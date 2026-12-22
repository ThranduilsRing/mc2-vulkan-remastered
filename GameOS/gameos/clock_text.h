#pragma once
// Pure text helpers behind gos_GetFormattedDate / gos_GetFormattedTime. No platform or engine includes,
// so the unit tier can exercise them directly.
#include <cstddef>
#include <cstdio>

namespace mc2::clock_text {

// A field that does not fit its printed width collapses to zero rather than overflowing the column.
constexpr unsigned fit(unsigned value, unsigned largest) { return value > largest ? 0u : value; }

// "DD/MM/YYYY". Day and month print as two digits, year as four; out-of-range fields print as zero.
inline void short_date(char* out, std::size_t capacity, unsigned day, unsigned month, unsigned year)
{
    std::snprintf(out, capacity, "%02u/%02u/%04u", fit(day, 99), fit(month, 99), fit(year, 9999));
}

// "HH:MM:SS" with the same collapse rule per field.
inline void clock_time(char* out, std::size_t capacity, unsigned hour, unsigned minute, unsigned second)
{
    std::snprintf(out, capacity, "%02u:%02u:%02u", fit(hour, 99), fit(minute, 99), fit(second, 99));
}

} // namespace mc2::clock_text
