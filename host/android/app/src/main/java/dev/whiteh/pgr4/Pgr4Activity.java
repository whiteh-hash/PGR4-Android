package dev.whiteh.pgr4;

import android.widget.Toast;

import org.libsdl.app.SDLActivity;

/**
 * PGR4 Android host — Gate A.
 *
 * Boots SDL3, then pgr4_shell.cpp: provider inventory, Vulkan Android surface,
 * ReXGlue runtime load check and recompiled game code probe. The shell renders
 * the verdict on screen (green = PASS, red = FAIL) and shows it as a toast, so
 * the gate is verifiable without a PC. Filter logcat with:
 *   adb logcat -s PGR4SMOKE SDL
 */
public class Pgr4Activity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {
            "SDL3",
            "pgr4_shell"
        };
    }

    /**
     * Called from native (pgr4_shell.cpp) via JNI on the SDL thread. Toasts
     * must be shown from the UI thread, and a toast survives this process
     * exiting, so even an early native FAIL is visible on the phone.
     */
    public void showResultToast(final String message) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Toast.makeText(Pgr4Activity.this, message, Toast.LENGTH_LONG).show();
            }
        });
    }
}
