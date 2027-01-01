// 1987: the TechScript reader of brain_special_dispatch.cpp against the fixtures of tests/fixtures/brain_runtime/manifest.json.
#include "doctest.h"
#include "Platform/DataPath.hpp"
// Own names for the slice's copies: a selected build can also link the real dispatcher, which defines these.
#define brainStateName scanStateName
#define specialIndexFind scanSpecialIndexFind
#define techScriptMarkStrict scanMarkStrict
#define techScriptMessage scanMessage
#define techScriptMessages scanMessages
#define techScriptMessagesClear scanMessagesClear
#include "brain_execution_policy.h"
#include "brain_special_dispatch.h"
#include "mc2fmt.h"
#include "techscript_bridge.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

static std::string s_capableFile;
static bool s_network = false;
static bool testOwnerHasCapability(std::string_view file, std::string_view) { return file == s_capableFile; }
namespace mc2::brainpolicy { static bool networkMatch() { return s_network; } static bool testTechBrain() { return true; } }
static bool s_brainFlowGate() { return true; }
namespace techscript { static const BridgeRow* noBridge(const char*) { return nullptr; } }
#define ModOwnerHasCapability testOwnerHasCapability
#define techBrain testTechBrain
#define bridgeFind noBridge
#include "techscript_scan.inc"
#undef bridgeFind
#undef techBrain
#undef ModOwnerHasCapability

// "<entry orders> / <key>:<orders> <key>:<orders> ...", orders joined with '|'.
static std::string readSpecials(const char* name, bool strict) {
    const std::string path = std::string(MC2_REPO_ROOT) + "/tests/fixtures/brain_runtime/mc2_01_techscript_" + name + "_specials.fit";
    techScriptMessagesClear();
    techScriptStrictFiles().clear();
    if (strict) techScriptMarkStrict(path);
    BrainSpecialBody entry;
    SpecialIndex index;
    std::string chosen;
    REQUIRE(parseBrainSpecialBody_RawScan(path.c_str(), entry, &index, &chosen));
    resolveVariantInheritance(&index);
    resyncEntryBodyAfterVariants(entry, &index, chosen);
    const auto orders = [](const BrainSpecialBody& body) {
        CHECK(body.where.size() == body.verbs.size());
        std::string text;
        for (const std::string& verb : body.verbs) text += (text.empty() ? "" : "|") + verb;
        return text;
    };
    std::string text = orders(entry) + " /";
    for (const SpecialIndexEntry& e : index) text += " " + e.key + ":" + orders(e.body);
    return text;
}
static bool said(const char* text) {
    for (const std::string& m : techScriptMessages())
        if (m.find(text) != std::string::npos) return true;
    return false;
}

TEST_CASE("TechScript scan: a refused Special stays refused") {
    CHECK(readSpecials("refused_inherit", true) == " / helper: helper: helper: child: good:OPORD.CoreGuard grandchild: secondbody: secondbody: : unclosed: last:");
    CHECK(readSpecials("if_strict", true) == " / mission.mc2_01.special.ifstrict:");
    CHECK(said("specials.fit(8): unknown line [in Special \"mission.mc2_01.special.ifstrict\"]"));
    CHECK(readSpecials("overlong_strict", true) == " / mission.mc2_01.special.long:");
    CHECK(readSpecials("eof_strict", true) == " / mission.mc2_01.special.open:");
    CHECK(readSpecials("dupkey_strict", true) == " / mission.mc2_01.special.same: mission.mc2_01.special.same: mission.mc2_01.special.other:");
}

TEST_CASE("TechScript scan: no block loses what follows it") {
    const std::string off = "Brain.CorePower false", guard = "OPORD.CoreGuard";
    CHECK(readSpecials("flags", false) == off + "|" + guard + " / mission.mc2_01.special.flags:" + off + "|" + guard);
    CHECK(readSpecials("nested", false) == off + " / mission.mc2_01.special.nested:" + guard + " mission.mc2_01.special.joined: mission.mc2_01.scenario_main:" + off);
    CHECK(readSpecials("sameline", false) == off + "|Unit.Retreat / sameline:" + off + " second: one:" + guard + " two: three:Unit.Eject four:" + guard +
        " mission.mc2_01.scenario_main:" + off + "|Unit.Retreat br}ackets:Var.Set [a}b] 1|TechSpecial.Call [c{;d]|WAIT_UNTIL [e}f] 1|Var.Get \"g}h\"|" + guard + " unclosed:" + guard + " last:Unit.Eject");
    CHECK(readSpecials("if_lenient", false) == guard + " / mission.mc2_01.special.iflenient:" + guard);
    CHECK(said("2 lines were not understood"));
}

TEST_CASE("TechScript scan: a control line that cannot be read refuses its Special in a lenient file too") {
    CHECK(readSpecials("controllines", false) == " / badelseif: badcase: badside: singleeq: badlet: fine:OPORD.CoreGuard badbracket: badnots: badquotedlet: badright: badelseright: badglued: badtwice: badelse:");
    CHECK(said("(95): an unclosed quote or bracket"));
    CHECK(said("a condition needs a value on each side"));
    CHECK(said("a condition compares with =="));
    CHECK(said("ELSE IF needs a condition"));
    CHECK(said("unknown line"));
}

TEST_CASE("TechScript scan: no block loses what follows it, quoted arguments in a strict file") {
    const std::string read = readSpecials("sameline", true);
    CAPTURE(read);
    CHECK(read.find(" br}ackets:Var.Set [a}b] 1|TechSpecial.Call [c{;d]|WAIT_UNTIL [e}f] 1|Var.Get \"g}h\"|OPORD.CoreGuard unclosed: last:Unit.Eject") != std::string::npos);
}

TEST_CASE("TechScript strictness follows file ownership, never in a network match") {
    techScriptStrictFiles().clear();
    s_capableFile = "data/missions/a_specials.fit";
    CHECK(techScriptFileIsStrict("data/missions/a_specials.fit"));
    CHECK_FALSE(techScriptFileIsStrict("data/missions/global_specials.fit"));
    s_capableFile = "data/missions/a.fit";
    CHECK(techScriptFileIsStrict("data/missions/a_specials.fit"));
    s_network = true;
    CHECK_FALSE(techScriptFileIsStrict("data/missions/a_specials.fit"));
    s_network = false;
}
