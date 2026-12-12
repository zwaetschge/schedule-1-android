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
        assert !SaveSlot.hasPlayerData(stage);
        File player = new File(stage, "Players/Player_0/Player.json");
        assert player.getParentFile().mkdir();
        assert player.createNewFile();
        assert !SaveSlot.hasPlayerData(stage);
        Files.write(player.toPath(), new byte[]{123, 125});
        assert SaveSlot.hasPlayerData(stage);
        File mod = new File(stage, "mod.data");
        Files.write(mod.toPath(), new byte[]{42});
        SaveSlot.install(stage, profile, "SaveGame_1");
        stage.mkdir();
        try {
            SaveSlot.install(stage, profile, "SaveGame_1");
            throw new AssertionError();
        } catch (FileAlreadyExistsException expected) {}
        assert SaveSlot.hasPlayerData(new File(profile, "SaveGame_1"));
        assert Files.readAllBytes(new File(profile, "SaveGame_1/mod.data").toPath())[0] == 42;
        File numeric = new File(saves, "76561198000000000");
        numeric.mkdir();
        assert SaveSlot.profile(saves) == null;
        profile.renameTo(new File(saves, "backup"));
        assert numeric.equals(SaveSlot.profile(saves));
    }
}
