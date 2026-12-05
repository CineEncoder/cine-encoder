// SPDX-License-Identifier: GPL-3.0-or-later
#include "files.h"
#include <algorithm>
#include <ctime>
#include <random>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
namespace cine
{
const char *OutputNaming::validationError() const
{
    const auto safe = [](const std::string &value)
    {
        return value.find_first_of("<>:\"/\\|?*") == std::string::npos &&
            std::none_of(value.begin(), value.end(), [](unsigned char ch) { return ch < 32; });
    };
    if (useCustomName && customName.empty())
        return "Enter a custom filename.";
    if (useCustomName && (!safe(customName) || customName.back() == '.' || customName.back() == ' '))
        return "Enter a valid custom filename.";
    if (!useTimestamp && (!safe(suffix) || (!suffix.empty() && (suffix.back() == '.' || suffix.back() == ' '))))
        return "Enter a valid custom suffix.";
    if (!useCustomName)
        return nullptr;
    auto device = customName + (useTimestamp ? "_date" : suffix);
    device = device.substr(0, device.find('.'));
    for (auto &ch : device)
        if (ch >= 'a' && ch <= 'z')
            ch -= 'a' - 'A';
    const bool reserved = device == "CON" || device == "PRN" || device == "AUX" || device == "NUL" ||
        (device.size() == 4 && (device.compare(0, 3, "COM") == 0 || device.compare(0, 3, "LPT") == 0) &&
            device.back() >= '0' && device.back() <= '9');
    return reserved ? "This filename is reserved. Choose another name." : nullptr;
}

std::string OutputNaming::stem(const std::filesystem::path &input) const
{
    auto result = useCustomName ? customName : input.stem().u8string();
    if (!useTimestamp)
        return result + suffix;
    if (useTimestamp)
    {
        const auto now = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char timestamp[32]{};
        if (std::strftime(timestamp, sizeof(timestamp), "_%H%M%S_%m%d%Y", &local))
            result += timestamp;
    }
    return result;
}

std::string reserveOutputPath(const std::filesystem::path &folder, const std::filesystem::path &input,
    const std::string &container, std::set<std::string> &reserved, std::error_code *error,
    const OutputNaming &naming)
{
    namespace fs = std::filesystem;
    const auto stem = naming.stem(input);
    auto candidate = folder / fs::u8path(stem + "." + container);
    for (unsigned n = 2; (error ? fs::exists(candidate, *error) : fs::exists(candidate)) ||
                         reserved.count(candidate.u8string()); ++n)
        candidate = folder / fs::u8path(stem + "_" + std::to_string(n) + "." + container);
    auto result = candidate.u8string();
    reserved.insert(result);
    return result;
}

std::filesystem::path temporaryDirectory(const std::filesystem::path &parent)
{
    std::random_device random;
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        auto path =
            parent / (".cine-encoder-" + std::to_string(random()) + "-" + std::to_string(random()));
        std::error_code error;
        if (std::filesystem::create_directory(path, error))
            return path;
        if (error && error != std::errc::file_exists)
            throw std::filesystem::filesystem_error("Create temporary directory", path, error);
    }
    throw std::runtime_error("Cannot create a private output directory");
}

void publishFile(const std::filesystem::path &from, const std::filesystem::path &to, bool replace)
{
#ifdef _WIN32
    if (!MoveFileExW(from.c_str(), to.c_str(),
            MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0)))
        throw std::filesystem::filesystem_error(
            "Publish file", from, to, std::error_code(GetLastError(), std::system_category()));
#else
    if (replace)
        std::filesystem::rename(from, to);
    else
    {
        // Link creation is atomic and fails if the destination was created by
        // another process after the queue reserved its name.
        std::filesystem::create_hard_link(from, to);
        std::error_code ignored;
        std::filesystem::remove(from, ignored);
    }
#endif
}
} // namespace cine
