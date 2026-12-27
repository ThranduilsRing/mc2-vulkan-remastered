// tests/unit/test_debug_layout_guards.cpp
//
// HIGH-1219 (Astra) debug windows and mod layouts. Pure helpers are proven directly; each call site is pinned by
// reading the source slice it lives in (red on the pre-fix source).
#include "doctest.h"
#include "debug_layout_guards.h"

#include <array>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#ifndef MC2_REPO_ROOT
#error "MC2_REPO_ROOT must be defined by the build"
#endif

using namespace mc2::dbg_guard;

namespace {
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + rel, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string s = ss.str();
    std::string out;
    for (char c : s) if (c != '\r') out += c;
    return out;
}

// Text from `begin` up to the next `end` (or the file end). Empty when `begin` is missing, so a moved function fails loud.
std::string slice(const std::string& text, const char* begin, const char* end) {
    const size_t a = text.find(begin);
    if (a == std::string::npos) return {};
    const size_t b = end ? text.find(end, a + 1) : std::string::npos;
    return text.substr(a, b == std::string::npos ? std::string::npos : b - a);
}

bool before(const std::string& s, const char* first, const char* second) {
    const size_t a = s.find(first), b = s.find(second);
    return a != std::string::npos && b != std::string::npos && a < b;
}
}

TEST_CASE("dbg guard: boundedAppend never writes past capacity (118 and 157)") {
    std::array<char, 40> mem{};            // 16-byte buffer followed by a canary region
    mem.fill('#');
    char* buf = mem.data();
    buf[0] = '\0';
    bool ok = true;
    for (int i = 0; i < 40; i++) ok = boundedAppend(buf, 16, " 1234") && ok;
    CHECK_FALSE(ok);
    CHECK(std::strlen(buf) <= 15);
    for (size_t i = 16; i < mem.size(); i++) CHECK(mem[i] == '#');
}

TEST_CASE("dbg guard: boundedAppend appends when it fits") {
    char buf[16] = "LR:";
    CHECK(boundedAppend(buf, sizeof buf, " 12"));
    CHECK(std::string(buf) == "LR: 12");
}

TEST_CASE("dbg guard: suffixedName keeps a 300-character stem whole (154)") {
    const std::string stem(300, 'a');
    CHECK(suffixedName(stem, "enc") == stem + "enc");
}

TEST_CASE("dbg guard #44: keyboardref checks the layout before indexing rects and buttons") {
    const auto fn = slice(readSource("code/keyboardref.cpp"), "mc2::fmt::to_buf(pageName, \"mcui_keyref_{}\"", "return true;");
    REQUIRE_FALSE(fn.empty());
    CHECK(before(fn, "layoutHasSlots( rectCount", "rects[2]"));
    CHECK(before(fn, "layoutHasSlots( buttonCount", "buttons[0]"));
    // a refused page must not be drawn or updated later
    const auto src = readSource("code/keyboardref.cpp");
    for (const char* f : {"void KeyboardRef::update()", "void KeyboardRef::render()", "void KeyboardRef::reseed("})
        CHECK(before(slice(src, f, "\n}"), "!ready_", "listBox"));
}

TEST_CASE("dbg guard #118: mover_diag long-range path text is bounded") {
    const auto fn = slice(readSource("code/mover_diag.cpp"), "mc2::fmt::to_buf(s, \"LR:\");", "debugWindow->print(s);");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.find("strcat(s, ") == std::string::npos);
    CHECK(fn.find("boundedAppend(s") != std::string::npos);
}

TEST_CASE("dbg guard #154: simplecamera setMech builds the enc name without a fixed buffer") {
    const auto fn = slice(readSource("code/simplecamera.cpp"), "fitChassis_ = NoPathFileName;", "FullPathFileName path;");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.find("strcpy(") == std::string::npos);
    CHECK(fn.find("strcat(") == std::string::npos);
    CHECK(fn.find("suffixedName(") != std::string::npos);
}

TEST_CASE("dbg guard #157: terrobj updateDebugWindow subarea text is bounded") {
    const auto fn = slice(readSource("code/terrobj.cpp"), "if (numSubAreas0 > 0) {\n\t\t(*std::format_to_n(s", "debugWindow->print(s);");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.find("strcat(s, ") == std::string::npos);
    CHECK(fn.find("boundedAppend(s") != std::string::npos);
}


TEST_CASE("mech clip fallback: the stock clip path is its own object and not a copy of the override path") {
    const auto fn = slice(readSource("mclib/mech3d_type.cpp"), "FullPathFileName stockAnimPath;", "if (fileExists(animPath) || fileExists(otherPath))");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.find("stockAnimPath = animPath") == std::string::npos);
    CHECK(fn.find("stockOtherPath = otherPath") == std::string::npos);
    CHECK(fn.find("stockAnimPath.init(") != std::string::npos);
}

TEST_CASE("mech nodes: a missing WeaponType on a named mount is a deterministic ANY fallback, not a shape error") {
    const auto fn = slice(readSource("mclib/mech3d_type.cpp"), "nodeData[i].weaponType = (*parsedNodes)[i].weaponType;", "// Load up sensor textures");
    REQUIRE_FALSE(fn.empty());
    CHECK(fn.find("n.name.empty()") != std::string::npos);
    CHECK(fn.find("missing WeaponType on a named mount") != std::string::npos);
    CHECK(fn.find("missing its block, name or WeaponType") == std::string::npos);
}

TEST_CASE("dbg guard #44: F1 does not toggle or pause while the key-help page is refused") {
    const auto fn = slice(readSource("code/missiongui_debugkeys.cpp"), "int MissionInterfaceManager::toggleHotKeys()", "return 1;\n}");
    REQUIRE_FALSE(fn.empty());
    CHECK(before(fn, "isReady()", "bDrawHotKeys ^= 1"));
    CHECK(fn.find("!bDrawHotKeys && !keyboardRef->isReady()") != std::string::npos);
}
