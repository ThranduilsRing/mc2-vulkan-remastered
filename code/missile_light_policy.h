#pragma once

namespace mc2 {
// Every missile in flight lights the ground; there is deliberately no per-launcher cap.
// A missile that already hit hands its light to the impact flash.
constexpr bool missileFlightLightAllowed(bool missile, bool hitTarget) {
    return !missile || !hitTarget;
}
} // namespace mc2
