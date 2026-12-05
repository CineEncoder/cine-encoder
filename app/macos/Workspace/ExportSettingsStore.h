// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/settings.h"

namespace cine::macos
{
EncodingSettings loadExportSettings();
void saveExportSettings(const EncodingSettings &settings);
}
