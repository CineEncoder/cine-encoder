// SPDX-License-Identifier: GPL-3.0-or-later
#include "winui/preferences.h"
#include "core/files.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;

void require(bool value, const char *message)
{
    if (!value)
        throw std::runtime_error(message);
}

int main()
{
    const auto directory = cine::temporaryDirectory(fs::temp_directory_path());
    int result = 0;
    try
    {
        using Preferences = cine::winui::WorkspacePreferences;
        const auto path = (directory / "settings.xml").u8string();
        cine::EncodingSettings settings;
        const auto defaults = settings.values();
        Preferences state;
        state.load(path, settings);
        state.selectDefaultPreset(settings);
        require(
            state.selectedPreset == "system:H.264/AVC 4:2:0 8 bit" && settings.values() == defaults,
            "First launch did not select H.264 without modifying encoding settings");

        const auto media = directory / fs::u8path("Медиа & видео");
        fs::create_directory(media);
        state.mediaDirectory = media.u8string();
        state.exportSection = "Audio & subtitles";
        state.geometry = {-1600, 60, 1440, 900, true};
        settings.quality = 21.5;
        settings.outputDirectory = fs::u8path("D:/Готовое видео").u8string();
        const auto user = directory / fs::u8path("H.264 & Пресет.xml");
        for (const auto &id : {state.selectedPreset, Preferences::userPreset(user),
                 Preferences::userPreset(directory / "ProRes HQ.xml"),
                 std::string("system:ProRes HQ"),
                 std::string("system:NVENC H.265/HEVC 4:2:0 10 bit")})
        {
            state.selectedPreset = id;
            state.save(path, settings);
            Preferences restored;
            cine::EncodingSettings loaded;
            restored.load(path, loaded);
            restored.selectDefaultPreset(loaded);
            require(restored.selectedPreset == id && restored.mediaDirectory == media.u8string(),
                "Selected preset or Unicode browser folder did not survive reopening");
            require(restored.exportSection == state.exportSection,
                "Export settings section did not survive reopening");
            require(loaded.values() == settings.values(),
                "Restoring a preset selection overwrote encoding settings");
            require(restored.geometry.values() == state.geometry.values(),
                "Window bounds or maximized state did not survive reopening");
            require(
                restored.mediaFolder(directory) == media, "Saved browser folder was not restored");
            cine::EncodingSettings compatible;
            compatible.load(path);
            require(compatible.values() == settings.values(),
                "Workspace fields broke the existing settings reader");
        }
        state.selectedPreset.clear();
        state.save(path, settings);
        Preferences custom;
        cine::EncodingSettings loaded;
        custom.load(path, loaded);
        custom.selectDefaultPreset(loaded);
        require(custom.selectedPreset.empty() && loaded.values() == settings.values(),
            "A default preset replaced saved custom settings");
        fs::remove(media);
        require(custom.mediaFolder(directory) == directory,
            "A missing browser directory did not fall back");

        // Previous versions wrote only encoding settings in settings.xml.
        settings.save(path);
        Preferences legacy;
        legacy.load(path, loaded);
        legacy.selectDefaultPreset(loaded);
        require(legacy.selectedPreset.empty() && legacy.mediaDirectory.empty() && legacy.exportSection.empty() &&
                    loaded.values() == settings.values(),
            "Legacy custom settings changed during migration");
        cine::EncodingSettings{}.save(path);
        legacy.load(path, loaded);
        legacy.selectDefaultPreset(loaded);
        require(legacy.selectedPreset == Preferences::systemPreset(3),
            "Legacy default settings did not select H.264");
        require(!legacy.geometry.valid(), "Legacy settings invented saved window bounds");

        auto invalidBounds = state.geometry.values();
        invalidBounds["windowWidth"] = "bad";
        cine::savePresets(path, {{"Settings", settings.values()}, {"Workspace", invalidBounds}});
        Preferences damaged;
        damaged.load(path, loaded);
        require(!damaged.geometry.valid() && loaded.values() == settings.values(),
            "Invalid window geometry broke encoding settings");

        settings.save(user.u8string());
        require(cine::loadPresets(user.u8string()).count("Workspace") == 0,
            "Named encoding presets contain workspace state");
        const auto before = loaded.values();
        cine::savePresets(path,
            {{"Settings", {{"codec", "999"}}}, {"Workspace", {{"selectedPreset", "user:bad"}}}});
        bool rejected = false;
        try
        {
            legacy.load(path, loaded);
        }
        catch (const std::runtime_error &)
        {
            rejected = true;
        }
        require(rejected && loaded.values() == before &&
                    legacy.selectedPreset == Preferences::systemPreset(3),
            "Invalid saved settings partially replaced the workspace");
        std::cout << "PASS: WinUI preferences, default preset, saved selection, Unicode folders, "
                     "migration, window geometry and custom settings\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        result = 1;
    }
    fs::remove_all(directory);
    return result;
}
