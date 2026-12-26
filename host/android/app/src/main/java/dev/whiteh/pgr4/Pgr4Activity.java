package dev.whiteh.pgr4;

import android.os.Bundle;
import android.view.ViewGroup;
import android.view.WindowManager;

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
        // Load the native host and configure the Vulkan loader before SDL starts
        // its native thread, so ReXGlue cannot race the selected driver settings.
        System.loadLibrary("SDL3");
        System.loadLibrary("pgr4_shell");
        NativeGate.setLogPath(new File(getFilesDir(), "gate_report.txt").getAbsolutePath());
        nativeConfigureGpuDriver(GpuDriverManager.selectedDir(this), GpuDriverManager.selectedName(this),
                getApplicationInfo().nativeLibraryDir);
        // Gate C: a driving session must never lose the screen to the
        // screensaver while the title owns the display.
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        super.onCreate(savedInstanceState);
        getWindow().getDecorView().post(() -> addContentView(new Pgr4TouchHud(this),
                new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.MATCH_PARENT)));
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {
            "SDL3",
            "pgr4_shell"
        };
    }

    public static native void nativeConfigureGpuDriver(String driverDir, String driverName, String nativeLibraryDir);
    public static native void nativeSetSteer(float value);
    /** Vertical component of the drag pad: up/down navigation in the menus. */
    public static native void nativeSetSteerY(float value);
    public static native void nativeSetThrottle(float value);
    public static native void nativeSetBrake(float value);
    public static native void nativeSetHandbrake(boolean down);
    public static native void nativeSetPause(boolean down);
    /** Presses any SDL gamepad button by its SDL_GamepadButton value (A/B/X/Y cluster). */
    public static native void nativeSetButton(int sdlButton, boolean down);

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
