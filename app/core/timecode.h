// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <locale>
#include <sstream>
#include <string>

namespace cine
{
inline std::string timecode(double seconds)
{
    if (!std::isfinite(seconds))
        seconds = 0;
    const auto ms = static_cast<long long>(std::llround(std::clamp(seconds, 0.0, 1e12) * 1000));
    char text[64];
    std::snprintf(text, sizeof(text), "%02lld:%02lld:%02lld.%03lld", ms / 3600000, ms / 60000 % 60,
        ms / 1000 % 60, ms % 1000);
    return text;
}

inline bool parseTimecode(const std::string &text, double &seconds)
{
    double result = 0;
    size_t begin = 0;
    int fields = 0;
    for (;;)
    {
        const auto end = text.find(':', begin);
        const auto part = text.substr(begin, end == std::string::npos ? end : end - begin);
        std::istringstream input(part);
        input.imbue(std::locale::classic());
        double value;
        if (!(input >> value) || !(input >> std::ws).eof() || !std::isfinite(value) || value < 0 ||
            ++fields > 3)
            return false;
        if ((fields > 1 && value >= 60) || (end != std::string::npos && value != std::floor(value)))
            return false;
        result = result * 60 + value;
        if (!std::isfinite(result) || result > 1e12)
            return false;
        if (end == std::string::npos)
            break;
        begin = end + 1;
    }
    seconds = result;
    return true;
}

} // namespace cine
