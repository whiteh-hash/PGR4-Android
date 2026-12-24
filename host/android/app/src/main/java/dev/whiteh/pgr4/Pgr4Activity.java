package dev.whiteh.pgr4;

import org.libsdl.app.SDLActivity;

/**
 * PGR4 Android host — Gate A.
 *
 * Boots SDL3, then pgr4_shell.cpp: provider inventory, Vulkan Android surface,
 * ReXGlue runtime load check and recompiled game code probe. Filter logcat
 * with:  adb logcat -s PGR4SMOKE SDL
 */
public class Pgr4Activity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {
            "SDL3",
            "pgr4_shell"
        };
    }
}
