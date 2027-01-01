#pragma once
// Simulation math v1: pinned OpenLibm 0.8.7 binary64 evaluation, then one binary32
// rounding for float callers. This deliberately replaces host-specific *f results.
// Contract: x64 IEEE arithmetic, round-to-nearest-even, gradual underflow, no x87,
// no fast math or FMA contraction (Mc2SimFpContract.cmake). Domain errors have a
// canonical quiet NaN; signed zero and infinities follow the pinned kernels.
// The kernels approximate the transcendentals; they are not correctly-rounded libm.
// Render-only camera, lighting, effects and UI continue to use their host libm.
#include "../../3rdparty/detmath/openlibm.h"
#include <cstdint>
#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace mc2::sim::math {
inline double canonical(double x) {
    return std::isnan(x) ? std::bit_cast<double>(std::uint64_t{0x7ff8000000000000}) : x;
}
inline double sin(double x) { return canonical(detail::sin64(x)); }
inline double cos(double x) { return canonical(detail::cos64(x)); }
inline double acos(double x) { return canonical(detail::acos64(x)); }
inline double asin(double x) { return canonical(detail::asin64(x)); }
inline double atan2(double y, double x) { return canonical(detail::atan264(y, x)); }
inline double pow(double x, double y) { return canonical(detail::pow64(x, y)); }
inline double exp(double x) { return canonical(detail::exp64(x)); }
inline float sin(float x) { return static_cast<float>(sin(static_cast<double>(x))); }
inline float cos(float x) { return static_cast<float>(cos(static_cast<double>(x))); }
inline float acos(float x) { return static_cast<float>(acos(static_cast<double>(x))); }
inline float asin(float x) { return static_cast<float>(asin(static_cast<double>(x))); }
inline float atan2(float y, float x) { return static_cast<float>(atan2(static_cast<double>(y), static_cast<double>(x))); }
inline float pow(float x, float y) { return static_cast<float>(pow(static_cast<double>(x), static_cast<double>(y))); }
inline float exp(float x) { return static_cast<float>(exp(static_cast<double>(x))); }
// Whole number toward zero. NaN, infinity and anything at or beyond 2^31 in size give INT32_MIN, as cvttss2si does on x64, so
// arm64 (which saturates) and the language (undefined) cannot differ from the recorded Windows results.
inline std::int32_t truncI32(float x) {
#if defined(__x86_64__) || defined(_M_X64)
    return _mm_cvttss_si32(_mm_set_ss(x));
#else
    if (!(x > -2147483904.0f && x < 2147483648.0f)) return INT32_MIN;
    return static_cast<std::int32_t>(x);
#endif
}
inline std::int32_t truncI32(double x) {
#if defined(__x86_64__) || defined(_M_X64)
    return _mm_cvttsd_si32(_mm_set_sd(x));
#else
    if (!(x > -2147483649.0 && x < 2147483648.0)) return INT32_MIN;
    return static_cast<std::int32_t>(x);
#endif
}
} // namespace mc2::sim::math
