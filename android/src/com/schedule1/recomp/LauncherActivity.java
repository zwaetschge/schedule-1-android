package com.schedule1.recomp;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Clean-room BYOG Android launcher for Schedule I (Cranelift ARM64 Lazy JIT / AOT).
 * Supports direct on-device import & Vulkan conversion of a raw Steam "Schedule I"
 * folder, a ZIP of the Steam folder, or a pre-built Android OBB.
 * Fully localized in English (default) and German (res/values-de/strings.xml).
 */
public class LauncherActivity extends Activity {
    private static final int REQ_IMPORT_FOLDER = 1001;
    private static final int REQ_IMPORT_ZIP_OR_OBB = 1002;

    private TextView statusView;
    private TextView progressTextView;
    private TextView logView;
    private ProgressBar progressBar;
    private Button playBtn;
    private Button importFolderBtn;
    private Button importZipObbBtn;
    private Button selfTestBtn;
    private Button clearCacheBtn;
    private Button rescanBtn;

    private File gameRootDir;
    private boolean busy = false;
    private boolean lazyJitMode = true;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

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

        TextView sub = new TextView(this);
        sub.setText(lazyJitMode ? R.string.launcher_subtitle_lazy : R.string.launcher_subtitle_aot);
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
        playBtn.setOnClickListener(v -> launchUnity());
        btnCol.addView(playBtn);

        importFolderBtn = makeButton(getString(R.string.btn_import_folder), "#2563EB");
        importFolderBtn.setOnClickListener(v -> startFolderPicker());
        btnCol.addView(importFolderBtn);

        importZipObbBtn = makeButton(getString(R.string.btn_import_zip_obb), "#1D4ED8");
        importZipObbBtn.setOnClickListener(v -> startZipOrObbPicker());
        btnCol.addView(importZipObbBtn);

        selfTestBtn = makeButton(getString(R.string.btn_selftest), "#0F766E");
        selfTestBtn.setOnClickListener(v -> runSelfTestAsync());
        btnCol.addView(selfTestBtn);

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

        btnCol.addView(utilRow);
        root.addView(btnCol);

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
            launchUnity();
        }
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
    private File getMainObbFile() { return new File(getObbDir(), "main.1." + getPackageName() + ".obb"); }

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

        String modeText = getString(lazyJitMode ? R.string.label_mode_lazy : R.string.label_mode_aot);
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
        sb.append(getString(R.string.label_obb_path)).append(":\n  ").append(mainObb.getAbsolutePath()).append("\n\n");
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

    /**
     * Auto-detects whether the chosen archive is a pre-built Android OBB (contains unity_obb_guid)
     * or a ZIP of the PC/Steam "Schedule I" folder, and handles both seamlessly.
     */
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

    /**
     * Normalizes an arbitrary ZIP entry path from a Steam Schedule I zip into a clean relative path
     * under stageDir: either "GameAssembly.dll" or "Schedule I_Data/...". Returns null to skip.
     */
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
        // Support ZIPs created directly from inside Schedule I_Data/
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

    private void importSteamFolderAsync(Uri treeUri) {
        setBusy(true);
        showProgress(getString(R.string.progress_import_folder_scanning), 0, true);

        new Thread(() -> {
            File stageDir = new File(gameRootDir, ".steam_stage");
            try {
                deleteRecursive(stageDir);
                stageDir.mkdirs();

                String rootDocId = DocumentsContract.getTreeDocumentId(treeUri);
                String gameDirId = rootDocId;
                String dataDirId = findChildDocumentId(treeUri, rootDocId, "Schedule I_Data");

                if (dataDirId == null) {
                    // Maybe the user picked the parent folder containing "Schedule I/"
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
                    // Maybe the user picked "Schedule I_Data" directly
                    if (findChildDocumentId(treeUri, rootDocId, "globalgamemanagers") != null) {
                        dataDirId = rootDocId;
                    }
                }
                if (dataDirId == null) {
                    throw new java.io.IOException(getString(R.string.progress_import_folder_missing));
                }

                long[] stats = new long[]{0L, System.nanoTime(), System.nanoTime()}; // copied, startNs, lastUiNs
                byte[] buf = new byte[256 * 1024];

                // Copy GameAssembly.dll if present in gameDirId
                String gaId = findChildDocumentId(treeUri, gameDirId, "GameAssembly.dll");
                if (gaId != null) {
                    copySafFile(treeUri, gaId, new File(stageDir, "GameAssembly.dll"), "GameAssembly.dll", buf, stats);
                }

                // Recursively copy Schedule I_Data/ (skipping Plugins/)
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
            if (c == null) return;
            while (c.moveToNext()) {
                String id = c.getString(0);
                String name = c.getString(1);
                String mime = c.getString(2);
                if (name == null || name.isEmpty() || name.contains("..")) continue;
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

    private void launchUnity() {
        Intent i = new Intent(this, Schedule1UnityActivity.class);
        i.putExtra("s1_dll", getGameAssemblyFile().getAbsolutePath());
        i.putExtra("s1_data", getGameDataDir().getAbsolutePath());
        startActivity(i);
    }
}
