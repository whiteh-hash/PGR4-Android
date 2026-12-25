package dev.whiteh.pgr4;

import android.os.Bundle;

import org.libsdl.app.SDLActivity;

import java.io.File;

/**
 * PGR4 Android host — SDL shell (Gate A smoke / Gate B title boot).
 *
 * Opened from Pgr4LauncherActivity's INICIAR button. Registers the in-app
 * report file (the launcher shows it), then runs pgr4_shell.cpp main():
 * provider inventory, Vulkan Android surface smoke, ReXGlue runtime load
 * check and recompiled game code probe. With game code present the session
 * is handed to the title app. Full trace:  adb logcat -s PGR4SMOKE SDL
 */
public class Pgr4Activity extends SDLActivity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // The shell appends every verdict line here; the launcher displays it.
        NativeGate.setLogPath(new File(getFilesDir(), "gate_report.txt").getAbsolutePath());
    }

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
     * exiting, so even an early native FAIL is visible without adb.
     */
    public void showResultToast(final String message) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                android.widget.Toast.makeText(Pgr4Activity.this, message,
                        android.widget.Toast.LENGTH_LONG).show();
            }
        });
    }
}
