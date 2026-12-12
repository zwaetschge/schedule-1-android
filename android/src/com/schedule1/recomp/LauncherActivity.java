package com.schedule1.recomp;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;
import java.io.BufferedInputStream;
import java.io.BufferedReader;
import java.io.DataInputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.NetworkInterface;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Random;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Clean-room BYOG Android launcher for Schedule I (Cranelift ARM64 Lazy JIT / AOT).
 * Features:
 *  - Direct on-device import & Vulkan conversion of a raw Steam "Schedule I" folder or ZIP
 *  - LAN (Zero-Config Wi-Fi) & Custom Relay Server multiplayer with live lobby browser
 *  - Full English (default) & German localization (res/values-de/strings.xml)
 */
public class LauncherActivity extends Activity {
    private static final int REQ_IMPORT_FOLDER = 1001;
    private static final int REQ_IMPORT_ZIP_OR_OBB = 1002;
    private static final int REQ_IMPORT_VK_DRIVER = 1003;
    private static final int REQ_EXPORT_LOG = 1004;
    private static final int DEFAULT_MP_PORT = 27060;
    private static final int LAN_BEACON_PORT = 27061;
    private static final String PREFS_NAME = "s1_launcher_prefs";

    private TextView statusView;
    private TextView progressTextView;
    private TextView logView;
    private ProgressBar progressBar;
    private Button playBtn;
    private Button importFolderBtn;
    private Button importZipObbBtn;
    private Button selfTestBtn;
    private Button copyLogBtn;
    private Button exportLogBtn;
    private Button clearCacheBtn;
    private Button rescanBtn;

    /* Vulkan Driver UI */
    private Spinner vkDriverSpinner;
    private Button vkImportBtn;
    private Button vkRemoveBtn;
    private List<VulkanDriverManager.Option> vkOptions;
    private boolean vkSpinnerBinding = false;

    /* Multiplayer UI */
    private EditText mpNameEdit;
    private Spinner mpModeSpinner;
    private TextView mpAddrLabel;
    private EditText mpAddrEdit;
    private Button mpScanBtn;
    private Button mpDirectJoinBtn;
    private LinearLayout mpLobbyListBox;
    private TextView mpLobbyStatusText;

    private File gameRootDir;
    private boolean busy = false;
    private boolean lazyJitMode = true;
    private SharedPreferences prefs;

    private static final class DiscoveredLobby {
        final long lobbyId;
        final String hostName;
        final String hostAddr;
        final int port;
        final int members;
        final int maxMembers;
        final boolean isRelay;

        DiscoveredLobby(long lid, String name, String addr, int p, int mem, int maxM, boolean relay) {
            this.lobbyId = lid;
            this.hostName = name;
            this.hostAddr = addr;
            this.port = p;
            this.members = mem;
            this.maxMembers = maxM;
            this.isRelay = relay;
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        if (!prefs.contains("mp_name")) {
            String rnd = String.format(Locale.US, "Player_%04X", new Random().nextInt(0x10000));
            prefs.edit().putString("mp_name", rnd).apply();
        }

        File ext = getExternalFilesDir(null);
        gameRootDir = new File(ext != null ? ext : getFilesDir(), "schedule1");
        if (!gameRootDir.exists()) {
            gameRootDir.mkdirs();
        }

        try {
            lazyJitMode = Schedule1Bridge.nativeIsLazyJit();
        } catch (Throwable ignored) {
            lazyJitMode = true;
        }

        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(Color.parseColor("#0B1116"));

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(20), dp(24), dp(20), dp(28));

        TextView title = new TextView(this);
        title.setText(R.string.launcher_title);
        title.setTextColor(Color.parseColor("#F8FAFC"));
        title.setTextSize(22f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        boolean bundledAot = Schedule1UnityActivity.hasBundledAot(this);
        TextView sub = new TextView(this);
        sub.setText((lazyJitMode && !bundledAot) ? R.string.launcher_subtitle_lazy : R.string.launcher_subtitle_aot);
        sub.setTextColor(Color.parseColor("#34D399"));
        sub.setTextSize(13f);
        sub.setPadding(0, dp(4), 0, dp(8));
        root.addView(sub);

        TextView notice = new TextView(this);
        notice.setText(R.string.byog_notice);
        notice.setTextColor(Color.parseColor("#94A3B8"));
        notice.setTextSize(12f);
        notice.setPadding(0, 0, 0, dp(16));
        root.addView(notice);

        TextView sectionLabel = new TextView(this);
        sectionLabel.setText(R.string.section_status);
        sectionLabel.setTextColor(Color.parseColor("#CBD5E1"));
        sectionLabel.setTextSize(13f);
        sectionLabel.setTypeface(Typeface.DEFAULT_BOLD);
        sectionLabel.setPadding(0, 0, 0, dp(6));
        root.addView(sectionLabel);

        statusView = new TextView(this);
        statusView.setTextColor(Color.parseColor("#E2E8F0"));
        statusView.setTypeface(Typeface.MONOSPACE);
        statusView.setTextSize(11.5f);
        statusView.setBackground(roundedRect("#131D26", "#233240", dp(10)));
        statusView.setPadding(dp(14), dp(12), dp(14), dp(12));
        root.addView(statusView);

        progressBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progressBar.setMax(1000);
        progressBar.setProgress(0);
        progressBar.setVisibility(View.GONE);
        LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        pbLp.topMargin = dp(12);
        progressBar.setLayoutParams(pbLp);
        root.addView(progressBar);

        progressTextView = new TextView(this);
        progressTextView.setTextColor(Color.parseColor("#38BDF8"));
        progressTextView.setTextSize(12.5f);
        progressTextView.setPadding(0, dp(6), 0, dp(4));
        progressTextView.setVisibility(View.GONE);
        root.addView(progressTextView);

        LinearLayout btnCol = new LinearLayout(this);
        btnCol.setOrientation(LinearLayout.VERTICAL);
        btnCol.setPadding(0, dp(12), 0, 0);

        playBtn = makeButton(getString(R.string.btn_play), "#059669");
        playBtn.setOnClickListener(v -> launchUnity("", DEFAULT_MP_PORT, 0L));
        btnCol.addView(playBtn);

        importFolderBtn = makeButton(getString(R.string.btn_import_folder), "#2563EB");
        importFolderBtn.setOnClickListener(v -> startFolderPicker());
        btnCol.addView(importFolderBtn);

        importZipObbBtn = makeButton(getString(R.string.btn_import_zip_obb), "#1D4ED8");
        importZipObbBtn.setOnClickListener(v -> startZipOrObbPicker());
        btnCol.addView(importZipObbBtn);

        root.addView(btnCol);

        /* ---- Vulkan Driver Section ---- */
        buildVulkanDriverSection(root);

        /* ---- Multiplayer Section (LAN / Custom Relay Server) ---- */
        buildMultiplayerSection(root);

        /* ---- Diagnostics & Cache Utilities ---- */
        LinearLayout diagCol = new LinearLayout(this);
        diagCol.setOrientation(LinearLayout.VERTICAL);
        diagCol.setPadding(0, dp(12), 0, 0);

        selfTestBtn = makeButton(getString(R.string.btn_selftest), "#0F766E");
        selfTestBtn.setOnClickListener(v -> runSelfTestAsync());
        diagCol.addView(selfTestBtn);

        LinearLayout logRow = new LinearLayout(this);
        logRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams logRowLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        logRowLp.topMargin = dp(10);
        logRow.setLayoutParams(logRowLp);

        copyLogBtn = makeRowButton(getString(R.string.btn_copy_log), "#475569", 0, dp(6));
        copyLogBtn.setOnClickListener(v -> copyDiagnosticLog());
        logRow.addView(copyLogBtn);

        exportLogBtn = makeRowButton(getString(R.string.btn_export_log), "#1D4ED8", dp(6), 0);
        exportLogBtn.setOnClickListener(v -> startExportLog());
        logRow.addView(exportLogBtn);
        diagCol.addView(logRow);

        LinearLayout utilRow = new LinearLayout(this);
        utilRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        rowLp.topMargin = dp(10);
        utilRow.setLayoutParams(rowLp);

        clearCacheBtn = makeRowButton(getString(R.string.btn_clear_cache), "#7F1D1D", 0, dp(6));
        clearCacheBtn.setOnClickListener(v -> clearJitCache());
        utilRow.addView(clearCacheBtn);

        rescanBtn = makeRowButton(getString(R.string.btn_rescan), "#334155", dp(6), 0);
        rescanBtn.setOnClickListener(v -> refreshStatus());
        utilRow.addView(rescanBtn);

        diagCol.addView(utilRow);
        root.addView(diagCol);

        logView = new TextView(this);
        logView.setTextColor(Color.parseColor("#CBD5E1"));
        logView.setTypeface(Typeface.MONOSPACE);
        logView.setTextSize(11f);
        logView.setBackground(roundedRect("#0F172A", "#1E293B", dp(8)));
        logView.setPadding(dp(12), dp(10), dp(12), dp(10));
        logView.setVisibility(View.GONE);
        LinearLayout.LayoutParams logLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        logLp.topMargin = dp(14);
        logView.setLayoutParams(logLp);
        root.addView(logView);

        scroll.addView(root);
        setContentView(scroll);

        refreshStatus();
        if (getIntent() != null && getIntent().getBooleanExtra("auto_launch", false) && playBtn.isEnabled()) {
            launchUnity("", DEFAULT_MP_PORT, 0L);
        }
    }

    private void buildVulkanDriverSection(LinearLayout root) {
        TextView vkHeading = new TextView(this);
        vkHeading.setText(R.string.vk_section_title);
        vkHeading.setTextColor(Color.parseColor("#CBD5E1"));
        vkHeading.setTextSize(13f);
        vkHeading.setTypeface(Typeface.DEFAULT_BOLD);
        vkHeading.setPadding(0, dp(18), 0, dp(6));
        root.addView(vkHeading);

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(roundedRect("#131D26", "#233240", dp(10)));
        card.setPadding(dp(14), dp(12), dp(14), dp(12));

        vkDriverSpinner = new Spinner(this);
        vkDriverSpinner.setBackground(roundedRect("#1E293B", "#334155", dp(6)));
        vkDriverSpinner.setPadding(dp(8), dp(6), dp(8), dp(6));
        vkDriverSpinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> parent, View view, int pos, long id) {
                if (view instanceof TextView) ((TextView) view).setTextColor(Color.WHITE);
                if (vkSpinnerBinding || vkOptions == null || pos < 0 || pos >= vkOptions.size()) return;
                VulkanDriverManager.setMode(LauncherActivity.this, PREFS_NAME, vkOptions.get(pos).mode);
                refreshStatus();
            }
            @Override public void onNothingSelected(AdapterView<?> parent) {}
        });
        card.addView(vkDriverSpinner);

        LinearLayout vkBtnRow = new LinearLayout(this);
        vkBtnRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams brLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        brLp.topMargin = dp(10);
        vkBtnRow.setLayoutParams(brLp);

        vkImportBtn = makeRowButton(getString(R.string.vk_btn_import), "#0369A1", 0, dp(6));
        vkImportBtn.setOnClickListener(v -> startVkDriverPicker());
        vkBtnRow.addView(vkImportBtn);

        vkRemoveBtn = makeRowButton(getString(R.string.vk_btn_remove), "#7F1D1D", dp(6), 0);
        vkRemoveBtn.setOnClickListener(v -> {
            VulkanDriverManager.removeCustomDriver(this, PREFS_NAME);
            refreshVulkanDriverUi();
            hideProgress(getString(R.string.vk_status_removed));
            refreshStatus();
        });
        vkBtnRow.addView(vkRemoveBtn);

        card.addView(vkBtnRow);
        root.addView(card);
        refreshVulkanDriverUi();
    }

    private void refreshVulkanDriverUi() {
        if (vkDriverSpinner == null) return;
        VulkanDriverManager.Config cfg = VulkanDriverManager.load(this, PREFS_NAME);
        vkOptions = VulkanDriverManager.buildOptions(this, cfg);
        String[] labels = new String[vkOptions.size()];
        int sel = 0;
        for (int i = 0; i < vkOptions.size(); i++) {
            labels[i] = vkOptions.get(i).label;
            if (vkOptions.get(i).mode.equals(cfg.mode)) sel = i;
        }
        vkSpinnerBinding = true;
        ArrayAdapter<String> ad = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, labels);
        ad.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        vkDriverSpinner.setAdapter(ad);
        vkDriverSpinner.setSelection(sel, false);
        vkSpinnerBinding = false;
        if (vkRemoveBtn != null) vkRemoveBtn.setEnabled(VulkanDriverManager.hasCustomDriver(cfg));
    }

    private void startVkDriverPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        try {
            startActivityForResult(intent, REQ_IMPORT_VK_DRIVER);
        } catch (ActivityNotFoundException e) {
            hideProgress(getString(R.string.progress_picker_unavailable));
        }
    }

    private static String probeGpuLabel() {
        try {
            String g = Schedule1Bridge.nativeGetGpuSummary();
            if (g != null && !g.trim().isEmpty() && !"unknown".equalsIgnoreCase(g.trim())) {
                return g.trim();
            }
        } catch (Throwable ignored) {}
        try {
            File f = new File("/sys/class/kgsl/kgsl-3d0/gpu_model");
            if (f.isFile() && f.canRead()) {
                try (BufferedReader br = new BufferedReader(new java.io.FileReader(f))) {
                    String line = br.readLine();
                    if (line != null && !line.trim().isEmpty()) return line.trim();
                }
            }
        } catch (Throwable ignored) {}
        String soc = Build.VERSION.SDK_INT >= 31 ? Build.SOC_MODEL : "";
        return (soc != null && !soc.isEmpty()) ? (Build.HARDWARE + " (" + soc + ")") : Build.HARDWARE;
    }

    private static String exitReasonName(int reason) {
        switch (reason) {
            case ApplicationExitInfo.REASON_EXIT_SELF: return "EXIT_SELF";
            case ApplicationExitInfo.REASON_SIGNALED: return "SIGNALED";
            case ApplicationExitInfo.REASON_LOW_MEMORY: return "LOW_MEMORY";
            case ApplicationExitInfo.REASON_CRASH: return "CRASH_JAVA";
            case ApplicationExitInfo.REASON_CRASH_NATIVE: return "CRASH_NATIVE";
            case ApplicationExitInfo.REASON_ANR: return "ANR";
            case ApplicationExitInfo.REASON_INITIALIZATION_FAILURE: return "INIT_FAILURE";
            case ApplicationExitInfo.REASON_PERMISSION_CHANGE: return "PERMISSION_CHANGE";
            case ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE: return "EXCESSIVE_RESOURCE";
            case ApplicationExitInfo.REASON_USER_REQUESTED: return "USER_REQUESTED";
            case ApplicationExitInfo.REASON_USER_STOPPED: return "USER_STOPPED";
            case ApplicationExitInfo.REASON_DEPENDENCY_DIED: return "DEPENDENCY_DIED";
            case ApplicationExitInfo.REASON_OTHER: return "OTHER";
            default: return "REASON_" + reason;
        }
    }

    private void appendRecentExitReasons(StringBuilder sb, boolean fullForExport) {
        if (Build.VERSION.SDK_INT < 30) return;
        try {
            ActivityManager am = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
            if (am == null) return;
            List<ApplicationExitInfo> exits = am.getHistoricalProcessExitReasons(getPackageName(), 0, 5);
            if (exits == null || exits.isEmpty()) return;
            sb.append("--- Recent Process Exit Reasons (ApplicationExitInfo) ---\n");
            java.text.SimpleDateFormat df = new java.text.SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US);
            int tracesDumped = 0;
            for (ApplicationExitInfo ei : exits) {
                sb.append("[").append(df.format(new java.util.Date(ei.getTimestamp()))).append("] ")
                  .append(ei.getProcessName()).append(" (pid=").append(ei.getPid()).append(") ")
                  .append("reason=").append(exitReasonName(ei.getReason()))
                  .append(" status=").append(ei.getStatus())
                  .append(" pss=").append(ei.getPss() / 1024).append("MB")
                  .append(" rss=").append(ei.getRss() / 1024).append("MB");
                String desc = ei.getDescription();
                if (desc != null && !desc.isEmpty()) {
                    sb.append(" desc=").append(desc);
                }
                sb.append('\n');
                if (tracesDumped < (fullForExport ? 2 : 1)) {
                    try (InputStream is = ei.getTraceInputStream()) {
                        if (is != null) {
                            byte[] raw = new byte[131072];
                            int total = 0;
                            while (total < raw.length) {
                                int r = is.read(raw, total, raw.length - total);
                                if (r <= 0) break;
                                total += r;
                            }
                            if (total > 0) {
                                tracesDumped++;
                                int nonPrint = 0;
                                int checkLen = Math.min(total, 512);
                                for (int i = 0; i < checkLen; i++) {
                                    int c = raw[i] & 0xFF;
                                    if (c < 0x09 || (c > 0x0D && c < 0x20) || c >= 0x7F) nonPrint++;
                                }
                                if (nonPrint * 20 <= checkLen) {
                                    // Plain UTF-8 text trace (e.g. ANR / text tombstone)
                                    String txt = new String(raw, 0, total, StandardCharsets.UTF_8);
                                    String[] lines = txt.split("\n");
                                    int limit = Math.min(lines.length, fullForExport ? 120 : 50);
                                    for (int i = 0; i < limit; i++) {
                                        sb.append("  ").append(lines[i]).append('\n');
                                    }
                                } else {
                                    // Android 12-16 binary Tombstone protobuf: extract readable crash/frame strings
                                    sb.append("  [Tombstone protobuf summary (").append(total).append(" B)]:\n");
                                    StringBuilder tok = new StringBuilder();
                                    int emitted = 0;
                                    int maxTokens = fullForExport ? 120 : 50;
                                    String prev = "";
                                    for (int i = 0; i < total && emitted < maxTokens; i++) {
                                        int c = raw[i] & 0xFF;
                                        if (c >= 0x20 && c < 0x7F) {
                                            tok.append((char) c);
                                        } else {
                                            if (tok.length() >= 5) {
                                                String s = tok.toString().trim();
                                                boolean interesting = s.contains(".so") || s.contains("SIG") ||
                                                    s.contains("signal") || s.contains("abort") || s.contains("Abort") ||
                                                    s.contains("fault") || s.contains("Vulkan") || s.contains("vulkan") ||
                                                    s.contains("mali") || s.contains("Mali") || s.contains("adreno") ||
                                                    s.contains("Unity") || s.contains("unity") || s.contains("il2cpp") ||
                                                    s.contains("::") || s.contains("Schedule") || s.contains("schedule1") ||
                                                    s.contains("libc") || s.contains("Vk") || s.contains("Render") ||
                                                    s.contains("Gfx") || s.contains("Thread") || s.contains("Error");
                                                if (interesting && !s.equals(prev)) {
                                                    sb.append("    ").append(s).append('\n');
                                                    prev = s;
                                                    emitted++;
                                                }
                                            }
                                            tok.setLength(0);
                                        }
                                    }
                                }
                            }
                        }
                    } catch (Throwable ignored) {}
                }
            }
            sb.append('\n');
        } catch (Throwable ignored) {}
    }

    private String buildDiagnosticLog(boolean fullForExport) {
        VulkanDriverManager.Config vkCfg = VulkanDriverManager.load(this, PREFS_NAME);
        String verName = "0.4.8-lazy";
        try {
            verName = getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (Throwable ignored) {}
        boolean aot = Schedule1UnityActivity.hasBundledAot(this);
        StringBuilder sb = new StringBuilder();
        sb.append("=== Schedule I Android Diagnostic Header ===\n");
        sb.append("APK: ").append(verName).append(" (").append(getPackageName())
          .append(", ").append(aot ? "AOT+JIT" : "Lazy JIT").append(")\n");
        sb.append("Device: ").append(Build.MANUFACTURER).append(" ").append(Build.MODEL)
          .append(" (Android ").append(Build.VERSION.RELEASE).append(", API ").append(Build.VERSION.SDK_INT).append(")\n");
        sb.append("GPU: ").append(probeGpuLabel()).append("\n");
        sb.append("Vulkan Driver: ").append(VulkanDriverManager.describeActive(this, vkCfg)).append("\n");
        File obbFile = getMainObbFile();
        sb.append("OBB: ").append(obbFile.exists() ? (obbFile.getName() + " (" + formatBytes(obbFile.length()) + ")") : ("MISSING (" + obbFile.getName() + ")"))
          .append(" | GA: ").append(getGameAssemblyFile().exists() ? formatBytes(getGameAssemblyFile().length()) : "MISSING").append("\n");
        sb.append("Status:\n").append(statusView.getText()).append("\n\n");
        if (logView.getVisibility() == View.VISIBLE && logView.getText().length() > 0) {
            sb.append(logView.getText()).append("\n\n");
        }
        appendRecentExitReasons(sb, fullForExport);
        File[] extraLogs = new File[] {
            new File(gameRootDir, "crash.log"),
            new File(gameRootDir, "runtime.log"),
            new File(getGameDataDir(), "Player.log")
        };
        long maxBytes = fullForExport ? (4L * 1024L * 1024L) : (256L * 1024L);
        for (File lf : extraLogs) {
            if (lf.isFile() && lf.length() > 0) {
                try (java.io.RandomAccessFile raf = new java.io.RandomAccessFile(lf, "r")) {
                    long len = raf.length();
                    long start = Math.max(0L, len - maxBytes);
                    raf.seek(start);
                    byte[] buf = new byte[(int) (len - start)];
                    raf.readFully(buf);
                    sb.append("--- ").append(lf.getName()).append(" ---\n");
                    for (String line : new String(buf, StandardCharsets.UTF_8).split("\n")) {
                        if (line.contains("VirtualFree") || line.contains("DeleteCriticalSection")) continue;
                        sb.append(line).append('\n');
                    }
                } catch (Throwable ignored) {}
            }
        }
        try {
            Process p = Runtime.getRuntime().exec(new String[]{
                "logcat", "-b", "main", "-b", "crash", "-d", "-t", fullForExport ? "600" : "250", "-s",
                "ScheduleI-Recomp:V", "Unity:V", "AndroidRuntime:E", "DEBUG:V", "libc:V",
                "tombstoned:V", "Vulkan:V", "mali:V", "AdrenoVK:W"
            });
            try (BufferedReader br = new BufferedReader(new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
                sb.append("--- logcat ---\n");
                String line;
                int asyncTexSpam = 0;
                while ((line = br.readLine()) != null) {
                    if (line.contains("VirtualFree") || line.contains("DeleteCriticalSection")) continue;
                    if (line.contains("async texture load: failed to load")) {
                        asyncTexSpam++;
                        if (asyncTexSpam <= 3) sb.append(line).append('\n');
                        continue;
                    }
                    if (asyncTexSpam > 3) {
                        sb.append("... [").append(asyncTexSpam - 3).append(" repeated async texture load lines omitted] ...\n");
                        asyncTexSpam = 0;
                    }
                    sb.append(line).append('\n');
                }
                if (asyncTexSpam > 3) {
                    sb.append("... [").append(asyncTexSpam - 3).append(" repeated async texture load lines omitted] ...\n");
                }
            }
        } catch (Throwable ignored) {}
        return sb.toString();
    }

    private void copyDiagnosticLog() {
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm != null) {
            cm.setPrimaryClip(ClipData.newPlainText("Schedule I Android Log", buildDiagnosticLog(false)));
        }
        Toast.makeText(this, R.string.msg_log_copied, Toast.LENGTH_SHORT).show();
    }

    private void startExportLog() {
        String ts = new java.text.SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new java.util.Date());
        Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("text/plain");
        intent.putExtra(Intent.EXTRA_TITLE, "schedule1-log-" + ts + ".txt");
        try {
            startActivityForResult(intent, REQ_EXPORT_LOG);
        } catch (ActivityNotFoundException e) {
            hideProgress(getString(R.string.progress_picker_unavailable));
        }
    }

    private void buildMultiplayerSection(LinearLayout root) {
        TextView mpHeading = new TextView(this);
        mpHeading.setText(R.string.section_multiplayer);
        mpHeading.setTextColor(Color.parseColor("#CBD5E1"));
        mpHeading.setTextSize(13f);
        mpHeading.setTypeface(Typeface.DEFAULT_BOLD);
        mpHeading.setPadding(0, dp(18), 0, dp(6));
        root.addView(mpHeading);

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(roundedRect("#131D26", "#233240", dp(10)));
        card.setPadding(dp(14), dp(12), dp(14), dp(12));

        TextView nameLbl = makeFieldLabel(getString(R.string.mp_label_name));
        card.addView(nameLbl);

        mpNameEdit = makeEditText(prefs.getString("mp_name", "Player"), "");
        card.addView(mpNameEdit);

        TextView modeLbl = makeFieldLabel(getString(R.string.mp_label_mode));
        card.addView(modeLbl);

        mpModeSpinner = new Spinner(this);
        String[] modeLabels = new String[]{
            getString(R.string.mp_mode_lan),
            getString(R.string.mp_mode_relay),
            getString(R.string.mp_mode_offline)
        };
        ArrayAdapter<String> adapter = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, modeLabels);
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        mpModeSpinner.setAdapter(adapter);
        mpModeSpinner.setBackground(roundedRect("#1E293B", "#334155", dp(6)));
        mpModeSpinner.setPadding(dp(8), dp(6), dp(8), dp(6));
        int savedMode = prefs.getInt("mp_mode", Schedule1Bridge.MP_MODE_LAN);
        int spinnerPos = (savedMode == Schedule1Bridge.MP_MODE_RELAY) ? 1
            : (savedMode == Schedule1Bridge.MP_MODE_OFFLINE) ? 2 : 0;
        mpModeSpinner.setSelection(spinnerPos);
        card.addView(mpModeSpinner);

        mpAddrLabel = makeFieldLabel(getString(R.string.mp_label_addr_lan));
        card.addView(mpAddrLabel);

        mpAddrEdit = makeEditText(prefs.getString("mp_addr", ""), getString(R.string.mp_hint_addr_lan));
        card.addView(mpAddrEdit);

        LinearLayout mpBtnRow = new LinearLayout(this);
        mpBtnRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams brLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        brLp.topMargin = dp(10);
        mpBtnRow.setLayoutParams(brLp);

        mpScanBtn = makeRowButton(getString(R.string.mp_btn_scan), "#0284C7", 0, dp(6));
        mpScanBtn.setOnClickListener(v -> scanLobbiesAsync());
        mpBtnRow.addView(mpScanBtn);

        mpDirectJoinBtn = makeRowButton(getString(R.string.mp_btn_direct_join), "#7C3AED", dp(6), 0);
        mpDirectJoinBtn.setOnClickListener(v -> directJoinHost());
        mpBtnRow.addView(mpDirectJoinBtn);

        card.addView(mpBtnRow);

        mpLobbyStatusText = new TextView(this);
        mpLobbyStatusText.setTextColor(Color.parseColor("#94A3B8"));
        mpLobbyStatusText.setTextSize(12f);
        mpLobbyStatusText.setPadding(0, dp(8), 0, 0);
        mpLobbyStatusText.setVisibility(View.GONE);
        card.addView(mpLobbyStatusText);

        mpLobbyListBox = new LinearLayout(this);
        mpLobbyListBox.setOrientation(LinearLayout.VERTICAL);
        mpLobbyListBox.setPadding(0, dp(6), 0, 0);
        card.addView(mpLobbyListBox);

        mpModeSpinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> parent, View view, int pos, long id) {
                if (view instanceof TextView) {
                    ((TextView) view).setTextColor(Color.WHITE);
                }
                updateMultiplayerModeUi(pos);
            }
            @Override public void onNothingSelected(AdapterView<?> parent) {}
        });
        updateMultiplayerModeUi(spinnerPos);

        root.addView(card);
    }

    private void updateMultiplayerModeUi(int spinnerPos) {
        boolean isOffline = (spinnerPos == 2);
        boolean isRelay = (spinnerPos == 1);
        mpAddrLabel.setVisibility(isOffline ? View.GONE : View.VISIBLE);
        mpAddrEdit.setVisibility(isOffline ? View.GONE : View.VISIBLE);
        mpScanBtn.setVisibility(isOffline ? View.GONE : View.VISIBLE);
        mpDirectJoinBtn.setVisibility(spinnerPos == 0 ? View.VISIBLE : View.GONE);
        if (isRelay) {
            mpAddrLabel.setText(R.string.mp_label_addr_relay);
            mpAddrEdit.setHint(R.string.mp_hint_addr_relay);
        } else {
            mpAddrLabel.setText(R.string.mp_label_addr_lan);
            mpAddrEdit.setHint(R.string.mp_hint_addr_lan);
        }
    }

    private int getSelectedMpMode() {
        int pos = mpModeSpinner.getSelectedItemPosition();
        if (pos == 1) return Schedule1Bridge.MP_MODE_RELAY;
        if (pos == 2) return Schedule1Bridge.MP_MODE_OFFLINE;
        return Schedule1Bridge.MP_MODE_LAN;
    }

    private void saveMpPrefs() {
        String name = mpNameEdit.getText().toString().trim();
        if (name.isEmpty()) name = "Player";
        String addr = mpAddrEdit.getText().toString().trim();
        prefs.edit()
            .putString("mp_name", name)
            .putInt("mp_mode", getSelectedMpMode())
            .putString("mp_addr", addr)
            .apply();
    }

    private static String[] parseHostPort(String raw, int defaultPort) {
        String s = (raw == null) ? "" : raw.trim();
        if (s.isEmpty()) return new String[]{"", String.valueOf(defaultPort)};
        int colon = s.lastIndexOf(':');
        if (colon > 0 && colon + 1 < s.length()) {
            try {
                int p = Integer.parseInt(s.substring(colon + 1).trim());
                if (p > 0 && p <= 65535) {
                    return new String[]{s.substring(0, colon).trim(), String.valueOf(p)};
                }
            } catch (NumberFormatException ignored) {}
        }
        return new String[]{s, String.valueOf(defaultPort)};
    }

    private static String getDeviceLanIp() {
        try {
            for (NetworkInterface nif : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (nif.isLoopback() || !nif.isUp()) continue;
                for (InetAddress addr : Collections.list(nif.getInetAddresses())) {
                    if (addr instanceof Inet4Address && !addr.isLoopbackAddress()) {
                        String ip = addr.getHostAddress();
                        if (ip != null && (ip.startsWith("192.168.") || ip.startsWith("10.") || ip.startsWith("172."))) {
                            return ip;
                        }
                    }
                }
            }
        } catch (Throwable ignored) {}
        return "127.0.0.1";
    }

    private void directJoinHost() {
        saveMpPrefs();
        String[] hp = parseHostPort(mpAddrEdit.getText().toString(), DEFAULT_MP_PORT);
        if (hp[0].isEmpty()) {
            mpLobbyStatusText.setVisibility(View.VISIBLE);
            mpLobbyStatusText.setText(R.string.mp_need_host_ip);
            return;
        }
        if (!playBtn.isEnabled()) return;
        launchUnity(hp[0], Integer.parseInt(hp[1]), 0L);
    }

    private void scanLobbiesAsync() {
        saveMpPrefs();
        final int mode = getSelectedMpMode();
        final String addrStr = mpAddrEdit.getText().toString().trim();
        if (mode == Schedule1Bridge.MP_MODE_RELAY && addrStr.isEmpty()) {
            mpLobbyStatusText.setVisibility(View.VISIBLE);
            mpLobbyStatusText.setText(R.string.mp_need_server);
            return;
        }

        mpScanBtn.setEnabled(false);
        mpLobbyListBox.removeAllViews();
        mpLobbyStatusText.setVisibility(View.VISIBLE);
        mpLobbyStatusText.setText(R.string.mp_scanning);

        new Thread(() -> {
            List<DiscoveredLobby> found = new ArrayList<>();
            String error = null;
            try {
                if (mode == Schedule1Bridge.MP_MODE_RELAY) {
                    String[] hp = parseHostPort(addrStr, DEFAULT_MP_PORT);
                    queryTcpLobbyList(hp[0], Integer.parseInt(hp[1]), true, found);
                } else {
                    // LAN Mode: listen on UDP 27061 for S1LN beacons + optional direct TCP probe
                    Map<Long, DiscoveredLobby> dedup = new LinkedHashMap<>();
                    WifiManager.MulticastLock mlock = null;
                    try {
                        WifiManager wm = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
                        if (wm != null) {
                            mlock = wm.createMulticastLock("s1_lan_scan");
                            mlock.setReferenceCounted(false);
                            mlock.acquire();
                        }
                        try (DatagramSocket ds = new DatagramSocket(null)) {
                            ds.setReuseAddress(true);
                            ds.setBroadcast(true);
                            ds.bind(new InetSocketAddress(LAN_BEACON_PORT));
                            ds.setSoTimeout(400);
                            byte[] pktBuf = new byte[256];
                            long deadline = System.currentTimeMillis() + 2200L;
                            while (System.currentTimeMillis() < deadline) {
                                DatagramPacket dp = new DatagramPacket(pktBuf, pktBuf.length);
                                try {
                                    ds.receive(dp);
                                    if (dp.getLength() >= 28 &&
                                        pktBuf[0] == 'S' && pktBuf[1] == '1' && pktBuf[2] == 'L' && pktBuf[3] == 'N') {
                                        ByteBuffer bb = ByteBuffer.wrap(pktBuf, 4, dp.getLength() - 4)
                                            .order(ByteOrder.LITTLE_ENDIAN);
                                        long lid = bb.getLong();
                                        bb.getLong(); // owner_id
                                        int tcpPort = bb.getShort() & 0xFFFF;
                                        int mem = bb.getShort() & 0xFFFF;
                                        int maxM = bb.getShort() & 0xFFFF;
                                        int nlen = bb.getShort() & 0xFFFF;
                                        String hname = "Host";
                                        if (nlen > 0 && nlen <= bb.remaining()) {
                                            byte[] nb = new byte[nlen];
                                            bb.get(nb);
                                            hname = new String(nb, StandardCharsets.UTF_8);
                                        }
                                        String ip = dp.getAddress().getHostAddress();
                                        dedup.put(lid, new DiscoveredLobby(lid, hname, ip, tcpPort, mem, maxM, false));
                                    }
                                } catch (java.net.SocketTimeoutException ignored) {}
                            }
                        }
                    } finally {
                        if (mlock != null && mlock.isHeld()) mlock.release();
                    }
                    found.addAll(dedup.values());
                    if (!addrStr.isEmpty()) {
                        String[] hp = parseHostPort(addrStr, DEFAULT_MP_PORT);
                        try {
                            queryTcpLobbyList(hp[0], Integer.parseInt(hp[1]), false, found);
                        } catch (Throwable ignored) {}
                    }
                }
            } catch (Throwable t) {
                error = String.valueOf(t.getMessage());
            }

            final String finalErr = error;
            runOnUiThread(() -> {
                mpScanBtn.setEnabled(true);
                mpLobbyListBox.removeAllViews();
                if (finalErr != null && found.isEmpty()) {
                    mpLobbyStatusText.setText(getString(R.string.mp_scan_error, finalErr));
                    return;
                }
                if (found.isEmpty()) {
                    mpLobbyStatusText.setText(R.string.mp_no_lobbies);
                    return;
                }
                mpLobbyStatusText.setVisibility(View.GONE);
                for (DiscoveredLobby lob : found) {
                    String endpoint = lob.hostAddr + ":" + lob.port;
                    String label = getString(R.string.mp_lobby_found_btn, lob.hostName, lob.members, lob.maxMembers, endpoint);
                    Button jb = makeButton(label, "#15803D");
                    jb.setEnabled(playBtn.isEnabled());
                    jb.setOnClickListener(v -> {
                        if (lob.isRelay) {
                            launchUnity("", lob.port, lob.lobbyId);
                        } else {
                            launchUnity(lob.hostAddr, lob.port, lob.lobbyId);
                        }
                    });
                    mpLobbyListBox.addView(jb);
                }
            });
        }).start();
    }

    private static void queryTcpLobbyList(String host, int port, boolean isRelay, List<DiscoveredLobby> out) throws Exception {
        try (Socket s = new Socket()) {
            s.connect(new InetSocketAddress(host, port), 2500);
            s.setSoTimeout(2500);
            OutputStream os = s.getOutputStream();
            // Send MSG_LOBBY_LIST_REQ (0x12) with 0 payload bytes
            os.write(new byte[]{0, 0, 0, 0, 0x12});
            os.flush();

            DataInputStream dis = new DataInputStream(s.getInputStream());
            byte[] hdr = new byte[5];
            dis.readFully(hdr);
            int plen = ByteBuffer.wrap(hdr, 0, 4).order(ByteOrder.LITTLE_ENDIAN).getInt();
            int mtype = hdr[4] & 0xFF;
            if (mtype != 0x13 || plen < 2 || plen > 1024 * 1024) return;
            byte[] payload = new byte[plen];
            dis.readFully(payload);

            ByteBuffer bb = ByteBuffer.wrap(payload).order(ByteOrder.LITTLE_ENDIAN);
            int cnt = bb.getShort() & 0xFFFF;
            for (int i = 0; i < cnt && bb.remaining() >= 22; ++i) {
                long lid = bb.getLong();
                bb.getLong(); // owner_id
                int mem = bb.getShort() & 0xFFFF;
                int maxM = bb.getShort() & 0xFFFF;
                int nlen = bb.getShort() & 0xFFFF;
                if (nlen > bb.remaining()) break;
                byte[] nb = new byte[nlen];
                bb.get(nb);
                String oname = new String(nb, StandardCharsets.UTF_8);
                if (bb.remaining() >= 2) {
                    int kvc = bb.getShort() & 0xFFFF;
                    for (int k = 0; k < kvc && bb.remaining() >= 2; ++k) {
                        int kl = bb.getShort() & 0xFFFF;
                        if (kl > bb.remaining()) break;
                        bb.position(bb.position() + kl);
                        if (bb.remaining() < 2) break;
                        int vl = bb.getShort() & 0xFFFF;
                        if (vl > bb.remaining()) break;
                        bb.position(bb.position() + vl);
                    }
                }
                out.add(new DiscoveredLobby(lid, oname, host, port, mem, maxM, isRelay));
            }
        }
    }

    private TextView makeFieldLabel(String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(Color.parseColor("#94A3B8"));
        tv.setTextSize(12f);
        tv.setPadding(0, dp(8), 0, dp(4));
        return tv;
    }

    private EditText makeEditText(String value, String hint) {
        EditText et = new EditText(this);
        et.setText(value);
        et.setHint(hint);
        et.setTextColor(Color.WHITE);
        et.setHintTextColor(Color.parseColor("#64748B"));
        et.setTextSize(13.5f);
        et.setSingleLine(true);
        et.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        et.setBackground(roundedRect("#1E293B", "#334155", dp(6)));
        et.setPadding(dp(10), dp(8), dp(10), dp(8));
        return et;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private GradientDrawable roundedRect(String fillHex, String strokeHex, int radiusPx) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(Color.parseColor(fillHex));
        d.setCornerRadius(radiusPx);
        if (strokeHex != null) {
            d.setStroke(dp(1), Color.parseColor(strokeHex));
        }
        return d;
    }

    private Button makeButton(String label, String hexBg) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(Color.WHITE);
        b.setTextSize(14f);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(roundedRect(hexBg, null, dp(8)));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(10);
        b.setLayoutParams(lp);
        b.setPadding(dp(14), dp(12), dp(14), dp(12));
        b.setGravity(Gravity.CENTER);
        return b;
    }

    private Button makeRowButton(String label, String hexBg, int leftMarginPx, int rightMarginPx) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(Color.WHITE);
        b.setTextSize(13f);
        b.setBackground(roundedRect(hexBg, null, dp(8)));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        lp.leftMargin = leftMarginPx;
        lp.rightMargin = rightMarginPx;
        b.setLayoutParams(lp);
        b.setPadding(dp(10), dp(10), dp(10), dp(10));
        b.setGravity(Gravity.CENTER);
        return b;
    }

    private File getGameAssemblyFile() { return new File(gameRootDir, "GameAssembly.dll"); }
    private File getGameDataDir() { return new File(gameRootDir, "Schedule I_Data"); }
    private File getMetadataFile() { return new File(getGameDataDir(), "il2cpp_data/Metadata/global-metadata.dat"); }
    private File getJitCacheDir() { return new File(gameRootDir, "jit_cache"); }
    private File getMainObbFile() { return Schedule1UnityActivity.resolveMainObbFile(this); }

    private String formatBytes(long bytes) {
        if (bytes >= 1024L * 1024L) {
            return getString(R.string.value_size_mb, bytes / (1024.0 * 1024.0));
        }
        return getString(R.string.value_size_kb, bytes / 1024.0);
    }

    private void setBusy(boolean isBusy) {
        busy = isBusy;
        importFolderBtn.setEnabled(!isBusy);
        importZipObbBtn.setEnabled(!isBusy);
        clearCacheBtn.setEnabled(!isBusy);
        rescanBtn.setEnabled(!isBusy);
        if (mpScanBtn != null) mpScanBtn.setEnabled(!isBusy);
        if (mpDirectJoinBtn != null) mpDirectJoinBtn.setEnabled(!isBusy);
        if (isBusy) {
            playBtn.setEnabled(false);
            selfTestBtn.setEnabled(false);
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        } else {
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        }
    }

    private void showProgress(String text, int progressPermille, boolean indeterminate) {
        runOnUiThread(() -> {
            progressBar.setVisibility(View.VISIBLE);
            progressBar.setIndeterminate(indeterminate);
            if (!indeterminate) {
                progressBar.setProgress(Math.max(0, Math.min(1000, progressPermille)));
            }
            progressTextView.setVisibility(View.VISIBLE);
            progressTextView.setText(text);
        });
    }

    private void hideProgress(String finalMessage) {
        runOnUiThread(() -> {
            progressBar.setVisibility(View.GONE);
            if (finalMessage != null && !finalMessage.isEmpty()) {
                progressTextView.setVisibility(View.VISIBLE);
                progressTextView.setText(finalMessage);
            } else {
                progressTextView.setVisibility(View.GONE);
            }
        });
    }

    private void refreshStatus() {
        File ga = getGameAssemblyFile();
        File meta = getMetadataFile();
        File mainObb = getMainObbFile();
        File cacheDir = getJitCacheDir();

        if (mainObb.exists() && (!ga.exists() || ga.length() == 0 || !meta.exists() || meta.length() == 0)) {
            Schedule1UnityActivity.ensureRuntimeFilesFromObb(mainObb, gameRootDir);
        }

        String buildInfo;
        try {
            buildInfo = Schedule1Bridge.nativeGetBuildInfo();
        } catch (Throwable t) {
            buildInfo = getString(R.string.value_load_error, String.valueOf(t.getMessage()));
        }

        long cacheBytes = 0;
        int cacheFiles = 0;
        if (cacheDir.isDirectory()) {
            File[] list = cacheDir.listFiles();
            if (list != null) {
                for (File f : list) {
                    if (f.isFile()) {
                        cacheBytes += f.length();
                        cacheFiles++;
                    }
                }
            }
        }

        boolean hasObb = mainObb.exists() && mainObb.length() > 0;
        boolean hasGa = ga.exists() && ga.length() > 0;
        boolean hasMeta = meta.exists() && meta.length() > 0;
        boolean ready = hasObb && hasGa && hasMeta;

        String modeText = getString((lazyJitMode && !Schedule1UnityActivity.hasBundledAot(this))
            ? R.string.label_mode_lazy : R.string.label_mode_aot);
        String obbVal = hasObb ? formatBytes(mainObb.length()) : getString(R.string.value_missing);
        String gaVal = hasGa ? formatBytes(ga.length())
            : getString(hasObb ? R.string.value_missing : R.string.value_auto_extract);
        String metaVal = hasMeta ? formatBytes(meta.length())
            : getString(hasObb ? R.string.value_missing : R.string.value_auto_extract);
        String cacheVal = (cacheFiles > 0)
            ? getString(R.string.value_cache_stats, cacheBytes / (1024.0 * 1024.0), cacheFiles)
            : getString(R.string.value_cache_empty);

        String stateVal;
        if (ready) {
            stateVal = getString(R.string.state_ready);
        } else if (!hasObb) {
            stateVal = getString(R.string.state_missing_obb);
        } else {
            stateVal = getString(R.string.state_missing_runtime);
        }

        StringBuilder sb = new StringBuilder();
        sb.append(getString(R.string.label_runtime)).append(": ").append(modeText).append('\n');
        sb.append("  ").append(buildInfo).append("\n\n");
        sb.append(getString(R.string.label_lan_ip)).append(": ").append(getDeviceLanIp()).append(":").append(DEFAULT_MP_PORT).append('\n');
        sb.append(getString(R.string.vk_section_title)).append(": ")
          .append(VulkanDriverManager.describeActive(this, VulkanDriverManager.load(this, PREFS_NAME))).append('\n');
        sb.append(getString(R.string.label_obb_file)).append(": ").append(obbVal).append('\n');
        sb.append(getString(R.string.label_game_assembly)).append(": ").append(gaVal).append('\n');
        sb.append(getString(R.string.label_metadata)).append(": ").append(metaVal).append('\n');
        if (lazyJitMode) {
            sb.append(getString(R.string.label_jit_cache)).append(": ").append(cacheVal).append('\n');
        }
        sb.append(getString(R.string.label_state)).append(": ").append(stateVal);

        statusView.setText(sb.toString());
        if (!busy) {
            playBtn.setEnabled(ready);
            selfTestBtn.setEnabled(hasGa && hasMeta);
            clearCacheBtn.setVisibility(lazyJitMode ? View.VISIBLE : View.GONE);
            clearCacheBtn.setEnabled(cacheFiles > 0);
            if (mpDirectJoinBtn != null) mpDirectJoinBtn.setEnabled(ready);
        }
    }

    private void startFolderPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        try {
            startActivityForResult(intent, REQ_IMPORT_FOLDER);
        } catch (ActivityNotFoundException e) {
            hideProgress(getString(R.string.progress_picker_unavailable));
        }
    }

    private void startZipOrObbPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        try {
            startActivityForResult(intent, REQ_IMPORT_ZIP_OR_OBB);
        } catch (ActivityNotFoundException e) {
            hideProgress(getString(R.string.progress_picker_unavailable));
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            return;
        }
        Uri uri = data.getData();
        if (requestCode == REQ_EXPORT_LOG) {
            final String content = buildDiagnosticLog(true);
            new Thread(() -> {
                String err = null;
                try (java.io.OutputStream os = getContentResolver().openOutputStream(uri)) {
                    if (os == null) throw new java.io.IOException("cannot open output stream");
                    os.write(content.getBytes(StandardCharsets.UTF_8));
                    os.flush();
                } catch (Throwable t) {
                    err = t.getMessage();
                }
                final String fErr = err;
                runOnUiThread(() -> {
                    if (fErr == null) {
                        Toast.makeText(this, R.string.msg_log_exported, Toast.LENGTH_SHORT).show();
                    } else {
                        Toast.makeText(this, getString(R.string.err_log_export_failed, fErr), Toast.LENGTH_LONG).show();
                    }
                });
            }, "s1-log-export").start();
            return;
        }
        if (requestCode == REQ_IMPORT_VK_DRIVER) {
            setBusy(true);
            showProgress(getString(R.string.progress_detecting_archive), 0, true);
            new Thread(() -> {
                String okName = null, err = null;
                try { okName = VulkanDriverManager.importFromUri(this, PREFS_NAME, uri); }
                catch (Throwable t) { err = t.getMessage(); }
                final String fName = okName, fErr = err;
                runOnUiThread(() -> {
                    setBusy(false);
                    refreshVulkanDriverUi();
                    hideProgress(fName != null
                        ? getString(R.string.vk_status_imported, fName)
                        : getString(R.string.vk_err_import_failed, String.valueOf(fErr)));
                    refreshStatus();
                });
            }).start();
            return;
        }
        if (requestCode == REQ_IMPORT_FOLDER) {
            importSteamFolderAsync(uri);
        } else if (requestCode == REQ_IMPORT_ZIP_OR_OBB) {
            importZipOrObbAsync(uri);
        }
    }

    private long queryUriSize(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[]{OpenableColumns.SIZE}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int idx = c.getColumnIndex(OpenableColumns.SIZE);
                if (idx >= 0 && !c.isNull(idx)) return c.getLong(idx);
            }
        } catch (Throwable ignored) {}
        return -1L;
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        if (f.isDirectory()) {
            File[] kids = f.listFiles();
            if (kids != null) {
                for (File k : kids) deleteRecursive(k);
            }
        }
        f.delete();
    }

    private void runNativeConversion(File stagedDir) throws Exception {
        File obb = getMainObbFile();
        File obbDir = obb.getParentFile();
        if (obbDir != null && !obbDir.exists()) obbDir.mkdirs();

        String err = Schedule1Repacker.nativeConvertSteamDir(
            stagedDir.getAbsolutePath(),
            obb.getAbsolutePath(),
            gameRootDir.getAbsolutePath(),
            (phase, done, total, detail) -> {
                int permille = (total > 0) ? (int) Math.min(1000L, (done * 1000L) / total) : 0;
                String d = (detail != null) ? detail : "";
                String msg;
                switch (phase) {
                    case 1: msg = getString(R.string.convert_phase_1, done, total, d); break;
                    case 2: msg = getString(R.string.convert_phase_2, done, total); break;
                    case 3: msg = getString(R.string.convert_phase_3, done, total, d); break;
                    case 4: msg = getString(R.string.convert_phase_4, done, total); break;
                    case 5: msg = getString(R.string.convert_phase_5, done, total, d); break;
                    default: msg = d; break;
                }
                showProgress(msg, permille, total <= 0);
            }
        );
        if (err != null) {
            throw new java.io.IOException(err);
        }
    }

    private void importZipOrObbAsync(Uri uri) {
        setBusy(true);
        showProgress(getString(R.string.progress_detecting_archive), 0, true);

        new Thread(() -> {
            File stageDir = new File(gameRootDir, ".steam_stage");
            try {
                boolean isPrebuiltObb = false;
                try (InputStream is = getContentResolver().openInputStream(uri);
                     ZipInputStream zis = new ZipInputStream(new BufferedInputStream(is, 65536))) {
                    ZipEntry ze;
                    int checked = 0;
                    while ((ze = zis.getNextEntry()) != null && checked < 64) {
                        String n = ze.getName().replace('\\', '/');
                        if (n.equals("unity_obb_guid") || n.equals("assets/bin/Data/data.unity3d")) {
                            isPrebuiltObb = true;
                            break;
                        }
                        if (n.endsWith("/globalgamemanagers") || n.equals("globalgamemanagers") ||
                            n.endsWith("/GameAssembly.dll") || n.equals("GameAssembly.dll")) {
                            break;
                        }
                        checked++;
                    }
                } catch (Throwable ignored) {}

                if (isPrebuiltObb) {
                    importPrebuiltObbSync(uri);
                } else {
                    deleteRecursive(stageDir);
                    stageDir.mkdirs();
                    extractSteamZipToStage(uri, stageDir);
                    if (!hasStagedSteamData(stageDir)) {
                        throw new java.io.IOException(getString(R.string.progress_import_folder_missing));
                    }
                    runNativeConversion(stageDir);
                    runOnUiThread(() -> {
                        setBusy(false);
                        hideProgress(getString(R.string.progress_import_steam_done));
                        refreshStatus();
                    });
                }
            } catch (Throwable t) {
                String errMsg = getString(R.string.progress_import_error, String.valueOf(t.getMessage()));
                runOnUiThread(() -> {
                    setBusy(false);
                    hideProgress(errMsg);
                    refreshStatus();
                });
            } finally {
                deleteRecursive(stageDir);
            }
        }).start();
    }

    private void importPrebuiltObbSync(Uri uri) throws Exception {
        final long totalBytes = queryUriSize(uri);
        final File dst = getMainObbFile();
        File obbDir = dst.getParentFile();
        if (obbDir != null && !obbDir.exists()) obbDir.mkdirs();
        File tmp = new File(obbDir, dst.getName() + ".part");
        try {
            long copied = 0L;
            long startNs = System.nanoTime();
            long lastUiNs = startNs;
            byte[] buf = new byte[256 * 1024];

            try (InputStream is = getContentResolver().openInputStream(uri);
                 FileOutputStream fos = new FileOutputStream(tmp)) {
                if (is == null) throw new java.io.IOException("openInputStream returned null");
                int n;
                while ((n = is.read(buf)) > 0) {
                    fos.write(buf, 0, n);
                    copied += n;
                    long now = System.nanoTime();
                    if (now - lastUiNs >= 150_000_000L) {
                        lastUiNs = now;
                        double elapsedS = Math.max(0.001, (now - startNs) / 1e9);
                        double mbCopied = copied / (1024.0 * 1024.0);
                        double mbps = mbCopied / elapsedS;
                        if (totalBytes > 0) {
                            double mbTotal = totalBytes / (1024.0 * 1024.0);
                            int permille = (int) Math.min(1000L, (copied * 1000L) / totalBytes);
                            showProgress(getString(R.string.progress_importing_obb, mbCopied, mbTotal, mbps),
                                permille, false);
                        } else {
                            showProgress(getString(R.string.progress_importing_obb_unknown, mbCopied, mbps),
                                0, true);
                        }
                    }
                }
            }
            if (dst.exists()) dst.delete();
            if (!tmp.renameTo(dst)) throw new java.io.IOException("rename failed");
            tmp = null;

            showProgress(getString(R.string.progress_extracting_obb), 1000, true);
            boolean complete = Schedule1UnityActivity.ensureRuntimeFilesFromObb(dst, gameRootDir);
            String doneMsg = getString(complete
                ? R.string.progress_import_obb_done
                : R.string.progress_import_obb_done_partial);
            runOnUiThread(() -> {
                setBusy(false);
                hideProgress(doneMsg);
                refreshStatus();
            });
        } finally {
            if (tmp != null && tmp.exists()) tmp.delete();
        }
    }

    private static String normalizeSteamZipEntry(String rawName) {
        String n = rawName.replace('\\', '/');
        while (n.startsWith("/")) n = n.substring(1);
        if (n.isEmpty() || n.contains("..") || n.startsWith("__MACOSX/")) return null;
        String lower = n.toLowerCase(Locale.ROOT);
        if (lower.endsWith(".exe") || lower.endsWith(".pdb")) return null;

        int dataIdx = lower.indexOf("schedule i_data/");
        if (dataIdx >= 0) {
            String sub = n.substring(dataIdx + "schedule i_data/".length());
            if (sub.isEmpty()) return null;
            if (sub.toLowerCase(Locale.ROOT).startsWith("plugins/")) return null;
            return "Schedule I_Data/" + sub;
        }
        int slash = n.lastIndexOf('/');
        String base = (slash >= 0) ? n.substring(slash + 1) : n;
        if (base.equalsIgnoreCase("GameAssembly.dll")) {
            return "GameAssembly.dll";
        }
        if (lower.startsWith("plugins/")) return null;
        if (base.equalsIgnoreCase("globalgamemanagers") || base.equalsIgnoreCase("globalgamemanagers.assets") ||
            base.startsWith("level") || base.startsWith("sharedassets") || base.startsWith("resources.") ||
            lower.startsWith("il2cpp_data/") || lower.startsWith("streamingassets/") || lower.startsWith("resources/")) {
            return "Schedule I_Data/" + n;
        }
        return null;
    }

    private void extractSteamZipToStage(Uri uri, File stageDir) throws Exception {
        long copied = 0L;
        long startNs = System.nanoTime();
        long lastUiNs = startNs;
        byte[] buf = new byte[256 * 1024];

        try (InputStream is = getContentResolver().openInputStream(uri);
             ZipInputStream zis = new ZipInputStream(new BufferedInputStream(is, 256 * 1024))) {
            ZipEntry ze;
            while ((ze = zis.getNextEntry()) != null) {
                if (ze.isDirectory()) continue;
                String rel = normalizeSteamZipEntry(ze.getName());
                if (rel == null) continue;
                File out = new File(stageDir, rel);
                File parent = out.getParentFile();
                if (parent != null && !parent.exists()) parent.mkdirs();
                String shortName = out.getName();
                try (FileOutputStream fos = new FileOutputStream(out)) {
                    int n;
                    while ((n = zis.read(buf)) > 0) {
                        fos.write(buf, 0, n);
                        copied += n;
                        long now = System.nanoTime();
                        if (now - lastUiNs >= 150_000_000L) {
                            lastUiNs = now;
                            double elapsedS = Math.max(0.001, (now - startNs) / 1e9);
                            double mb = copied / (1024.0 * 1024.0);
                            showProgress(getString(R.string.progress_extracting_zip, mb, mb / elapsedS, shortName),
                                0, true);
                        }
                    }
                }
            }
        }
    }

    private static boolean hasStagedSteamData(File stageDir) {
        File ggm = new File(stageDir, "Schedule I_Data/globalgamemanagers");
        File ga = new File(stageDir, "GameAssembly.dll");
        return ggm.isFile() && ggm.length() > 0 && ga.isFile() && ga.length() > 0;
    }

    private void importSaveSlot(Uri tree, String id, File stage) throws Exception {
        String slot = null;
        Uri doc = DocumentsContract.buildDocumentUriUsingTree(tree, id);
        try (Cursor c = getContentResolver().query(doc,
                new String[]{DocumentsContract.Document.COLUMN_DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) slot = c.getString(0);
        }
        File external = getExternalFilesDir(null);
        if (external == null || slot == null || !slot.matches("SaveGame_[1-5]"))
            throw new java.io.IOException(getString(R.string.save_invalid));
        File profile = SaveSlot.profile(new File(external, "Saves"));
        if (profile == null) throw new java.io.IOException(getString(R.string.save_profile));
        final String slotName = slot;
        long now = System.nanoTime();
        copySafTreeRecursive(tree, id, stage, false, new byte[65536], new long[]{0, now, now});
        for (String name : new String[]{"Game.json", "Metadata.json", "Money.json"}) {
            File file = new File(stage, name);
            if (!file.isFile() || file.length() == 0 || file.length() > 4194304)
                throw new java.io.IOException(getString(R.string.save_invalid));
            try {
                new org.json.JSONObject(new String(java.nio.file.Files.readAllBytes(file.toPath()),
                        java.nio.charset.StandardCharsets.UTF_8));
            } catch (org.json.JSONException e) {
                throw new java.io.IOException(getString(R.string.save_invalid));
            }
        }
        if (!new File(stage, "Players").isDirectory())
            throw new java.io.IOException(getString(R.string.save_invalid));
        try {
            SaveSlot.install(stage, profile, slotName);
        } catch (java.nio.file.FileAlreadyExistsException e) {
            throw new java.io.IOException(getString(R.string.save_exists, slot));
        }
        runOnUiThread(() -> {
            setBusy(false);
            hideProgress(getString(R.string.save_done, slotName));
        });
    }

    private void importSteamFolderAsync(Uri treeUri) {
        setBusy(true);
        showProgress(getString(R.string.progress_import_folder_scanning), 0, true);

        new Thread(() -> {
            File stageDir = new File(gameRootDir, ".steam_stage");
            try {
                deleteRecursive(stageDir);
                stageDir.mkdirs();

                String rootDocId = DocumentsContract.getTreeDocumentId(treeUri);
                if (findChildDocumentId(treeUri, rootDocId, "Game.json") != null) {
                    importSaveSlot(treeUri, rootDocId, stageDir);
                    return;
                }
                String gameDirId = rootDocId;
                String dataDirId = findChildDocumentId(treeUri, rootDocId, "Schedule I_Data");

                if (dataDirId == null) {
                    String subGame = findChildDocumentId(treeUri, rootDocId, "Schedule I");
                    if (subGame != null) {
                        String subData = findChildDocumentId(treeUri, subGame, "Schedule I_Data");
                        if (subData != null) {
                            gameDirId = subGame;
                            dataDirId = subData;
                        }
                    }
                }
                if (dataDirId == null) {
                    if (findChildDocumentId(treeUri, rootDocId, "globalgamemanagers") != null) {
                        dataDirId = rootDocId;
                    }
                }
                if (dataDirId == null) {
                    throw new java.io.IOException(getString(R.string.progress_import_folder_missing));
                }

                String gaId = findChildDocumentId(treeUri, gameDirId, "GameAssembly.dll");
                File existingGa = getGameAssemblyFile();
                if (gaId == null && (!existingGa.isFile() || existingGa.length() == 0)) {
                    throw new java.io.IOException(getString(R.string.progress_import_folder_missing));
                }

                long[] stats = new long[]{0L, System.nanoTime(), System.nanoTime()};
                byte[] buf = new byte[256 * 1024];

                if (gaId != null) {
                    copySafFile(treeUri, gaId, new File(stageDir, "GameAssembly.dll"), "GameAssembly.dll", buf, stats);
                } else {
                    try (InputStream is = new java.io.FileInputStream(existingGa);
                         FileOutputStream fos = new FileOutputStream(new File(stageDir, "GameAssembly.dll"))) {
                        int n;
                        while ((n = is.read(buf)) > 0) fos.write(buf, 0, n);
                    }
                }

                File stagedData = new File(stageDir, "Schedule I_Data");
                copySafTreeRecursive(treeUri, dataDirId, stagedData, true, buf, stats);

                if (!new File(stagedData, "globalgamemanagers").isFile()) {
                    throw new java.io.IOException(getString(R.string.progress_import_folder_missing));
                }

                runNativeConversion(stageDir);

                runOnUiThread(() -> {
                    setBusy(false);
                    hideProgress(getString(R.string.progress_import_steam_done));
                    refreshStatus();
                });
            } catch (Throwable t) {
                String errMsg = getString(R.string.progress_import_error, String.valueOf(t.getMessage()));
                runOnUiThread(() -> {
                    setBusy(false);
                    hideProgress(errMsg);
                    refreshStatus();
                });
            } finally {
                deleteRecursive(stageDir);
            }
        }).start();
    }

    private void copySafTreeRecursive(
        Uri treeUri, String dirDocId, File dstDir, boolean skipPlugins, byte[] buf, long[] stats) throws Exception {
        if (!dstDir.exists()) dstDir.mkdirs();
        Uri childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, dirDocId);
        String[] proj = new String[]{
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE
        };
        try (Cursor c = getContentResolver().query(childrenUri, proj, null, null, null)) {
            if (c == null) throw new java.io.IOException(getString(R.string.progress_import_folder_missing));
            while (c.moveToNext()) {
                String id = c.getString(0);
                String name = c.getString(1);
                String mime = c.getString(2);
                if (name == null || name.isEmpty() || name.equals(".") || name.contains("/") || name.contains("..")) continue;
                boolean isDir = DocumentsContract.Document.MIME_TYPE_DIR.equals(mime);
                if (isDir) {
                    if (skipPlugins && name.equalsIgnoreCase("Plugins")) continue;
                    copySafTreeRecursive(treeUri, id, new File(dstDir, name), false, buf, stats);
                } else {
                    String lower = name.toLowerCase(Locale.ROOT);
                    if (lower.endsWith(".exe") || lower.endsWith(".pdb")) continue;
                    copySafFile(treeUri, id, new File(dstDir, name), name, buf, stats);
                }
            }
        }
    }

    private void copySafFile(Uri treeUri, String docId, File dst, String label, byte[] buf, long[] stats) throws Exception {
        File parent = dst.getParentFile();
        if (parent != null && !parent.exists()) parent.mkdirs();
        Uri docUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, docId);
        try (InputStream is = getContentResolver().openInputStream(docUri);
             FileOutputStream fos = new FileOutputStream(dst)) {
            if (is == null) throw new java.io.IOException("openInputStream returned null for " + label);
            int n;
            while ((n = is.read(buf)) > 0) {
                fos.write(buf, 0, n);
                stats[0] += n;
                long now = System.nanoTime();
                if (now - stats[2] >= 150_000_000L) {
                    stats[2] = now;
                    double elapsedS = Math.max(0.001, (now - stats[1]) / 1e9);
                    double mb = stats[0] / (1024.0 * 1024.0);
                    showProgress(getString(R.string.progress_import_folder_copying, mb, mb / elapsedS, label), 0, true);
                }
            }
        }
    }

    private String findChildDocumentId(Uri treeUri, String parentDocId, String targetName) {
        Uri childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentDocId);
        String[] proj = new String[]{
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME
        };
        try (Cursor c = getContentResolver().query(childrenUri, proj, null, null, null)) {
            if (c != null) {
                while (c.moveToNext()) {
                    String id = c.getString(0);
                    String name = c.getString(1);
                    if (name != null && name.equalsIgnoreCase(targetName)) return id;
                }
            }
        } catch (Throwable ignored) {}
        return null;
    }

    private void clearJitCache() {
        File cacheDir = getJitCacheDir();
        int removed = 0;
        if (cacheDir.isDirectory()) {
            File[] files = cacheDir.listFiles();
            if (files != null) {
                for (File f : files) {
                    if (f.isFile() && f.delete()) removed++;
                }
            }
        }
        String msg = (removed > 0)
            ? getString(R.string.cache_cleared, removed)
            : getString(R.string.cache_already_empty);
        hideProgress(msg);
        refreshStatus();
    }

    private void runSelfTestAsync() {
        setBusy(true);
        showProgress(getString(R.string.selftest_running), 0, true);
        new Thread(() -> {
            String res;
            try {
                res = Schedule1Bridge.nativeRunBootSelfTest(
                    getGameAssemblyFile().getAbsolutePath(),
                    getGameDataDir().getAbsolutePath()
                );
            } catch (Throwable t) {
                res = String.format(Locale.US, "ERROR: %s", String.valueOf(t));
            }
            final String out = getString(R.string.selftest_header) + "\n" + res;
            runOnUiThread(() -> {
                setBusy(false);
                hideProgress(null);
                logView.setVisibility(View.VISIBLE);
                logView.setText(out);
                refreshStatus();
            });
        }).start();
    }

    private void launchUnity(String directJoinHost, int directJoinPort, long joinLobbyId) {
        saveMpPrefs();
        int mode = getSelectedMpMode();
        String playerName = mpNameEdit.getText().toString().trim();
        if (playerName.isEmpty()) playerName = "Player";
        String[] addrHp = parseHostPort(mpAddrEdit.getText().toString(), DEFAULT_MP_PORT);

        Intent i = new Intent(this, Schedule1UnityActivity.class);
        VulkanDriverManager.Config vkCfg = VulkanDriverManager.load(this, PREFS_NAME);
        i.putExtra("s1_vk_mode", vkCfg.mode);
        i.putExtra("s1_vk_dir", vkCfg.dir);
        i.putExtra("s1_vk_lib", vkCfg.lib);
        i.putExtra("s1_vk_name", vkCfg.name);
        i.putExtra("s1_dll", getGameAssemblyFile().getAbsolutePath());
        i.putExtra("s1_data", getGameDataDir().getAbsolutePath());
        i.putExtra("s1_mp_mode", mode);
        i.putExtra("s1_mp_name", playerName);
        if (mode == Schedule1Bridge.MP_MODE_RELAY) {
            i.putExtra("s1_mp_relay_host", addrHp[0]);
            i.putExtra("s1_mp_relay_port", Integer.parseInt(addrHp[1]));
            i.putExtra("s1_mp_join_host", "");
            i.putExtra("s1_mp_join_port", Integer.parseInt(addrHp[1]));
        } else {
            i.putExtra("s1_mp_relay_host", "");
            i.putExtra("s1_mp_relay_port", DEFAULT_MP_PORT);
            i.putExtra("s1_mp_join_host", directJoinHost != null ? directJoinHost : "");
            i.putExtra("s1_mp_join_port", directJoinPort > 0 ? directJoinPort : DEFAULT_MP_PORT);
        }
        i.putExtra("s1_mp_join_lobby", joinLobbyId);
        startActivity(i);
    }
}
