package com.schedule1.recomp;

public final class Schedule1Bridge {
    public static final int MP_MODE_OFFLINE = 0;
    public static final int MP_MODE_LAN     = 1;
    public static final int MP_MODE_RELAY   = 2;

    static {
        System.loadLibrary("il2cpp");
    }

    private Schedule1Bridge() {}

    public static native void nativeConfigure(String gameAssemblyDllPath, String dataDirPath);
    public static native String nativeRunBootSelfTest(String gameAssemblyDllPath, String dataDirPath);
    public static native String nativeGetBuildInfo();
    public static native boolean nativeIsLazyJit();
    public static native void nativeFlushJitCache();
    public static native void nativeConfigureMultiplayer(
        int mode, String playerName,
        String relayHost, int relayPort,
        String autoJoinHost, int autoJoinPort, long autoJoinLobbyId);
    public static native String nativeGetMultiplayerStatus();
    public static native void nativeShutdownMultiplayer();
    public static native void nativeConfigureVulkanDriver(
        String mode, String driverDir, String driverLib, String driverName, String tempDir);
    public static native String nativeGetVulkanDriverSummary();
    public static native String nativeGetGpuSummary();
    public static native void nativeResetGamepad();
    public static native void nativeUpdateGamepad(
        int buttons, int leftTrigger, int rightTrigger,
        int leftStickX, int leftStickY, int rightStickX, int rightStickY);
}
