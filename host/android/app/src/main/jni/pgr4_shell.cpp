/*
 * Project Gotham Racing 4 (ReXGlue static recompilation) — Android host shell.
 *
 * Gate A (docs/ANDROID_PORT.md): boot SDL3, enumerate input/audio providers,
 * create a Vulkan Android surface, load every ReXGlue Android runtime library
 * the recompiled game will need, and probe whether recompiled game code
 * (libpgr4_recompiled.so) has been provisioned yet.
 *
 * On-device visibility: the smoke no longer hides in logcat. A toast is shown
 * at start and at the verdict, and the gate finishes with a rendered screen —
 * animated color bars while the probes run, then solid GREEN = PASS or
 * RED = FAIL until the user taps. adb logcat still carries the full trace:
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
#include <dirent.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define SHELL_TAG "PGR4SMOKE"

static void Verdict(const char* line)
{
    __android_log_print(ANDROID_LOG_INFO, SHELL_TAG, "%s", line);
    SDL_Log("%s", line);
}

static bool g_providers_listed = false;
static bool g_surface_created = false;
static bool g_required_runtime_loaded = false;
static bool g_sdl_ready = false;

/* ---- On-screen feedback (toast via the activity, JNI) ---- */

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
                  "Gate A: FAIL (rojo) — %s. Toca para cerrar.", detail);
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

static void* ProbeGameCode()
{
    void* game = dlopen("libpgr4_recompiled.so", RTLD_NOW | RTLD_LOCAL);
    if (game) {
        Verdict("PGR4SMOKE: recompiled game code present (libpgr4_recompiled.so)");
        /* Kept loaded; the entry below runs the title for the whole session. */
    } else {
        SDL_Log("game: libpgr4_recompiled.so absent (%s)", dlerror());
        Verdict("PGR4SMOKE: game code absent (expected until you run codegen with your own disc)");
    }
    return game;
}

/* Gate B: run the title session inside this process. The bridge's entry does
 * the full TitleApp lifecycle (Init -> LaunchTitle -> Run -> Shutdown) on
 * this thread and returns the title's exit code. */
static int RunGateBBoot(void* game_lib, const char* pref_path)
{
    GameEntryFn entry = reinterpret_cast<GameEntryFn>(
        dlsym(game_lib, "pgr4_recompiled_entry"));
    if (!entry) {
        Verdict("PGR4SMOKE: FAIL game entry missing (pgr4_recompiled_entry)");
        SDL_Log("game: dlsym(pgr4_recompiled_entry) failed: %s", dlerror());
        SDL_Log("game: rebuild libpgr4_recompiled.so from game/CMakeLists.txt "
                "(docs/CODEGEN.md)");
        return 1;
    }
    Verdict("PGR4SMOKE: game entry resolved — booting title (Gate B)");

    /* argv the title app receives. --gpu.driver=vulkan selects the Xenos
     * Vulkan provider (the Android runtime ships no other GPU driver);
     * --app.root points the SDK's app.* path settings at the app-private
     * data dir where the game image, title update and saves live. */
    std::vector<std::string> arg_storage;
    arg_storage.emplace_back("pgr4_recompiled");
    arg_storage.emplace_back("--gpu.driver=vulkan");
    if (pref_path && *pref_path) {
        arg_storage.emplace_back(std::string("--app.root=") + pref_path);
    }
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

    char line[128];
    std::snprintf(line, sizeof(line),
                  "PGR4SMOKE: %s Gate B title session ended (exit code %d)",
                  exit_code == 0 ? "PASS" : "FAIL", exit_code);
    Verdict(line);
    return exit_code == 0 ? 0 : 1;
}

/* ---- Gate A verdict screen ---- */

static bool UserWantsClose()
{
    bool wants_close = false;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_FINGER_DOWN:
                wants_close = true;
                break;
            default:
                break;
        }
    }
    return wants_close;
}

static void HsvToRgb(float h, float s, float v, Uint8* out_r, Uint8* out_g, Uint8* out_b)
{
    const float c = v * s;
    const float hp = h / 60.0f;
    const float x = c * (1.0f - std::fabs(std::fmod(hp, 2.0f) - 1.0f));
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    if (hp < 1.0f) { r = c; g = x; }
    else if (hp < 2.0f) { r = x; g = c; }
    else if (hp < 3.0f) { g = c; b = x; }
    else if (hp < 4.0f) { g = x; b = c; }
    else if (hp < 5.0f) { r = x; b = c; }
    else { r = c; b = x; }
    const float m = v - c;
    *out_r = static_cast<Uint8>((r + m) * 255.0f + 0.5f);
    *out_g = static_cast<Uint8>((g + m) * 255.0f + 0.5f);
    *out_b = static_cast<Uint8>((b + m) * 255.0f + 0.5f);
}

/* Animated color bars: visible proof the host composites frames on screen
 * while the probes run. Best effort — a renderer failure only falls back to
 * logcat, never changes the verdict. */
static void ShowVerdictWindow(bool pass)
{
    SDL_Window* window = SDL_CreateWindow("PGR4 Gate A", 1280, 720,
                                          SDL_WINDOW_FULLSCREEN | SDL_WINDOW_RESIZABLE);
    if (!window) {
        SDL_Log("verdict window error: %s", SDL_GetError());
        return;
    }
    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) {
        SDL_Log("verdict renderer error: %s", SDL_GetError());
        SDL_DestroyWindow(window);
        return;
    }

    bool quit = false;
    const Uint64 anim_start = SDL_GetTicks();
    const Uint64 anim_end = anim_start + 3500;
    /* A 1.5 s grace: a stray launch tap must not dismiss the animation. */
    const Uint64 grace_end = anim_start + 1500;
    while (!quit && SDL_GetTicks() < anim_end) {
        if (UserWantsClose() && SDL_GetTicks() >= grace_end) {
            quit = true;
        }
        int w = 0;
        int h = 0;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        if (w <= 0 || h <= 0) {
            w = 1280;
            h = 720;
        }
        const int bar_count = 8;
        const float bar_w = static_cast<float>(w) / static_cast<float>(bar_count);
        for (int i = 0; i < bar_count; ++i) {
            float hue = std::fmod(static_cast<float>(i) * 45.0f +
                static_cast<float>(SDL_GetTicks() % 2000) * 0.18f, 360.0f);
            Uint8 r = 0;
            Uint8 g = 0;
            Uint8 b = 0;
            HsvToRgb(hue, 0.85f, 1.0f, &r, &g, &b);
            SDL_SetRenderDrawColor(renderer, r, g, b, 0xFF);
            const SDL_FRect bar{i * bar_w, 0.0f, bar_w, static_cast<float>(h)};
            SDL_RenderFillRect(renderer, &bar);
        }
        SDL_RenderPresent(renderer);
        SDL_Delay(16);
    }

    /* Verdict color stays on screen until the user taps or a timeout ends the
     * session: green = PASS, red = FAIL. */
    SDL_SetRenderDrawColor(renderer,
                           pass ? 0x10 : 0xC8,
                           pass ? 0xC8 : 0x14,
                           pass ? 0x10 : 0x18,
                           0xFF);
    SDL_RenderClear(renderer);
    SDL_RenderPresent(renderer);

    const Uint64 deadline = SDL_GetTicks() + 120000;
    while (!quit && SDL_GetTicks() < deadline) {
        quit = UserWantsClose();
        SDL_Delay(16);
    }

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
}

/* Gate A verdict: toast + on-screen color, then exit code. Call with the SDL
 * state appropriate to how far the boot got (g_sdl_ready gates the window). */
static int FinishGateA(bool pass, const char* detail)
{
    if (pass) {
        ShowToast("Gate A: PASS (verde) — SDL, Vulkan y runtime OK. Toca para cerrar.");
    } else {
        FailToast(detail);
    }
    if (g_sdl_ready) {
        ShowVerdictWindow(pass);
    }
    return pass ? 0 : 1;
}

int main(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    Verdict("PGR4SMOKE: starting PGR4 Android shell (no game data)");
    ShowToast("PGR4 Gate A: iniciando...");

    /* ---- Phase 1: SDL providers ---- */
    const SDL_InitFlags init_flags = SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD;
    if (!SDL_Init(init_flags)) {
        Verdict("PGR4SMOKE: FAIL SDL_Init");
        SDL_Log("SDL_Init error: %s", SDL_GetError());
        /* No window possible without SDL; the toast survives the exit. */
        return FinishGateA(false, "SDL_Init");
    }
    g_sdl_ready = true;
    SDL_Log("SDL %d.%d.%d initialized (video+audio+gamepad)",
            SDL_VERSIONNUM_MAJOR(SDL_GetVersion()),
            SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
            SDL_VERSIONNUM_MICRO(SDL_GetVersion()));
    LogProviders();

    char* pref_path = SDL_GetPrefPath("whiteh", "pgr4-android");
    if (pref_path) {
        SDL_Log("game data dir: %s", pref_path);
    }

    /* ---- Phase 2: ReXGlue runtime ---- */
    LoadRequiredRuntime();
    LogRuntimeInventory();

    /* ---- Phase 3: recompiled game code + Gate B handover ---- */
    void* game_lib = ProbeGameCode();
    if (game_lib) {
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

    /* Vulkan smoke done: tear the Vulkan state down; the verdict window (a
     * separate, non-Vulkan window) takes over the screen. */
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

    /* ---- Phase 5: verdict on screen, then clean shutdown ---- */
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
