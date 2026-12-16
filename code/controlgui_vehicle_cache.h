#pragma once
// Support-panel cost-string cache (PERF-03.4): the per-button cost label is re-formatted only when the numeric
// cost changes. Pure UI state: never in sim or save structs. Header-only so the unit test drives the production body.
#include <cstddef>

namespace mc2gui {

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
