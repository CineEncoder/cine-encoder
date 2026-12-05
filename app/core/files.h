// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <set>
#include <string>

namespace cine
{
struct OutputNaming
{
    bool useCustomName = false;
    bool useTimestamp = false;
    std::string customName = "output", suffix = "_encoded";

    const char *validationError() const;
    bool valid() const { return validationError() == nullptr; }
    std::string stem(const std::filesystem::path &input) const;
    void load(const std::string &path);
    void save(const std::string &path) const;
};

std::string reserveOutputPath(const std::filesystem::path &folder, const std::filesystem::path &input,
    const std::string &container, std::set<std::string> &reserved, std::error_code *error = nullptr,
    const OutputNaming &naming = {});
std::filesystem::path temporaryDirectory(const std::filesystem::path &parent);
void publishFile(
    const std::filesystem::path &from, const std::filesystem::path &to, bool replace = false);
} // namespace cine
