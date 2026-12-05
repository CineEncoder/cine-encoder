// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>

namespace cine::macos
{
// Preserve usable text in paths, metadata and diagnostics, replacing each
// malformed byte as GTK's g_utf8_make_valid does.
inline std::string repairDisplayUTF8(std::string_view input)
{
    std::string output;
    output.reserve(input.size());
    for (std::size_t i = 0; i < input.size();)
    {
        const auto lead = static_cast<unsigned char>(input[i]);
        const std::size_t length = lead > 0 && lead < 0x80 ? 1 :
            lead >= 0xc2 && lead <= 0xdf ? 2 :
            lead >= 0xe0 && lead <= 0xef ? 3 :
            lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
        bool valid = length && length <= input.size() - i;
        for (std::size_t j = 1; valid && j < length; ++j)
        {
            const auto byte = static_cast<unsigned char>(input[i + j]);
            const auto minimum = j == 1 && lead == 0xe0 ? 0xa0 :
                j == 1 && lead == 0xf0 ? 0x90 : 0x80;
            const auto maximum = j == 1 && lead == 0xed ? 0x9f :
                j == 1 && lead == 0xf4 ? 0x8f : 0xbf;
            valid = byte >= minimum && byte <= maximum;
        }
        if (valid)
        {
            output.append(input.substr(i, length));
            i += length;
        }
        else
        {
            output += "\xef\xbf\xbd";
            ++i;
        }
    }
    return output;
}
}

#ifdef __OBJC__
#import <Foundation/Foundation.h>

inline NSString *CineDisplayUTF8(const std::string &value)
{
    if (value.find('\0') == std::string::npos)
        if (NSString *decoded = [NSString stringWithUTF8String:value.c_str()])
            return decoded;
    return [NSString stringWithUTF8String:cine::macos::repairDisplayUTF8(value).c_str()] ?: @"";
}
#endif
