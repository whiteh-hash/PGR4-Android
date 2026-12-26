/*
 * Project Gotham Racing 4 (ReXGlue static recompilation) — Android host shell.
 *
 * Gate A (docs/ANDROID_PORT.md): boot SDL3, enumerate input/audio providers,
 * create a Vulkan Android surface, load every ReXGlue Android runtime library
 * the recompiled game will need, and probe whether recompiled game code
 * (libpgr4_recompiled.so) has been provisioned yet.
 *
 * On-device visibility: the app now opens into a native Android launcher
 * (Pgr4LauncherActivity) that shows the system status (SDL3, Vulkan device,
 * ReXGlue runtime, game code) via JNI probes (NativeGate), persistent options
 * and an in-app log of the last Gate A run (gate_report.txt). The SDL shell
 * only flashes briefly for the Vulkan surface smoke or boots the title; its
 * verdict lines land both in logcat and in the launcher-visible report file:
 *   adb logcat -s PGR4SMOKE SDL
 *
 * Gate B: when recompiled game code is present and exports
 * pgr4_recompiled_entry, the shell hands the session over to the title app
 * (rex::app::TitleApp inside libpgr4_recompiled.so) instead of running the
 * smoke window: the SDK's SDL3 UI driver owns the window, Vulkan surface and
 * frame loop from there, and the shell process exits with the title's exit
 * code.
 *
 * No proprietary game content is used, read, or referenced here. The shell
 * never ships game data; users provide their own disc dump locally.
 */

#include <SDL3/SDL_main.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_system.h>
#include <SDL3/SDL_vulkan.h>

#include <android/log.h>
#include <jni.h>

/* VK_USE_PLATFORM_ANDROID_KHR is defined on the toolchain command line for
 * Android targets, which pulls vkCreateAndroidSurfaceKHR into vulkan.h. */
#include <vulkan/vulkan.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <algorithm>
#include <dirent.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#include <unwind.h>
#include <ucontext.h>
#include <mutex>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define SHELL_TAG "PGR4SMOKE"

static bool g_providers_listed = false;
static bool g_surface_created = false;
static bool g_required_runtime_loaded = false;
static std::string g_report_path;
static std::string g_stderr_log_path;
static std::string g_stdout_log_path;
static std::mutex g_report_mutex;

/* Count of allocator check failures seen this session (rate-limited for
 * logging: the first 20 and every 100th are recorded, the count is
 * summarized when the title session ends). */
static std::atomic<unsigned> g_allocator_errors{0};

static SDL_JoystickID g_touch_joystick_id = 0;
static SDL_Joystick* g_touch_joystick = nullptr;

static bool InitTouchGamepad()
{
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id = 0x1209;
    desc.product_id = 0x5047;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_LEFTX) |
                     (1u << SDL_GAMEPAD_AXIS_LEFTY) |
                     (1u << SDL_GAMEPAD_AXIS_RIGHTX) |
                     (1u << SDL_GAMEPAD_AXIS_RIGHTY) |
                     (1u << SDL_GAMEPAD_AXIS_LEFT_TRIGGER) |
                     (1u << SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_SOUTH) |
                       (1u << SDL_GAMEPAD_BUTTON_EAST) |
                       (1u << SDL_GAMEPAD_BUTTON_WEST) |
                       (1u << SDL_GAMEPAD_BUTTON_NORTH) |
                       (1u << SDL_GAMEPAD_BUTTON_START) |
                       (1u << SDL_GAMEPAD_BUTTON_BACK) |
                       (1u << SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) |
                       (1u << SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) |
                       (1u << SDL_GAMEPAD_BUTTON_DPAD_UP) |
                       (1u << SDL_GAMEPAD_BUTTON_DPAD_DOWN) |
                       (1u << SDL_GAMEPAD_BUTTON_DPAD_LEFT) |
                       (1u << SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    desc.name = "PGR4 Android Touch Controller";
    g_touch_joystick_id = SDL_AttachVirtualJoystick(&desc);
    if (!g_touch_joystick_id) {
        SDL_Log("touch gamepad attach failed: %s", SDL_GetError());
        return false;
    }
    g_touch_joystick = SDL_OpenJoystick(g_touch_joystick_id);
    if (!g_touch_joystick) {
        SDL_Log("touch gamepad open failed: %s", SDL_GetError());
        SDL_DetachVirtualJoystick(g_touch_joystick_id);
        g_touch_joystick_id = 0;
        return false;
    }
    SDL_SetJoystickPlayerIndex(g_touch_joystick, 0);
    SDL_Log("touch gamepad attached (SDL virtual joystick id=%u)", g_touch_joystick_id);
    return true;
}

extern "C" JNIEXPORT void JNICALL
Java_dev_whiteh_pgr4_Pgr4Activity_nativeSetSteer(JNIEnv*, jclass, jfloat value)
{
    if (g_touch_joystick) SDL_SetJoystickVirtualAxis(g_touch_joystick, SDL_GAMEPAD_AXIS_LEFTX,
        static_cast<Sint16>(SDL_clamp(value, -1.0f, 1.0f) * 32767.0f));
}
extern "C" JNIEXPORT void JNICALL
Java_dev_whiteh_pgr4_Pgr4Activity_nativeSetThrottle(JNIEnv*, jclass, jfloat value)
{
    if (g_touch_joystick) SDL_SetJoystickVirtualAxis(g_touch_joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,
        static_cast<Sint16>(SDL_clamp(value, 0.0f, 1.0f) * 32767.0f));
}
extern "C" JNIEXPORT void JNICALL
Java_dev_whiteh_pgr4_Pgr4Activity_nativeSetBrake(JNIEnv*, jclass, jfloat value)
{
    if (g_touch_joystick) SDL_SetJoystickVirtualAxis(g_touch_joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER,
        static_cast<Sint16>(SDL_clamp(value, 0.0f, 1.0f) * 32767.0f));
}
extern "C" JNIEXPORT void JNICALL
Java_dev_whiteh_pgr4_Pgr4Activity_nativeSetHandbrake(JNIEnv*, jclass, jboolean down)
{
    if (g_touch_joystick) SDL_SetJoystickVirtualButton(g_touch_joystick, SDL_GAMEPAD_BUTTON_WEST, down);
}
extern "C" JNIEXPORT void JNICALL
Java_dev_whiteh_pgr4_Pgr4Activity_nativeSetPause(JNIEnv*, jclass, jboolean down)
{
    if (g_touch_joystick) SDL_SetJoystickVirtualButton(g_touch_joystick, SDL_GAMEPAD_BUTTON_START, down);
}

/* Menu navigation (Gate C): the A/B/X/Y HUD cluster presses any SDL gamepad
 * button by its SDL_GamepadButton value, and the drag pad's vertical axis
 * drives LEFTY for up/down selection in the front-end menus. */
extern "C" JNIEXPORT void JNICALL
Java_dev_whiteh_pgr4_Pgr4Activity_nativeSetSteerY(JNIEnv*, jclass, jfloat value)
{
    if (g_touch_joystick) SDL_SetJoystickVirtualAxis(g_touch_joystick, SDL_GAMEPAD_AXIS_LEFTY,
        static_cast<Sint16>(SDL_clamp(value, -1.0f, 1.0f) * 32767.0f));
}
extern "C" JNIEXPORT void JNICALL
Java_dev_whiteh_pgr4_Pgr4Activity_nativeSetButton(JNIEnv*, jclass, jint sdl_button, jboolean down)
{
    if (!g_touch_joystick) return;
    if (sdl_button < 0 || sdl_button >= SDL_GAMEPAD_BUTTON_COUNT) return;
    SDL_SetJoystickVirtualButton(g_touch_joystick, static_cast<int>(sdl_button), down);
}


/* In-app log (the launcher's VER LOG button shows it): every Verdict line is
 * appended, so the last run is always visible inside the app, no adb needed. */
static void ReportAppend(const char* line)
{
    if (g_report_path.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_report_mutex);
    FILE* f = std::fopen(g_report_path.c_str(), "a");
    if (!f) {
        return;
    }
    std::fprintf(f, "%s\n", line);
    std::fclose(f);
}

/* logcat + report only: the SDL_Log mirror already appends SDL_Log output to
 * the report, so logging the verdict through SDL_Log too wrote every verdict
 * line twice in VER LOG. */
static void Verdict(const char* line)
{
    __android_log_print(ANDROID_LOG_INFO, SHELL_TAG, "%s", line);
    ReportAppend(line);
}

/* The SDK and the shell both report through SDL_Log, which on Android only
 * reaches logcat (adb-only). The launcher has no adb, so mirror INFO-and-up
 * messages into the in-app report: when Gate B fails, VER LOG shows the
 * exact SDK line (e.g. the real LaunchTitle failure reason) on the device. */
static void MirroredLogOutput(void* /*userdata*/, int category,
                              SDL_LogPriority priority, const char* message)
{
    int android_level = ANDROID_LOG_INFO;
    switch (priority) {
    case SDL_LOG_PRIORITY_TRACE:
    case SDL_LOG_PRIORITY_VERBOSE:
        android_level = ANDROID_LOG_VERBOSE;
        break;
    case SDL_LOG_PRIORITY_DEBUG:
        android_level = ANDROID_LOG_DEBUG;
        break;
    case SDL_LOG_PRIORITY_INFO:
        android_level = ANDROID_LOG_INFO;
        break;
    case SDL_LOG_PRIORITY_WARN:
        android_level = ANDROID_LOG_WARN;
        break;
    case SDL_LOG_PRIORITY_ERROR:
        android_level = ANDROID_LOG_ERROR;
        break;
    case SDL_LOG_PRIORITY_CRITICAL:
        android_level = ANDROID_LOG_FATAL;
        break;
    default:
        break;
    }
    if (priority >= SDL_LOG_PRIORITY_VERBOSE && priority <= SDL_LOG_PRIORITY_DEBUG) {
        /* keep logcat verbose, but do not flood the in-app report */
        __android_log_print(android_level, "SDL", "(%d) %s", category, message);
        return;
    }
    __android_log_print(android_level, "SDL", "(%d) %s", category, message);
    ReportAppend(message);
}

static void InstallLogMirror()
{
    /* SDL3 renamed the setter (SDL_LogSetOutputFunction -> SDL_SetLogOutputFunction). */
    SDL_SetLogOutputFunction(MirroredLogOutput, nullptr);
}

/* ---- Gate B crash diagnostics (0.8-controls) ----
 *
 * The title session runs in this process: a fatal signal inside the
 * recompiled game or the SDK runtime kills the process with NOTHING after
 * "booting title (Gate B)" in the in-app report — exactly the state the
 * on-device Gate B runs hit. The handler below records the signal, the
 * faulting address and a small backtrace (module + offset, matched against
 * a /proc/self/maps snapshot taken before the boot — no I/O in the handler)
 * into gate_report.txt, so VER LOG alone answers "what crashed, where".
 * Afterwards the default disposition is restored and the signal re-raised,
 * so the Android tombstone/debuggerd still capture the full trace.
 *
 * Writes use only write(2) on a pre-opened O_APPEND descriptor; the maps
 * lookup is a scan over an in-memory table. */

struct CrashModule {
    uintptr_t start;
    uintptr_t end;
    char name[112];
};
static CrashModule g_crash_modules[48];
static int g_crash_module_count = 0;
static int g_crash_fd = -1;      /* pre-opened report fd for the handler */
static void* g_crash_altstack = nullptr;

static void SnapshotModules()
{
    g_crash_module_count = 0;
    FILE* f = std::fopen("/proc/self/maps", "r");
    if (!f) {
        return;
    }
    char line[512];
    while (g_crash_module_count < 48 && std::fgets(line, sizeof(line), f)) {
        unsigned long start = 0;
        unsigned long end = 0;
        char perms[8] = {0};
        char path[256] = {0};
        if (std::sscanf(line, "%lx-%lx %7s %*x %*s %*s %255[^\n\r]",
                        &start, &end, perms, path) < 4) {
            continue;
        }
        if (!std::strchr(perms, 'x')) {
            continue;
        }
        const char* slash = std::strrchr(path, '/');
        const char* base = slash ? slash + 1 : path;
        if (!std::strstr(base, ".so")) {
            continue;
        }
        /* Keep the table small: the modules a game crash can plausibly
         * land in (runtime, GPU plugin, game code, host shell, libc). */
        const bool interesting = std::strstr(base, "librex") != nullptr ||
                                 std::strstr(base, "libpgr4") != nullptr ||
                                 std::strstr(base, "libSDL") != nullptr ||
                                 std::strstr(base, "libhook") != nullptr ||
                                 std::strcmp(base, "libc.so") == 0 ||
                                 std::strcmp(base, "libc++_shared.so") == 0 ||
                                 std::strcmp(base, "libvulkan.so") == 0;
        if (!interesting) {
            continue;
        }
        CrashModule& m = g_crash_modules[g_crash_module_count++];
        m.start = start;
        m.end = end;
        std::snprintf(m.name, sizeof(m.name), "%s", base);
    }
    std::fclose(f);
    SDL_Log("crash handler: %d modules snapshotted", g_crash_module_count);
}

static const CrashModule* ModuleFor(uintptr_t addr)
{
    for (int i = 0; i < g_crash_module_count; ++i) {
        if (addr >= g_crash_modules[i].start && addr < g_crash_modules[i].end) {
            return &g_crash_modules[i];
        }
    }
    return nullptr;
}

static const char* SignalName(int sig)
{
    switch (sig) {
    case SIGSEGV: return "SIGSEGV";
    case SIGBUS:  return "SIGBUS";
    case SIGFPE:  return "SIGFPE";
    case SIGILL:  return "SIGILL";
    case SIGABRT: return "SIGABRT";
    default:      return "signal";
    }
}

struct BacktraceBuffer {
    uintptr_t pcs[24];
    int count;
};

static _Unwind_Reason_Code CollectFrame(struct _Unwind_Context* ctx, void* arg)
{
    BacktraceBuffer* buf = static_cast<BacktraceBuffer*>(arg);
    if (buf->count >= static_cast<int>(sizeof(buf->pcs) / sizeof(buf->pcs[0]))) {
        return _URC_END_OF_STACK;
    }
    const uintptr_t pc = _Unwind_GetIP(ctx);
    if (pc != 0) {
        buf->pcs[buf->count++] = pc;
    }
    return _URC_NO_REASON;
}

/* Only async-signal-safe calls below: write(2) on a pre-opened fd, strlen,
 * snprintf into stack buffers. Anything heavier must happen before. */
static void CrashWrite(const char* s)
{
    if (g_crash_fd >= 0) {
        const ssize_t written = ::write(g_crash_fd, s, std::strlen(s));
        (void)written;
    }
}

static void CrashHandler(int sig, siginfo_t* info, void* uctx)
{
    /* uctx is consumed on aarch64 (exact faulting PC); keep the handler
     * warning-clean on every target. */
    (void)uctx;
    CrashWrite("\n---- CRASH ----\n");
    char line[192];
    std::snprintf(line, sizeof(line), "PGR4SMOKE: CRASH signal %d (%s) si_code %d fault addr 0x%llx\n",
                  sig, SignalName(sig), info ? info->si_code : 0,
                  static_cast<unsigned long long>(
                      info && info->si_addr ? reinterpret_cast<uintptr_t>(info->si_addr) : 0u));
    CrashWrite(line);

    const uintptr_t fault = info && info->si_addr
        ? reinterpret_cast<uintptr_t>(info->si_addr) : 0u;
    if (fault != 0) {
        const CrashModule* m = ModuleFor(fault);
        if (m) {
            std::snprintf(line, sizeof(line), "crash address inside %.96s +0x%lx\n",
                          m->name, static_cast<unsigned long>(fault - m->start));
            CrashWrite(line);
        }
    }

#if defined(__aarch64__)
    /* Exact faulting PC straight from the signal context (bionic aarch64). */
    const ucontext_t* uc = static_cast<const ucontext_t*>(uctx);
    if (uc) {
        const uintptr_t pc = static_cast<uintptr_t>(uc->uc_mcontext.pc);
        const CrashModule* m = ModuleFor(pc);
        if (m) {
            std::snprintf(line, sizeof(line), "fault pc 0x%llx in %.96s +0x%lx\n",
                          static_cast<unsigned long long>(pc), m->name,
                          static_cast<unsigned long>(pc - m->start));
        } else {
            std::snprintf(line, sizeof(line), "fault pc 0x%llx (modulo no identificado)\n",
                          static_cast<unsigned long long>(pc));
        }
        CrashWrite(line);
    }
#endif

    BacktraceBuffer bt{};
    _Unwind_Backtrace(CollectFrame, &bt);
    CrashWrite("backtrace (modulo + offset):\n");
    for (int i = 0; i < bt.count; ++i) {
        const CrashModule* m = ModuleFor(bt.pcs[i]);
        if (m) {
            std::snprintf(line, sizeof(line), "  #%02d pc 0x%llx %.96s +0x%lx\n",
                          i, static_cast<unsigned long long>(bt.pcs[i]), m->name,
                          static_cast<unsigned long>(bt.pcs[i] - m->start));
        } else {
            std::snprintf(line, sizeof(line), "  #%02d pc 0x%llx <anonimo>\n",
                          i, static_cast<unsigned long long>(bt.pcs[i]));
        }
        CrashWrite(line);
    }
    CrashWrite("---- fin CRASH (el tombstone de Android conserva el trazo completo) ----\n");

    /* Chain to the default disposition: restore, unblock, re-raise so the
     * system tombstone still happens; never return from the handler. */
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_DFL;
    ::sigaction(sig, &sa, nullptr);
    sigset_t empty;
    sigemptyset(&empty);
    ::sigprocmask(SIG_SETMASK, &empty, nullptr);
    ::raise(sig);
    ::_exit(128 + sig);
}

static void InstallCrashHandler()
{
    if (g_report_path.empty()) {
        SDL_Log("crash handler: report path not set, skipping");
        return;
    }
    if (g_crash_fd >= 0) {
        SnapshotModules();
        return;
    }
    g_crash_fd = ::open(g_report_path.c_str(), O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (g_crash_fd < 0) {
        SDL_Log("crash handler: cannot open report (%s)", std::strerror(errno));
        return;
    }
    SnapshotModules();
    g_crash_altstack = std::malloc(64 * 1024);
    if (g_crash_altstack) {
        stack_t stack_desc;
        std::memset(&stack_desc, 0, sizeof(stack_desc));
        stack_desc.ss_sp = g_crash_altstack;
        stack_desc.ss_size = 64 * 1024;
        stack_desc.ss_flags = 0;
        if (::sigaltstack(&stack_desc, nullptr) != 0) {
            SDL_Log("crash handler: sigaltstack failed (%s)", std::strerror(errno));
        }
    }
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = CrashHandler;
    sa.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    const int monitored[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT };
    for (int s : monitored) {
        if (::sigaction(s, &sa, nullptr) != 0) {
            SDL_Log("crash handler: sigaction(%d) failed (%s)", s, std::strerror(errno));
        }
    }
    SDL_Log("crash handler installed: fatal signals land in gate_report.txt");
}

/* Long Gate C sessions mirror every SDK INFO line into the report forever;
 * cap the file so the launcher's VER LOG stays responsive: past 2 MiB only
 * the last 512 KiB survive. Runs at launch, before anything appends. */
static void TrimFileIfLarge(const std::string& path)
{
    if (path.empty()) {
        return;
    }
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return;
    }
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return;
    }
    const long size = std::ftell(f);
    constexpr long kCapBytes = 2 * 1024 * 1024;
    constexpr long kKeepBytes = 512 * 1024;
    if (size <= kCapBytes) {
        std::fclose(f);
        return;
    }
    if (std::fseek(f, size - kKeepBytes, SEEK_SET) != 0) {
        std::fclose(f);
        return;
    }
    int skip;
    while ((skip = std::fgetc(f)) != EOF && skip != '\n') {
    }
    const std::string temp_path = path + ".tmp";
    FILE* out = std::fopen(temp_path.c_str(), "wb");
    if (!out) {
        std::fclose(f);
        return;
    }
    char buf[8192];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        std::fwrite(buf, 1, n, out);
    }
    std::fclose(f);
    std::fclose(out);
    std::rename(temp_path.c_str(), path.c_str());
}

static void TrimReportIfLarge()
{
    TrimFileIfLarge(g_report_path);
}

/* C stderr vanishes on Android (app stderr is /dev/null, and only debuggable
 * adb sessions can read logcat's stderr copy), yet third-party and runtime C
 * code reports real failures through it: C asserts, fortify checks and the
 * SDK host allocator's pre-abort "host allocator: %p: ..." fprintf.
 * Mirror it into <files>/stderr.log (unbuffered, appended) so the launcher's
 * VER LOG shows it next to gate_report.txt. */
static void RedirectStderrToLog()
{
    if (g_stderr_log_path.empty()) {
        return;
    }
    if (!std::freopen(g_stderr_log_path.c_str(), "ab", stderr)) {
        SDL_Log("stderr redirect to %s failed: %s", g_stderr_log_path.c_str(),
                std::strerror(errno));
        return;
    }
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    SDL_Log("process stderr mirrored to %s", g_stderr_log_path.c_str());
}

/* Same treatment for C stdout: the SDK's logger writes its console sink to
 * stdout ("Write to the console", logger.h), and that channel is /dev/null
 * on Android too. Its in-file log lives under <app.root>/logs (surfaced by
 * the launcher), but pre-log-file output only ever reached stdout, so the
 * session-end failure lines were invisible on device. */
static void RedirectStdoutToLog()
{
    if (g_stdout_log_path.empty()) {
        return;
    }
    if (!std::freopen(g_stdout_log_path.c_str(), "ab", stdout)) {
        SDL_Log("stdout redirect to %s failed: %s", g_stdout_log_path.c_str(),
                std::strerror(errno));
        return;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SDL_Log("process stdout mirrored to %s", g_stdout_log_path.c_str());
}

/* ---- Host allocator error handler (0.9-gateb-alloc) ----
 *
 * librexbase's tagged allocator validates every block on free and, without
 * a handler, reports to stderr and calls rex::platform::Break() + abort()
 * (host_alloc.cpp ReportError -> SIGABRT, the Gate B crash of run #15).
 * With a handler installed, ReportError calls the handler and RETURNS: the
 * session survives, the unfreed block leaks, and the evidence lands in the
 * report. The root cause of the 0.9 abort is fixed at build time
 * (_LIBCPP_DISABLE_EXTERN_TEMPLATE, see apply_rexglue_android.py and
 * docs/ANDROID_PORT.md), so this handler is the safety net for any other
 * allocator check failure discovered later in Gate C. */
typedef void (*RexBlockErrorHandlerFn)(unsigned error, const void* ptr);
typedef RexBlockErrorHandlerFn (*RexSetBlockErrorHandlerFn)(RexBlockErrorHandlerFn);

static void AllocatorErrorHandler(unsigned error, const void* ptr)
{
    static const char* const kText[] = {
        "foreign pointer or double free (kForeignPointer)",
        "freed with the other form of new/delete (kTypeMismatch)",
        "sized delete size mismatch (kSizeMismatch)",
    };
    const unsigned kind = error & 0xffu;
    const char* text = kind < 3 ? kText[kind] : "unknown block error";
    /* Rate-limit: a flood here once buried the real failure line under
     * hundreds of repeats (0.9.1). First 20 events + every 100th. */
    const unsigned event = g_allocator_errors.fetch_add(1, std::memory_order_relaxed) + 1;
    if (event > 20 && event % 100 != 0) {
        return;
    }
    char line[192];
    std::snprintf(line, sizeof(line),
                  "PGR4SMOKE: WARN host allocator #%u: %p: %s (leaking, session continues)",
                  event, ptr, text);
    __android_log_print(ANDROID_LOG_WARN, SHELL_TAG, "%s", line);
    ReportAppend(line);
}

static void InstallAllocatorErrorHandler()
{
    void* rexbase = dlopen("librexbase.so", RTLD_LAZY | RTLD_NOLOAD);
    if (!rexbase) {
        SDL_Log("allocator error handler: librexbase.so not loaded, skipped");
        return;
    }
    const auto set_handler = reinterpret_cast<RexSetBlockErrorHandlerFn>(
        dlsym(rexbase,
              "_ZN3rex6memory6detail20SetBlockErrorHandlerEPFvNS1_10BlockErrorEPKvE"));
    if (!set_handler) {
        SDL_Log("allocator error handler: SetBlockErrorHandler missing: %s", dlerror());
        return;
    }
    set_handler(AllocatorErrorHandler);
    Verdict("PGR4SMOKE: allocator error handler installed (check failures log "
            "and leak instead of abort)");
}

/* Pgr4Activity.showResultToast(String) posts a Toast on the UI thread. A
 * toast is drawn by the system and survives process exit, so even an early
 * FAIL that quits the process is visible without adb. */
static void ShowToast(const char* text)
{
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) {
        SDL_Log("toast skipped (no JNI env/activity): %s", text);
        return;
    }
    jclass cls = env->GetObjectClass(activity);
    if (!cls) {
        env->ExceptionClear();
        return;
    }
    const jmethodID mid = env->GetMethodID(cls, "showResultToast", "(Ljava/lang/String;)V");
    if (!mid) {
        env->ExceptionClear();
        env->DeleteLocalRef(cls);
        return;
    }
    const jstring str = env->NewStringUTF(text);
    if (str) {
        env->CallVoidMethod(activity, mid, str);
        env->DeleteLocalRef(str);
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
    }
    env->DeleteLocalRef(cls);
}

/* Human-readable, on-phone verdict detail for a failed phase. */
static void FailToast(const char* detail)
{
    char toast[160];
    std::snprintf(toast, sizeof(toast),
                  "Gate A: FAIL — %s. Detalle en el launcher.", detail);
    ShowToast(toast);
}

static std::string FailDetail()
{
    std::string detail;
    if (!g_providers_listed) {
        detail += "proveedores SDL ";
    }
    if (!g_required_runtime_loaded) {
        detail += "runtime ReXGlue ";
    }
    if (!g_surface_created) {
        detail += "superficie Vulkan ";
    }
    if (detail.empty()) {
        detail = "incompleto";
    }
    return detail;
}

/* ---- Phase 1 helpers: provider inventory (proven SRTT host code) ---- */

static void LogProviders()
{
    const char* video_driver = SDL_GetCurrentVideoDriver();
    SDL_Log("video driver: %s", video_driver ? video_driver : "(none)");

    const int audio_driver_count = SDL_GetNumAudioDrivers();
    for (int i = 0; i < audio_driver_count; ++i) {
        SDL_Log("audio driver[%d]: %s", i, SDL_GetAudioDriver(i));
    }
    const char* audio_driver = SDL_GetCurrentAudioDriver();
    SDL_Log("audio driver in use: %s", audio_driver ? audio_driver : "(none)");

    int playback_count = 0;
    SDL_AudioDeviceID* playback = SDL_GetAudioPlaybackDevices(&playback_count);
    if (playback) {
        for (int i = 0; i < playback_count; ++i) {
            SDL_Log("audio playback[%d]: %s", i, SDL_GetAudioDeviceName(playback[i]));
        }
        SDL_free(playback);
    } else {
        SDL_Log("audio playback enumeration failed: %s", SDL_GetError());
    }

    int gamepad_count = 0;
    SDL_JoystickID* gamepads = SDL_GetGamepads(&gamepad_count);
    if (gamepads) {
        for (int i = 0; i < gamepad_count; ++i) {
            const char* name = SDL_GetGamepadNameForID(gamepads[i]);
            SDL_Log("gamepad[%d]: %s", i, name ? name : "(unnamed)");
        }
        SDL_free(gamepads);
        if (gamepad_count == 0) {
            SDL_Log("gamepads: none attached (touch overlay covers input for now)");
        }
    } else {
        SDL_Log("gamepad enumeration failed: %s", SDL_GetError());
    }
    g_providers_listed = true;
}

/* ---- Phase 2 helpers: Vulkan device inventory ---- */

static void LogVulkanDevices(VkInstance instance, PFN_vkEnumeratePhysicalDevices enum_devices,
                             PFN_vkGetPhysicalDeviceProperties get_props)
{
    if (!instance || !enum_devices || !get_props) {
        return;
    }
    uint32_t count = 0;
    if (enum_devices(instance, &count, nullptr) != VK_SUCCESS || count == 0) {
        Verdict("PGR4SMOKE: no Vulkan physical devices found");
        return;
    }
    VkPhysicalDevice* devices = static_cast<VkPhysicalDevice*>(
        SDL_malloc(sizeof(VkPhysicalDevice) * count));
    if (!devices) {
        return;
    }
    if (enum_devices(instance, &count, devices) == VK_SUCCESS) {
        for (uint32_t i = 0; i < count; ++i) {
            VkPhysicalDeviceProperties props{};
            get_props(devices[i], &props);
            SDL_Log("vulkan device[%u]: %s (api %u.%u.%u, driver %u.%u.%u)",
                    i, props.deviceName,
                    VK_API_VERSION_MAJOR(props.apiVersion),
                    VK_API_VERSION_MINOR(props.apiVersion),
                    VK_API_VERSION_PATCH(props.apiVersion),
                    VK_API_VERSION_MAJOR(props.driverVersion),
                    VK_API_VERSION_MINOR(props.driverVersion),
                    VK_API_VERSION_PATCH(props.driverVersion));
        }
    }
    SDL_free(devices);
}

/* ---- Phase 3: ReXGlue Android runtime ---- */

/* The GPU plugin name moved between SDK releases (rexgpu-xenos-vulkan on the
 * pinned v0.13.1, rexgpu-xenos elsewhere), so accept either. */
static bool LoadGpuPlugin()
{
    const char* candidates[] = {
        "librexgpu-xenos-vulkan.so",
        "librexgpu-xenos.so",
        "librexgpu-xenos-vk.so",
    };
    for (const char* name : candidates) {
        void* handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (handle) {
            SDL_Log("runtime: %s loaded", name);
            /* Kept loaded deliberately: the runtime registers module providers
             * at load time and stays resident for the whole game session. */
            return true;
        }
        SDL_Log("runtime: %s not present (%s)", name, dlerror());
    }
    return false;
}

static void LoadRequiredRuntime()
{
    /* Core set every recompiled title links against. A missing entry is a
     * packaging bug: the APK must stage the whole out/ directory. */
    const char* required[] = {
        "librexbase.so",
        "librexkernel.so",
        "librexppc.so",
    };
    bool all_loaded = true;
    for (const char* name : required) {
        void* handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (handle) {
            SDL_Log("runtime: %s loaded", name);
        } else {
            all_loaded = false;
            Verdict("PGR4SMOKE: FAIL runtime library missing");
            SDL_Log("runtime: %s failed: %s", name, dlerror());
        }
    }
    if (!LoadGpuPlugin()) {
        all_loaded = false;
        Verdict("PGR4SMOKE: FAIL Xenos GPU plugin missing");
    }
    g_required_runtime_loaded = all_loaded;
}

/* Full inventory: whatever librex*.so the APK ships, from the app lib dir
 * (Android exports it to the process as LD_LIBRARY_PATH). Informational. */
static void LogRuntimeInventory()
{
    const char* ld_path = getenv("LD_LIBRARY_PATH");
    if (!ld_path || !*ld_path) {
        SDL_Log("runtime inventory: LD_LIBRARY_PATH not set, skipping scan");
        return;
    }
    std::string first_dir;
    const char* colon = std::strchr(ld_path, ':');
    first_dir.assign(ld_path, colon ? static_cast<size_t>(colon - ld_path) : std::strlen(ld_path));

    DIR* dir = opendir(first_dir.c_str());
    if (!dir) {
        SDL_Log("runtime inventory: cannot open %s (%s)", first_dir.c_str(), strerror(errno));
        return;
    }
    int rex_count = 0;
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
        const std::string name = entry->d_name;
        if (name.size() < 10 || name.compare(0, 6, "librex") != 0 ||
            name.compare(name.size() - 3, 3, ".so") != 0) {
            continue;
        }
        ++rex_count;
        void* handle = dlopen(name.c_str(), RTLD_NOW | RTLD_LOCAL);
        SDL_Log("runtime[%d]: %s %s", rex_count, name.c_str(), handle ? "ok" : "FAILED");
        /* intentionally no dlclose: stay resident like a game session */
    }
    closedir(dir);
    SDL_Log("runtime inventory: %d librex* modules in %s", rex_count, first_dir.c_str());
}

/* ---- Phase 4: recompiled game code probe and Gate B entry ---- */

/* Exported by game/pgr4_android_bridge.cpp inside libpgr4_recompiled.so. */
using GameEntryFn = int (*)(int, char**);
using GameImageMarkerFn = int (*)();

static void* ProbeGameCode()
{
    void* game = dlopen("libpgr4_recompiled.so", RTLD_NOW | RTLD_LOCAL);
    if (game) {
        const auto marker = reinterpret_cast<GameImageMarkerFn>(
            dlsym(game, "pgr4_recompiled_has_game_image"));
        if (!marker || marker() != 1) {
            Verdict("PGR4SMOKE: bridge stub detected — no generated PGR4 image; refusing Gate B");
            dlclose(game);
            return nullptr;
        }
        Verdict("PGR4SMOKE: generated PGR4 game image present (libpgr4_recompiled.so)");
        /* Kept loaded; the entry below runs the title for the whole session. */
    } else {
        SDL_Log("game: libpgr4_recompiled.so absent (%s)", dlerror());
        Verdict("PGR4SMOKE: game code absent (expected until you run codegen with your own disc)");
    }
    return game;
}

/* ---- Gate C data wiring: title.game_root (CLI --game_data_root) ----
 *
 * The SDK refuses to boot a title without it: TitleApp::LaunchTitle fails
 * with "--game_data_root was not provided" and TitleState::Load additionally
 * Stats game:\default.xex against the mounted game partition. IMPORTAR JUEGO
 * (Pgr4LauncherActivity.importTree) stages the user's game tree at
 * <external files dir>/whiteh/pgr4-android — the app-scoped EXTERNAL dir
 * (SDL_GetAndroidExternalStoragePath), not SDL_GetPrefPath, which resolves
 * to the INTERNAL /data dir that --app.root uses for config/logs/user data.
 */

static bool IsFile(const std::string& path)
{
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

static bool IsDir(const std::string& path)
{
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

/* The import keeps the user's source structure, so default.xex may sit below
 * the staged root. Bounded depth-first search for the folder that contains
 * it; "" when nothing within `depth` holds one. */
static std::string FindXexFolder(const std::string& root, int depth)
{
    if (IsFile(root + "/default.xex")) {
        return root;
    }
    if (depth <= 0) {
        return {};
    }
    DIR* dir = opendir(root.c_str());
    if (!dir) {
        return {};
    }
    std::vector<std::string> subdirs;
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
        const std::string name = entry->d_name;
        if (name == "." || name == "..") {
            continue;
        }
        const std::string child = root + "/" + name;
        if (IsDir(child)) {
            subdirs.push_back(child);
        }
    }
    closedir(dir);
    for (const std::string& child : subdirs) {
        std::string found = FindXexFolder(child, depth - 1);
        if (!found.empty()) {
            return found;
        }
    }
    return {};
}

static std::string ResolveGameDataRoot()
{
    /* Explicit override, settable from Java without rebuilding the shell. */
    if (const char* staged = std::getenv("PGR4_GAME_DATA_ROOT"); staged && *staged) {
        SDL_Log("game data root: PGR4_GAME_DATA_ROOT=%s", staged);
        return staged;
    }
    const char* ext = SDL_GetAndroidExternalStoragePath();
    if (!ext || !*ext) {
        return {};
    }
    return FindXexFolder(std::string(ext) + "/whiteh/pgr4-android", 3);
}

/* ---- Title Update assurance (0.9.2-gateb-tu) ----
 *
 * TitleApp::Shutdown returns "1 when a step failed" (include/rex/app/app.h):
 * the silent "exit code 1" of the 0.9.x runs is a failed Init/LaunchTitle,
 * and upstream refuses to launch without the Title Update (docs/CODEGEN.md).
 * The 12:59 on-device report booted WITHOUT --update_data_root (no
 * "update data root:" line): IMPORTAR JUEGO keeps the dump's own layout, so
 * the update arrives as a TitleUpdate/ folder somewhere else, a loose
 * already-patched XEX (TitleUpdate_default.xex), or the TU_ STFS package
 * that the PC pipeline extracts but the phone previously did not.
 *
 * This block stages <game_data_root>/TitleUpdate/default.xex from any of
 * those before booting — search, copy, or on-device STFS extraction (SHA-1
 * verified against the package's own hash tables) — and fails the boot with
 * a loud verdict when nothing usable is found, instead of the silent exit 1.
 *
 * The STFS reader mirrors tools/stfs.py offsets exactly (Xenia-derived
 * layout, cross-checked against real Microsoft-signed packages and the
 * synthetic fixtures of tools/test_stfs.py).
 */
/* The STFS reader + SHA-1 live in pgr4_stfs.h, shared with
 * scripts/test_stfs_native.cpp so the synthetic-package fixtures of
 * tools/test_stfs.py validate the shipped code byte for byte. */
#include "pgr4_stfs.h"

/* XEX2 magic check on the first four bytes. */
static bool LooksLikeXex(const std::string& path)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    unsigned char magic[4] = {0, 0, 0, 0};
    const size_t n = std::fread(magic, 1, 4, f);
    std::fclose(f);
    return n == 4 && std::memcmp(magic, "XEX2", 4) == 0;
}

static bool CopyFileTo(const std::string& src, const std::string& dst,
                       unsigned long long* bytes_out)
{
    FILE* in = std::fopen(src.c_str(), "rb");
    if (!in) {
        return false;
    }
    FILE* out = std::fopen(dst.c_str(), "wb");
    if (!out) {
        std::fclose(in);
        return false;
    }
    char buf[256 * 1024];
    unsigned long long total = 0;
    size_t n;
    bool ok = true;
    while ((n = std::fread(buf, 1, sizeof(buf), in)) > 0) {
        if (std::fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
        total += n;
    }
    const bool read_err = std::ferror(in) != 0;
    std::fclose(in);
    if (std::fclose(out) != 0) {
        ok = false;
    }
    if (!ok || read_err) {
        ::remove(dst.c_str());
        return false;
    }
    if (bytes_out) {
        *bytes_out = total;
    }
    return true;
}

namespace pgr4_tu {

struct UpdateCandidate {
    std::string path; /* folder (kind 0) or file (kind 1/2) */
    int kind;         /* 0 = TitleUpdate/default.xex folder, 1 = loose
                         *titleupdate*.xex, 2 = TU_ XContent package */
};

/* Bounded depth-first collection, best candidates first at every level:
 * a real TitleUpdate folder beats a loose patched XEX beats a package. */
void CollectUpdateCandidates(const std::string& dir, int depth,
                             std::vector<UpdateCandidate>* out)
{
    const std::string folder = dir + "/TitleUpdate";
    if (IsDir(folder) && IsFile(folder + "/default.xex")) {
        out->push_back({folder, 0});
        return;
    }
    if (depth <= 0) {
        return;
    }
    DIR* d = opendir(dir.c_str());
    if (!d) {
        return;
    }
    std::vector<std::string> subdirs;
    struct dirent* entry = nullptr;
    while ((entry = readdir(d)) != nullptr) {
        const std::string name = entry->d_name;
        if (name == "." || name == "..") {
            continue;
        }
        const std::string child = dir + "/" + name;
        const std::string lower = ToLowerCopy(name);
        if (IsDir(child)) {
            subdirs.push_back(child);
            continue;
        }
        if (out->size() >= 12) {
            continue;
        }
        if (lower.find("titleupdate") != std::string::npos &&
            lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".xex") == 0) {
            out->push_back({child, 1});
        } else if (lower.compare(0, 3, "tu_") == 0) {
            FILE* f = std::fopen(child.c_str(), "rb");
            unsigned char magic[4] = {0, 0, 0, 0};
            const size_t n = f ? std::fread(magic, 1, 4, f) : 0;
            if (f) {
                std::fclose(f);
            }
            if (n == 4 && (std::memcmp(magic, "PIRS", 4) == 0 ||
                           std::memcmp(magic, "CON ", 4) == 0 ||
                           std::memcmp(magic, "LIVE", 4) == 0)) {
                out->push_back({child, 2});
            }
        }
    }
    closedir(d);
    for (const std::string& child : subdirs) {
        CollectUpdateCandidates(child, depth - 1, out);
        if (std::any_of(out->begin(), out->end(),
                        [](const UpdateCandidate& c) { return c.kind == 0; })) {
            return;
        }
    }
}

}  // namespace pgr4_tu

/* Stages <game_data_root>/TitleUpdate/default.xex. Returns false (with the
 * reason already in the report) when nothing usable is found — RunGateBBoot
 * then fails the boot BEFORE the title session, so a missing update can no
 * longer surface as the silent "exit code 1". */
static bool EnsureTitleUpdate(const std::string& game_data_root, std::string* update_root)
{
    const std::string target_dir = game_data_root + "/TitleUpdate";
    const std::string target_xex = target_dir + "/default.xex";
    if (IsFile(target_xex)) {
        *update_root = target_dir;
        Verdict("PGR4SMOKE: Title Update presente en TitleUpdate/default.xex");
        return true;
    }
    Verdict("PGR4SMOKE: WARN falta TitleUpdate/default.xex (LaunchTitle no arranca sin "
            "Title Update); buscando en el árbol importado...");

    std::vector<pgr4_tu::UpdateCandidate> candidates;
    pgr4_tu::CollectUpdateCandidates(game_data_root, 3, &candidates);

    for (const pgr4_tu::UpdateCandidate& cand : candidates) {
        if (cand.kind == 0) {
            *update_root = cand.path;
            Verdict("PGR4SMOKE: PASS Title Update hallado en otra carpeta del árbol");
            SDL_Log("update root moved: %s", cand.path.c_str());
            return true;
        }
        if (cand.kind == 1) {
            char line[256];
            std::snprintf(line, sizeof(line), "PGR4SMOKE: copiando XEX con TU aplicado %.160s",
                          cand.path.c_str());
            Verdict(line);
            ::mkdir(target_dir.c_str(), 0755);
            unsigned long long bytes = 0;
            ::remove(target_xex.c_str());
            if (!CopyFileTo(cand.path, target_xex, &bytes)) {
                Verdict("PGR4SMOKE: WARN la copia del XEX falló");
                continue;
            }
            if (!LooksLikeXex(target_xex)) {
                Verdict("PGR4SMOKE: WARN el archivo copiado no es XEX2");
                ::remove(target_xex.c_str());
                continue;
            }
            std::snprintf(line, sizeof(line),
                          "PGR4SMOKE: PASS Title Update preparado (%llu bytes copiados)", bytes);
            Verdict(line);
            *update_root = target_dir;
            return true;
        }
        if (cand.kind == 2) {
            char line[256];
            std::snprintf(line, sizeof(line), "PGR4SMOKE: extrayendo paquete STFS %.160s",
                          cand.path.c_str());
            Verdict(line);
            pgr4_tu::StfsPackage pkg;
            std::string error;
            if (!pgr4_tu::OpenPackage(cand.path, &pkg, &error)) {
                std::snprintf(line, sizeof(line), "PGR4SMOKE: WARN paquete ilegible: %.160s",
                              error.c_str());
                Verdict(line);
                continue;
            }
            SDL_Log("stfs: title %08X, versión %s (base %s)", pkg.title_id,
                    pgr4_tu::VersionText(pkg.version).c_str(),
                    pgr4_tu::VersionText(pkg.base_version).c_str());
            std::vector<pgr4_tu::StfsEntry> entries;
            if (!pkg.WalkFileTable(&entries)) {
                Verdict("PGR4SMOKE: WARN tabla de archivos STFS ilegible");
                pgr4_tu::ClosePackage(&pkg);
                continue;
            }
            pkg.entry_count = static_cast<unsigned>(entries.size());
            const pgr4_tu::StfsEntry* xex = nullptr;
            for (const pgr4_tu::StfsEntry& e : entries) {
                if (!e.is_directory && e.length > 0 &&
                    pgr4_tu::ToLowerCopy(e.name) == "default.xex") {
                    xex = &e;
                    break;
                }
            }
            if (!xex) {
                Verdict("PGR4SMOKE: WARN el paquete no lleva default.xex (TU delta-only: "
                        "se necesita el flujo xextool del PC, docs/CODEGEN.md)");
                pgr4_tu::ClosePackage(&pkg);
                continue;
            }
            ::mkdir(target_dir.c_str(), 0755);
            ::remove(target_xex.c_str());
            unsigned verified = 0;
            if (!pkg.ExtractFile(*xex, target_xex, &verified, &error)) {
                std::snprintf(line, sizeof(line), "PGR4SMOKE: WARN extracción falló: %.160s",
                              error.c_str());
                Verdict(line);
                pgr4_tu::ClosePackage(&pkg);
                continue;
            }
            pgr4_tu::ClosePackage(&pkg);
            if (!LooksLikeXex(target_xex)) {
                Verdict("PGR4SMOKE: WARN el extraído no es XEX2");
                ::remove(target_xex.c_str());
                continue;
            }
            std::snprintf(line, sizeof(line),
                          "PGR4SMOKE: PASS Title Update extraído y verificado (%u bloques SHA-1 ok)",
                          verified);
            Verdict(line);
            *update_root = target_dir;
            return true;
        }
    }
    if (candidates.empty()) {
        Verdict("PGR4SMOKE: FAIL Gate B sin Title Update: no hay TitleUpdate/, "
                "ni *titleupdate*.xex, ni paquete TU_* en el árbol importado");
    } else {
        Verdict("PGR4SMOKE: FAIL Gate B sin Title Update utilizable — revisa las "
                "líneas WARN y vuelve a IMPORTAR JUEGO");
    }
    return false;
}

/* Gate B: run the title session inside this process. The bridge's entry does
 * the full TitleApp lifecycle (Init -> LaunchTitle -> Run -> Shutdown) on
 * this thread and returns the title's exit code. */
static int RunGateBBoot(void* game_lib, const char* pref_path)
{
    /* Gate C data gate: without title.game_root the SDK's LaunchTitle fails
     * with "--game_data_root was not provided" and the session never starts
     * (black SDL surface under the touch HUD). Fail early with a visible
     * verdict instead of a silent boot attempt. */
    const std::string game_data_root = ResolveGameDataRoot();
    if (game_data_root.empty() || !IsFile(game_data_root + "/default.xex")) {
        Verdict("PGR4SMOKE: FAIL Gate B game data missing — run IMPORTAR JUEGO "
                "(default.xex + Title Update) and try again");
        ShowToast("PGR4: faltan los datos del juego importado (IMPORTAR JUEGO) — Gate B cancelado");
        return 1;
    }
    SDL_Log("game data root: %s", game_data_root.c_str());

    /* LaunchTitle also refuses to boot without the Title Update; with the
     * 0.9.x shell it failed as a silent "exit code 1" (no SDK line on stderr
     * or SDL_Log reached the report). Stage it — search, copy or on-device
     * STFS extraction — and fail the boot HERE with a clear verdict when
     * nothing usable is staged. */
    std::string update_root;
    if (!EnsureTitleUpdate(game_data_root, &update_root)) {
        ShowToast("PGR4: falta el Title Update (LaunchTitle no arranca sin él) — abre VER LOG");
        return 1;
    }

    GameEntryFn entry = reinterpret_cast<GameEntryFn>(
        dlsym(game_lib, "pgr4_recompiled_entry"));
    if (!entry) {
        Verdict("PGR4SMOKE: FAIL game entry missing (pgr4_recompiled_entry)");
        SDL_Log("game: dlsym(pgr4_recompiled_entry) failed: %s", dlerror());
        SDL_Log("game: rebuild libpgr4_recompiled.so from game/CMakeLists.txt "
                "(docs/CODEGEN.md)");
        ShowToast("PGR4: el APK no exporta pgr4_recompiled_entry — instalaste "
                  "un APK sin el código del juego");
        return 1;
    }
    Verdict("PGR4SMOKE: game entry resolved — booting title (Gate B)");

    /* argv the title app receives. --gpu.driver=vulkan selects the Xenos
     * Vulkan provider (the Android runtime ships no other GPU driver);
     * --app.root points the SDK's app.* path settings at the app-private
     * data dir where config, logs and saves live; --game_data_root sets
     * title.game_root, the game tree IMPORTAR JUEGO staged, mounted as
     * game:/d:. */
    std::vector<std::string> arg_storage;
    arg_storage.emplace_back("pgr4_recompiled");
    arg_storage.emplace_back("--gpu.driver=vulkan");
    if (pref_path && *pref_path) {
        arg_storage.emplace_back(std::string("--app.root=") + pref_path);
    }
    arg_storage.emplace_back(std::string("--game_data_root=") + game_data_root);
    /* EnsureTitleUpdate staged (or found) the update tree; pass it always —
     * LaunchTitle refuses to boot without it. */
    arg_storage.emplace_back(std::string("--update_data_root=") + update_root);
    SDL_Log("update data root: %s", update_root.c_str());
    std::vector<char*> argv;
    argv.reserve(arg_storage.size());
    for (std::string& arg : arg_storage) {
        argv.push_back(arg.data());
    }
    SDL_Log("game: title argv:");
    for (const char* arg : argv) {
        SDL_Log("game:   %s", arg);
    }

    const int exit_code = entry(static_cast<int>(argv.size()), argv.data());
    SDL_Log("game: title session exit code: %d", exit_code);

    /* Session-level allocator summary: with the rate limit the individual
     * events no longer drown the report; the total still quantifies how
     * often the allocator check fired. */
    const unsigned allocator_errors = g_allocator_errors.load(std::memory_order_relaxed);
    if (allocator_errors != 0) {
        char line[128];
        std::snprintf(line, sizeof(line),
                      "PGR4SMOKE: %u allocator check failures this session "
                      "(first 20 + every 100th logged)",
                      allocator_errors);
        ReportAppend(line);
    }

    char line[128];
    std::snprintf(line, sizeof(line),
                  "PGR4SMOKE: %s Gate B title session ended (exit code %d)",
                  exit_code == 0 ? "PASS" : "FAIL", exit_code);
    Verdict(line);
    if (exit_code != 0) {
        char toast[160];
        std::snprintf(toast, sizeof(toast),
                      "PGR4: Gate B terminó con error (código %d). "
                      "Abre el lanzador y pulsa VER LOG para el motivo exacto.",
                      exit_code);
        ShowToast(toast);
    }
    return exit_code == 0 ? 0 : 1;
}

/* ---- Gate A verdict ---- */

/* The verdict is displayed by the native launcher (status rows refresh when
 * this activity returns); the shell only toasts on failure. */
static int FinishGateA(bool pass, const char* detail)
{
    if (!pass) {
        FailToast(detail);
    }
    return pass ? 0 : 1;
}

/* ---- JNI probes for the launcher (dev.whiteh.pgr4.NativeGate) ----
 * These run in the launcher process (no SDL activity): pure dlopen/Vulkan
 * checks that mirror the shell's Gate A phases. Format: "<state>|<detail>". */

extern "C" JNIEXPORT void JNICALL
Java_dev_whiteh_pgr4_Pgr4Activity_nativeConfigureGpuDriver(
    JNIEnv* env, jclass, jstring driver_dir, jstring driver_name, jstring native_lib_dir)
{
    auto set_from_java = [env](const char* key, jstring value) {
        if (!value) { unsetenv(key); return; }
        const char* text = env->GetStringUTFChars(value, nullptr);
        if (text) {
            if (*text) setenv(key, text, 1); else unsetenv(key);
            env->ReleaseStringUTFChars(value, text);
        }
    };
    set_from_java("PGR4_GPU_DRIVER_DIR", driver_dir);
    set_from_java("PGR4_GPU_DRIVER_NAME", driver_name);
    set_from_java("PGR4_NATIVE_LIB_DIR", native_lib_dir);
}

extern "C" JNIEXPORT void JNICALL
Java_dev_whiteh_pgr4_NativeGate_setLogPath(JNIEnv* env, jclass /*clazz*/, jstring path)
{
    const char* utf = env->GetStringUTFChars(path, nullptr);
    if (utf) {
        g_report_path = utf;
        env->ReleaseStringUTFChars(path, utf);
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_whiteh_pgr4_NativeGate_sdlStatus(JNIEnv* env, jclass /*clazz*/)
{
    char buf[160];
    void* sdl = dlopen("libSDL3.so", RTLD_NOW | RTLD_LOCAL);
    if (!sdl) {
        std::snprintf(buf, sizeof(buf), "fail|libSDL3.so no carga (%s)", dlerror());
        return env->NewStringUTF(buf);
    }
    const int version = SDL_GetVersion();
    std::snprintf(buf, sizeof(buf), "ok|SDL %d.%d.%d",
                  version / 1000000, (version / 1000) % 1000, version % 1000);
    return env->NewStringUTF(buf);
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_whiteh_pgr4_NativeGate_vulkanStatus(JNIEnv* env, jclass /*clazz*/)
{
    char buf[384];
    void* loader = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!loader) {
        std::snprintf(buf, sizeof(buf), "fail|no hay libvulkan.so (%s)", dlerror());
        return env->NewStringUTF(buf);
    }
    const auto create = reinterpret_cast<PFN_vkCreateInstance>(
        dlsym(loader, "vkCreateInstance"));
    const auto get_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        dlsym(loader, "vkGetInstanceProcAddr"));
    if (!create || !get_proc) {
        std::snprintf(buf, sizeof(buf), "fail|loader Vulkan sin símbolos");
        return env->NewStringUTF(buf);
    }
    const auto enum_devices = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
        get_proc(VK_NULL_HANDLE, "vkEnumeratePhysicalDevices"));
    const auto device_props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        get_proc(VK_NULL_HANDLE, "vkGetPhysicalDeviceProperties"));
    const auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(
        get_proc(VK_NULL_HANDLE, "vkDestroyInstance"));

    VkApplicationInfo app_info{};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = "pgr4-launcher-probe";
    app_info.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app_info;
    VkInstance instance = VK_NULL_HANDLE;
    const VkResult result = create(&info, nullptr, &instance);
    if (result != VK_SUCCESS || instance == VK_NULL_HANDLE) {
        std::snprintf(buf, sizeof(buf), "fail|vkCreateInstance=%d", static_cast<int>(result));
        return env->NewStringUTF(buf);
    }
    std::snprintf(buf, sizeof(buf), "ok|instancia Vulkan 1.1 creada");
    if (enum_devices && device_props) {
        uint32_t count = 0;
        if (enum_devices(instance, &count, nullptr) == VK_SUCCESS && count > 0) {
            VkPhysicalDevice device = VK_NULL_HANDLE;
            if (enum_devices(instance, &count, &device) == VK_SUCCESS && device) {
                VkPhysicalDeviceProperties props{};
                device_props(device, &props);
                std::snprintf(buf, sizeof(buf), "ok|%.96s (Vulkan %u.%u)",
                              props.deviceName,
                              VK_API_VERSION_MAJOR(props.apiVersion),
                              VK_API_VERSION_MINOR(props.apiVersion));
            }
        } else {
            std::snprintf(buf, sizeof(buf), "fail|sin dispositivos Vulkan");
        }
    }
    if (destroy) {
        destroy(instance, nullptr);
    }
    return env->NewStringUTF(buf);
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_whiteh_pgr4_NativeGate_runtimeStatus(JNIEnv* env, jclass /*clazz*/, jstring lib_dir)
{
    char buf[512];
    const char* dir_utf = env->GetStringUTFChars(lib_dir, nullptr);
    if (!dir_utf) {
        return env->NewStringUTF("fail|ruta de librerías ilegible");
    }
    DIR* dir = opendir(dir_utf);
    if (!dir) {
        std::snprintf(buf, sizeof(buf), "fail|no abre %s", dir_utf);
        env->ReleaseStringUTFChars(lib_dir, dir_utf);
        return env->NewStringUTF(buf);
    }
    int total = 0;
    int ok_count = 0;
    char first_fail[192] = "";
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
        const std::string name = entry->d_name;
        if (name.size() < 10 || name.compare(0, 6, "librex") != 0 ||
            name.compare(name.size() - 3, 3, ".so") != 0) {
            continue;
        }
        ++total;
        void* handle = dlopen(name.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (handle) {
            ++ok_count;
        } else if (first_fail[0] == '\0') {
            const char* err = dlerror();
            std::snprintf(first_fail, sizeof(first_fail), "%.96s: %.80s",
                          name.c_str(), err ? err : "?");
        }
    }
    closedir(dir);
    env->ReleaseStringUTFChars(lib_dir, dir_utf);
    if (total == 0) {
        std::snprintf(buf, sizeof(buf), "fail|sin librex*.so en el APK");
    } else if (ok_count == total) {
        std::snprintf(buf, sizeof(buf), "ok|%d/%d módulos cargan", ok_count, total);
    } else {
        std::snprintf(buf, sizeof(buf), "fail|%d/%d cargan · %s", ok_count, total, first_fail);
    }
    return env->NewStringUTF(buf);
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_whiteh_pgr4_NativeGate_gameStatus(JNIEnv* env, jclass /*clazz*/, jstring lib_dir)
{
    const char* dir_utf = env->GetStringUTFChars(lib_dir, nullptr);
    if (!dir_utf) {
        return env->NewStringUTF("fail|ruta ilegible");
    }
    const std::string path = std::string(dir_utf) + "/libpgr4_recompiled.so";
    env->ReleaseStringUTFChars(lib_dir, dir_utf);
    void* game = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!game) {
        return env->NewStringUTF("absent|sin código de juego (se genera desde tu disco)");
    }
    const auto marker = reinterpret_cast<int (*)()>(dlsym(game, "pgr4_recompiled_has_game_image"));
    if (!marker || marker() != 1) {
        return env->NewStringUTF("stub|bridge CI sin imagen PGR4 generada");
    }
    void* entry = dlsym(game, "pgr4_recompiled_entry");
    if (!entry) {
        return env->NewStringUTF("fail|imagen generada sin pgr4_recompiled_entry");
    }
    return env->NewStringUTF("ok|imagen PGR4 generada y entry disponible");
}

int main(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    /* Mirror every INFO+ SDL_Log into the in-app report first: without this
     * the SDK's failure lines never leave logcat and the launcher's VER LOG
     * only sees our verdicts. */
    InstallLogMirror();
    TrimReportIfLarge();

    /* Same app files dir as gate_report.txt: derive the stderr mirror and
     * start capturing BEFORE any runtime library is loaded or the game
     * boots, so a pre-abort fprintf is never lost. */
    const std::size_t slash = g_report_path.rfind('/');
    if (slash != std::string::npos) {
        g_stderr_log_path = g_report_path.substr(0, slash) + "/stderr.log";
    }
    TrimFileIfLarge(g_stderr_log_path);
    RedirectStderrToLog();
    g_stdout_log_path = g_report_path.substr(0, slash) + "/stdout.log";
    TrimFileIfLarge(g_stdout_log_path);
    RedirectStdoutToLog();

    Verdict("PGR4SMOKE: starting PGR4 Android shell (no game data)");
    char header[96];
    const std::time_t now = std::time(nullptr);
    std::strftime(header, sizeof(header), "---- lanzamiento %Y-%m-%d %H:%M:%S ----",
                  std::localtime(&now));
    ReportAppend(header);

    /* ---- Phase 1: SDL providers ---- */
    const SDL_InitFlags init_flags = SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD;
    if (!SDL_Init(init_flags)) {
        Verdict("PGR4SMOKE: FAIL SDL_Init");
        SDL_Log("SDL_Init error: %s", SDL_GetError());
        /* No window possible without SDL; the toast survives the exit. */
        return FinishGateA(false, "SDL_Init");
    }
    SDL_Log("SDL %d.%d.%d initialized (video+audio+gamepad)",
            SDL_VERSIONNUM_MAJOR(SDL_GetVersion()),
            SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
            SDL_VERSIONNUM_MICRO(SDL_GetVersion()));
    LogProviders();
    if (!InitTouchGamepad()) Verdict("PGR4SMOKE: WARN touch virtual gamepad unavailable");

    char* pref_path = SDL_GetPrefPath("whiteh", "pgr4-android");
    if (pref_path) {
        SDL_Log("game data dir: %s", pref_path);
    }

    /* ---- Phase 2: ReXGlue runtime ---- */
    LoadRequiredRuntime();
    LogRuntimeInventory();

    /* librexbase is resident now: install the allocator error handler so an
     * unexpected block-check failure is diagnosed in VER LOG instead of
     * killing the session (the Gate B SIGABRT pattern). */
    InstallAllocatorErrorHandler();

    /* Crash diagnostics live from here on: any fatal signal in the runtime,
     * the game module or the shell lands in gate_report.txt (VER LOG). */
    InstallCrashHandler();

    /* ---- Phase 3: recompiled game code + Gate B handover ---- */
    void* game_lib = ProbeGameCode();
    if (game_lib) {
        /* Re-snapshot so the freshly dlopened libpgr4_recompiled.so ranges
         * are part of the crash-handler's module table. */
        SnapshotModules();
        ShowToast("PGR4: game code present — booting title (Gate B)...");
        const int gate_b_exit = RunGateBBoot(game_lib, pref_path);
        if (pref_path) {
            SDL_free(pref_path);
        }
        /* The title app owns its window and Vulkan surface; nothing else to
         * tear down here beyond SDL itself. */
        SDL_Quit();
        return gate_b_exit;
    }

    if (pref_path) {
        SDL_free(pref_path);
    }

    /* ---- Phase 4: Vulkan surface smoke (Gate A, no game data) ---- */
    SDL_Window* window = SDL_CreateWindow("PGR4 Android shell", 1280, 720,
                                          SDL_WINDOW_VULKAN | SDL_WINDOW_FULLSCREEN |
                                              SDL_WINDOW_RESIZABLE);
    if (!window) {
        Verdict("PGR4SMOKE: FAIL SDL_CreateWindow(VULKAN)");
        SDL_Log("SDL_CreateWindow error: %s", SDL_GetError());
        return FinishGateA(false, "SDL_CreateWindow(VULKAN)");
    }

    Uint32 extension_count = 0;
    const char* const* extensions = SDL_Vulkan_GetInstanceExtensions(&extension_count);
    if (!extensions) {
        Verdict("PGR4SMOKE: FAIL SDL_Vulkan_GetInstanceExtensions");
        SDL_Log("error: %s", SDL_GetError());
        SDL_DestroyWindow(window);
        return FinishGateA(false, "SDL_Vulkan_GetInstanceExtensions");
    }
    SDL_Log("vulkan instance extensions requested by SDL:");
    for (Uint32 i = 0; i < extension_count; ++i) {
        SDL_Log("  ext[%u]: %s", i, extensions[i]);
    }

    /* The Android Vulkan loader is resolved at runtime, exactly like the
     * ReXGlue Xenos provider resolves kVulkanLoader ("libvulkan.so"). */
    void* loader = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!loader) {
        Verdict("PGR4SMOKE: FAIL dlopen(libvulkan.so)");
        SDL_DestroyWindow(window);
        return FinishGateA(false, "dlopen(libvulkan.so)");
    }
    const auto vk_create_instance = reinterpret_cast<PFN_vkCreateInstance>(
        dlsym(loader, "vkCreateInstance"));
    const auto vk_get_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        dlsym(loader, "vkGetInstanceProcAddr"));
    const auto vk_enumerate_devices = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
        vk_get_proc ? vk_get_proc(VK_NULL_HANDLE, "vkEnumeratePhysicalDevices") : nullptr);
    const auto vk_device_props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        vk_get_proc ? vk_get_proc(VK_NULL_HANDLE, "vkGetPhysicalDeviceProperties") : nullptr);
    if (!vk_create_instance || !vk_get_proc) {
        Verdict("PGR4SMOKE: FAIL vulkan loader symbols");
        SDL_DestroyWindow(window);
        return FinishGateA(false, "vkCreateInstance/vkGetInstanceProcAddr");
    }

    VkApplicationInfo app_info{};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = "pgr4-android-shell";
    app_info.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo instance_info{};
    instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_info.pApplicationInfo = &app_info;
    instance_info.enabledExtensionCount = extension_count;
    instance_info.ppEnabledExtensionNames = extensions;

    VkInstance instance = VK_NULL_HANDLE;
    VkResult result = vk_create_instance(&instance_info, nullptr, &instance);
    if (result != VK_SUCCESS || instance == VK_NULL_HANDLE) {
        Verdict("PGR4SMOKE: FAIL vkCreateInstance");
        SDL_Log("vkCreateInstance result: %d", static_cast<int>(result));
        SDL_DestroyWindow(window);
        return FinishGateA(false, "vkCreateInstance");
    }
    LogVulkanDevices(instance, vk_enumerate_devices, vk_device_props);

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface)) {
        Verdict("PGR4SMOKE: FAIL SDL_Vulkan_CreateSurface");
        SDL_Log("SDL_Vulkan_CreateSurface error: %s", SDL_GetError());
        const auto vk_destroy_instance = reinterpret_cast<PFN_vkDestroyInstance>(
            vk_get_proc(instance, "vkDestroyInstance"));
        if (vk_destroy_instance) {
            vk_destroy_instance(instance, nullptr);
        }
        SDL_DestroyWindow(window);
        return FinishGateA(false, "SDL_Vulkan_CreateSurface");
    }
    g_surface_created = true;
    Verdict("PGR4SMOKE: PASS Vulkan Android surface created");

    /* Vulkan smoke done: tear the Vulkan state down and report; the launcher
     * shows the verdict when this activity returns. */
    const auto vk_destroy_surface = reinterpret_cast<PFN_vkDestroySurfaceKHR>(
        vk_get_proc(instance, "vkDestroySurfaceKHR"));
    if (vk_destroy_surface) {
        vk_destroy_surface(instance, surface, nullptr);
    }
    const auto vk_destroy_instance = reinterpret_cast<PFN_vkDestroyInstance>(
        vk_get_proc(instance, "vkDestroyInstance"));
    if (vk_destroy_instance) {
        vk_destroy_instance(instance, nullptr);
    }
    dlclose(loader);
    SDL_DestroyWindow(window);

    /* ---- Phase 5: verdict, then clean shutdown ---- */
    const bool pass = g_providers_listed && g_surface_created && g_required_runtime_loaded;
    if (pass) {
        Verdict("PGR4SMOKE: PASS clean shutdown after full Gate A");
    } else {
        Verdict("PGR4SMOKE: FAIL incomplete Gate A run");
    }
    const int exit_code = FinishGateA(pass, pass ? "SDL+Vulkan+runtime OK" : FailDetail().c_str());
    SDL_Quit();
    return exit_code;
}
