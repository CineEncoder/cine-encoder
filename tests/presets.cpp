// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/settings.h"
#include "preset_browser.h"
#include "core/files.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;

void require(bool value, const char *message)
{
    if (!value)
        throw std::runtime_error(message);
}

std::string read(const fs::path &path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

void write(const fs::path &path, const std::string &text)
{
    std::ofstream file(path, std::ios::binary);
    file << text;
}

template <typename F> void rejects(F action, const char *message)
{
    bool rejected = false;
    try
    {
        action();
    }
    catch (const std::runtime_error &)
    {
        rejected = true;
    }
    require(rejected, message);
}

int main()
{
    const auto directory = cine::temporaryDirectory(fs::temp_directory_path());
    int result = 0;
    try
    {
        const auto path = directory / fs::u8path("Пресеты кодирования.xml");
        cine::EncodingSettings settings;
        settings.codec = 1;
        settings.container = "mp4";
        settings.audio = "aac";
        settings.audioBitrate = 6144;
        settings.sampleRate = 384000;
        settings.channels = 32;
        settings.quality = 19.75;
        settings.bitrate = 12.5;
        settings.fps = 23.976;
        settings.width = 1920;
        settings.height = 1080;
        settings.cropLeft = 8;
        settings.twoPass = true;
        settings.copyMetadata = false;
        settings.squarePixels = true;
        settings.title = "Фильм <HDR> & \"title\" '2026'";
        settings.description = " \t\n  ";
        settings.videoOptions = "threads=2\r\nx265-params=keyint=48:aq-mode=3\n#quoted=\\\"value\"";
        settings.outputDirectory = "D:\\Видео\\Готовое";
        settings.masteringPreset = "display-p3";
        settings.minLuminance = 0.005;
        settings.maxLuminance = 4000;
        settings.maxContentLight = 1000;
        settings.maxFrameLight = 400;
        settings.colorPrimaries = "bt2020";
        settings.colorTransfer = "smpte2084";
        settings.save(path.u8string());
        const auto xml = read(path);
        require(
            xml.find("<?xml version=\"1.0\" encoding=\"UTF-8\"?>") == 0, "Missing XML declaration");
        require(
            xml.find("&lt;HDR&gt;") != std::string::npos && xml.find("&amp;") != std::string::npos,
            "XML text was not escaped");
        require(xml.find("&#13;") != std::string::npos, "CRLF settings were not escaped");
        cine::EncodingSettings restored;
        restored.load(path.u8string());
        require(restored.values() == settings.values(), "XML round-trip changed encoding fields");
        const auto missingExtension = directory / "portable";
        rejects([&] { cine::exportUserPresetFile(settings, missingExtension.u8string()); },
            "Export accepted a file name without an XML extension");
        require(!std::filesystem::exists(missingExtension), "Rejected export created a file");
        const auto exportedPath = directory / "portable.xml";
        cine::exportUserPresetFile(settings, exportedPath.u8string());
        cine::EncodingSettings portable;
        portable.load(exportedPath.u8string());
        auto expectedPortable = settings.values();
        expectedPortable.at("outputDirectory").clear();
        require(portable.values() == expectedPortable && !settings.outputDirectory.empty(),
            "Exporting a portable preset changed settings other than the copied output folder");
        const auto library = directory / "library";
        const auto importedPath = cine::importUserPresetFile(exportedPath, library);
        const auto duplicatePath = cine::importUserPresetFile(exportedPath, library);
        require(importedPath.filename() == "portable.xml" && duplicatePath.filename() == "portable (2).xml" &&
                read(importedPath) == read(exportedPath) && read(duplicatePath) == read(exportedPath),
            "Importing a duplicate preset did not retain both copies");

        // Replacing one named preset must retain every other preset in the file.
        const std::string name = "Тест [HEVC] <10 bit> & \"HDR\"";
        cine::SavedPresets presets{
            {name, settings.values()}, {"Other", cine::EncodingSettings{}.values()}};
        cine::savePresets(path.u8string(), presets);
        require(cine::loadPresets(path.u8string()) == presets, "Named XML presets changed");
        presets[name]["quality"] = "21.5";
        cine::savePresets(path.u8string(), presets);
        require(
            cine::loadPresets(path.u8string()) == presets, "Replacing a preset lost other presets");

        settings.save(path.u8string());
        const auto before = read(path);
        auto invalid = settings;
        invalid.title = std::string("bad\0text", 8);
        rejects(
            [&]
            {
                invalid.save(path.u8string());
            },
            "Invalid XML control character accepted");
        require(read(path) == before, "Failed save overwrote the existing XML file");
        for (const auto *text : {"<cine-encoder-presets version=\"1\"><preset>",
                 "<cine-encoder-presets version=\"2\"/>", "<unrelated/>",
                 "<cine-encoder-presets version=\"1\"/><extra/>",
                 "<cine-encoder-presets version=\"1\"><preset name=\"Settings\"><setting "
                 "name=\"codec\">999</setting></preset></cine-encoder-presets>",
                 "<cine-encoder-presets version=\"1\"><preset name=\"Settings\"><setting "
                 "name=\"quality\">nan</setting></preset></cine-encoder-presets>",
                 "<cine-encoder-presets version=\"1\"><preset name=\"Settings\"><setting "
                 "name=\"twoPass\">maybe</setting></preset></cine-encoder-presets>",
                 "<cine-encoder-presets version=\"1\"><preset name=\"Settings\"><setting "
                 "name=\"codec\">1</setting><setting "
                 "name=\"codec\">3</setting></preset></cine-encoder-presets>",
                 "<cine-encoder-presets version=\"1\"><preset name=\"Settings\"/><preset "
                 "name=\"Settings\"/></cine-encoder-presets>",
                 "<cine-encoder-presets version=\"1\"><preset name=\"Settings\"><setting "
                 "name=\"title\"><nested/></setting></preset></cine-encoder-presets>",
                 "CineEncoder settings 1\n\"codec\" \"3\"\n"})
        {
            write(path, text);
            rejects(
                [&]
                {
                    restored.load(path.u8string());
                },
                "Invalid XML preset accepted");
            require(
                restored.values() == settings.values(), "Failed load partially replaced settings");
        }
        const auto rejectedLibrary = directory / "rejected-library";
        for (const auto &invalidPresets : {cine::SavedPresets{},
                 cine::SavedPresets{{"Settings", settings.values()}, {"Other", settings.values()}}})
        {
            cine::savePresets(path.u8string(), invalidPresets);
            rejects([&] { cine::importUserPresetFile(path, rejectedLibrary); },
                "Import accepted an empty or multi-preset file");
            require(!std::filesystem::exists(rejectedLibrary),
                "Rejected import created a preset library");
        }
        write(path, std::string(1024 * 1024 + 1, ' '));
        rejects(
            [&]
            {
                restored.load(path.u8string());
            },
            "Oversized preset accepted");

        // XML declarations, BOM, comments, character references and CDATA are readable.
        write(path, "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- edited -->\n"
                    "<cine-encoder-presets version=\"1\"><preset name=\"Settings\">"
                    "<setting name=\"title\">&#x424;&#1080;&#1083;&#1100;&#1084; &amp; "
                    "<![CDATA[<HDR>]]></setting>"
                    "<setting name=\"description\"/><setting name=\"quality\">18.5</setting>"
                    "</preset></cine-encoder-presets>");
        restored.load(path.u8string());
        require(restored.title == "Фильм & <HDR>" && restored.description.empty() &&
                    restored.quality == 18.5,
            "Edited XML preset was not read correctly");
        require(restored.width == settings.width, "Missing fields replaced existing values");
        std::cout << "PASS: XML presets, Unicode, escaping, named presets, atomic replacement and "
                     "invalid input\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        result = 1;
    }
    fs::remove_all(directory);
    return result;
}
