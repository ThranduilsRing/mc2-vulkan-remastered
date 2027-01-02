#pragma once
#include "career_steps.h"
#include "career_zones_game.h"
#include "career_standing.h"

// The career's features, one line each, added at the END of the table: a feature's steps run in this order. A step changes only the blocks of
// its own name and never funds, day or phase (the caller refuses the step otherwise); money moves only through `pay`.
namespace mc2::career {
inline constexpr Step featureRows[] = {
    // {"name", started, offers, refusal, contractSigned, cancelled, pay, settled},
    {"zones", zg::started, nullptr, nullptr, zg::signedOffer, zg::cancelled, nullptr, zg::settled},
    {"standing", nullptr, nullptr, cs::refusal, cs::signedOffer, cs::cancelled, cs::pay, cs::settled},
};
inline constexpr std::span<const Step> features{featureRows};
}
