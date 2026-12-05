// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "job.h"
#include <charconv>
#include <limits>

namespace cine
{
struct WindowGeometry
{
    int x = 0, y = 0, width = 0, height = 0;
    bool maximized = false;

    bool valid() const
    {
        return width > 0 && height > 0 && width <= 32768 && height <= 32768 &&
               x <= std::numeric_limits<int>::max() - width &&
               y <= std::numeric_limits<int>::max() - height;
    }

    Job::Options values() const
    {
        return {{"windowX", std::to_string(x)}, {"windowY", std::to_string(y)},
            {"windowWidth", std::to_string(width)}, {"windowHeight", std::to_string(height)},
            {"windowMaximized", maximized ? "1" : "0"}};
    }

    void assign(const Job::Options &values)
    {
        WindowGeometry next;
        auto number = [&](const char *key, int &target)
        {
            const auto found = values.find(key);
            if (found == values.end())
                return false;
            const auto &text = found->second;
            const auto result = std::from_chars(text.data(), text.data() + text.size(), target);
            return result.ec == std::errc() && result.ptr == text.data() + text.size();
        };
        if (number("windowX", next.x) && number("windowY", next.y) &&
            number("windowWidth", next.width) && number("windowHeight", next.height) &&
            next.valid())
        {
            const auto state = values.find("windowMaximized");
            next.maximized = state != values.end() && state->second == "1";
            *this = next;
        }
        else
            *this = {};
    }
};
} // namespace cine
