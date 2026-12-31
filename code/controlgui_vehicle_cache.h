#pragma once
// Support-panel cost-string cache (PERF-03.4): the per-button cost label is re-formatted only when the numeric
// cost changes. Pure UI state: never in sim or save structs. Header-only so the unit test drives the production body.
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

namespace mc2gui {

// True when the fitted name stays at least 9 px high in its box.
inline bool supportNameReadable(int boxWidth, int textWidth, int fontHeight)
{
    if (boxWidth <= 0 || textWidth <= 0 || fontHeight <= 0) return false;
    const float fit = textWidth > boxWidth ? static_cast<float>(boxWidth) / textWidth : 1.f;
    return fontHeight * fit >= 9.f;
}

// The resource points under the support buttons: spaces before the number go when the line is too long, then it starts further
// left. `paint` runs once and last: no text is measured after it has set the colour.
template <class Measure, class Paint>
void drawPointsLine(std::string format, long points, long left, long minLeft, long right, Measure measure, Paint paint)
{
    char text[256];
    const auto write = [&] { std::snprintf(text, sizeof(text), format.c_str(), points); };
    write();
    long width = measure(text);
    for (std::size_t at = format.find("%ld"); at != std::string::npos && at > 0 && format[at - 1] == ' ' && width > right - left; --at) {
        format.erase(at - 1, 1);
        write();
        width = measure(text);
    }
    paint(text, std::min(left, std::max(minLeft, right - width)));
}

template <std::size_t N>
struct CostTextCache
{
    static constexpr std::size_t kTextCap = 32;

    // Returns the cached text for slot `i`; `format(char* dst)` runs only on a miss (or an out-of-range slot,
    // which formats into `scratch` every call).
    template <class Format>
    char* get(std::size_t i, long cost, char* scratch, Format&& format)
    {
        if (i >= N)
        {
            format(scratch);
            return scratch;
        }
        if (!valid[i] || key[i] != cost)
        {
            format(text[i]);
            key[i] = cost;
            valid[i] = true;
        }
        return text[i];
    }

    long key[N] = {};
    bool valid[N] = {};
    char text[N][kTextCap] = {};
};

} // namespace mc2gui
