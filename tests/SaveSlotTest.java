package com.schedule1.recomp;

import java.io.File;
import java.nio.file.Files;
import java.nio.file.FileAlreadyExistsException;

public class SaveSlotTest {
    public static void main(String[] args) throws Exception {
        File saves = Files.createTempDirectory("saves").toFile();
        assert SaveSlot.profile(saves) == null;
        File profile = new File(saves, "TempPlayer");
        profile.mkdir();
        assert profile.equals(SaveSlot.profile(saves));
        File stage = new File(saves, "stage");
        new File(stage, "Players").mkdirs();
        new File(stage, "Players/test").createNewFile();
        SaveSlot.install(stage, profile, "SaveGame_1");
        stage.mkdir();
        try {
            SaveSlot.install(stage, profile, "SaveGame_1");
            throw new AssertionError();
        } catch (FileAlreadyExistsException expected) {}
        assert new File(profile, "SaveGame_1/Players/test").isFile();
        File numeric = new File(saves, "76561198000000000");
        numeric.mkdir();
        assert SaveSlot.profile(saves) == null;
        profile.renameTo(new File(saves, "backup"));
        assert numeric.equals(SaveSlot.profile(saves));
    }
}
