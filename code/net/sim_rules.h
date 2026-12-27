#pragma once
#include <cstdint>

namespace mc2::net {
// Raise by hand for any change in simulation results, even outside the pinned missions.
// Add the corresponding determinism row to cmake/CheckSimulationRules.cmake.
inline constexpr std::uint32_t simulationRules = 1;

// Until paired traces certify another target, admit only the Windows x64
// toolchain family under Mc2SimFpContract. Even compiler revisions must match.
#if defined(_WIN64) && defined(_M_X64) && !defined(_M_ARM64EC) && _MSC_VER == 1944 && !defined(__clang__) && !defined(_M_FP_FAST) && !defined(_CHAR_UNSIGNED)
inline constexpr std::uint32_t simulationTarget = _MSC_FULL_VER;
#else
inline constexpr std::uint32_t simulationTarget = 0;
#endif
}
