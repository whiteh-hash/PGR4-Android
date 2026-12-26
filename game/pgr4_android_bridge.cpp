/*
 * Project Gotham Racing 4 (ReXGlue static recompilation) — Android app bridge.
 *
 * Gate B (docs/ANDROID_PORT.md): wires the recompiled game code into the
 * SDK's title lifecycle. This translation unit is the only hand-written host
 * source inside libpgr4_recompiled.so; everything else comes from codegen
 * (game/generated/, produced locally from your own disc, never committed).
 *
 * The generated init header declares kPPCImageConfig, the rex::ppc::PPCImage
 * of the recompiled PGR4 image. The bridge hands it to rex::app::TitleApp and
 * runs the same Init -> LaunchTitle -> Run -> Shutdown sequence the SDK's
 * REX_TITLE_APP macro generates, exposed as the C entry
 * pgr4_recompiled_entry(argc, argv), which the Android host shell resolves
 * with dlsym after dlopen("libpgr4_recompiled.so").
 *
 * The codegen entry template (resources/templates/init/main_cpp.inja, SDK
 * v0.13.1) defines main() via REX_TITLE_APP. This bridge intentionally does
 * not: on Android the shell owns main and starts the title through the
 * exported entry, so the process keeps a single SDL main.
 *
 * 0.9.2-gateb-tu: every lifecycle step is logged (Init / LaunchTitle / Run /
 * Shutdown) and App::ReportError is overridden to mirror the SDK's own error
 * messages — "Ok, or an error, which the app shows to the player" — into
 * stderr. TitleApp::Shutdown returns "1 when a step failed" with no other
 * on-device trace, and the SDK's console sink writes to stdout (both channels
 * were invisible to the launcher's report before the stdout mirror). stderr
 * reaches <files>/stderr.log (the shell mirrors it before any runtime
 * library loads), so the real failure reason is now visible in VER LOG.
 *
 * No proprietary game content is used, read, or referenced here.
 */

#include <rex/app/title_app.h>

#if __has_include("generated/default/pgr4_recompiled_init.h")
#include "generated/default/pgr4_recompiled_init.h"
#elif __has_include("generated/pgr4_recompiled_init.h")
#include "generated/pgr4_recompiled_init.h"
#else
#error "pgr4_recompiled_init.h not found: run rexglue codegen first \
(docs/CODEGEN.md), or configure with PGR4_ANDROID_STUB_INIT=ON for the CI \
contract build"
#endif

#include <android/log.h>
#include <cstdio>
#include <string>
#include <string_view>

namespace {

/* stderr is already the shell-mirrored stderr.log at this point (redirected
 * before any runtime library loads), so one fprintf is enough for the
 * in-app report; logcat keeps the adb-visible copy under the PGR4SMOKE tag. */
void BridgeLog(const std::string& message)
{
  __android_log_print(ANDROID_LOG_INFO, "PGR4SMOKE", "pgr4 bridge: %s",
                      message.c_str());
  std::fprintf(stderr, "PGR4SMOKE: pgr4 bridge: %s\n", message.c_str());
}

}  // namespace

class Pgr4AndroidApp : public rex::app::TitleApp {
 public:
  Pgr4AndroidApp() : TitleApp("pgr4_recompiled", kPPCImageConfig) {}

 protected:
  void ReportError(std::string_view message) override {
    BridgeLog("TitleApp error: " + std::string(message));
    TitleApp::ReportError(message);
  }
};

extern "C" __attribute__((visibility("default"))) int pgr4_recompiled_entry(
    int argc, char** argv) {
  Pgr4AndroidApp app;
  const rex::Result<void> init = app.Init(rex::CLIArgList::Parse(argc, argv));
  BridgeLog(init ? "TitleApp::Init ok"
                 : "TitleApp::Init FAILED: " + init.error().GetDescription());
  if (init) {
    const rex::Result<void> launch = app.LaunchTitle();
    BridgeLog(launch ? "TitleApp::LaunchTitle ok"
                     : "TitleApp::LaunchTitle FAILED: " +
                           launch.error().GetDescription());
    if (launch) {
      BridgeLog("TitleApp::Run (frame loop starts)");
      app.Run();
      BridgeLog("TitleApp::Run returned");
    }
  }
  const int exit_code = app.Shutdown();
  BridgeLog("TitleApp::Shutdown -> " + std::to_string(exit_code));
  return exit_code;
}

/* Runtime identity contract: CI's synthetic bridge must never be mistaken
 * for a generated game image by the Android launcher or shell. */
extern "C" __attribute__((visibility("default"))) int pgr4_recompiled_has_game_image() {
#if defined(PGR4_ANDROID_STUB_INIT)
  return 0;
#else
  return 1;
#endif
}
