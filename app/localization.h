// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "about.h"
#include <array>
#include <initializer_list>
#include <string>
#include <string_view>

namespace cine::ui
{
enum class Language { German, Dutch, Russian, Chinese, Source };

inline Language language = Language::Source;

inline Language matchLanguage(std::string_view tag)
{
    std::string key(tag.substr(0, tag.find_first_of(".@")));
    for (auto &character : key)
    {
        if (character == '_')
            character = '-';
        else if (character >= 'A' && character <= 'Z')
            character += 'a' - 'A';
    }
    const auto base = std::string_view(key).substr(0, key.find('-'));
    if (base == "de")
        return Language::German;
    if (base == "nl")
        return Language::Dutch;
    if (base == "ru")
        return Language::Russian;
    if (base == "zh")
    {
        // A bare zh may be synthesized from zh-TW by the system locale fallback.
        // Require an explicit Simplified script or region before selecting zh_CN.
        bool simplified = false;
        auto rest = std::string_view(key).substr(2);
        while (!rest.empty())
        {
            rest.remove_prefix(1);
            const auto separator = rest.find('-');
            const auto token = rest.substr(0, separator);
            if (token == "hant" || token == "tw" || token == "hk" || token == "mo")
                return Language::Source;
            simplified |= token == "hans" || token == "cn" || token == "sg";
            if (separator == std::string_view::npos)
                break;
            rest.remove_prefix(separator);
        }
        if (simplified)
            return Language::Chinese;
    }
    return Language::Source;
}

inline const char *tr(const char *source)
{
    if (language != Language::Source)
    {
        struct Translation
        {
            std::string_view source;
            std::array<const char *, 4> text;
        };
        static constexpr Translation catalog[] = {
#include "resources/translations.inc"
        };
        for (const auto &entry : catalog)
            if (entry.source == source)
                return entry.text[static_cast<std::size_t>(language)];
    }
    return source;
}

template <class Value, class Convert>
std::string formatValues(const char *source, std::initializer_list<Value> values, Convert convert)
{
    std::string result = tr(source);
    std::size_t offset = 0;
    for (const auto value : values)
    {
        const auto marker = result.find("{}", offset);
        if (marker == std::string::npos)
            break;
        const auto text = convert(value);
        result.replace(marker, 2, text);
        offset = marker + text.size();
    }
    return result;
}

inline std::string format(const char *source, std::initializer_list<std::size_t> values)
{
    return formatValues(source, values, [](std::size_t value) { return std::to_string(value); });
}

inline std::string formatText(const char *source, std::initializer_list<std::string_view> values)
{
    return formatValues(source, values, [](std::string_view value) { return value; });
}
} // namespace cine::ui
