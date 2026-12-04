#include "runtime_bridge.h"
#include "diagnostic_trace.h"
#include "../../Gates/gate_cold.h"
#include <cstdio>

// The dev transport is Winsock-only. On other platforms it is compiled out: one log line when
// the owner asked for it, and the game runs without a bridge.
namespace mc2::bridge {
bool configured() {
    static const bool warned = [] {
        if (mc2::gate::get<"MC2_BRIDGE">() && mc2_diag::tagRequested("BRIDGE")) {
            std::printf("[BRIDGE v0] ev=unsupported protocol=1\n");
        }
        return true;
    }();
    (void)warned;
    return false;
}
bool sampleDue() { return false; }
void publish(std::string, std::string) {}
void shutdown() {}
} // namespace mc2::bridge
