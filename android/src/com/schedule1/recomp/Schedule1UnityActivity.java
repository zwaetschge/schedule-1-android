package com.schedule1.recomp;

import android.content.Context;
import android.os.Bundle;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.WindowManager;
import com.unity3d.player.UnityPlayerActivity;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.Enumeration;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Configures libil2cpp.so (Clean-Room Cranelift ARM64 Lazy JIT or Static AOT)
 * with the user-supplied GameAssembly.dll and Schedule I_Data paths before
 * UnityPlayer boots, unpacks StreamingAssets/ from the unified OBB, flushes
 * the persistent JIT cache on pause/destroy, and bridges Android gamepads to XInput.
 */
public class Schedule1UnityActivity extends UnityPlayerActivity {
    private static final String TAG = "ScheduleI-Recomp";

    /**
     * Extracts runtime-needed files (GameAssembly.dll, global-metadata.dat, and
     * StreamingAssets/ DefaultSave JSON templates) from the unified main OBB
     * so the user only needs to place ONE game data file on the device.
     */
    static boolean ensureRuntimeFilesFromObb(File obb, File gameRootDir) {
        if (obb == null || !obb.exists() || gameRootDir == null) return false;
        File dataDir = new File(gameRootDir, "Schedule I_Data");
        File gaOut = new File(gameRootDir, "GameAssembly.dll");
        File metaOut = new File(dataDir, "il2cpp_data/Metadata/global-metadata.dat");
        File saSentinel = new File(dataDir, "StreamingAssets/DefaultSave/Time.json");

        boolean needGa = !gaOut.exists() || gaOut.length() == 0;
        boolean needMeta = !metaOut.exists() || metaOut.length() == 0;
        boolean needSa = !saSentinel.exists() || saSentinel.length() == 0;
        if (!needGa && !needMeta && !needSa) return true;

        final String saPrefix = "assets/bin/Data/StreamingAssets/";
        byte[] buf = new byte[65536];
        int saExtracted = 0;
        try (ZipFile zf = new ZipFile(obb)) {
            if (needGa) {
                ZipEntry ze = zf.getEntry("schedule1_recomp/GameAssembly.dll");
                if (ze != null) {
                    extractEntry(zf, ze, gaOut, buf);
                    Log.i(TAG, "Extracted GameAssembly.dll (" + gaOut.length() + " B) from OBB");
                }
            }
            if (needMeta) {
                ZipEntry ze = zf.getEntry("assets/bin/Data/Managed/Metadata/global-metadata.dat");
                if (ze == null) ze = zf.getEntry("assets/bin/Data/il2cpp_data/Metadata/global-metadata.dat");
                if (ze != null) {
                    extractEntry(zf, ze, metaOut, buf);
                    Log.i(TAG, "Extracted global-metadata.dat (" + metaOut.length() + " B) from OBB");
                }
            }
            if (needSa) {
                Enumeration<? extends ZipEntry> en = zf.entries();
                while (en.hasMoreElements()) {
                    ZipEntry ze = en.nextElement();
                    String name = ze.getName();
                    if (!name.startsWith(saPrefix) || ze.isDirectory()) continue;
                    String rel = name.substring(saPrefix.length());
                    if (rel.isEmpty() || rel.contains("..")) continue;
                    File out = new File(dataDir, "StreamingAssets/" + rel);
                    extractEntry(zf, ze, out, buf);
                    saExtracted++;
                }
                Log.i(TAG, "Extracted " + saExtracted + " StreamingAssets files from OBB");
            }
            return gaOut.exists() && gaOut.length() > 0 && metaOut.exists() && metaOut.length() > 0;
        } catch (Throwable t) {
            Log.w(TAG, "Single-OBB runtime extraction failed: " + t);
            return false;
        }
    }

    private static void extractEntry(ZipFile zf, ZipEntry ze, File out, byte[] buf) throws Exception {
        File parent = out.getParentFile();
        if (parent != null && !parent.exists()) parent.mkdirs();
        File tmp = new File(parent, out.getName() + ".tmp");
        try (InputStream is = zf.getInputStream(ze);
             FileOutputStream fos = new FileOutputStream(tmp)) {
            int n;
            while ((n = is.read(buf)) > 0) fos.write(buf, 0, n);
        }
        if (out.exists()) out.delete();
        if (!tmp.renameTo(out)) {
            throw new java.io.IOException("Failed to rename " + tmp + " -> " + out);
        }
    }

    /**
     * If this is a Self-Build AOT APK containing precompiled ARM64 code under assets/aot/,
     * seed it into <gameRoot>/jit_cache/ once before native runtime initialization.
     */
    static boolean hasBundledAot(android.content.Context ctx) {
        try {
            String[] list = ctx.getAssets().list("aot");
            if (list != null) {
                for (String f : list) {
                    if (f != null && f.endsWith(".bin")) return true;
                }
            }
        } catch (Throwable ignored) {}
        return false;
    }

    static void seedBundledAotCache(android.content.Context ctx, File cacheDir) {
        if (ctx == null || cacheDir == null) return;
        try {
            String[] list = ctx.getAssets().list("aot");
            if (list == null || list.length == 0) return;
            if (!cacheDir.exists()) cacheDir.mkdirs();
            byte[] buf = new byte[262144];
            for (String name : list) {
                if (name == null || !name.endsWith(".bin")) continue;
                File out = new File(cacheDir, name);
                long assetLen = -1;
                try (android.content.res.AssetFileDescriptor afd = ctx.getAssets().openFd("aot/" + name)) {
                    assetLen = afd.getLength();
                } catch (Throwable ignored) {}
                if (out.exists() && assetLen > 0 && out.length() >= assetLen) continue;
                File tmp = new File(cacheDir, name + ".tmp");
                try (InputStream is = ctx.getAssets().open("aot/" + name);
                     FileOutputStream fos = new FileOutputStream(tmp)) {
                    int n;
                    while ((n = is.read(buf)) > 0) fos.write(buf, 0, n);
                }
                if (out.exists()) out.delete();
                if (tmp.renameTo(out)) {
                    Log.i(TAG, "Seeded bundled ARM64 AOT code cache: " + out.getName() + " (" + out.length() + " B)");
                }
            }
        } catch (Throwable t) {
            Log.w(TAG, "seedBundledAotCache failed: " + t);
        }
    }

    // Unity asks the Activity for its expansion directory. Keep the launcher
    // and player on the same volume and prefer existing internal installations.
    private static File expansionDir(Context ctx) {
        File[] dirs = ctx.getObbDirs();
        String suffix = "." + ctx.getPackageName() + ".obb";
        for (File dir : dirs) {
            if (dir == null) continue;
            File[] files = dir.listFiles();
            if (files == null) continue;
            for (File file : files) {
                String name = file.getName();
                if (name.startsWith("main.") && name.endsWith(suffix)
                        && file.isFile() && file.length() > (100L << 20)) return dir;
            }
        }
        return ctx.getApplicationContext().getObbDir();
    }

    @Override public File getObbDir() { return expansionDir(this); }

    /**
     * Returns the expected Unity OBB path for the current APK versionCode
     * (main.<versionCode>.<pkg>.obb) and atomically migrates any existing
     * main.<oldVersionCode>.<pkg>.obb in-place so APK upgrades never break OBB mounting
     * or trigger deprecated READ_EXTERNAL_STORAGE prompts on Android 13-16.
     */
    static File resolveMainObbFile(Context ctx) {
        long vc = 1L;
        try {
            android.content.pm.PackageInfo pi = ctx.getPackageManager().getPackageInfo(ctx.getPackageName(), 0);
            vc = pi.getLongVersionCode();
        } catch (Throwable ignored) {}
        File obbDir = expansionDir(ctx);
        if (obbDir != null && !obbDir.exists()) obbDir.mkdirs();
        String pkg = ctx.getPackageName();
        File target = new File(obbDir, "main." + vc + "." + pkg + ".obb");
        if (!target.isFile() && obbDir != null && obbDir.isDirectory()) {
            File[] list = obbDir.listFiles();
            File best = null;
            if (list != null) {
                String suffix = "." + pkg + ".obb";
                for (File f : list) {
                    String n = f.getName();
                    if (f.isFile() && n.startsWith("main.") && n.endsWith(suffix) && f.length() > (100L << 20)) {
                        if (best == null || f.lastModified() > best.lastModified()) best = f;
                    }
                }
            }
            if (best != null) {
                if (best.renameTo(target)) {
                    Log.i(TAG, "Auto-migrated OBB " + best.getName() + " -> " + target.getName()
                        + " (" + target.length() + " B)");
                } else {
                    Log.w(TAG, "Failed to rename OBB " + best.getName() + " -> " + target.getName());
                }
            }
        }
        return target;
    }

    private void ensureStreamingAssetsExtracted(String dataDir) {
        if (dataDir == null || dataDir.isEmpty()) return;
        File obb = resolveMainObbFile(this);
        File gameRoot = new File(dataDir).getParentFile();
        if (gameRoot != null) {
            ensureRuntimeFilesFromObb(obb, gameRoot);
            seedBundledAotCache(this, new File(gameRoot, "jit_cache"));
        }
    }

    @Override
    protected String updateUnityCommandLineArguments(String cmdLine) {
        String base = (cmdLine == null) ? "" : cmdLine;
        if (!base.contains("-force-vulkan")) {
            base = base.isEmpty() ? "-force-vulkan" : (base + " -force-vulkan");
        }
        return base;
    }

    private int gpButtons = 0;
    private int gpLTKey = 0, gpRTKey = 0;
    private int gpLTAxis = 0, gpRTAxis = 0;
    private int gpLX = 0, gpLY = 0, gpRX = 0, gpRY = 0;
    private boolean gpHatActive = false;
    private int gpKeyLogs = 0, gpYLogs = 0;

    private static boolean isGamepadEvent(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
            || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
            || (source & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD;
    }

    private static int axisToShort(float v) {
        if (v > 1.0f) v = 1.0f;
        else if (v < -1.0f) v = -1.0f;
        int s = Math.round(v * 32767.0f);
        if (s > 32767) s = 32767;
        else if (s < -32768) s = -32768;
        return s;
    }

    private static int triggerToByte(float v) {
        if (v < 0.08f) return 0; /* Deadzone prevents analog rest drift from sticking L2/R2 */
        if (v > 1.0f) v = 1.0f;
        return Math.round(((v - 0.08f) / 0.92f) * 255.0f);
    }

    private static boolean hasAnalogTrigger(InputDevice dev, int axis1, int axis2) {
        if (dev == null) return false;
        return dev.getMotionRange(axis1, InputDevice.SOURCE_JOYSTICK) != null
            || dev.getMotionRange(axis2, InputDevice.SOURCE_JOYSTICK) != null;
    }

    private void pushGamepadState() {
        int lt = Math.max(gpLTKey, gpLTAxis);
        int rt = Math.max(gpRTKey, gpRTAxis);
        Schedule1Bridge.nativeUpdateGamepad(gpButtons, lt, rt, gpLX, gpLY, gpRX, gpRY);
    }

    private void resetGamepadState() {
        gpButtons = 0;
        gpLTKey = gpRTKey = gpLTAxis = gpRTAxis = 0;
        gpLX = gpLY = gpRX = gpRY = 0;
        gpHatActive = false;
        Schedule1Bridge.nativeResetGamepad();
    }

    private void detectInitialGamepad() {
        try {
            for (int id : InputDevice.getDeviceIds()) {
                if (id <= 0) continue;
                InputDevice dev = InputDevice.getDevice(id);
                if (dev != null && ((dev.getSources() & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                        || (dev.getSources() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK)) {
                    // Source flags alone also match some built-in sensors.
                    boolean[] face = dev.hasKeys(KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B);
                    if (!face[0] || !face[1] || dev.getMotionRange(MotionEvent.AXIS_X) == null
                            || dev.getMotionRange(MotionEvent.AXIS_Y) == null) continue;
                    Log.i(TAG, "Detected Android gamepad at startup: id=" + id + " name='" + dev.getName() + "'");
                    pushGamepadState();
                    return;
                }
            }
        } catch (Throwable t) {
            Log.w(TAG, "detectInitialGamepad failed: " + t);
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (isGamepadEvent(event.getSource())) {
            int action = event.getAction();
            boolean down = (action == KeyEvent.ACTION_DOWN);
            boolean up = (action == KeyEvent.ACTION_UP);
            if (down || up) {
                int bit = 0;
                int kc = event.getKeyCode();
                switch (kc) {
                    case KeyEvent.KEYCODE_DPAD_UP:       bit = 0x0001; break;
                    case KeyEvent.KEYCODE_DPAD_DOWN:     bit = 0x0002; break;
                    case KeyEvent.KEYCODE_DPAD_LEFT:     bit = 0x0004; break;
                    case KeyEvent.KEYCODE_DPAD_RIGHT:    bit = 0x0008; break;
                    case KeyEvent.KEYCODE_BUTTON_START:  bit = 0x0010; break;
                    case KeyEvent.KEYCODE_BUTTON_SELECT:
                    case KeyEvent.KEYCODE_BACK:          bit = 0x0020; break;
                    case KeyEvent.KEYCODE_BUTTON_THUMBL: bit = 0x0040; break;
                    case KeyEvent.KEYCODE_BUTTON_THUMBR: bit = 0x0080; break;
                    case KeyEvent.KEYCODE_BUTTON_L1:     bit = 0x0100; break;
                    case KeyEvent.KEYCODE_BUTTON_R1:     bit = 0x0200; break;
                    case KeyEvent.KEYCODE_BUTTON_A:      bit = 0x1000; break;
                    case KeyEvent.KEYCODE_BUTTON_B:      bit = 0x2000; break;
                    case KeyEvent.KEYCODE_BUTTON_X:      bit = 0x4000; break;
                    case KeyEvent.KEYCODE_BUTTON_Y:      bit = 0x8000; break;
                    case KeyEvent.KEYCODE_BUTTON_L2:
                        /* Ignore digital L2 if controller exposes analog LTRIGGER/BRAKE so key-vs-axis never desyncs */
                        if (!hasAnalogTrigger(event.getDevice(), MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_BRAKE)) {
                            if (event.getRepeatCount() == 0) {
                                gpLTKey = down ? 255 : 0;
                                pushGamepadState();
                            }
                        }
                        return true;
                    case KeyEvent.KEYCODE_BUTTON_R2:
                        /* Ignore digital R2 if controller exposes analog RTRIGGER/GAS so R2 never sticks or drops mid-drag */
                        if (!hasAnalogTrigger(event.getDevice(), MotionEvent.AXIS_RTRIGGER, MotionEvent.AXIS_GAS)) {
                            if (event.getRepeatCount() == 0) {
                                gpRTKey = down ? 255 : 0;
                                pushGamepadState();
                            }
                        }
                        return true;
                    default:
                        break;
                }
                if (bit != 0) {
                    if (event.getRepeatCount() == 0) {
                        if (down) gpButtons |= bit;
                        else gpButtons &= ~bit;
                        if (gpKeyLogs < 8 || (kc == KeyEvent.KEYCODE_BUTTON_Y && gpYLogs < 16)) {
                            if (kc == KeyEvent.KEYCODE_BUTTON_Y) gpYLogs++;
                            gpKeyLogs++;
                            Log.i(TAG, "[gamepad] Java key kc=" + kc + " down=" + down + " btn=0x" + Integer.toHexString(gpButtons));
                        }
                        pushGamepadState();
                    }
                    return true;
                }
            }
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if ((event.getSource() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                && event.getAction() == MotionEvent.ACTION_MOVE) {
            float lx = event.getAxisValue(MotionEvent.AXIS_X);
            float ly = -event.getAxisValue(MotionEvent.AXIS_Y);
            float rx = event.getAxisValue(MotionEvent.AXIS_Z);
            float ry = -event.getAxisValue(MotionEvent.AXIS_RZ);
            float lt = Math.max(event.getAxisValue(MotionEvent.AXIS_LTRIGGER),
                                event.getAxisValue(MotionEvent.AXIS_BRAKE));
            float rt = Math.max(event.getAxisValue(MotionEvent.AXIS_RTRIGGER),
                                event.getAxisValue(MotionEvent.AXIS_GAS));
            float hx = event.getAxisValue(MotionEvent.AXIS_HAT_X);
            float hy = event.getAxisValue(MotionEvent.AXIS_HAT_Y);

            InputDevice dev = event.getDevice();
            gpLX = axisToShort(lx);
            gpLY = axisToShort(ly);
            gpRX = axisToShort(rx);
            gpRY = axisToShort(ry);
            if (hasAnalogTrigger(dev, MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_BRAKE)) {
                gpLTAxis = triggerToByte(lt);
                gpLTKey = 0;
            }
            if (hasAnalogTrigger(dev, MotionEvent.AXIS_RTRIGGER, MotionEvent.AXIS_GAS)) {
                gpRTAxis = triggerToByte(rt);
                gpRTKey = 0;
            }

            if (hx != 0.0f || hy != 0.0f || gpHatActive) {
                gpButtons &= ~0x000F;
                if (hy < -0.5f) gpButtons |= 0x0001;
                if (hy >  0.5f) gpButtons |= 0x0002;
                if (hx < -0.5f) gpButtons |= 0x0004;
                if (hx >  0.5f) gpButtons |= 0x0008;
                gpHatActive = (hx != 0.0f || hy != 0.0f);
            }

            pushGamepadState();
            return true;
        }
        return super.dispatchGenericMotionEvent(event);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        resolveMainObbFile(this);
        String dll = getIntent().getStringExtra("s1_dll");
        String data = getIntent().getStringExtra("s1_data");
        int mpMode = getIntent().getIntExtra("s1_mp_mode", Schedule1Bridge.MP_MODE_LAN);
        String mpName = getIntent().getStringExtra("s1_mp_name");
        String mpRelayHost = getIntent().getStringExtra("s1_mp_relay_host");
        int mpRelayPort = getIntent().getIntExtra("s1_mp_relay_port", 27060);
        String mpJoinHost = getIntent().getStringExtra("s1_mp_join_host");
        int mpJoinPort = getIntent().getIntExtra("s1_mp_join_port", 27060);
        long mpJoinLobby = getIntent().getLongExtra("s1_mp_join_lobby", 0L);

        String vkMode = getIntent().getStringExtra("s1_vk_mode");
        String vkDir  = getIntent().getStringExtra("s1_vk_dir");
        String vkLib  = getIntent().getStringExtra("s1_vk_lib");
        String vkName = getIntent().getStringExtra("s1_vk_name");
        String vkTemp = VulkanDriverManager.tempDir(this).getAbsolutePath();
        try {
            System.loadLibrary("unity");
        } catch (Throwable t) {
            Log.w(TAG, "Preload libunity failed: " + t);
        }
        try {
            Schedule1Bridge.nativeConfigureVulkanDriver(
                vkMode != null ? vkMode : "auto",
                vkDir != null ? vkDir : "",
                vkLib != null ? vkLib : "",
                vkName != null ? vkName : "",
                vkTemp
            );
            Log.i(TAG, Schedule1Bridge.nativeGetVulkanDriverSummary() + " | GPU: " + Schedule1Bridge.nativeGetGpuSummary());
        } catch (Throwable t) {
            Log.w(TAG, "nativeConfigureVulkanDriver failed: " + t);
        }

        Schedule1Bridge.nativeConfigureMultiplayer(
            mpMode,
            mpName != null ? mpName : "Player",
            mpRelayHost != null ? mpRelayHost : "",
            mpRelayPort,
            mpJoinHost != null ? mpJoinHost : "",
            mpJoinPort,
            mpJoinLobby
        );

        if (dll != null && data != null) {
            ensureStreamingAssetsExtracted(data);
            Schedule1Bridge.nativeConfigure(dll, data);
        }
        detectInitialGamepad();
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus) resetGamepadState();
        Log.i(TAG, "[input] window focus=" + hasFocus);
    }

    @Override
    protected void onPause() {
        try {
            resetGamepadState();
            Schedule1Bridge.nativeFlushJitCache();
        } catch (Throwable t) {
            Log.w(TAG, "nativeFlushJitCache onPause failed: " + t);
        }
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        try {
            Schedule1Bridge.nativeFlushJitCache();
            Schedule1Bridge.nativeShutdownMultiplayer();
        } catch (Throwable t) {
            Log.w(TAG, "cleanup onDestroy failed: " + t);
        }
        super.onDestroy();
        // Isolated :game process — exit cleanly so relaunch never reuses stale IL2CPP/Unity state.
        System.exit(0);
    }
}
