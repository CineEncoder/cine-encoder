// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>

namespace cine::macos
{
constexpr bool finishesLogLine(char16_t current, char16_t next)
{
    return current == u'\n' || current == u'\u2029' || (current == u'\r' && next != u'\n');
}

constexpr bool startsLogDelimiter(char16_t current, char16_t previous)
{
    return current == u'\r' || current == u'\u2029' || (current == u'\n' && previous != u'\r');
}

// Return the delimiter's final character index, or limit if not found.
template <class FinishesLine>
constexpr std::size_t firstLogDelimiter(std::size_t start, std::size_t limit, FinishesLine finishes)
{
    while (start < limit && !finishes(start))
        ++start;
    return start;
}
}
