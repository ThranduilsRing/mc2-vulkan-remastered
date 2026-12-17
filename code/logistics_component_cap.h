// code/logistics_component_cap.h
//
// HUNT-027 01: LogisticsVehicle / LogisticsVariant keep components[54]. The vehicle FIT loader read NumWeapons
// (a uchar, up to 255) and wrote components[componentCount] with no bound.
#pragma once

namespace mc2::logistics_cap {

inline constexpr int kMaxComponents = 54;

// Walks FIT item blocks [firstItem, firstItem + numItems) and calls addItem(i, slot) for each that resolves to a
// component (slot = the index it must be stored at), never more than (kMaxComponents - count) times. addItem returns true when it stored a component.
// Returns the new count; sets truncated when valid items were left over.
template <class AddItem>
int appendInventoryItems(int count, int firstItem, int numItems, AddItem&& addItem, bool& truncated)
{
    truncated = false;
    for (int i = firstItem; i < firstItem + numItems; ++i) {
        if (count >= kMaxComponents) {
            truncated = true;
            break;
        }
        if (addItem(i, count))
            ++count;
    }
    return count;
}

} // namespace mc2::logistics_cap
