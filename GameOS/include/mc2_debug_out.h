// Keep the debugger sink separate from formatting-only callers.
#pragma once

#include <cstdio>

#include "mc2fmt.h"
#include "Platform/Process.hpp"

namespace mc2::fmt {

inline void debug_out(mc2::czstring text) noexcept {
    const auto* message = text ? text : "";
    if (!mc2::platform::EmitNativeDebugText(message))
        std::fputs(message, stderr);
}

}  // namespace mc2::fmt
