// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/settings.h"
#include "core/window_geometry.h"
#include <filesystem>
#include <stdexcept>
#include <utility>

namespace cine::winui
{
struct WorkspacePreferences
{
    std::string mediaDirectory, selectedPreset, exportSection;
    WindowGeometry geometry;

    static std::string systemPreset(int codec)
    {
        return "system:" + codecs().at(codec).name;
    }

    static std::string userPreset(const std::filesystem::path &path)
    {
        return "user:" + path.stem().u8string();
    }

    void selectDefaultPreset(const EncodingSettings &settings)
    {
        if (selectedPreset.empty() && settings.values() == EncodingSettings{}.values())
            selectedPreset = systemPreset(settings.codec);
    }

    std::filesystem::path mediaFolder(const std::filesystem::path &fallback) const
    {
        std::error_code ignored;
        const auto path = std::filesystem::u8path(mediaDirectory);
        return !mediaDirectory.empty() && std::filesystem::is_directory(path, ignored) ? path
                                                                                       : fallback;
    }

    void load(const std::string &path, EncodingSettings &settings)
    {
        const auto presets = loadPresets(path);
        if (presets.empty())
            return;
        const auto found = presets.find("Settings");
        if (found == presets.end())
            throw std::runtime_error("Settings preset is missing");
        auto nextSettings = settings;
        nextSettings.assign(found->second);
        WorkspacePreferences next;
        if (const auto group = presets.find("Workspace"); group != presets.end())
        {
            auto read = [&](const char *key)
            {
                const auto value = group->second.find(key);
                return value == group->second.end() ? std::string() : value->second;
            };
            next.mediaDirectory = read("mediaDirectory");
            next.selectedPreset = read("selectedPreset");
            next.exportSection = read("exportSection");
            next.geometry.assign(group->second);
        }
        settings = std::move(nextSettings);
        *this = std::move(next);
    }

    void save(const std::string &path, const EncodingSettings &settings) const
    {
        auto values = geometry.values();
        values["mediaDirectory"] = mediaDirectory;
        values["selectedPreset"] = selectedPreset;
        values["exportSection"] = exportSection;
        savePresets(path, {{"Settings", settings.values()}, {"Workspace", values}});
    }
};
} // namespace cine::winui
