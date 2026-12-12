package com.schedule1.recomp;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Enumeration;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

final class StreamingAssets {
    private static final String PREFIX = "assets/bin/Data/StreamingAssets/";

    // One extracted template cannot prove that the rest survived an interrupted copy.
    static int restoreMissing(ZipFile obb, File directory) throws IOException {
        int count = 0;
        Path root = directory.getCanonicalFile().toPath();
        Enumeration<? extends ZipEntry> entries = obb.entries();
        while (entries.hasMoreElements()) {
            ZipEntry entry = entries.nextElement();
            if (!entry.getName().startsWith(PREFIX) || entry.isDirectory()) continue;
            String rel = entry.getName().substring(PREFIX.length());
            if (rel.isEmpty() || rel.contains("..") || rel.startsWith("/")) continue;
            Path target = new File(directory, rel).getCanonicalFile().toPath();
            if (!target.startsWith(root) || Files.exists(target)) continue;
            Files.createDirectories(target.getParent());
            Path temp = Files.createTempFile(target.getParent(), ".s1-", ".tmp");
            try {
                try (InputStream in = obb.getInputStream(entry)) {
                    Files.copy(in, temp, java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                }
                Files.move(temp, target);
                count++;
            } finally {
                Files.deleteIfExists(temp);
            }
        }
        return count;
    }
}
