// Harness stub of code/techscript_bridge.cpp: the harness has no script interpreter, so it has no bridge words.
// Every word is unknown here, as it was before the bridge existed.
#include "techscript_bridge.h"
#include <cstdio>

namespace techscript {

std::span<const BridgeRow> bridgeRows () { return {}; }
const BridgeRow* bridgeFind (const char*) { return nullptr; }
std::string bridgeNearest (const char*) { return {}; }
uint32_t bridgeEntries () { return 0; }
Outcome bridgePrepare (const char*, const BridgeCaller&, BridgeCall&, std::string& why) {
	why = "no bridge in the harness";
	return Outcome::Refused;
}
BridgeResult bridgeRun (const BridgeCall&, MechWarrior*) { return {}; }
void bridgeReport (const char* where, const char* reason) {
	std::fprintf(stderr, "[TECHSCRIPT_BRIDGE] %s: %s\n", where ? where : "", reason);
}

}  // namespace techscript
