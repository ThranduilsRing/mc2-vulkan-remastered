// Hotkey reassignment: other bindings keep their modifiers and a real waypoint twin follows (code/missiongui_debugkeys.cpp).
#include "doctest.h"

namespace hotkey_slice {
inline constexpr long CTRL = 0x10000000, SHIFT = 0x01000000, ALT = 0x00100000, WAYPT = 0x20000000;
inline constexpr int MAX_COMMAND = 108;
using gosEnum_KeyIndex = int;
#define gosASSERT(cond) do { (void)(cond); } while (0)
struct Command { long key = 0; int function = 0; };
struct MissionInterfaceManager {
    static Command commands[108];
    static int setHotKey(int whichCommand, gosEnum_KeyIndex newKey, bool bShift, bool bControl, bool bAlt);
};
Command MissionInterfaceManager::commands[108];
#include "hotkey_set.inc"
}
#undef gosASSERT

TEST_CASE("hotkey reassignment keeps modified bindings apart and follows the waypoint twin") {
    using M = hotkey_slice::MissionInterfaceManager;
    using namespace hotkey_slice;
    M::commands[0].key = 'J';
    M::commands[1].key = 'J' | WAYPT;
    M::commands[2].key = 'J' | CTRL;
    M::commands[2].function = 1;
    M::setHotKey(2, 'K', false, true, false);
    CHECK(M::commands[0].key == 'J');
    CHECK(M::commands[1].key == ('J' | WAYPT));
    CHECK(M::commands[2].key == ('K' | CTRL));
    M::setHotKey(0, 'J', false, true, false);
    CHECK(M::commands[1].key == ('J' | CTRL | WAYPT));
    M::commands[2].key = 'G';
    M::setHotKey(0, 'G', false, false, false);
    M::setHotKey(2, 'J', false, false, false);
    CHECK(M::commands[1].key == ('G' | WAYPT));
}
