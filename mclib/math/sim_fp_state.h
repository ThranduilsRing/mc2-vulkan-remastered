#pragma once
// The floating-point state the simulation's contract needs (sim_math.h): round to nearest even, gradual underflow (no flush-to-zero,
// no denormals-are-zero). Nothing else in the process may change that for a step: an overlay, a capture hook or a driver that
// leaves another rounding mode behind would make this PC round differently from the other one, and the match would stop at the
// first step whose result differs. pinSimFpState() puts the default back and says whether it had to; call it at the start of
// every simulation step. One rule for every system: SSE control word on x64, the default environment elsewhere.
#include <cfenv>
#if defined(__SSE2__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

namespace mc2::sim::math {
inline bool pinSimFpState() {
#if defined(__SSE2__) || defined(_M_X64)
    constexpr unsigned int wanted = 0x1F80u, sticky = 0x3Fu;   // every exception masked, nearest, FZ and DAZ off; the flag bits stay
    const unsigned int now = _mm_getcsr();
    if ((now & ~sticky) == wanted) return false;
    _mm_setcsr(wanted | (now & sticky));
    return true;
#else
    const bool changed = std::fegetround() != FE_TONEAREST;
    std::fesetenv(FE_DFL_ENV);   // also clears flush-to-zero where the default environment has it off (arm64)
    return changed;
#endif
}
} // namespace mc2::sim::math
