#ifdef MC2_CLIFF_LIST
#include "cliff_assets.slang"
#endif
// Positive inside the sunken overlap. Depth, skirts, reflections and the
// material feather must all agree on where the parent stops.
float headlandInset(float2 wp) {
#ifdef MC2_CLIFF_LIST
    if (headlandReplaced()) return -1e4;
#endif
    float2 d = min(wp - float2(-720,370), float2(600,1280) - wp);
    return min(d.x, d.y);
}

bool headlandCut(float2 wp) {
#ifdef MC2_CLIFF_LIST
    if (cliffAssetsCut(wp)) return true;
#endif
    // Keep the old slope where the west end of the scan falls short.
    if (wp.x < -605.0 && abs(wp.y - wp.x - 1852.0) < 125.0) return false;
    return headlandInset(wp) >= 0.0;
}
