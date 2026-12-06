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
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.Locale;

/**
 * Clean-room BYOG Android launcher for Schedule I (Cranelift ARM64 Lazy JIT / AOT).
 * Fully localized in English (default) and German (res/values-de/strings.xml).
 * Keeps all user-owned game files strictly outside the APK.
 */
public class LauncherActivity extends Activity {
    private static final int REQ_IMPORT_OBB = 1001;
    private static final int REQ_IMPORT_FOLDER = 1002;

    private TextView statusView;
    private TextView progressTextView;
    private TextView logView;
    private ProgressBar progressBar;
    private Button playBtn;
    private Button importObbBtn;
    private Button importFolderBtn;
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

        importObbBtn = makeButton(getString(R.string.btn_import_obb), "#2563EB");
        importObbBtn.setOnClickListener(v -> startObbPicker());
        btnCol.addView(importObbBtn);

        importFolderBtn = makeButton(getString(R.string.btn_import_folder), "#1E40AF");
        importFolderBtn.setOnClickListener(v -> startFolderPicker());
        btnCol.addView(importFolderBtn);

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

    private File getGameAssemblyFile() {
        return new File(gameRootDir, "GameAssembly.dll");
    }

    private File getGameDataDir() {
        return new File(gameRootDir, "Schedule I_Data");
    }

    private File getMetadataFile() {
        return new File(getGameDataDir(), "il2cpp_data/Metadata/global-metadata.dat");
    }

    private File getJitCacheDir() {
        return new File(gameRootDir, "jit_cache");
    }

    private File getMainObbFile() {
        return new File(getObbDir(), "main.1." + getPackageName() + ".obb");
    }

    private String formatBytes(long bytes) {
        if (bytes >= 1024L * 1024L) {
            return getString(R.string.value_size_mb, bytes / (1024.0 * 1024.0));
        }
        return getString(R.string.value_size_kb, bytes / 1024.0);
    }

    private void setBusy(boolean isBusy) {
        busy = isBusy;
        importObbBtn.setEnabled(!isBusy);
        importFolderBtn.setEnabled(!isBusy);
        clearCacheBtn.setEnabled(!isBusy);
        rescanBtn.setEnabled(!isBusy);
        if (isBusy) {
            playBtn.setEnabled(false);
            selfTestBtn.setEnabled(false);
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

    private void startObbPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        try {
            startActivityForResult(intent, REQ_IMPORT_OBB);
        } catch (ActivityNotFoundException e) {
            hideProgress(getString(R.string.progress_picker_unavailable));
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

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            return;
        }
        Uri uri = data.getData();
        if (requestCode == REQ_IMPORT_OBB) {
            importObbAsync(uri);
        } else if (requestCode == REQ_IMPORT_FOLDER) {
            importPcFolderAsync(uri);
        }
    }

    private long queryUriSize(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[]{OpenableColumns.SIZE}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int idx = c.getColumnIndex(OpenableColumns.SIZE);
                if (idx >= 0 && !c.isNull(idx)) {
                    return c.getLong(idx);
                }
            }
        } catch (Throwable ignored) {}
        return -1L;
    }

    private void importObbAsync(Uri uri) {
        setBusy(true);
        final long totalBytes = queryUriSize(uri);
        final File dst = getMainObbFile();
        showProgress(getString(R.string.progress_importing_obb_unknown, 0.0, 0.0), 0, totalBytes <= 0);

        new Thread(() -> {
            File tmp = null;
            try {
                File obbDir = dst.getParentFile();
                if (obbDir != null && !obbDir.exists()) obbDir.mkdirs();
                tmp = new File(obbDir, dst.getName() + ".part");
                long copied = 0L;
                long startNs = System.nanoTime();
                long lastUiNs = startNs;
                byte[] buf = new byte[256 * 1024];

                try (InputStream is = getContentResolver().openInputStream(uri);
                     FileOutputStream fos = new FileOutputStream(tmp)) {
                    if (is == null) {
                        throw new java.io.IOException("openInputStream returned null");
                    }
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
                                showProgress(
                                    getString(R.string.progress_importing_obb, mbCopied, mbTotal, mbps),
                                    permille, false);
                            } else {
                                showProgress(
                                    getString(R.string.progress_importing_obb_unknown, mbCopied, mbps),
                                    0, true);
                            }
                        }
                    }
                }
                if (dst.exists()) dst.delete();
                if (!tmp.renameTo(dst)) {
                    throw new java.io.IOException("rename failed");
                }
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
            } catch (Throwable t) {
                if (tmp != null && tmp.exists()) tmp.delete();
                String errMsg = getString(R.string.progress_import_error, String.valueOf(t.getMessage()));
                runOnUiThread(() -> {
                    setBusy(false);
                    hideProgress(errMsg);
                    refreshStatus();
                });
            }
        }).start();
    }

    private void importPcFolderAsync(Uri treeUri) {
        setBusy(true);
        showProgress(getString(R.string.progress_import_folder_scanning), 0, true);
        new Thread(() -> {
            try {
                String rootDocId = DocumentsContract.getTreeDocumentId(treeUri);
                int imported = 0;

                Uri gaUri = findChildDocument(treeUri, rootDocId, "GameAssembly.dll");
                if (gaUri != null) {
                    copyDocumentToFile(gaUri, getGameAssemblyFile(), "GameAssembly.dll");
                    imported++;
                }

                // Locate global-metadata.dat under Schedule I_Data/il2cpp_data/Metadata/ or direct Metadata/
                Uri metaUri = findNestedDocument(treeUri, rootDocId,
                    new String[]{"Schedule I_Data", "il2cpp_data", "Metadata", "global-metadata.dat"});
                if (metaUri == null) {
                    metaUri = findNestedDocument(treeUri, rootDocId,
                        new String[]{"il2cpp_data", "Metadata", "global-metadata.dat"});
                }
                if (metaUri == null) {
                    metaUri = findNestedDocument(treeUri, rootDocId,
                        new String[]{"Metadata", "global-metadata.dat"});
                }
                if (metaUri == null) {
                    metaUri = findChildDocument(treeUri, rootDocId, "global-metadata.dat");
                }
                if (metaUri != null) {
                    copyDocumentToFile(metaUri, getMetadataFile(), "global-metadata.dat");
                    imported++;
                }

                final int count = imported;
                final String msg = (count > 0)
                    ? getString(R.string.progress_import_folder_done, count)
                    : getString(R.string.progress_import_folder_missing);
                runOnUiThread(() -> {
                    setBusy(false);
                    hideProgress(msg);
                    refreshStatus();
                });
            } catch (Throwable t) {
                String errMsg = getString(R.string.progress_import_error, String.valueOf(t.getMessage()));
                runOnUiThread(() -> {
                    setBusy(false);
                    hideProgress(errMsg);
                    refreshStatus();
                });
            }
        }).start();
    }

    private Uri findNestedDocument(Uri treeUri, String parentDocId, String[] pathParts) {
        String curId = parentDocId;
        Uri lastUri = null;
        for (String part : pathParts) {
            String nextId = findChildDocumentId(treeUri, curId, part);
            if (nextId == null) return null;
            curId = nextId;
            lastUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, curId);
        }
        return lastUri;
    }

    private Uri findChildDocument(Uri treeUri, String parentDocId, String targetName) {
        String id = findChildDocumentId(treeUri, parentDocId, targetName);
        return (id != null) ? DocumentsContract.buildDocumentUriUsingTree(treeUri, id) : null;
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
                    if (name != null && name.equalsIgnoreCase(targetName)) {
                        return id;
                    }
                }
            }
        } catch (Throwable ignored) {}
        return null;
    }

    private void copyDocumentToFile(Uri srcUri, File dst, String label) throws Exception {
        File parent = dst.getParentFile();
        if (parent != null && !parent.exists()) parent.mkdirs();
        File tmp = new File(parent, dst.getName() + ".tmp");
        byte[] buf = new byte[128 * 1024];
        long copied = 0L;
        long lastUi = System.nanoTime();
        try (InputStream is = getContentResolver().openInputStream(srcUri);
             FileOutputStream fos = new FileOutputStream(tmp)) {
            if (is == null) throw new java.io.IOException("openInputStream returned null");
            int n;
            while ((n = is.read(buf)) > 0) {
                fos.write(buf, 0, n);
                copied += n;
                long now = System.nanoTime();
                if (now - lastUi >= 150_000_000L) {
                    lastUi = now;
                    showProgress(
                        getString(R.string.progress_import_folder_copying, label, copied / (1024.0 * 1024.0)),
                        0, true);
                }
            }
        }
        if (dst.exists()) dst.delete();
        if (!tmp.renameTo(dst)) throw new java.io.IOException("rename failed");
    }

    private void clearJitCache() {
        File cacheDir = getJitCacheDir();
        int removed = 0;
        if (cacheDir.isDirectory()) {
            File[] files = cacheDir.listFiles();
            if (files != null) {
                for (File f : files) {
                    if (f.isFile() && f.delete()) {
                        removed++;
                    }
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
