package com.schedule1.recomp;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;

final class SaveSlot {
    // Use the profile the game actually created. Never guess between accounts.
    static File profile(File saves) {
        File[] profiles = saves.listFiles(file -> file.isDirectory()
                && (file.getName().equals("TempPlayer") || file.getName().matches("[0-9]{17}")));
        return profiles != null && profiles.length == 1 ? profiles[0] : null;
    }

    static void install(File stage, File profile, String slot) throws IOException {
        if (!slot.matches("SaveGame_[1-5]")) throw new IllegalArgumentException();
        Files.move(stage.toPath(), new File(profile, slot).toPath());
    }
}
