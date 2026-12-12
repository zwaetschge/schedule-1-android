package com.schedule1.recomp;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

public class StreamingAssetsTest {
    public static void main(String[] args) throws Exception {
        Path dir = Files.createTempDirectory("templates");
        Path root = dir.resolve("StreamingAssets");
        String time = "DefaultSave/Time.json";
        String player = "DefaultTutorialSave/Players/Player_0/Player.json";
        Path obb = dir.resolve("fixture.obb");
        try (ZipOutputStream out = new ZipOutputStream(Files.newOutputStream(obb))) {
            for (String name : new String[]{time, player}) {
                out.putNextEntry(new ZipEntry("assets/bin/Data/StreamingAssets/" + name));
                out.write(new byte[]{123, 125});
                out.closeEntry();
            }
        }
        try (ZipFile zip = new ZipFile(obb.toFile())) {
            assert StreamingAssets.restoreMissing(zip, root.toFile()) == 2;
            Files.delete(root.resolve(player));
            assert StreamingAssets.restoreMissing(zip, root.toFile()) == 1;
            assert Files.size(root.resolve(player)) == 2;
            Files.write(root.resolve(player), new byte[]{42});
            Files.delete(root.resolve(time));
            assert StreamingAssets.restoreMissing(zip, root.toFile()) == 1;
            assert Files.readAllBytes(root.resolve(player))[0] == 42;
            assert StreamingAssets.restoreMissing(zip, root.toFile()) == 0;
        }
    }
}
