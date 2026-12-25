package dev.whiteh.pgr4;

/**
 * JNI bridge to the Gate A probes in libpgr4_shell.so, so the launcher can
 * show the system status on screen without opening the SDL activity.
 *
 * Every status method returns "<state>|<detail>" where <state> is one of:
 *   ok      — the check passed
 *   fail    — the check failed (detail says why)
 *   absent  — optional piece not staged yet (game code; not an error)
 */
public final class NativeGate {
    static {
        // libpgr4_shell.so carries the probes; it pulls in libSDL3.so.
        System.loadLibrary("pgr4_shell");
    }

    private NativeGate() {
    }

    /** Path of the in-app report file the shell appends verdict lines to. */
    public static native void setLogPath(String path);

    public static native String sdlStatus();

    public static native String vulkanStatus();

    /** Scans <libDir> for librex*.so and tries to dlopen each one. */
    public static native String runtimeStatus(String libDir);

    /** Probes libpgr4_recompiled.so and its pgr4_recompiled_entry export. */
    public static native String gameStatus(String libDir);
}
