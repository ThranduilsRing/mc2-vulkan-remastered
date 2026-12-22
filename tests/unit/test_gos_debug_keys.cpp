#include "doctest.h"
#include <cstdint>

// Black-box pins for the draw-call stepping keys handled by gameos_graphics_debug.cpp.
namespace {
typedef unsigned long DWORD;
enum { KEY_FREE = 0, KEY_ESCAPE = 0x1B, KEY_LSHIFT = 0x10, KEY_LEFT = 0x25, KEY_RIGHT = 0x27, KEY_B = 'B', KEY_R = 'R' };
#define gosASSERT(x) ((void)0)

struct gosRenderer {
    uint32_t count = 0, breakAt = 0;
    bool breaking = false;
    void setNumDrawCallsToDraw(uint32_t n) { count = n; }
    uint32_t getNumDrawCallsToDraw() { return count; }
    void setBreakOnDrawCall(bool b) { breaking = b; }
    bool getBreakOnDrawCall() { return breaking; }
    void setBreakDrawCall(uint32_t n) { breakAt = n; }
};
gosRenderer* g_gos_renderer = nullptr;
DWORD g_key = 0;
bool g_shift = false;
DWORD gos_GetKey() { return g_key; }
int gos_GetKeyStatus(int index) { return index == KEY_LSHIFT && g_shift ? 1 : KEY_FREE; }

#include "debug_keys.inc"

struct Fixture {
    gosRenderer r;
    Fixture() { g_gos_renderer = &r; g_shift = false; g_key = 0; }
    ~Fixture() { g_gos_renderer = nullptr; }
    void press(int key, bool shift = false) { g_key = DWORD(key) << 8; g_shift = shift; gos_RenderUpdateDebugInput(); }
};
}

TEST_CASE("debug keys: enable flag starts off and latches on") {
    CHECK_FALSE(gos_RenderGetEnableDebugDrawCalls());
    gos_RenderEnableDebugDrawCalls();
    CHECK(gos_RenderGetEnableDebugDrawCalls());
}

TEST_CASE("debug keys: arrows step the draw-call count by 1, or 10 with shift, never below 0") {
    Fixture f;
    f.press(KEY_RIGHT);        CHECK(f.r.count == 1);
    f.press(KEY_RIGHT, true);  CHECK(f.r.count == 11);
    f.press(KEY_LEFT);         CHECK(f.r.count == 10);
    f.press(KEY_LEFT, true);   CHECK(f.r.count == 0);
    f.press(KEY_LEFT, true);   CHECK(f.r.count == 0);
    f.r.count = 5;
    f.press(KEY_LEFT, true);   CHECK(f.r.count == 0);
}

TEST_CASE("debug keys: B toggles break-on-draw-call and records the current count") {
    Fixture f;
    f.r.count = 7;
    f.press(KEY_B);
    CHECK(f.r.breaking); CHECK(f.r.breakAt == 7); CHECK(f.r.count == 7);
    f.r.count = 9;
    f.press(KEY_B);
    CHECK_FALSE(f.r.breaking); CHECK(f.r.breakAt == 9);
}

TEST_CASE("debug keys: R resets and escape also disables the mode") {
    Fixture f;
    gos_RenderEnableDebugDrawCalls();
    f.r.count = 4; f.r.breaking = true;
    f.press(KEY_R);
    CHECK(f.r.count == 0); CHECK_FALSE(f.r.breaking);
    CHECK(gos_RenderGetEnableDebugDrawCalls());
    f.r.count = 4; f.r.breaking = true;
    f.press(KEY_ESCAPE);
    CHECK(f.r.count == 0); CHECK_FALSE(f.r.breaking);
    CHECK_FALSE(gos_RenderGetEnableDebugDrawCalls());
}

TEST_CASE("debug keys: other keys change nothing") {
    Fixture f;
    f.r.count = 3; f.r.breaking = true; f.r.breakAt = 2;
    f.press('Z'); f.press(0);
    CHECK(f.r.count == 3); CHECK(f.r.breaking); CHECK(f.r.breakAt == 2);
}
