#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include "../Platform/Process.hpp"

// Half-open [begin, end) executable range of a loaded image.
struct AblCodeRange {
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
};

// The address rule with no platform calls: true only inside one of the executable ranges.
inline bool ablAddressInCodeRanges(std::uintptr_t address, std::span<const AblCodeRange> ranges)
{
    for (const auto& range : ranges)
        if (range.begin < range.end && address >= range.begin && address < range.end)
            return true;
    return false;
}

// Null slots use the dispatcher's separate undefined-routine diagnostic.
inline bool ablCallbackIsBogus(void (*callback)())
{
    return callback && mc2::platform::IsBogusCallbackAddress(reinterpret_cast<std::uintptr_t>(callback));
}
