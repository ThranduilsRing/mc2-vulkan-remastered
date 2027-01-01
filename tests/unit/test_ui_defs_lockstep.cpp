// Pure decision logic for the data/defs/ui <-> exe
// lockstep contract (gui/UiDefsLockstep.h). Locks package version-compare,
// zero-element load decision, and the zero-draw fail-soft-to-legacy decision.

#include "doctest.h"

#include "../../gui/UiDefs.h"
#include "../../gui/UiDefsLockstep.h"

using namespace UiDefs;

TEST_CASE("parseUiPackageVersionText: canonical PACKAGE.fit") {
    const char* fit =
        "FITini\n"
        "\n"
        "[UiPackage]\n"
        "l Version = 1\n"
        "\n"
        "FITend\n";
    CHECK(parseUiPackageVersionText(fit) == 1);
}

TEST_CASE("parseUiPackageVersionText: case-insensitive key, flexible spacing") {
    CHECK(parseUiPackageVersionText("VERSION=7") == 7);
    CHECK(parseUiPackageVersionText("version   =   42") == 42);
    CHECK(parseUiPackageVersionText("ul VeRsIoN\t=\t3\n") == 3);
}

TEST_CASE("parseUiPackageVersionText: comments do not satisfy the key") {
    const char* fit =
        "FITini\n"
        "// version manifest, expected version = 99 (comment, must not parse)\n"
        "[UiPackage]\n"
        "l Version = 2\n"
        "FITend\n";
    CHECK(parseUiPackageVersionText(fit) == 2);
}

TEST_CASE("parseUiPackageVersionText: missing / malformed => -1") {
    CHECK(parseUiPackageVersionText(nullptr) == -1);
    CHECK(parseUiPackageVersionText("") == -1);
    CHECK(parseUiPackageVersionText("FITini\n[UiPackage]\nFITend\n") == -1);
    CHECK(parseUiPackageVersionText("Version = abc") == -1);   // non-numeric
    CHECK(parseUiPackageVersionText("Version 1") == -1);       // no '='
}

TEST_CASE("uiPackageVersionOk: exact match only") {
    CHECK(uiPackageVersionOk(1, 1));
    CHECK_FALSE(uiPackageVersionOk(2, 1));   // newer package, older exe
    CHECK_FALSE(uiPackageVersionOk(1, 2));   // older package, newer exe
    CHECK_FALSE(uiPackageVersionOk(-1, 1));  // manifest missing/unparseable
    CHECK_FALSE(uiPackageVersionOk(-1, -1)); // both invalid is still not ok
}

TEST_CASE("uiPackageVersionOk: current expected version accepts shipped manifest") {
    // Lock: the constant and the shipped data/defs/ui/PACKAGE.fit move together.
    CHECK(uiPackageVersionOk(kExpectedUiPackageVersion, kExpectedUiPackageVersion));
}

TEST_CASE("pageElementCountAcceptable: zero-element page is a load failure") {
    CHECK_FALSE(pageElementCountAcceptable(0));
    CHECK(pageElementCountAcceptable(1));
    CHECK(pageElementCountAcceptable(250));
}

TEST_CASE("pageShouldFailSoftToLegacy: zero-draw decision") {
    // loaded, non-passthrough, rendered once, zero draws => fail-soft
    CHECK(pageShouldFailSoftToLegacy(true, false, true, 0));
    // produced output => page owns the screen
    CHECK_FALSE(pageShouldFailSoftToLegacy(true, false, true, 12));
    // not yet rendered => give the page its first measured frame
    CHECK_FALSE(pageShouldFailSoftToLegacy(true, false, false, 0));
    // legacy passthrough pages never black-clear; no fail-soft needed
    CHECK_FALSE(pageShouldFailSoftToLegacy(true, true, true, 0));
    // unloaded page is handled by the load-failure path, not fail-soft
    CHECK_FALSE(pageShouldFailSoftToLegacy(false, false, true, 0));
}

TEST_CASE("wheel rows: ten movements of 0.1 move one row") {
    UiDefs::WheelRows wheel;
    for (int i = 0; i < 9; ++i) CHECK(wheel.add(0.1f) == 0);
    CHECK(wheel.add(0.1f) == 1);
    CHECK(wheel.add(0.1f) == 0);
}

TEST_CASE("wheel rows: three notches in one frame move three rows") {
    UiDefs::WheelRows wheel;
    CHECK(wheel.add(3.0f) == 3);
    CHECK(wheel.add(1.0f) == 1);
}

TEST_CASE("wheel rows: turning round drops the old fraction") {
    UiDefs::WheelRows wheel;
    CHECK(wheel.add(0.6f) == 0);
    CHECK(wheel.add(-0.5f) == 0);
    CHECK(wheel.add(-0.5f) == -1);
}

TEST_CASE("wheel rows: one float source, fractions add up to whole rows") {
    CHECK(UiDefs::wheelNotches(-1.0f) == doctest::Approx(1.0f));
    CHECK(UiDefs::wheelNotches(0.5f) == doctest::Approx(-0.5f));
    UiDefs::WheelRows wheel;
    int rows = 0;
    for (int cycle = 0; cycle < 10; ++cycle)
        for (int i = 0; i < 10; ++i)
            rows += wheel.add(UiDefs::wheelNotches(-0.1f));
    CHECK(rows == 10);
}

TEST_CASE("button pointer: an invisible button or one under an open popup takes no click") {
    CHECK(UiDefs::buttonTakesPointer(true, false, true));
    CHECK_FALSE(UiDefs::buttonTakesPointer(false, false, true));
    CHECK_FALSE(UiDefs::buttonTakesPointer(true, true, true));
    CHECK_FALSE(UiDefs::buttonTakesPointer(true, false, false));
}

TEST_CASE("list keys: opt-in list only, never with own-keyboard page or menu focus") {
    CHECK(UiDefs::listTakesArrowKeys(true, false, false));
    CHECK_FALSE(UiDefs::listTakesArrowKeys(false, false, false));
    CHECK_FALSE(UiDefs::listTakesArrowKeys(true, true, false));
    CHECK_FALSE(UiDefs::listTakesArrowKeys(true, false, true));
}

TEST_CASE("list keys: selection passes over header rows and stays selectable") {
    const std::vector<unsigned char> skipped{0, 1, 0, 0};
    CHECK(UiDefs::moveListSelection(0, 4, 1, skipped) == 2);
    CHECK(UiDefs::moveListSelection(2, 4, -1, skipped) == 0);
    CHECK(UiDefs::moveListSelection(1, 4, 1, skipped) == 2);
    CHECK(UiDefs::moveListSelection(1, 4, -1, skipped) == 0);
    CHECK(UiDefs::moveListSelection(3, 4, 1, skipped) == 3);
    CHECK(UiDefs::moveListSelection(-1, 4, 1, skipped) == 0);
    CHECK(UiDefs::moveListSelection(-1, 4, -1, skipped) == 3);
    CHECK(UiDefs::firstListRow(4, skipped) == 0);
    CHECK(UiDefs::lastListRow(4, skipped) == 3);
    const std::vector<unsigned char> headerFirst{1, 0, 0};
    CHECK(UiDefs::firstListRow(3, headerFirst) == 1);
    CHECK(UiDefs::lastListRow(3, headerFirst) == 2);
    CHECK(UiDefs::moveListSelection(1, 3, -1, headerFirst) == 1);
}

TEST_CASE("list scroll: only save/load lists keep their place when items change") {
    CHECK(UiDefs::listScrollAfterItemsChange(12, false, 60, 10) == 0);
    CHECK(UiDefs::listScrollAfterItemsChange(12, true, 60, 10) == 12);
    CHECK(UiDefs::listScrollAfterItemsChange(50, true, 20, 10) == 10);
}

// parseUInt sliced from gui/UiDefs_parse.cpp: signed legacyColor wraps as in 0.2.1 (quit dialog pane -16711680)
#include <cstdint>
#include <string>
namespace ui_parse_uint_test {
static std::string trim(const std::string& s) { return s; }
#include "ui_parse_uint.inc"
TEST_CASE("parseUInt: signed 32-bit colour wraps, out of range and junk rejected") {
    unsigned int v = 7;
    CHECK(parseUInt("-16711680", v));
    CHECK(v == 0xFF010000u);
    v = 7;
    CHECK(parseUInt("0xFF000000", v));
    CHECK(v == 0xFF000000u);
    v = 7;
    CHECK_FALSE(parseUInt("-4294967296", v));
    CHECK_FALSE(parseUInt("-12x", v));
    CHECK(v == 7u);
}
}

// 2279: every button of every shipped screen layout is reachable. One table over the folder; no file count and no file name is pinned.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <vector>
namespace layout_table_test {
namespace fs = std::filesystem;
using Fields = std::map<std::string, std::string>;
struct Block { std::string type; Fields f; };

std::string stripQuotes(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\t')) s.pop_back();
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    return s;
}

std::vector<Block> readBlocks(const fs::path& path) {
    std::vector<Block> out;
    std::ifstream in(path);
    std::string line;
    bool open = false;
    while (std::getline(in, line)) {
        if (!open) {
            if (line.rfind("Gui", 0) == 0 && line.find('{') != std::string::npos) {
                out.push_back({line.substr(0, line.find_first_of(" {")), {}});
                open = true;
            }
        } else if (!line.empty() && line[0] == '}') {
            open = false;
        } else {
            const size_t eq = line.find('=');
            const size_t a = line.find_first_not_of(" \t");
            if (eq == std::string::npos || a == std::string::npos || a >= eq) continue;
            const size_t b = line.find_last_not_of(" \t", eq - 1);
            const size_t v = line.find_first_not_of(" \t", eq + 1);
            out.back().f[line.substr(a, b - a + 1)] = v == std::string::npos ? std::string() : stripQuotes(line.substr(v));
        }
    }
    return out;
}

struct Rect { int x = 0, y = 0, w = 0, h = 0; };
bool parseRect(const std::string& s, Rect& r) {
    return std::sscanf(s.c_str(), "%d,%d,%d,%d", &r.x, &r.y, &r.w, &r.h) == 4;
}

struct Layout { std::string name; int width = 0, height = 0; std::vector<Fields> buttons, texts; };

std::string field(const Fields& f, const char* k) { const auto it = f.find(k); return it == f.end() ? std::string() : it->second; }

const std::vector<Layout>& layouts() {
    static const std::vector<Layout> all = [] {
        std::vector<Layout> v;
        const fs::path dir = fs::path(MC2_REPO_ROOT) / "data/defs/ui/game/legacy_imgui";
        std::vector<fs::path> files;
        for (const auto& e : fs::directory_iterator(dir))
            if (e.path().extension() == ".fit") files.push_back(e.path());
        std::sort(files.begin(), files.end());
        for (const auto& p : files) {
            Layout l;
            l.name = p.filename().string();
            for (const auto& b : readBlocks(p)) {
                if (b.type == "GuiPage") { l.width = std::atoi(field(b.f, "localWidth").c_str()); l.height = std::atoi(field(b.f, "localHeight").c_str()); }
                else if (b.type == "GuiButton") l.buttons.push_back(b.f);
                else l.texts.push_back(b.f);
            }
            v.push_back(std::move(l));
        }
        return v;
    }();
    return all;
}

std::string shortId(const Fields& f) { const std::string k = field(f, "key"); return k.substr(k.rfind('.') + 1); }
// A button that is not marked invisible can be pressed.
bool pressable(const Fields& f) { return field(f, "visible") != "false"; }

// Layout faults that stand until repaired, each with the word FAULT.
struct Exception { const char* file; const char* a; const char* b; const char* reason; };
const Exception kOutside[] = {
    {"mcl_mc_combobox0.fit", "button", "", "FAULT: the arrow rect 164,97,12,6 ends right of the 156 wide page"},
    {"mcl_mp_addai_combobox3.fit", "button", "", "FAULT: the arrow rect 285,318,16,30 ends right of the 247 wide page and below its 348 height"},
};
const char* const kAttackRange[] = {"default_attack", "default_attack_defunct", "short_range_attack", "short_range_attack_defunct", "medium_attack", "medium_attack_defunct", "l_attack", "l_attack_defunct"};
const char* const kCommandStack[] = {"run", "jump", "guard", "stop", "info", "objectives", "pause_window", "pause_button_com_palette"};
const char* const kUnitKindStack[] = {"minelayer", "repair", "salvage", "artillery_piece_supression_fire", "artillery_piece_suppression_fire", "filler_button"};
template <size_t N> bool inSet(const char* const (&set)[N], const std::string& id) { return std::find(set, set + N, id) != set + N; }

// Two buttons of one layout that may overlap, each row with its reason.
bool overlapAllowed(const std::string& file, const std::string& a, const std::string& b) {
    if (file.rfind("buttonlayout", 0) == 0) {
        // The command bar: the attack-range and the unit-kind buttons take the places of the command buttons for the unit selected.
        if ((inSet(kAttackRange, a) && inSet(kCommandStack, b)) || (inSet(kAttackRange, b) && inSet(kCommandStack, a))) return true;
        if ((inSet(kUnitKindStack, a) && inSet(kCommandStack, b)) || (inSet(kUnitKindStack, b) && inSet(kCommandStack, a))) return true;
        if (inSet(kUnitKindStack, a) && inSet(kUnitKindStack, b)) return true;   // one place, one of them for the unit selected
    }
    static const Exception kOverlap[] = {
        {"mcl_mm.fit", "editor", "mods", "FAULT: both at 274,500,256,32 (the editor button carries the comment 'multiplayer')"},
        {"mcl_mc.fit", "add_component_button", "undo_button", "FAULT: 69x16 overlap; maybe shown in other modes, not proven"},
        {"mcl_mc.fit", "add_component_button", "reset_button", "FAULT: 66x16 overlap; maybe shown in other modes, not proven"},
        {"mcl_mc.fit", "remove_component_button", "undo_button", "FAULT: 69x3 overlap; maybe shown in other modes, not proven"},
        {"mcl_mc.fit", "remove_component_button", "reset_button", "FAULT: 66x3 overlap; maybe shown in other modes, not proven"},
        {"mcl_cm_op1_6.fit", "mission_7", "mission_9", "FAULT: the two 51x59 mission pictures overlap by 7x8 at their corners"},
    };
    for (const auto& e : kOverlap)
        if (file == e.file && ((a == e.a && b == e.b) || (a == e.b && b == e.a))) return true;
    return false;
}

TEST_CASE("layouts: the table reads the folder and every page has a size") {
    CHECK(layouts().size() > 100);
    for (const auto& l : layouts()) {
        INFO(l.name);
        CHECK(l.width > 0);
        CHECK(l.height > 0);
    }
}

TEST_CASE("layouts: every pressable button lies inside its page size and has a width and height") {
    for (const auto& l : layouts()) {
        for (const auto& b : l.buttons) {
            if (!pressable(b)) continue;
            INFO(l.name << " " << field(b, "key") << " rect " << field(b, "rect") << " page " << l.width << "x" << l.height);
            Rect r;
            REQUIRE(parseRect(field(b, "rect"), r));
            CHECK(r.w > 0);
            CHECK(r.h > 0);
            bool known = false;
            for (const auto& e : kOutside) known = known || (l.name == e.file && shortId(b) == e.a);
            if (known) continue;
            CHECK(r.x >= 0);
            CHECK(r.y >= 0);
            CHECK(r.x + r.w <= l.width);
            CHECK(r.y + r.h <= l.height);
        }
    }
}

TEST_CASE("layouts: no two pressable buttons of one file overlap by more than 2 pixels") {
    for (const auto& l : layouts()) {
        std::vector<std::pair<std::string, Rect>> rects;
        for (const auto& b : l.buttons) {
            Rect r;
            if (pressable(b) && parseRect(field(b, "rect"), r)) rects.push_back({shortId(b), r});
        }
        for (size_t i = 0; i < rects.size(); ++i)
            for (size_t j = i + 1; j < rects.size(); ++j) {
                const Rect& a = rects[i].second;
                const Rect& c = rects[j].second;
                const int ox = std::min(a.x + a.w, c.x + c.w) - std::max(a.x, c.x);
                const int oy = std::min(a.y + a.h, c.y + c.h) - std::max(a.y, c.y);
                if (ox > 2 && oy > 2) {
                    INFO(l.name << ": " << rects[i].first << " and " << rects[j].first << " overlap by " << ox << "x" << oy);
                    CHECK(overlapAllowed(l.name, rects[i].first, rects[j].first));
                }
            }
    }
}

TEST_CASE("layouts: every button id occurs once in its file") {
    for (const auto& l : layouts()) {
        std::set<std::string> seen;
        for (const auto& b : l.buttons) {
            INFO(l.name << " " << field(b, "key"));
            CHECK(seen.insert(field(b, "key")).second);
        }
    }
}

TEST_CASE("layouts: every text id a layout names exists in the string tables of the repository") {
    std::set<std::string> known;
    for (const auto& e : fs::recursive_directory_iterator(fs::path(MC2_REPO_ROOT) / "data/defs/text/en_us")) {
        if (e.path().extension() != ".fit") continue;
        std::ifstream in(e.path());
        std::string line;
        while (std::getline(in, line)) {
            const size_t k = line.find("key = \"");
            if (k != std::string::npos && line.find_first_not_of(" \t") == k) known.insert(stripQuotes(line.substr(k + 6)));
        }
    }
    REQUIRE(known.size() > 1000);
    int checked = 0;
    for (const auto& l : layouts()) {
        const auto one = [&](const Fields& f, const char* keyField, const char* missingField) {
            const std::string k = field(f, keyField);
            if (k.empty() || field(f, missingField) == "true") return;   // a symbol the layout itself marks as without text
            ++checked;
            INFO(l.name << " " << field(f, "key") << " " << keyField << " " << k);
            CHECK(known.count(k) == 1);
        };
        for (const auto& b : l.buttons) { one(b, "textKey", "textMissing"); one(b, "helpCaptionKey", "helpCaptionMissing"); one(b, "helpDescKey", "helpDescMissing"); }
        for (const auto& t : l.texts) one(t, "textKey", "textMissing");
    }
    CHECK(checked > 100);
}
} // namespace layout_table_test
