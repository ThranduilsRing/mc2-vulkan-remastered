// The release ships object textures only at data/tgl/32, 64 and 128; a pref naming another tier would leave every
// object texture handle missing, so the pref is clamped to what ships.
#pragma once

namespace mc2 {

constexpr int kMaxShippedObjectTextureTier = 128;

// Round down to a shipped tier; anything that is not 32, 64 or 128 after rounding falls back to 128.
inline int clampObjectTextureTier(long requested) {
    if (requested == 32 || requested == 64 || requested == 128) return static_cast<int>(requested);
    if (requested > kMaxShippedObjectTextureTier) return kMaxShippedObjectTextureTier;
    if (requested >= 64 && requested < 128) return 64;
    if (requested >= 32 && requested < 64) return 32;
    return kMaxShippedObjectTextureTier;
}

} // namespace mc2
