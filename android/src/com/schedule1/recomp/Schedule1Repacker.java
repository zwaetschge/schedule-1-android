package com.schedule1.recomp;

/**
 * Native on-device converter that transforms a raw PC/Steam Schedule I directory
 * (GameAssembly.dll + Schedule I_Data) into a ready-to-play Android Vulkan OBB
 * (DXBC -> Vulkan SPIR-V -> SMOL-V + Android asset patches + UnityFS LZ4HC + ZIP32 OBB).
 */
public final class Schedule1Repacker {
    static {
        System.loadLibrary("s1repack");
    }

    public interface ProgressCallback {
        void onProgress(int phase, int done, int total, String detail);
    }

    private Schedule1Repacker() {}

    /**
     * Converts a staged PC/Steam Schedule I directory on-device.
     * @return null on success, or an error description string on failure.
     */
    public static native String nativeConvertSteamDir(
        String srcDir,
        String outObbPath,
        String outRuntimeDir,
        ProgressCallback callback
    );
}
