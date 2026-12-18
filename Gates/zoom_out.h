// Max zoom-out mode (Options > Controls > Camera > Max zoom-out): how far the gameplay camera may pull back.
//
// WHAT: the factor applied to the camera's altitude ceiling (and the clip / haze distances that must follow it) when a mission loads.
// 0 Stock = 1.0 (the shipped ceiling, default), 1 Far = kFarFactor. The owner picks the number: 1.5 is the proposal.
#pragma once

namespace mc2::zoomout {

inline constexpr float kFarFactor = 1.5f;
inline constexpr float factor(int mode) { return mode == 1 ? kFarFactor : 1.0f; }

}  // namespace mc2::zoomout
