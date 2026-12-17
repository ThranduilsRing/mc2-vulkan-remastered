// code/logistics_component_cap.h
//
// HUNT-027 01: LogisticsVehicle / LogisticsVariant keep components[54]. The vehicle FIT loader read NumWeapons
// (a uchar, up to 255) and wrote components[componentCount] with no bound.
#pragma once

namespace mc2::logistics_cap {

inline constexpr int kMaxComponents = 54;

// Walks FIT item blocks [firstItem, firstItem + numItems) and calls addItem(i) for each that resolves to a
// component, never more than (kMaxComponents - count) times. addItem returns true when it stored a component.
// Advances the caller's count after each successful store so callbacks can use it as the slot index.
// Returns the new count; sets truncated when items were left over.
template <class Count, class AddItem>
int appendInventoryItems(Count& count, int firstItem, int numItems, AddItem&& addItem, bool& truncated)
{
    truncated = false;
    for (int i = firstItem; i < firstItem + numItems; ++i) {
        if (count >= kMaxComponents) {
            truncated = true;
            break;
        }
        if (addItem(i))
            ++count;
    }
    return count;
}

} // namespace mc2::logistics_cap
