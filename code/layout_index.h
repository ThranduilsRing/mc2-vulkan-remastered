#pragma once

namespace mc2::layout {
// -1 is the authored "no animation" sentinel, not a malformed layout.
constexpr long animIndexOrNone(long index, long count)
{
    return index >= 0 && index < count ? index : -1;
}
} // namespace mc2::layout
