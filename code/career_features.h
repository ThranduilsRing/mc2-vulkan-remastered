#pragma once
#include "career_steps.h"

// The career's features, one line each, added at the END of the table: a feature's steps run in this order. A step changes only the blocks of
// its own name and never funds, day or phase (the caller refuses the step otherwise); money moves only through `pay`.
// The last row is empty on purpose: a table of no rows cannot be declared, and an empty step is skipped by every runner.
namespace mc2::career {
inline constexpr Step featureRows[] = {
    // {"name", started, offers, refusal, contractSigned, cancelled, pay, settled},
    {},
};
inline constexpr std::span<const Step> features{featureRows};
}
