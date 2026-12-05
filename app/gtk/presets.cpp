// SPDX-License-Identifier: GPL-3.0-or-later
#include "presets.h"
#include <glib.h>
#include <filesystem>
#include <memory>
#include <stdexcept>

namespace cine::gtk
{
namespace
{
using KeyFile = std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)>;

void saveKeyFile(GKeyFile *file, const std::string &path)
{
    std::filesystem::create_directories(std::filesystem::u8path(path).parent_path());
    GError *error = nullptr;
    if (!g_key_file_save_to_file(file, path.c_str(), &error))
    {
        std::string message = error->message;
        g_error_free(error);
        throw std::runtime_error(message);
    }
}
} // namespace

std::string settingsPath()
{
    return std::string(g_get_user_config_dir()) + "/cine-encoder/gtk-settings.ini";
}

std::string presetsPath()
{
    return std::string(g_get_user_config_dir()) + "/cine-encoder/gtk-presets.xml";
}

void Settings::load(const std::string &path, const std::string &group)
{
    if (std::filesystem::u8path(path).extension() == ".xml")
    {
        const auto presets = loadPresets(path);
        const auto found = presets.find(group);
        if (found != presets.end())
            assign(found->second);
        return;
    }
    KeyFile file(g_key_file_new(), g_key_file_unref);
    if (!g_key_file_load_from_file(file.get(), path.c_str(), G_KEY_FILE_NONE, nullptr))
        return;
    const char *g = group.c_str();
#define STRING(key)                                                                                \
    if (g_key_file_has_key(file.get(), g, #key, nullptr))                                          \
    {                                                                                              \
        gchar *v = g_key_file_get_string(file.get(), g, #key, nullptr);                            \
        key = v ? v : "";                                                                          \
        g_free(v);                                                                                 \
    }
#define NUMBER(key)                                                                                \
    if (g_key_file_has_key(file.get(), g, #key, nullptr))                                          \
    key = g_key_file_get_double(file.get(), g, #key, nullptr)
#define BOOL(key)                                                                                  \
    if (g_key_file_has_key(file.get(), g, #key, nullptr))                                          \
    key = g_key_file_get_boolean(file.get(), g, #key, nullptr)
    STRING(container);
    STRING(audio);
    STRING(subtitle);
    STRING(rateMode);
    STRING(speed);
    STRING(videoOptions);
    STRING(videoFilter);
    STRING(audioFilter);
    STRING(outputDirectory);
    STRING(title);
    STRING(colorPrimaries);
    STRING(colorTransfer);
    STRING(colorSpace);
    STRING(masteringDisplay);
    STRING(maxCll);
    NUMBER(codec);
    NUMBER(quality);
    NUMBER(bitrate);
    NUMBER(start);
    NUMBER(duration);
    NUMBER(fps);
    NUMBER(width);
    NUMBER(height);
    NUMBER(audioBitrate);
    NUMBER(sampleRate);
    NUMBER(channels);
    BOOL(twoPass);
    BOOL(copyMetadata);
    BOOL(copyChapters);
    STRING(frameRateMode);
    STRING(level);
    STRING(profile);
    STRING(pixelFormat);
    STRING(colorRange);
    STRING(author);
    STRING(performer);
    STRING(year);
    STRING(description);
    NUMBER(minRate);
    NUMBER(maxRate);
    NUMBER(bufferSize);
    NUMBER(cropLeft);
    NUMBER(cropRight);
    NUMBER(cropTop);
    NUMBER(cropBottom);
    BOOL(squarePixels);
    BOOL(convertPrimaries);
    BOOL(convertTransfer);
    BOOL(convertSpace);
    BOOL(nvencMultipass);
    BOOL(cutToShortest);
    STRING(masteringPreset);
    NUMBER(minLuminance);
    NUMBER(maxLuminance);
    NUMBER(maxContentLight);
    NUMBER(maxFrameLight);
#undef STRING
#undef NUMBER
#undef BOOL
    if (!isVideoCodecPreset(codec))
        codec = EncodingSettings{}.codec;
}

void Settings::save(const std::string &path, const std::string &group) const
{
    if (std::filesystem::u8path(path).extension() == ".xml")
    {
        auto presets = loadPresets(path);
        presets[group] = values();
        savePresets(path, presets);
        return;
    }
    KeyFile file(g_key_file_new(), g_key_file_unref);
    g_key_file_load_from_file(file.get(), path.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
    const char *g = group.c_str();
#define STRING(key) g_key_file_set_string(file.get(), g, #key, key.c_str())
#define NUMBER(key) g_key_file_set_double(file.get(), g, #key, key)
#define BOOL(key) g_key_file_set_boolean(file.get(), g, #key, key)
    STRING(container);
    STRING(audio);
    STRING(subtitle);
    STRING(rateMode);
    STRING(speed);
    STRING(videoOptions);
    STRING(videoFilter);
    STRING(audioFilter);
    STRING(outputDirectory);
    STRING(title);
    STRING(colorPrimaries);
    STRING(colorTransfer);
    STRING(colorSpace);
    STRING(masteringDisplay);
    STRING(maxCll);
    NUMBER(codec);
    NUMBER(quality);
    NUMBER(bitrate);
    NUMBER(start);
    NUMBER(duration);
    NUMBER(fps);
    NUMBER(width);
    NUMBER(height);
    NUMBER(audioBitrate);
    NUMBER(sampleRate);
    NUMBER(channels);
    BOOL(twoPass);
    BOOL(copyMetadata);
    BOOL(copyChapters);
    STRING(frameRateMode);
    STRING(level);
    STRING(profile);
    STRING(pixelFormat);
    STRING(colorRange);
    STRING(author);
    STRING(performer);
    STRING(year);
    STRING(description);
    NUMBER(minRate);
    NUMBER(maxRate);
    NUMBER(bufferSize);
    NUMBER(cropLeft);
    NUMBER(cropRight);
    NUMBER(cropTop);
    NUMBER(cropBottom);
    BOOL(squarePixels);
    BOOL(convertPrimaries);
    BOOL(convertTransfer);
    BOOL(convertSpace);
    BOOL(nvencMultipass);
    BOOL(cutToShortest);
    STRING(masteringPreset);
    NUMBER(minLuminance);
    NUMBER(maxLuminance);
    NUMBER(maxContentLight);
    NUMBER(maxFrameLight);
#undef STRING
#undef NUMBER
#undef BOOL
    saveKeyFile(file.get(), path);
}

void WorkspaceState::load(const std::string &path)
{
    KeyFile file(g_key_file_new(), g_key_file_unref);
    if (!g_key_file_load_from_file(file.get(), path.c_str(), G_KEY_FILE_NONE, nullptr))
        return;
    auto read = [&](const char *key)
    {
        gchar *value = g_key_file_get_string(file.get(), "Workspace", key, nullptr);
        std::string result = value ? value : "";
        g_free(value);
        return result;
    };
    mediaDirectory = read("mediaDirectory");
    selectedPreset = read("selectedPreset");
    exportSection = read("exportSection");
    Job::Options bounds{{"windowX", "0"}, {"windowY", "0"}};
    for (const auto *key : {"windowWidth", "windowHeight", "windowMaximized"})
        bounds[key] = read(key);
    geometry.assign(bounds);
}

void WorkspaceState::save(const std::string &path) const
{
    KeyFile file(g_key_file_new(), g_key_file_unref);
    g_key_file_load_from_file(file.get(), path.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
    g_key_file_set_string(file.get(), "Workspace", "mediaDirectory", mediaDirectory.c_str());
    g_key_file_set_string(file.get(), "Workspace", "selectedPreset", selectedPreset.c_str());
    g_key_file_set_string(file.get(), "Workspace", "exportSection", exportSection.c_str());
    g_key_file_remove_key(file.get(), "Workspace", "windowX", nullptr);
    g_key_file_remove_key(file.get(), "Workspace", "windowY", nullptr);
    const auto bounds = geometry.values();
    for (const auto *key : {"windowWidth", "windowHeight", "windowMaximized"})
        g_key_file_set_string(file.get(), "Workspace", key, bounds.at(key).c_str());
    saveKeyFile(file.get(), path);
}

std::vector<std::string> savedPresets()
{
    std::vector<std::string> result;
    for (const auto &[name, values] : loadPresets(presetsPath()))
        result.push_back(name);
    return result;
}
} // namespace cine::gtk
