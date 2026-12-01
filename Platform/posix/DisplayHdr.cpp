#include "Platform/DisplayHdr.hpp"
namespace mc2::platform {
// Until desktop HDR state is available, Auto deliberately stays SDR.
DisplayHdr QueryDisplayHdr(SDL_Window*, DisplayHdr, bool) { return {nullptr, true, false, 1000.0f}; }
}
