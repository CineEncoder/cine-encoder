// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/settings.h"
#include "core/window_geometry.h"

namespace cine::gtk
{
using cine::CodecPreset;
using cine::codecs;

struct Settings : EncodingSettings
{
    void load(const std::string &path, const std::string &group = "Settings");
    void save(const std::string &path, const std::string &group = "Settings") const;
};

struct WorkspaceState
{
    std::string mediaDirectory, selectedPreset, exportSection;
    WindowGeometry geometry;
    void load(const std::string &path);
    void save(const std::string &path) const;
};

std::string settingsPath();
std::string presetsPath();
std::vector<std::string> savedPresets();
} // namespace cine::gtk
