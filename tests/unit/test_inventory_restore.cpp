// Trigger paths: code/inventory_restore.h, code/logisticsdata_save.cpp, code/mechbayscreen.cpp.
// A saved inventory mech comes back on the current catalog or is reported; it is never lost silently (Gulag 0.5.1 save, 11 mechs).
#include "doctest.h"
#include "inventory_restore.h"
#include "test_repo_root.h"
#include <fstream>
#include <sstream>

namespace ir = mc2::inventory_restore;

static std::vector<ir::Candidate> catalog() {
    return {
        {"", "data\\objects\\atlas.csv", "Atlas", true},
        {"", "data\\objects\\atlas.csv", "Atlas AS7-D-HT", false},
        {"", "data\\objects\\madcat.csv", "Mad Cat Prime", true},
        {"mw5_mechs", "data/objects/mw5_atlas.csv", "Atlas Stock", true},
    };
}

TEST_CASE("inventory_restore/chassis stem ignores separators, case and extension") {
    CHECK(ir::chassisStem("data/objects/Atlas.csv") == "atlas");
    CHECK(ir::chassisStem("DATA\\OBJECTS\\ATLAS.CSV") == "atlas");
    CHECK(ir::chassisStem("atlas") == "atlas");
    CHECK(ir::sameChassis("data/objects/atlas.csv", "data\\objects\\Atlas.csv"));
    CHECK_FALSE(ir::sameChassis("", ""));
    CHECK_FALSE(ir::sameChassis("data/objects/atlas.csv", "data/objects/madcat.csv"));
}

TEST_CASE("inventory_restore/path spelling does not lose the mech") {
    const auto d = ir::decide({"data/objects/atlas.csv", std::string(""), "Atlas AS7-D-HT", false}, catalog());
    CHECK(d.kind == ir::Match::Exact);
    CHECK(d.index == 1);
}

TEST_CASE("inventory_restore/missing custom loadout falls back to the chassis stock loadout") {
    const auto d = ir::decide({"data/objects/atlas.csv", std::string(""), "My Sniper Atlas", false}, catalog());
    CHECK(d.kind == ir::Match::StockFallback);
    CHECK(d.index == 0);
}

TEST_CASE("inventory_restore/a custom variant that only matches a stock variant's name is a stock fallback, not exact (#43)") {
    // The saved custom "Atlas" (designer=false) is gone; the stock "Atlas" of the same chassis is what the player gets, and is reported.
    const auto d = ir::decide({"data/objects/atlas.csv", std::string(""), "Atlas", false}, catalog());
    CHECK(d.kind == ir::Match::StockFallback);
    CHECK(d.index == 0);
    const auto older = ir::decide({"data/objects/atlas.csv", std::string("some-removed-pack"), "Atlas", false}, catalog());
    CHECK(older.kind == ir::Match::StockFallback);
    const auto stock = ir::decide({"data/objects/atlas.csv", std::string(""), "Atlas", true}, catalog());
    CHECK(stock.kind == ir::Match::Exact);
}

TEST_CASE("inventory_restore/a pack spelling that differs still returns the stock loadout") {
    const auto d = ir::decide({"data/objects/madcat.csv", std::string("some-removed-pack"), "Gone Variant", false}, catalog());
    CHECK(d.kind == ir::Match::StockFallback);
    CHECK(d.index == 2);
}

TEST_CASE("inventory_restore/older entries without chassis or pack match by variant name") {
    const auto d = ir::decide({"", std::nullopt, "Mad Cat Prime", std::nullopt}, catalog());
    CHECK(d.kind == ir::Match::Exact);
    CHECK(d.index == 2);
}

TEST_CASE("inventory_restore/an unknown chassis is reported, not hidden") {
    const auto d = ir::decide({"data/objects/nosuch.csv", std::string(""), "Ghost", false}, catalog());
    CHECK(d.kind == ir::Match::Dropped);
    ir::Report r;
    r.dropped.push_back("Ghost (nosuch)");
    r.inventoryEntries = 1;
    CHECK(ir::needsNotice(r));
    CHECK(ir::noticeText(r).find("Ghost (nosuch)") != std::string::npos);
}

TEST_CASE("inventory_restore/notice names replaced mechs and flags an empty roster") {
    ir::Report ok;
    ok.inventoryEntries = 11;
    ok.loaded = 11;
    CHECK_FALSE(ir::needsNotice(ok));
    CHECK(ir::noticeText(ok).empty());
    ir::Report r = ok;
    r.replaced = {"A (atlas)", "B (madcat)"};
    CHECK(ir::noticeText(r).find("A (atlas), B (madcat)") != std::string::npos);
    ir::Report empty;
    empty.inventoryEntries = 11;
    CHECK(ir::needsNotice(empty));
    CHECK(ir::noticeText(empty).find("No mechs were restored") != std::string::npos);
}

TEST_CASE("inventory_restore/the Gulag 0.5.1 save names 11 inventory chassis, all restorable by stem") {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/tests/fixtures/saves/gulag_0_5_1_mc2_10.fit", std::ios::binary);
    REQUIRE(in);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    int inv = 0;
    for (size_t p = text.find("[Inventory"); p != std::string::npos; p = text.find("[Inventory", p + 1)) {
        const auto end = text.find("\r\n[", p + 1);
        const std::string block = text.substr(p, end - p);
        const auto c = block.find("Chassis = \"");
        REQUIRE(c != std::string::npos);
        const auto q = block.find('"', c + 11);
        const std::string chassis = block.substr(c + 11, q - c - 11);
        CHECK_FALSE(ir::chassisStem(chassis).empty());
        const auto v = block.find("Variant = \"");
        REQUIRE(v != std::string::npos);
        const auto vq = block.find('"', v + 11);
        const std::string variant = block.substr(v + 11, vq - v - 11);
        // a catalog holding only the stock loadout of this chassis still restores the mech
        const auto d = ir::decide({chassis, std::string(""), variant, false}, {{"", chassis, "Stock", true}});
        CHECK(d.kind != ir::Match::Dropped);
        ++inv;
    }
    CHECK(inv == 11);
}

// after_mc2_01 (Nov 29 save, Carver V campaign, mc2x-compat mounted, no @purchase-all in its rules): the 0.1.4 release dropped this Mad Cat MKIII
// ("matches no chassis in the catalog") because the compat-only chassis joined the catalog only under Purchase All, and the release dedupe
// moved madcatmkiii.csv from mc2x-compat into compat-core.
static ir::Saved madcatMkiiiRecord() {
    // [Inventory0] Chassis = "data/objects/madcatmkiii.csv", PurchasePack = "mc2x-compat", Variant = "Mad Cat MKIII Prime", Pilot = "pmwtwitch", Designer = TRUE
    return {"data/objects/madcatmkiii.csv", std::string("mc2x-compat"), "Mad Cat MKIII Prime", true};
}

TEST_CASE("inventory_restore/after_mc2_01 Mad Cat MKIII restores from the mc2x-compat pack") {
    const std::vector<ir::Candidate> cat = {{"", "data/objects/madcat.csv", "Mad Cat Prime", true},
                                            {"mc2x-compat", "data/objects/madcatmkiii.csv", "Mad Cat MKIII Prime", true}};
    const auto d = ir::decide(madcatMkiiiRecord(), cat);
    CHECK(d.kind == ir::Match::Exact);
    CHECK(d.index == 1);
}

TEST_CASE("inventory_restore/after_mc2_01 Mad Cat MKIII restores when the release moved it to compat-core") {
    const std::vector<ir::Candidate> cat = {{"", "data/objects/madcat.csv", "Mad Cat Prime", true},
                                            {"compat-core", "data/objects/madcatmkiii.csv", "Mad Cat MKIII Prime", true},
                                            {"compat-core", "data/objects/madcatmkiii.csv", "Mad Cat MKIII B", false}};
    const auto d = ir::decide(madcatMkiiiRecord(), cat);
    CHECK(d.kind == ir::Match::Exact);
    CHECK(d.index == 1);
    // A renamed loadout of the same chassis still keeps the mech on the compat-core stock loadout, never drops it.
    auto renamed = madcatMkiiiRecord();
    renamed.variant = "Gone Variant";
    const auto s = ir::decide(renamed, cat);
    CHECK(s.kind == ir::Match::StockFallback);
    CHECK(s.index == 1);
}

TEST_CASE("inventory_restore/old pack names resolve to the shared compat layer, others do not") {
    CHECK(ir::samePack("MC2X-Compat", "compat-core"));
    CHECK(ir::samePack("mco-compat", "compat-core"));
    CHECK(ir::samePack("compat-core", "mc2x-compat"));
    CHECK_FALSE(ir::samePack("mw5_mechs", "compat-core"));
    CHECK_FALSE(ir::samePack("", "compat-core"));
}

TEST_CASE("inventory_restore/a save asks the catalog for each chassis it names once") {
    const auto stems = ir::savedChassisStems({"data/objects/madcatmkiii.csv", "DATA\\OBJECTS\\MadCatMkIII.CSV", "data/objects/atlas.csv", ""});
    REQUIRE(stems.size() == 2);
    CHECK(stems[0] == "madcatmkiii");
    CHECK(stems[1] == "atlas");
}
