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

class Pgr4AndroidApp : public rex::app::TitleApp {
 public:
  Pgr4AndroidApp() : TitleApp("pgr4_recompiled", kPPCImageConfig) {}
};

extern "C" __attribute__((visibility("default"))) int pgr4_recompiled_entry(
    int argc, char** argv) {
  Pgr4AndroidApp app;
  if (app.Init(rex::CLIArgList::Parse(argc, argv)) && app.LaunchTitle()) {
    app.Run();
  }
  return app.Shutdown();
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
