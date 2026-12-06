package com.schedule1.recomp;

public final class Schedule1Bridge {
    static {
        System.loadLibrary("il2cpp");
    }

    private Schedule1Bridge() {}

    public static native void nativeConfigure(String gameAssemblyDllPath, String dataDirPath);
    public static native String nativeRunBootSelfTest(String gameAssemblyDllPath, String dataDirPath);
    public static native String nativeGetBuildInfo();
    public static native boolean nativeIsLazyJit();
    public static native void nativeFlushJitCache();
    public static native void nativeUpdateGamepad(
        int buttons, int leftTrigger, int rightTrigger,
        int leftStickX, int leftStickY, int rightStickX, int rightStickY);
}
