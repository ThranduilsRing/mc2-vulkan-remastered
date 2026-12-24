#pragma once
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string_view>

namespace mc2::gui {

// The caller supplies font measurement and character boundaries. Extra trailing
// lines are intentional: the legacy layout callers compensate for them.
template<class WidthOf, class NextByte, class LeadByte>
unsigned long wrappedLineCount(std::string_view text, int areaWidth,
    WidthOf widthOf, NextByte nextByte, LeadByte leadByte)
{
    const auto measured = widthOf(text);
    if (areaWidth <= 0 || measured < static_cast<unsigned>(areaWidth))
        return 1;

    const bool characterBreaks = text.find_first_of(" \n") == std::string_view::npos;
    unsigned long lines = 1;
    std::size_t begin = 0, end = 0, previousSpace = 0;
    auto overflows = [&] {
        return widthOf(text.substr(begin, end - begin)) > static_cast<unsigned>(areaWidth);
    };
    while (end < text.size() && end - begin < 2046)
    {
        const auto byte = static_cast<unsigned char>(text[end]);
        if (byte == '\n')
        {
            ++lines;
            // The newline occupies a byte in the new line's bounded buffer.
            begin = previousSpace = end;
        }
        else if (characterBreaks)
        {
            if (end && !leadByte(static_cast<unsigned char>(text[end - 1])) && overflows())
            {
                ++lines;
                begin = end - (end - begin > 1 ? 1 : 0);
                end = begin;
            }
        }
        else if (std::isspace(byte))
        {
            while (overflows())
            {
                ++lines;
                // Once the previous break has been used, consume the long word.
                begin = previousSpace > begin ? previousSpace : end;
            }
            previousSpace = end;
        }
        end = std::min(text.size(), nextByte(end));
    }
    if (overflows())
        ++lines;
    return lines + (end == text.size() ? 1 : 0);
}

template<class WidthOf>
unsigned long wrappedLineCount(std::string_view text, int areaWidth, WidthOf widthOf)
{
    return wrappedLineCount(text, areaWidth, widthOf,
        [](std::size_t at) { return at + 1; }, [](unsigned char) { return false; });
}
} // namespace mc2::gui
