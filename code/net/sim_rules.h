#pragma once
#include <cstdint>

namespace mc2::net {
// The number of the simulation's rules. Two games with the same number compute the same match from the same orders and the same
// files, whatever their version. Raise it by hand with every change that alters what the simulation computes (the table value of a
// simulation switch counts), and add the row to cmake/CheckSimulationRules.cmake: the build refuses when the determinism pins
// changed and the number did not. A change the pins cannot see (a mission none of them plays) is still a rules change.
inline constexpr std::uint32_t simulationRules = 1;

// Which systems calculate alike: games with different numbers never meet. One number per family until the cross-system proof
// (equal step rows of the pinned missions on every pair, roadmap C03) lets a family take another's number; that edit is the whole
// switch. The compiler revision is deliberately not part of it: the pins run on every build and are the proof for a new compiler.
// 0 = a system nobody has measured, which cannot open a lobby.
#if defined(_WIN64) && defined(_M_X64) && !defined(_M_ARM64EC) && !defined(_M_FP_FAST) && !defined(_CHAR_UNSIGNED)
inline constexpr std::uint32_t simulationTarget = 1;   // Windows x64 under Mc2SimFpContract (MSVC, clang-cl; Wine and Proton run this build)
#elif defined(__linux__) && defined(__x86_64__) && !defined(__FAST_MATH__)
inline constexpr std::uint32_t simulationTarget = 2;   // Linux x64
#elif defined(__APPLE__) && defined(__aarch64__) && !defined(__FAST_MATH__)
inline constexpr std::uint32_t simulationTarget = 3;   // macOS arm64
#elif defined(__APPLE__) && defined(__x86_64__) && !defined(__FAST_MATH__)
inline constexpr std::uint32_t simulationTarget = 4;   // macOS x64
#else
inline constexpr std::uint32_t simulationTarget = 0;
#endif
}
