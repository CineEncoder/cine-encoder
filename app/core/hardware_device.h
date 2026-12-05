// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdlib>
#include <string>
#include <string_view>
extern "C"
{
#include <libavutil/hwcontext.h>
}

namespace cine
{
inline AVHWDeviceType hardwareEncoderDeviceType(std::string_view encoder)
{
    const auto separator = encoder.find_last_of('_');
    if (separator == std::string_view::npos)
        return AV_HWDEVICE_TYPE_NONE;
    const auto suffix = encoder.substr(separator + 1);
    if (suffix == "qsv")
        return AV_HWDEVICE_TYPE_QSV;
    if (suffix == "vaapi")
        return AV_HWDEVICE_TYPE_VAAPI;
    return AV_HWDEVICE_TYPE_NONE;
}

inline const char *hardwareEncoderDeviceName(AVHWDeviceType type)
{
    const auto *name = type == AV_HWDEVICE_TYPE_VAAPI ? std::getenv("CINE_VAAPI_DEVICE") : nullptr;
    return name && *name ? name : nullptr;
}

inline std::string hardwareEncoderDeviceOperation(AVHWDeviceType type, const char *name)
{
    if (type == AV_HWDEVICE_TYPE_VAAPI)
        return name ? std::string("Open VAAPI device ") + name :
            "Open the default VAAPI device (set CINE_VAAPI_DEVICE to select a GPU)";
    return "Create Intel QSV hardware encoding device";
}
} // namespace cine
