// Trigger paths: code/inventory_restore.h, code/logisticsdata_save.cpp, code/mechbayscreen.cpp.
// A saved inventory mech comes back on the current catalog or is reported; it is never lost silently (Gulag 0.5.1 save, 11 mechs).
#include "doctest.h"
#include "career_home.h"
#include "career_archive.h"
#include "inventory_restore.h"
#include "test_repo_root.h"
#include <fstream>
#include <set>
#include <sstream>
#include "logistics_save_version.h"
#include "package_chassis.h"
#include <expected>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <ranges>
#include <utility>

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

TEST_CASE("inventory_restore/a pilot with no roster entry is named in the notice (1241)") {
    ir::Report r;
    CHECK(!ir::needsNotice(r));
    r.pilots.push_back("Gone Pilot");
    CHECK(ir::needsNotice(r));
    CHECK(ir::noticeText(r).find("Gone Pilot") != std::string::npos);
    CHECK(ir::rulesSwitchNotice("Parts changed.", true, ir::noticeText(r)).find("Gone Pilot") != std::string::npos);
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

TEST_CASE("inventory_restore/a rules switch keeps the load's notice of a dropped mech (1189 A1)") {
    ir::Report r;
    r.dropped.push_back("Ghost (nosuch)");
    r.inventoryEntries = 2;
    r.loaded = 1;
    const std::string restored = ir::noticeText(r);
    const std::string none = ir::rulesSwitchNotice("Rules changed. Every mech still fits its loadout.", false, restored);
    CHECK(none.find("Ghost (nosuch)") != std::string::npos);
    CHECK(none.find("still fits") == std::string::npos);
    const std::string parts = ir::rulesSwitchNotice("Rules changed. 1 part(s) no longer fit or exist and were removed (PPC).", true, restored);
    CHECK(parts.find("(PPC).") != std::string::npos);
    CHECK(parts.find("Ghost (nosuch)") != std::string::npos);
    CHECK(ir::rulesSwitchNotice("Rules changed. Every mech still fits its loadout.", false, "") == "Rules changed. Every mech still fits its loadout.");
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/code/logisticsdata_save.cpp", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string src = ss.str(), body = src.substr(src.find("void LogisticsData::noteRulesSwitch()"));
    CHECK(body.find("std::exchange( loadNotice") < body.find("for ( const LayoutNote&"));   // taken before the parts line overwrites it
    CHECK(body.find("rulesSwitchNotice(") < body.find("MC2_LOG"));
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

TEST_CASE("inventory_restore/an owned mech of an uninstalled pack names that pack (1737)") {
    const auto installed = [](const std::string& p) { return p == "mw4_mechs"; };
    CHECK(ir::firstMissingPack({"mw4_mechs", "bt2018_mechs"}, installed) == "bt2018_mechs");
    CHECK(ir::firstMissingPack({"", "mc2x-compat", "mw4_mechs"}, installed).empty());
    CHECK(ir::firstMissingPack({}, installed).empty());
    CHECK(ir::firstMissingPack({"mw4_mechs#scratch"}, installed).empty());
}

TEST_CASE("inventory_restore/a save asks the catalog for each chassis it names once") {
    const auto stems = ir::savedChassisStems({"data/objects/madcatmkiii.csv", "DATA\\OBJECTS\\MadCatMkIII.CSV", "data/objects/atlas.csv", ""});
    REQUIRE(stems.size() == 2);
    CHECK(stems[0] == "madcatmkiii");
    CHECK(stems[1] == "atlas");
}

// Only engine services are doubled here. The generated includes are verbatim
// production code, including the VariantCount reader and every refusal branch.
// To run RED, retain this test and CMakeLists and restore the production files
// from origin/main; the optional new helper slices are empty on that revision.
namespace refused_campaign {
constexpr long CAMPAIGN_SAVE_FINISHED = -3;
constexpr long CAMPAIGN_SAVE_PACK_MISSING = -5;
std::string& missingPackName() { static std::string name; return name; }
std::string g_modId = "mw4_campaign";
namespace PlayerFrontEnd { std::string_view activeModId() { return g_modId; } }
constexpr long NO_ERR = 0, INVALID_FILE_NAME = -1, BAD_WRITE_ERR = -2;
std::vector<std::string> messages;
template<class... Args>
void log(std::format_string<Args...> fmt, Args&&... args) {
    messages.push_back(std::format(fmt, std::forward<Args>(args)...));
}
#define MC2_LOG(domain, level, ...) log(__VA_ARGS__)

struct LogisticsOneButtonDialog {   // the rules-write refusal says so in a dialog (50f9e22547)
    static LogisticsOneButtonDialog* instance() { static LogisticsOneButtonDialog d; return &d; }
    void setText(const char*) {}
    void begin() {}
};

struct FitIniFile {
    std::map<std::string, std::map<std::string, std::string>> blocks;
    std::string current;
    int writes = 0;
    bool closeFailed = false, missionFails = false;
    // career::captureRaw reads the block as raw bytes; no case here has an unreadable [Career] block, so the body is empty.
    unsigned long getLength() const { return 0; }
    unsigned long getLogicalPosition() const { return 0; }
    long read(unsigned long, unsigned char*, long) { return 0; }
    long seekBlock(const char* name) {
        current = name;
        return blocks.contains(current) ? NO_ERR : INVALID_FILE_NAME;
    }
    long readIdString(std::string_view key, char* out, std::size_t size) {
        const auto& row = blocks.at(current);
        const auto it = row.find(std::string(key));
        if (it == row.end() || it->second.size() >= size) return INVALID_FILE_NAME;
        std::ranges::copy(it->second, out);
        out[it->second.size()] = 0;
        return NO_ERR;
    }
    long readIdLong(std::string_view name, long& out) {
        const std::string key(name);
        const auto block = blocks.find(current);
        if (block == blocks.end()) return INVALID_FILE_NAME;
        const auto value = block->second.find(key);
        if (value == block->second.end()) return INVALID_FILE_NAME;
        out = std::stol(value->second);
        return NO_ERR;
    }
    long readIdBoolean(std::string_view key, bool& out) {
        const auto block = blocks.find(current);
        if (block == blocks.end()) return INVALID_FILE_NAME;
        const auto value = block->second.find(std::string(key));
        if (value == block->second.end()) return INVALID_FILE_NAME;
        out = value->second == "1";
        return NO_ERR;
    }
    long create(const char*) { return NO_ERR; }
    long createWithCase(const char*) { return NO_ERR; }
    void writeBlock(const char*) { ++writes; }
    void close() {}
    bool writeFailed() const { return closeFailed; }
};
namespace objective_text {
std::optional<std::string> readPlain(FitIniFile& file, const char* key) {
    const auto block = file.blocks.find(file.current);
    if (block == file.blocks.end()) return std::nullopt;
    const auto value = block->second.find(key);
    return value == block->second.end() ? std::nullopt : std::optional(value->second);
}
}
namespace mc2purchase {
bool sameStem(std::string_view a, std::string_view b) { return ir::sameChassis(a, b); }
std::string chassisSource(std::string_view) { return {}; }
}
namespace mc2 {
namespace logistics_save = ::mc2::logistics_save;
namespace inventory_restore = ::mc2::inventory_restore;
namespace career = ::mc2::career;
namespace rules_switch {
struct State { std::string pendingSave; };
State& state() { static State value; return value; }
}
namespace fmt { const char* safe(const char* text) { return text; } }
namespace platform { bool RemovePath(const char*) { return true; } }
}

// The real registry snapshot/restore bodies run against these registry globals.
// This local API shape also lets the harness compile against pre-fix headers.
struct PackageChassisRegistrySnapshot {
    std::vector<mc2pkg::PackageChassis> chassis;
    uint64_t generation;
};
std::vector<mc2pkg::PackageChassis> g_chassis;
uint64_t g_generation = 0;
#include "refused_registry.inc"

// The real equipment snapshot/restore bodies run against these ADD-fill globals.
struct EquipmentAddFillRow {
    long ordinal = -1;
    std::string qualifiedId;
    bool operator==(const EquipmentAddFillRow&) const = default;
};
struct EquipmentRegistry {
    std::vector<std::string> ids;
};
struct EquipmentAddFillSnapshot {
    std::vector<EquipmentAddFillRow> rows;
    std::map<long, std::string> qualifiedIds;
    EquipmentRegistry registry;
    const char* (*uiTextHook)(long);
};
std::vector<EquipmentAddFillRow> g_addFillRows;
std::map<long, std::string> g_addFillQualifiedIds;
EquipmentRegistry g_equipmentRegistry;
const char* runningUiText(long) { return "running"; }
const char* saveUiText(long) { return "save"; }
const char* (*gEquipmentUiTextHook)(long) = nullptr;
#include "refused_equipment.inc"

struct MasterComponent {
    static inline int* masterList = nullptr;
    static inline long numComponents = 0, armActuatorID = 4, legActuatorID = 5;
    static inline long clanAntiMissileSystemID = 115, innerSphereAntiMissileSystemID = 106;
    static inline int freed = 0, saveWeapons = 99;
    static void freeMasterList() { masterList = nullptr; ++freed; }
};
bool equipmentAddPublishes() { return true; }   // the target package supplies equipment ADD rows
struct Chassis {
    const mc2pkg::PackageChassis* getPackage() const { return nullptr; }
};
struct Variant {
    std::string fileName;
    bool designer = true;
    Chassis chassis;
    const char* getFileName() const { return fileName.c_str(); }
    const char* getName() const { return "Stock"; }
    bool matchesKey(std::string_view key) const { return key == "Stock"; }   // as an ordinary variant name does
    bool isDesignerMech() const { return designer; }
    const Chassis* getChassis() const { return &chassis; }
    long save(FitIniFile& file, int) { file.writeBlock("Variant"); return NO_ERR; }
};
using VARIANT_LIST = std::vector<std::unique_ptr<Variant>>;
struct LayoutNote {};
struct Campaign {
    std::vector<int> roster{1, 2, 3}, inventory{11, 12, 13}, pilots{21, 22};
    long cbills = 12345;
    std::string mission = "mc2_07";
    bool operator==(const Campaign&) const = default;
};
struct LogisticsMissionInfo {
    bool finished = false;
    bool savedCampaignFinished() const { return finished; }
    struct Rules { bool archiveWhenFinished = false; } rules;   // the campaign file's key, stood in by a file block
    const Rules& linear() const { return rules; }
    int loads = 0;   // the live object counts the loads it ran; a refused file must never reach it
    std::string contract;   // the map the loaded file left in the home slot
    bool contractIs(const std::string& mission) const { return contract == mission; }
    std::expected<void, long> load(FitIniFile& file, const mc2::career::HomeSlot& = {}) {
        ++loads;
        finished = file.blocks.contains("Completed");
        rules.archiveWhenFinished = file.blocks.contains("ArchiveKey");
        if (file.missionFails) return std::unexpected(INVALID_FILE_NAME);
        return {};
    }
};

// The double of savedPurchaseAll (readFit + the campaign mods): the file's PurchaseAll key.
bool savedPurchaseAll(FitIniFile& file) {
    long on = 0;
    file.seekBlock("GameRules");
    file.readIdLong("PurchaseAll", on);
    return on != 0;
}

struct LogisticsData {
    static inline LogisticsData* instance = nullptr;
    static inline int probes = 0;
    static inline bool publishedPurchaseAll = false;   // the running rules; load() publishes only behind the slice under test
    static inline bool kitMounted = true, lastBuildPurchaseAll = false;
    ir::CatalogBuild catalogBuild;
    std::optional<bool> savePurchaseAll;
    Campaign campaign;
    std::vector<int> pilots{21, 22}, inventory{11, 12, 13}, hiredPilots;
    VARIANT_LIST variants;
    std::vector<std::string> savedChassisWanted{"oldchassis"};
    std::string campaignSoldKey; std::set<std::string> campaignSoldStems;   // the campaign-sells cache load() clears
    std::unique_ptr<LogisticsMissionInfo> missionInfo = std::make_unique<LogisticsMissionInfo>();
    bool campaignChosen = false;
    std::optional<int> careerTrip;   // only reset() is read: the real one holds the company's trip
    bool m_phaseBComplete = true, pendingCatalog = false;
    int rebuilds = 0, commits = 0, currentRules = 1, writtenRules = 0;
    LogisticsData() { instance = this; addVariant("stock"); }
    // As in production, destruction does not assign instance. RestoreInstance
    // must restore the live object explicitly before the probe is destroyed.
    void addVariant(std::string stem, bool designer = true) {
        variants.push_back(std::make_unique<Variant>(Variant{std::move(stem), designer, {}}));
    }
    void initComponents() {
        ++probes;
        if (MasterComponent::masterList) return;
        // As in initComponents: loading the table runs the ADD pass and the registry rebuild.
        MasterComponent::numComponents = 255;
        MasterComponent::masterList = &MasterComponent::saveWeapons;
        g_addFillRows = {{200, "save:laser"}};
        g_addFillQualifiedIds = {{200, "save:laser"}};
        g_equipmentRegistry.ids = {"save:laser"};
        gEquipmentUiTextHook = saveUiText;
    }
    void initVariants() {
        variants.clear();
        addVariant("stock");
        // Stock campaign, MC2_ACTIVE_MOD empty: Purchase All or a saved
        // name admits a compat-kit chassis. No pack supplies nosuchmech.
        const bool all = lastBuildPurchaseAll = savePurchaseAll.value_or(publishedPurchaseAll);
        const bool owned = std::ranges::find(savedChassisWanted, "kitmech") != savedChassisWanted.end();
        catalogBuild = {.purchaseAll = all, .addedByPurchaseAll = kitMounted && all && !owned, .leftOut = kitMounted && !all && !owned};
        if (kitMounted && (all || owned))
            addVariant("kitmech");
        g_chassis.clear();
        mc2pkg::PackageChassis package;
        package.chassisId = "save:kitmech";
        package.layoutRev = 9;
        g_chassis.push_back(package);
        g_generation = 20;
    }
    void ensureMechBayDataLoaded(const char*) {
        if (pendingCatalog) { initVariants(); pendingCatalog = false; m_phaseBComplete = true; }
    }
    void reloadForModLayers() {
        ++rebuilds;
        campaign.roster.clear(); campaign.inventory.clear(); campaign.pilots.clear();
        campaign.cbills = 0; campaign.mission = "mc2_01";
        inventory.clear(); pilots.clear();
        initVariants();
    }
    std::expected<void, long> validateCampaignSave(FitIniFile&);
    std::expected<void, long> readSavedVariant(FitIniFile& file, VARIANT_LIST& out, std::vector<LayoutNote>&) {
        CHECK(instance == this);
        auto chassis = objective_text::readPlain(file, "Chassis");
        if (!chassis) chassis = objective_text::readPlain(file, "LayoutChassis");
        if (!chassis || !objective_text::readPlain(file, "VariantName")) return std::unexpected(INVALID_FILE_NAME);
        if (std::ranges::none_of(variants, [&](const auto& v) { return ir::sameChassis(v->fileName, *chassis); }))
            return std::unexpected(INVALID_FILE_NAME);
        long part = 0, cell = 0;
        file.readIdLong("Component", part);
        file.readIdLong("Cell", cell);
        if (part == 200 && !g_addFillQualifiedIds.contains(part)) return std::unexpected(INVALID_FILE_NAME);   // only the target package's ADD pass knows it
        if (part == 9999 || cell < 0) return std::unexpected(INVALID_FILE_NAME);
        out.push_back(std::make_unique<Variant>(Variant{*chassis, false, {}}));
        return {};
    }
    std::expected<void, long> readSavedVariants(FitIniFile&, VARIANT_LIST&, std::vector<LayoutNote>&);
    std::string firstUnrestorableMech(FitIniFile&, const VARIANT_LIST&);
    std::expected<void, long> preflightModCampaignSave(FitIniFile&);
    std::expected<void, long> load(FitIniFile&);
    void setRules(int value) { currentRules = value; }
    long save(FitIniFile& file) {
#include "refused_save.inc"
        writtenRules = currentRules;
        file.writeBlock("Version");
        return NO_ERR;
    }
};
// The tail of the real validateCampaignSave: the roster counts, then the save's campaign loaded into a throwaway mission info.
std::expected<void, long> LogisticsData::validateCampaignSave(FitIniFile& file) {
#include "refused_validate.inc"
#include "refused_names.inc"
#include "refused_reader.inc"
#include "refused_preflight.inc"
std::expected<void, long> LogisticsData::load(FitIniFile& file) {
    mc2::career::State restoredCareer;
#include "refused_load.inc"
    ++commits;
    return {};
}

struct Fixture {
    LogisticsData live;
    Fixture() {
        LogisticsData::probes = 0;
        LogisticsData::publishedPurchaseAll = false;
        LogisticsData::kitMounted = true;
        MasterComponent::masterList = nullptr;
        MasterComponent::numComponents = 0;
        MasterComponent::freed = 0;
        messages.clear();
        mc2::rules_switch::state() = {};
        mc2pkg::PackageChassis package;
        package.chassisId = "running:mech";
        package.layoutRev = 7;
        g_chassis = {package};
        g_generation = 10;
        g_addFillRows = {{100, "running:laser"}};
        g_addFillQualifiedIds = {{100, "running:laser"}};
        g_equipmentRegistry.ids = {"running:laser"};
        gEquipmentUiTextHook = runningUiText;
    }
    ~Fixture() { LogisticsData::instance = nullptr; MasterComponent::masterList = nullptr; }
};
FitIniFile saved(std::string chassis, bool custom = true) {
    FitIniFile file;
    file.blocks["General"] = {{"InventoryCount", "1"}, {"VariantCount", custom ? "1" : "0"}};
    file.blocks["Inventory0"] = {{"Chassis", chassis}};
    if (custom) file.blocks["Variant0"] = {{"Chassis", chassis}, {"VariantName", "Custom"}};
    return file;
}

TEST_CASE("MW4: a retry save is resumable, a completed company stays archived") {
    Fixture f;
    auto file = saved("stock", false);
    CHECK(f.live.validateCampaignSave(file).has_value());
    file.blocks["Completed"] = {};
    CHECK(f.live.validateCampaignSave(file) == std::unexpected(CAMPAIGN_SAVE_FINISHED));
    CHECK(f.live.commits == 0);
}

TEST_CASE("2239: ArchiveWhenFinished refuses a finished save outside mw4_campaign, an appended group still opens") {
    Fixture f;
    g_modId = "other_campaign";
    auto file = saved("stock", false);
    file.blocks["Completed"] = {};
    CHECK(f.live.validateCampaignSave(file).has_value());   // no key, no archive
    file.blocks["ArchiveKey"] = {};
    CHECK(f.live.validateCampaignSave(file) == std::unexpected(CAMPAIGN_SAVE_FINISHED));
    file.blocks.erase("Completed");   // a group was appended: the save is no longer at its end
    CHECK(f.live.validateCampaignSave(file).has_value());
    g_modId = "mw4_campaign";
}

TEST_CASE("refused campaign: a save owning a mech of an uninstalled pack is refused before any change (1737)") {
    Fixture f;
    auto file = saved("stock", false);
    CHECK(f.live.validateCampaignSave(file).has_value());
    file.blocks["Inventory0"]["PurchasePack"] = "nosuchpack1737";
    CHECK(f.live.validateCampaignSave(file) == std::unexpected(CAMPAIGN_SAVE_PACK_MISSING));
    CHECK(missingPackName() == "nosuchpack1737");
    CHECK(f.live.commits == 0);
}

TEST_CASE("refused campaign: missing chassis variant preserves every campaign field") {
    Fixture f;
    auto file = saved("nosuchmech");
    const auto before = f.live.campaign;
    CHECK_FALSE(f.live.load(file).has_value());
    CHECK(f.live.rebuilds == 0);
    CHECK(f.live.commits == 0);
    CHECK(f.live.campaign == before);
    CHECK(f.live.inventory == before.inventory);
    CHECK(f.live.pilots == before.pilots);
    CHECK(f.live.savedChassisWanted == std::vector<std::string>{"oldchassis"});
    CHECK(LogisticsData::instance == &f.live);
}

TEST_CASE("refused campaign: invalid variants are refused before any rebuild") {
    Fixture f;
    auto file = saved("kitmech");
    SUBCASE("kit chassis with unknown part") { file.blocks["Variant0"]["Component"] = "9999"; }
    SUBCASE("inventory missing and stock variant with unknown part") {
        file.blocks["Inventory0"]["Chassis"] = "nosuchmech";
        file.blocks["Variant0"]["Chassis"] = "stock";
        file.blocks["Variant0"]["Component"] = "9999";
    }
    SUBCASE("variant name missing") { file.blocks["Variant0"].erase("VariantName"); }
    SUBCASE("bad component cell") { file.blocks["Variant0"]["Cell"] = "-1"; }
    SUBCASE("later variant is corrupt") {
        file.blocks["General"]["VariantCount"] = "2";
        file.blocks["Variant1"] = {{"Chassis", "stock"}, {"VariantName", "Broken"}, {"Component", "9999"}};
    }
    SUBCASE("missing variant block") { file.blocks.erase("Variant0"); }
    SUBCASE("count past cap") { file.blocks["General"]["VariantCount"] = "4097"; }
    const auto before = f.live.campaign;
    CHECK_FALSE(f.live.load(file).has_value());
    CHECK(f.live.rebuilds == 0);
    CHECK(f.live.campaign == before);
    CHECK(f.live.savedChassisWanted == std::vector<std::string>{"oldchassis"});
}

TEST_CASE("refused campaign: an owned mech the catalog cannot give back refuses the load before any commit (1737)") {
    namespace fs = std::filesystem;
    Fixture f;
    auto file = saved("nosuchmech", false);
    std::string expected = "'Mech  (nosuchmech)";
    SUBCASE("no PurchasePack") {}
    SUBCASE("a compat pack") { file.blocks["Inventory0"]["PurchasePack"] = "mc2x-compat"; }
    SUBCASE("an installed pack folder whose chassis data is gone") {
        file.blocks["Inventory0"]["PurchasePack"] = "gonepack1737#scratch";
        expected = "gonepack1737";
        fs::create_directories("mods/gonepack1737");
    }
    SUBCASE("a missing chassis whose variant name matches another installed chassis") {
        file.blocks["Inventory0"] = {{"Chassis", "gone"}, {"Variant", "Stock"}};
        expected = "'Mech Stock (gone)";
    }
    SUBCASE("an entry that names a variant and no chassis") {
        file.blocks["Inventory0"] = {{"Variant", "Ghost"}};
        expected = "'Mech Ghost (unknown chassis)";
    }
    const auto before = f.live.campaign;
    CHECK(f.live.load(file) == std::unexpected(CAMPAIGN_SAVE_PACK_MISSING));
    CHECK(missingPackName() == expected);
    CHECK(f.live.rebuilds == 0);   // refused before the live campaign is rebuilt
    CHECK(f.live.campaign == before);
    CHECK(f.live.inventory == before.inventory);
    CHECK(f.live.pilots == before.pilots);
    CHECK(f.live.commits == 0);
    CHECK(f.live.savedChassisWanted == std::vector<std::string>{"oldchassis"});
    CHECK(LogisticsData::instance == &f.live);
    std::error_code ec;
    fs::remove_all("mods/gonepack1737", ec);
    fs::remove("mods", ec);   // only if it is empty
}

TEST_CASE("refused campaign: the probe sees the catalog the reset leaves, not the live one (1737)") {
    Fixture f;
    f.live.addVariant("kitmech", false);   // a player variant of the running campaign: resetCampaignRoster removes it
    auto file = saved("kitmech", false);
    file.blocks["Inventory0"]["Variant"] = "Stock";
    SUBCASE("a current custom variant alone is no restore") {
        const auto before = f.live.campaign;
        CHECK(f.live.load(file) == std::unexpected(CAMPAIGN_SAVE_PACK_MISSING));
        CHECK(f.live.commits == 0);
        CHECK(f.live.campaign == before);
    }
    SUBCASE("the save's own variants bring it back") {
        file = saved("kitmech");
        file.blocks["Inventory0"]["Variant"] = "Stock";
        CHECK(f.live.load(file).has_value());
        CHECK(f.live.commits == 1);
    }
    SUBCASE("a designer variant is kept by the reset") {
        f.live.variants.back()->designer = true;
        CHECK(f.live.load(file).has_value());
        CHECK(f.live.commits == 1);
    }
}

TEST_CASE("refused campaign: existing and pending catalogs need no probe") {
    Fixture f;
    auto file = saved("stock");
    SUBCASE("complete catalog") {}
    SUBCASE("pending catalog sees saved compat names before construction") {
        file = saved("kitmech");
        f.live.pendingCatalog = true;
        f.live.m_phaseBComplete = false;
    }
    REQUIRE(f.live.load(file).has_value());
    CHECK(f.live.rebuilds == 0);
    CHECK(LogisticsData::probes == 0);
}

// 1004: the catalog of a load has the shop of the save, not that of the rules in force when it was built.
TEST_CASE("refused campaign: a save with another Purchase All rebuilds the catalog once") {
    Fixture f;
    const auto kitOffered = [&] { return std::ranges::any_of(f.live.variants, [](const auto& v) { return v->fileName == "kitmech"; }); };
    auto file = saved("stock");
    SUBCASE("on in the save, off when the catalog was built") {
        f.live.initVariants();
        REQUIRE_FALSE(kitOffered());
        file.blocks["GameRules"] = {{"PurchaseAll", "1"}};
        REQUIRE(f.live.load(file).has_value());
        CHECK(f.live.rebuilds == 1);
        CHECK(kitOffered());
        CHECK(f.live.catalogBuild.purchaseAll);
    }
    SUBCASE("off in the save, on when the catalog was built") {
        LogisticsData::publishedPurchaseAll = true;
        f.live.initVariants();
        REQUIRE(kitOffered());
        REQUIRE(f.live.load(file).has_value());
        CHECK(f.live.rebuilds == 1);
        CHECK_FALSE(kitOffered());
    }
    CHECK_FALSE(f.live.savePurchaseAll.has_value());   // after the load the published rules answer
    LogisticsData::publishedPurchaseAll = f.live.catalogBuild.purchaseAll;
    REQUIRE(f.live.load(file).has_value());
    CHECK(f.live.rebuilds == 1);   // the same save again: nothing to build
}

TEST_CASE("refused campaign: no second catalog when the shop would be the same") {
    Fixture f;
    auto file = saved("stock");
    SUBCASE("the same answer") { f.live.initVariants(); }
    SUBCASE("another answer, but no kit is mounted") {
        LogisticsData::kitMounted = false;
        f.live.initVariants();
        file.blocks["GameRules"] = {{"PurchaseAll", "1"}};
    }
    SUBCASE("the catalog is still to be built: it is built with the save's answer") {
        f.live.pendingCatalog = true;
        f.live.m_phaseBComplete = false;
        file.blocks["GameRules"] = {{"PurchaseAll", "1"}};
    }
    REQUIRE(f.live.load(file).has_value());
    CHECK(f.live.rebuilds == 0);
}

TEST_CASE("refused campaign: a refused save with another Purchase All leaves catalog, answer and rules") {
    Fixture f;
    f.live.initVariants();
    auto file = saved("stock");
    file.blocks["GameRules"] = {{"PurchaseAll", "1"}};
    file.blocks["Variant0"]["Component"] = "9999";
    const auto before = f.live.campaign;
    CHECK_FALSE(f.live.load(file).has_value());
    CHECK(f.live.rebuilds == 0);
    CHECK(f.live.commits == 0);
    CHECK(f.live.campaign == before);
    CHECK_FALSE(f.live.savePurchaseAll.has_value());
    CHECK_FALSE(f.live.catalogBuild.purchaseAll);
    CHECK_FALSE(LogisticsData::publishedPurchaseAll);
}

TEST_CASE("refused campaign: the preflight builds with the save's Purchase All") {
    Fixture f;
    f.live.initVariants();
    auto file = saved("stock");
    file.blocks["GameRules"] = {{"PurchaseAll", "1"}};
    REQUIRE(f.live.preflightModCampaignSave(file).has_value());
    CHECK(LogisticsData::lastBuildPurchaseAll);   // the probe's build, not the running catalog
    CHECK(LogisticsData::instance == &f.live);
    CHECK_FALSE(f.live.catalogBuild.purchaseAll);
}

TEST_CASE("refused campaign: eager catalog also rebuilds for a valid compat save") {
    Fixture f;
    f.live.m_phaseBComplete = false; // MC2_SMART_LOAD=0
    auto file = saved("kitmech");
    f.live.careerTrip = 1;
    REQUIRE(f.live.load(file).has_value());
    CHECK(f.live.rebuilds == 1);
    CHECK(LogisticsData::probes == 1);
    CHECK(f.live.campaignChosen);   // the file's own campaign is the chosen one, and the trip of the company that was running is gone
    CHECK_FALSE(f.live.careerTrip.has_value());
}

TEST_CASE("refused campaign: unchanged catalog and mission refusals restore saved names") {
    Fixture f;
    auto file = saved("stock");
    SUBCASE("variant refusal") { file.blocks["Variant0"]["Component"] = "9999"; }
    SUBCASE("mission refusal") { file.missionFails = true; }
    f.live.careerTrip = 1;
    const auto before = f.live.campaign;
    CHECK_FALSE(f.live.load(file).has_value());
    CHECK(f.live.savedChassisWanted == std::vector<std::string>{"oldchassis"});
    CHECK(f.live.campaign == before);
    CHECK(f.live.rebuilds == 0);
    CHECK(LogisticsData::probes == 0);
    CHECK_FALSE(f.live.campaignChosen);   // a refused load leaves the running company, its chosen campaign and its trip as they are
    CHECK(f.live.careerTrip.has_value());
}

// A save of a removed mod's campaign: its campaign file is gone, so LogisticsMissionInfo::load refuses it. That refusal must come
// before the rebuild and before the live mission info is loaded, also when no saved variant needs the probe catalog.
TEST_CASE("refused campaign: a campaign file that cannot load is refused before any rebuild") {
    Fixture f;
    auto file = saved("nosuchmech", false);
    SUBCASE("missing chassis, no saved variants") {}
    SUBCASE("missing chassis, saved variants the probe accepts") { file = saved("kitmech"); }
    SUBCASE("catalog has every chassis") { file = saved("stock"); }
    file.missionFails = true;
    const auto before = f.live.campaign;
    CHECK_FALSE(f.live.load(file).has_value());
    CHECK(f.live.rebuilds == 0);
    CHECK(f.live.commits == 0);
    CHECK(f.live.missionInfo->loads == 0);
    CHECK(f.live.campaign == before);
    CHECK(f.live.inventory == before.inventory);
    CHECK(f.live.pilots == before.pilots);
    CHECK(f.live.savedChassisWanted == std::vector<std::string>{"oldchassis"});
    CHECK(LogisticsData::instance == &f.live);
}

TEST_CASE("refused campaign: preflight refuses a campaign file that cannot load") {
    Fixture f;
    auto file = saved("stock", false);
    SUBCASE("no saved variants") {}
    SUBCASE("saved variants") { file = saved("kitmech"); }
    file.missionFails = true;
    const auto before = f.live.campaign;
    CHECK_FALSE(f.live.preflightModCampaignSave(file).has_value());
    CHECK(f.live.campaign == before);
    CHECK(LogisticsData::instance == &f.live);
    CHECK(g_addFillRows == std::vector<EquipmentAddFillRow>{{100, "running:laser"}});
}

TEST_CASE("refused campaign: pending catalog refusal restores saved names without rebuilding") {
    Fixture f;
    f.live.pendingCatalog = true;
    f.live.m_phaseBComplete = false;
    auto file = saved("kitmech");
    file.blocks["Variant0"]["Component"] = "9999";
    const auto before = f.live.campaign;
    CHECK_FALSE(f.live.load(file).has_value());
    CHECK_FALSE(f.live.pendingCatalog);
    CHECK(f.live.savedChassisWanted == std::vector<std::string>{"oldchassis"});
    CHECK(f.live.campaign == before);
    CHECK(f.live.inventory == before.inventory);
    CHECK(f.live.pilots == before.pilots);
    CHECK(f.live.rebuilds == 0);
    CHECK(f.live.commits == 0);
    CHECK(LogisticsData::probes == 0);
    CHECK(LogisticsData::instance == &f.live);
}

TEST_CASE("refused campaign: preflight admits compat names and restores singleton") {
    Fixture f;
    auto file = saved("kitmech");
    SUBCASE("ordinary chassis key") {}
    SUBCASE("custom variant owns compat chassis without an inventory mech") {
        file.blocks["General"]["InventoryCount"] = "0";
        file.blocks.erase("Inventory0");
    }
    SUBCASE("layout-revised chassis key") {
        file.blocks["Variant0"].erase("Chassis");
        file.blocks["Variant0"]["LayoutChassis"] = "kitmech";
        file.blocks["General"]["InventoryCount"] = "0";
    }
    const auto before = f.live.campaign;
    REQUIRE(f.live.preflightModCampaignSave(file).has_value());
    CHECK(LogisticsData::instance == &f.live);
    CHECK(f.live.campaign == before);
    CHECK(MasterComponent::masterList == &MasterComponent::saveWeapons);
    CHECK(MasterComponent::freed == 0);
    REQUIRE(g_chassis.size() == 1);
    CHECK(g_chassis.front().chassisId == "save:kitmech");
    CHECK(g_generation == 20);
    CHECK(g_addFillRows == std::vector<EquipmentAddFillRow>{{200, "save:laser"}});
}

TEST_CASE("cross-mod preflight (1728): a variant using only the target package's ADD weapon passes a stale weapon table") {
    Fixture f;
    int runningWeapons = 42;
    MasterComponent::masterList = &runningWeapons;
    MasterComponent::numComponents = 101;
    auto file = saved("stock");
    file.blocks["Variant0"]["Component"] = "200";
    REQUIRE(f.live.preflightModCampaignSave(file).has_value());
    CHECK(MasterComponent::masterList == &runningWeapons);
    CHECK(MasterComponent::numComponents == 101);
}

TEST_CASE("refused campaign: refused preflight restores weapons, equipment ADD rows and package layout registry") {
    Fixture f;
    int runningWeapons = 42;
    SUBCASE("weapon table was empty after a mission") {}
    SUBCASE("existing weapon table must not be freed") { MasterComponent::masterList = &runningWeapons; }
    auto* beforeWeapons = MasterComponent::masterList;
    auto file = saved("nosuchmech");
    CHECK_FALSE(f.live.preflightModCampaignSave(file).has_value());
    CHECK(LogisticsData::instance == &f.live);
    CHECK(MasterComponent::masterList == beforeWeapons);
    CHECK(MasterComponent::freed == 1);   // only the probe's own table
    CHECK(MasterComponent::numComponents == 0);
    REQUIRE(g_chassis.size() == 1);
    CHECK(g_chassis.front().chassisId == "running:mech");
    CHECK(g_chassis.front().layoutRev == 7);
    CHECK(g_generation == 10);
    // updateAvailability appends g_addFillRows to the running catalog: the refused save's rows must not reach it.
    CHECK(g_addFillRows == std::vector<EquipmentAddFillRow>{{100, "running:laser"}});
    CHECK(g_addFillQualifiedIds == std::map<long, std::string>{{100, "running:laser"}});
    CHECK(g_equipmentRegistry.ids == std::vector<std::string>{"running:laser"});
    CHECK(gEquipmentUiTextHook == &runningUiText);
}

TEST_CASE("refused campaign: save counts only custom variants before writing blocks") {
    Fixture f;
    long custom = mc2::logistics_save::kMaxSavedVariants;
    SUBCASE("cap accepted") {}
    SUBCASE("cap plus one refused") { ++custom; }
    SUBCASE("factory variants are not counted") {
        for (int i = 0; i < 5000; ++i) f.live.addVariant("stock");
        custom = 1;
    }
    for (long i = 0; i < custom; ++i) f.live.addVariant("stock", false);
    FitIniFile file;
    const auto rc = f.live.save(file);
    if (custom > mc2::logistics_save::kMaxSavedVariants) {
        CHECK(rc == BAD_WRITE_ERR);
        CHECK(file.writes == 0);
        REQUIRE_FALSE(messages.empty());
        CHECK(messages.back().find("4097 custom variants") != std::string::npos);
    } else {
        CHECK(rc == NO_ERR);
        CHECK(file.writes == custom + 1);
    }
}

TEST_CASE("refused campaign: MODS scratch save keeps new rules but live campaign keeps old rules") {
    Fixture f;
    const int before = 1, MAINMENU = 2;
    int status = 0;
    bool noticeOpen = false;
    const char* path = "rules-switch-test.fit";
    bool freeName = true;
    FitIniFile file;
    f.live.setRules(9);
    SUBCASE("successful scratch save awaiting load or refusal") {}
    SUBCASE("footer write refused") { file.closeFailed = true; }
    SUBCASE("no free scratch name") { freeName = false; }
#include "refused_rules.inc"
    CHECK(f.live.currentRules == before);
    if (freeName) CHECK(f.live.writtenRules == 9);
    if (!freeName) CHECK(noticeOpen);
    if (freeName && !file.closeFailed) {
        CHECK(status == MAINMENU);
        CHECK(mc2::rules_switch::state().pendingSave == path);
    } else {
        CHECK(status == 0);
        CHECK(mc2::rules_switch::state().pendingSave.empty());
    }
}
#undef MC2_LOG
} // namespace refused_campaign
