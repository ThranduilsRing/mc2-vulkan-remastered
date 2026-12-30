// Trigger: code/unit_display_name.h (resolve, readNameCell) and code/icon_registry.h (firstCell, fitCell,
// fitWidget, sheetServes, Registry::select: the order apply() draws by), with the mech-bay name and icon paths
// that call them. The fixtures under fixtures/unit_display are copied read-only from the MCO install
// (data/objects/ryoken.csv, compbas.csv, data/art/buildings.csv), from the stock buildings.csv (header row)
// and from data/defs/text/en_us/mc2res_legacy.fit; buildings.csv is the header and three mech rows.
#include "doctest.h"
#include "csvfile.h"
#include "unit_display_name.h"
#include "icon_registry.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string fixture(const char* name)
{
    const auto path = std::filesystem::path(MC2_TEST_FIXTURE_DIR) / "unit_display" / name;
    std::ifstream input(path);
    return std::string(std::istreambuf_iterator<char>(input), {});
}

// The cells of one CSV line, honoring the quotes the authoring sheets use.
std::vector<std::string> cells(const std::string& line)
{
    std::vector<std::string> out;
    std::string cell;
    bool quoted = false;
    for (size_t i = 0; i <= line.size(); ++i)
    {
        const char c = i < line.size() ? line[i] : ',';
        if (c == '"') { quoted = !quoted; continue; }
        if (c == ',' && !quoted) { out.push_back(cell); cell.clear(); continue; }
        cell += c;
    }
    return out;
}

// The cell after `label` in the first row that starts with it: what CSVFile hands the loader for that row.
std::string cellAfter(const std::string& csv, const std::string& label)
{
    std::istringstream lines(csv);
    for (std::string line; std::getline(lines, line);)
    {
        const auto row = cells(line);
        if (!row.empty() && row[0] == label) return row.size() > 1 ? row[1] : std::string();
    }
    return {};
}

// The string table's text for a legacy slot.
std::string slot(long id)
{
    const std::string table = fixture("string_table.fit");
    const auto key = table.find("key = \"legacy.mc2res." + std::to_string(id) + "\"");
    if (key == std::string::npos) return {};
    const auto text = table.find("text = \"", key) + 8;
    return table.substr(text, table.find('"', text) - text);
}

// What LogisticsChassis::getDisplayName asks the resolver, in its order.
std::string chassisName(long nameID, const std::string& freeText, const std::string& variant, const std::string& stem)
{
    return mc2::names::resolve(slot(nameID), freeText, variant, stem);
}

// What MasterComponent::initEXCEL and LogisticsComponent::init ask: the row's name slot, then its authored name.
std::string componentName(const std::string& row)
{
    const auto fields = cells(row);
    return mc2::names::resolve(slot(32000 + std::stol(fields[0])), fields[2], "", "");
}

// A sheet of cw x ch cells; each cell holds a mech-sized opaque block with a transparent margin.
std::vector<uint32_t> sheet(int cols, int rows, int cw, int ch)
{
    std::vector<uint32_t> pixels(static_cast<size_t>(cols) * cw * rows * ch, 0);
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < cols; ++c)
            for (int y = 6; y < ch - 6; ++y)
                for (int x = 5; x < cw - 5; ++x)
                    pixels[static_cast<size_t>(r * ch + y) * cols * cw + c * cw + x] = 0xff00ff00;
    return pixels;
}

// aObject's rect contract: move() is relative, resize() keeps the top-left, width()/height() are floats.
struct FakeWidget {
    float x = 0, y = 0, w = 0, h = 0;
    float width() const { return w; }
    float height() const { return h; }
    void move(float dx, float dy) { x += dx; y += dy; }
    void resize(long ww, long hh) { w = static_cast<float>(ww); h = static_cast<float>(hh); }
};

// Art as init() registers it: named icons with their source's rank, and a sheet of eight 25 x 30 cells.
// Ranks are LookupModPriority's: 0 the active mod, 1 its dependency, 999998 loose in the install, 1000000 stock.
struct Art {
    unit_icons::Registry registry;
    std::map<std::string, int> priority;
    Art() { registry.add("missing", 16, 16, std::vector<uint32_t>(256, 0xff202020)); }
    const unit_icons::Icon* icon(const std::string& key, int rank, int size = 64) {
        registry.add(key, size, size, std::vector<uint32_t>(static_cast<size_t>(size) * size, 0xff00ff00));
        priority[key] = rank;
        return registry.find(key);
    }
    const unit_icons::Icon* cell(const std::string& key, long index) {
        if (!registry.find(unit_icons::legacyKey(key, 0))) registry.sheet(key, sheet(8, 1, 25, 30), 200, 30, 25, 30);
        return registry.find(unit_icons::legacyKey(key, index));
    }
    // What apply() asks for one chassis: null is the placeholder it draws.
    const unit_icons::Icon* pick(const char* stem, const char* name, long index, const std::string& file,
                                 int dataRank, int sheetRank) {
        const unit_icons::Query query{stem, name, file, index, dataRank, sheetRank, {}};
        return registry.select(priority, query).icon;
    }
};
}

TEST_SUITE("unit display") {

TEST_CASE("unit display: the MCO Storm Crow row resolves to a real name at every step") {
    const std::string ryoken = fixture("ryoken.csv");
    const std::string nameID = cellAfter(ryoken, "DescIndex");
    REQUIRE(nameID == "32081");
    // The mod's slot is one the stock table never filled: this is the word the mech bay showed.
    CHECK_FALSE(mc2::names::usable(slot(std::stol(nameID))));
    CHECK(chassisName(std::stol(nameID), cellAfter(ryoken, "MechName"), cellAfter(ryoken, "VariantName"), "ryoken") == "Storm Crow");
    // No free-text name: the variant names the chassis; neither: the file does.
    CHECK(chassisName(std::stol(nameID), "", cellAfter(ryoken, "VariantName"), "ryoken") == "Storm Crow Prime");
    CHECK(chassisName(std::stol(nameID), "", "", "ryoken") == "ryoken");
}

TEST_CASE("unit display: a stock mech keeps its string-table name and a free-text NameID cell names the chassis") {
    std::istringstream rows(fixture("buildings.csv"));
    std::string mco, stock, freeText;
    for (std::string line; std::getline(rows, line);) {
        const auto row = cells(line);
        if (row.size() < 4 || row[3] != "MECH") continue;                    // the stock header row
        (line.rfind("RyokenCustom,", 0) == 0 ? freeText : row[1] == "4" ? stock : mco) = line;
    }
    REQUIRE(cells(stock).size() > 3);
    CHECK(slot(std::stol(cells(stock)[2])) == "Ryoken");
    CHECK(chassisName(std::stol(cells(stock)[2]), "Mad Dog", "Ryoken Prime", "ryoken") == "Ryoken");
    // MCO's row points the same chassis at its own slot; the free-text row carries a name, not a number.
    CHECK(cells(mco)[2] == "32081");
    CHECK(chassisName(0, cells(freeText)[2], "", "ryokencustom") == "Storm Crow Custom");
}

TEST_CASE("unit display: a mod weapon row falls back to its authored name, a stock row keeps its slot") {
    std::istringstream rows(fixture("compbas.csv"));
    for (std::string line; std::getline(rows, line);) {
        const std::string authored = cells(line)[2];
        if (cells(line)[0] == "1") CHECK(componentName(line) == "Fusion Engine");
        else {
            CHECK_FALSE(mc2::names::usable(slot(32128)));
            CHECK(componentName(line) == authored);
        }
    }
}

TEST_CASE("unit display: placeholders and missing markers are not names") {
    CHECK(mc2::names::usable("Storm Crow"));
    for (const char* text : {"", "undefined", "Undefined", " <missing-string:32081>", "NULL for ID: 0"})
        CHECK_FALSE(mc2::names::usable(text));
    CHECK(mc2::names::resolve("", "", "", "").empty());
}

TEST_CASE("unit display: encyclopedia vehicles keep distinct fallback names sharing a NameID and drop duplicates") {
    std::vector<std::string> seen;
    // Two valid vehicles with NameID 0 but different authored/fallback names, then a genuine duplicate.
    CHECK(mc2::names::firstDisplayName(seen, "Bulldog"));
    CHECK(mc2::names::firstDisplayName(seen, "Drillson"));
    CHECK_FALSE(mc2::names::firstDisplayName(seen, "bulldog"));
    CHECK_FALSE(mc2::names::firstDisplayName(seen, "undefined"));
}

TEST_CASE("unit icons: a sheet that reached the named path yields its first cell, one icon stays whole") {
    using unit_icons::firstCell;
    const std::pair<int, int> cell{25, 30}, whole{64, 64};
    CHECK(firstCell(100, 60, sheet(4, 2, 25, 30)) == cell);                 // the four-over-three strip the bay showed
    CHECK(firstCell(25, 60, sheet(1, 2, 25, 30)) == cell);                  // a two-row HUD strip
    CHECK(firstCell(64, 64, sheet(1, 1, 64, 64)) == whole);                 // MCO's own 64x64 icon, margins and all
    auto hollow = sheet(1, 1, 64, 64);
    for (uint32_t& p : hollow) p = 0;                                        // one mech in two pieces: still one icon
    for (int y = 0; y < 64; ++y) for (int x : {8, 20, 36, 50}) hollow[static_cast<size_t>(y) * 64 + x] = 0xff00ff00;
    CHECK(firstCell(64, 64, hollow) == whole);
}

TEST_CASE("unit icons: an icon of any source size maps inside the cell rect") {
    using unit_icons::fitCell;
    const std::array<int, 4> exact{0, 0, 25, 30}, square{0, 2, 25, 25}, strip{0, 12, 40, 24}, empty{0, 0, 10, 10};
    CHECK(fitCell(25, 30, 25, 30) == exact);
    CHECK(fitCell(25, 30, 64, 64) == square);
    CHECK(fitCell(40, 48, 100, 60) == strip);                               // a 4x2 strip, one cell high
    CHECK(fitCell(10, 10, 0, 0) == empty);
    for (const auto [cw, ch, iw, ih] : {std::array{25, 30, 64, 64}, std::array{40, 48, 16, 16}, std::array{96, 45, 300, 20}}) {
        const auto [x, y, w, h] = fitCell(cw, ch, iw, ih);
        CHECK(x >= 0);
        CHECK(y >= 0);
        CHECK(w > 0);
        CHECK(h > 0);
        CHECK(w <= cw);
        CHECK(h <= ch);
        CHECK(2 * x + w <= cw);
        CHECK(2 * y + h <= ch);
    }
}

TEST_CASE("unit icons: a sheet serves only the chassis the same source declares") {
    using unit_icons::sheetServes;
    CHECK(sheetServes(1000000, 1000000));   // base sheet, base chassis
    CHECK(sheetServes(999998, 999998));     // both loose in the install
    CHECK(sheetServes(5, 1000000));         // a mod's sheet may serve a base chassis
    CHECK(sheetServes(5, 5));               // a mod's sheet serves its own chassis
    CHECK(sheetServes(1000000, 999998));    // v0.4c: loose chassis CSV, sheet packed with the stock data
    CHECK_FALSE(sheetServes(1000000, 5));   // a mod chassis has no cell in a base sheet
    CHECK_FALSE(sheetServes(5, 6));         // nor in another mod's sheet: that index names another mech
}

TEST_CASE("unit icons: a mod mech's authored-name icon wins over the stock stem icon another source owns") {
    const std::string sheet = "data/art/mcui_gn_mechicons.tga";
    Art art;
    const auto* stockRyoken = art.icon("mech/ryoken", 999998);    // the install's loose icon for that stem
    const auto* stormCrow = art.icon("mech/storm crow", 0);       // MCO's own file
    const auto* cell = art.cell(sheet, 4);
    REQUIRE(stockRyoken != stormCrow);
    // MCO's data/objects/ryoken.csv is the Storm Crow: the stock Ryoken art is another mech's.
    CHECK(art.pick("ryoken", "storm crow", 4, sheet, 0, 1000000) == stormCrow);
    // A stock Ryoken keeps the install's icon.
    CHECK(art.pick("ryoken", "ryoken", 4, sheet, 999998, 1000000) == stockRyoken);
    CHECK(art.pick("ryoken", "ryoken", 4, sheet, 1000000, 1000000) == stockRyoken);
}

TEST_CASE("unit icons: a mod chassis sharing a stock stem gets no stock art, by the stem or by the HUD path") {
    const std::string sheet = "data/art/mc2x_mechicons.tga";
    // What apply() asks for a mod's data/objects/ryoken.csv (the Storm Crow): data rank 0, the stock sheet at
    // 1000000, HUD front art keyed by the stem.
    const unit_icons::Query stormCrow{"ryoken", "storm crow", sheet, 4, 0, 1000000, {"hud/front/ryoken"}};
    Art stock;
    const auto* stockIcon = stock.icon("mech/ryoken", 999998);           // the install's loose icon for that stem
    const auto* stockHud = stock.icon("hud/front/ryoken", 999998);
    stock.cell(sheet, 4);
    REQUIRE(stockIcon != nullptr);
    REQUIRE(stockHud != nullptr);
    // Only the stock stem icon and the stock HUD file exist: both are another mech's, the placeholder it is.
    CHECK(stock.registry.select(stock.priority, stormCrow).icon == nullptr);
    CHECK(stock.registry.select(stock.priority, stormCrow).hud == nullptr);
    // The mod's own HUD front art serves its chassis.
    Art mod;
    const auto* ownHud = mod.icon("hud/front/ryoken", 0);
    CHECK(mod.registry.select(mod.priority, stormCrow).icon == ownHud);
    // A stock Ryoken keeps the install's HUD art.
    const unit_icons::Query stockRyoken{"ryoken", "ryoken", sheet, 4, 999998, 1000000, {"hud/front/ryoken"}};
    CHECK(stock.registry.select(stock.priority, stockRyoken).icon == stockHud);
}

TEST_CASE("unit icons: a BT2018-style mod shows its one own icon or the placeholder, never another mech's cell") {
    const std::string sheet = "data/art/mc2x_mechicons.tga";
    Art art;
    const auto* cell = art.cell(sheet, 3);                        // the stock cell the copied CSV still names
    // One own icon (data/art/mechicons/bt2018_enforcer.png), authored "Enforcer MC2 Adaptation": the stem comes first.
    const auto* own = art.icon("mech/bt2018_enforcer", 0);
    art.icon("mech/enforcer mc2 adaptation", 0);
    CHECK(art.pick("bt2018_enforcer", "enforcer mc2 adaptation", 3, sheet, 0, 1000000) == own);
    // No own art: the placeholder, although the stock sheet has the cell the CSV names.
    CHECK(art.pick("bt2018_hunchback", "hunchback mc2 adaptation", 3, sheet, 0, 1000000) == nullptr);
    // Another mod's drop-in sheet (Exodus, MCO ship the stock path) is not this mod's layout either.
    CHECK(art.pick("bt2018_hunchback", "hunchback mc2 adaptation", 3, sheet, 0, 1) == nullptr);
    // A dependency's file that happens to carry the authored name is not the mod's art.
    Art borrowed;
    borrowed.icon("mech/hunchback mc2 adaptation", 1);
    borrowed.cell(sheet, 3);
    CHECK(borrowed.pick("bt2018_hunchback", "hunchback mc2 adaptation", 3, sheet, 0, 1000000) == nullptr);
    // The mod's own sheet does carry its chassis.
    CHECK(art.pick("bt2018_hunchback", "hunchback mc2 adaptation", 3, sheet, 0, 0) == cell);
    // A stock mech keeps its cell under the stock sheet, under a loose CSV, and under a mod's drop-in sheet.
    CHECK(art.pick("madcat", "mad cat", 3, sheet, 1000000, 1000000) == cell);
    CHECK(art.pick("madcat", "mad cat", 3, sheet, 999998, 1000000) == cell);
    CHECK(art.pick("madcat", "mad cat", 3, sheet, 1000000, 0) == cell);
}

TEST_CASE("unit icons: an unrelated sheet of a lower rank holds no precedence over a dependency chassis' own art") {
    const std::string sheet = "data/art/mc2x_mechicons.tga";
    constexpr int active = 0, dependency = 1;
    Art dep;
    const auto* cell = dep.cell(sheet, 3);
    const auto* own = dep.icon("mech/depmech", dependency);
    const unit_icons::Query query{"depmech", "depmech", sheet, 3, dependency, active, {}};
    REQUIRE(cell != own);
    CHECK(dep.registry.select(dep.priority, query).icon == own);
    CHECK(dep.registry.select(dep.priority, query).own);
    Art depHud;
    const auto* ownHud = depHud.icon("hud/front/depmech", dependency);
    depHud.cell(sheet, 3);
    const unit_icons::Query hudQuery{"depmech", "depmech", sheet, 3, dependency, active, {"hud/front/depmech"}};
    CHECK(depHud.registry.select(depHud.priority, hudQuery).icon == ownHud);
    CHECK(dep.pick("othermech", "othermech", 3, sheet, dependency, active) == nullptr);
}

TEST_CASE("unit icons: a dependency's chassis keeps its authored-name icon under the active mod's sheet of the stock "
          "path, the Exodus/MagicExpansion layering") {
    const std::string sheet = "data/art/mcui_gn_mechicons.tga";
    constexpr int active = 0, dependency = 1;
    const std::string name = unit_icons::canonical(cellAfter(fixture("ryoken.csv"), "MechName"));
    Art dep;
    const auto* cell = dep.cell(sheet, 4);
    const auto* stormCrow = dep.icon("mech/" + name, dependency);
    const unit_icons::Query query{"ryoken", name, sheet, 4, dependency, active,
                                  {"hud/front/ryoken", "hud/mcui_high7/front/ryoken", "hud/mcui_high8/front/ryoken"}};
    REQUIRE(cell != stormCrow);
    CHECK(dep.registry.select(dep.priority, query).icon == stormCrow);
    CHECK(dep.registry.select(dep.priority, query).own);
}

TEST_CASE("unit icons: a card authored for a larger box lands inside the page's slot") {
    using unit_icons::cardScale;
    using unit_icons::scaleCardChild;
    CHECK(cardScale(75, 64, 75, 64) == std::array<float, 2>{1.f, 1.f});    // stock card: nothing moves
    CHECK(cardScale(0, 64, 90, 80) == std::array<float, 2>{1.f, 1.f});
    // MCO's 90 x 80 box into the stock 75 x 64 slot: every child inside the slot, the art in proportion.
    const auto k = cardScale(75, 64, 90, 80);
    FakeWidget icon{3, 31, 40, 48}, pilot{51, 30, 33, 46}, link{1, 27, 84, 52}, name{4, 4, 220, 24};
    scaleCardChild(icon, 3, 31, k, true);
    scaleCardChild(pilot, 51, 30, k, true);
    scaleCardChild(link, 1, 27, k, true);
    scaleCardChild(name, 4, 4, k, false);
    CHECK(icon.w == 33);
    CHECK(icon.h == 38);
    CHECK(pilot.w == 28);
    CHECK(pilot.h == 37);
    CHECK(icon.x + icon.w <= 75);
    CHECK(pilot.x + pilot.w <= 75);
    CHECK(pilot.y + pilot.h <= 64);
    CHECK(link.x + link.w <= 75);
    CHECK(link.y + link.h <= 64);
    CHECK(name.w == 220);                                                    // text keeps its own size
    CHECK(name.x == doctest::Approx(4 * 75.f / 90));
    const FakeWidget same = [&] { FakeWidget w{3, 31, 25, 30}; scaleCardChild(w, 3, 31, cardScale(75, 64, 75, 64), true); return w; }();
    CHECK(same.x == 3);
    CHECK(same.y == 31);
    CHECK(same.w == 25);
    CHECK(same.h == 30);
}

TEST_CASE("unit icons: reassigning a cell's icon never moves the cell") {
    using unit_icons::fitCell;
    using unit_icons::fitWidget;
    // A 25 x 30 cell at (100, 200). 64 x 64 and 100 x 60 leave an odd padding whose float half is .5.
    FakeWidget widget{100, 200, 25, 30};
    for (int round = 0; round < 4; ++round)
        for (const auto [iw, ih] : {std::array{64, 64}, std::array{100, 60}, std::array{25, 30}, std::array{16, 16}}) {
            const std::array<int, 4> expected = fitCell(25, 30, iw, ih);
            fitWidget(widget, 25, 30, iw, ih);
            CHECK(widget.x == 100 + expected[0]);
            CHECK(widget.y == 200 + expected[1]);
            CHECK(widget.w == expected[2]);
            CHECK(widget.h == expected[3]);
        }
    CHECK(widget.y == 200 + fitCell(25, 30, 16, 16)[1]);
}

TEST_CASE("unit display: the master list's NameID cell reads as a slot or as free text through the real CSVFile") {
    const auto path = std::filesystem::path(MC2_TEST_FIXTURE_DIR) / "unit_display" / "buildings.csv";
    CSVFile master;
    REQUIRE(master.open(path.string().c_str()) == NO_ERR);
    // Row 1 is the header, rows 2..4 the mechs: the file's last row is its last mech, and the loader stops one
    // row later, where readString fails.
    long id = -1;
    REQUIRE(master.readLong(4, 3, id) == NO_ERR);
    CHECK(id == 0);
    char text[256] = "";
    mc2::names::readNameCell(master, 2, 3, id, text, sizeof(text));     // MCO's row: its own slot
    CHECK(id == 32081);
    CHECK(std::string(text).empty());
    mc2::names::readNameCell(master, 3, 3, id, text, sizeof(text));     // the stock row: the stock slot
    CHECK(id == 30915);
    CHECK(std::string(text).empty());
    id = 0;
    text[0] = 'x';
    mc2::names::readNameCell(master, 4, 3, id, text, sizeof(text));     // free text: the chassis' name
    CHECK(id == 0);
    CHECK(std::string(text) == "Storm Crow Custom");
    CHECK(mc2::names::resolve(slot(id), text, "", "ryokencustom") == "Storm Crow Custom");
    char type[256] = "";
    CHECK(master.readString(4, 4, type, sizeof(type)) == NO_ERR);        // the file's last row
    CHECK(std::string(type) == "MECH");
    CHECK(master.readString(5, 4, type, sizeof(type)) != NO_ERR);        // the loader's break, one row later
    mc2::names::readNameCell(master, 5, 3, id, text, sizeof(text));     // past the last row: nothing
    CHECK(id == 0);
    CHECK(std::string(text) == "Storm Crow Custom");
}

TEST_CASE("unit display: a paragraph in the name slot (MC2X Monster, slot 34212 shared with an ammunition description) yields to the authored name") {
    const std::string ammo = "This ammunition supplies the Clan heavy Ultra autocannon. Ultra autocannons increase the firing rate of conventional autocannons and place greater demands on ammunition stocks.";
    CHECK(mc2::names::resolve(ammo, "Monster", "Monster", "monster") == "Monster");
    CHECK(mc2::names::resolve(ammo, "", "", "") == ammo);                  // nothing else to show: keep the text
    CHECK(mc2::names::resolve("Atlas", "Monster", "", "") == "Atlas");      // a real slot still wins
}

TEST_CASE("unit display: a NameID cell is a slot only when the whole cell is one integer") {
    struct Ram : CSVFile {                                                  // a master list held in memory
        std::string held;                                                   // File::open borrows the buffer: it must outlive the reads
        long load(std::string text) {
            held = std::move(text);
            const auto result = File::open(held.data(), static_cast<int>(held.size()));
            return result == NO_ERR ? afterOpen() : result;
        }
    } master;
    // Column 3 of rows 2..5: a name starting with a digit, one starting with a sign, a slot, a negative slot.
    REQUIRE(master.load("File Name,Group ID,NameID,Type\n"
                        "3DCustom,22,3D Custom,MECH\n"
                        "Uziel,22,+Uziel,MECH\n"
                        "Ryoken,22,32081,MECH\n"
                        "Vulture,22,-7,VEHICLE\n") == NO_ERR);
    long id = -1;
    char text[256] = "";
    mc2::names::readNameCell(master, 2, 3, id, text, sizeof(text));
    CHECK(id == -1);                                                       // no slot was read
    CHECK(std::string(text) == "3D Custom");
    text[0] = 'x';
    mc2::names::readNameCell(master, 3, 3, id, text, sizeof(text));
    CHECK(id == -1);
    CHECK(std::string(text) == "+Uziel");
    text[0] = 'x';
    mc2::names::readNameCell(master, 4, 3, id, text, sizeof(text));     // a slot: the caller's text is left alone
    CHECK(id == 32081);
    CHECK(text[0] == 'x');
    mc2::names::readNameCell(master, 5, 3, id, text, sizeof(text));     // the file's last row
    CHECK(id == -7);
    Ram quoted;
    REQUIRE(quoted.load("Name,Type\n  \"Storm Crow Custom\"  ,MECH\n\"+32081\",VEHICLE\n") == NO_ERR);
    id = 0;
    mc2::names::readNameCell(quoted, 2, 1, id, text, sizeof(text));
    CHECK(id == 0);
    CHECK(std::string(text) == "Storm Crow Custom");
    mc2::names::readNameCell(quoted, 3, 1, id, text, sizeof(text));
    CHECK(id == 32081);
}

}

TEST_CASE("unit display: spaced splits a run-in capital suffix only") {
    using mc2::names::spaced;
    CHECK(spaced("UrbanMech") == "UrbanMech");
    CHECK(spaced("MarauderIIC") == "Marauder IIC");
    CHECK(spaced("ERPPC") == "ERPPC");
}

TEST_CASE("unit icons: storage, purchase and deployment take a vehicle's own cell, the cell its salvage row draws") {
    using namespace unit_icons;
    // Stock vehicle IconIndex values (mc2srcdata objects/*.fit General; no key: 0, a cell). Foot infantry is cell 24.
    struct Vehicle { const char* stem; long index; };
    constexpr Vehicle stock[] = {
        {"aerospotter", 5}, {"alacorn", 0}, {"ambulance", 5}, {"apc1", 1}, {"armoredcar", 2}, {"artillerypiece", 6},
        {"cargotruck", 5}, {"centipede", 3}, {"drillson", 4}, {"dunebuggy", 5}, {"forklift", 5}, {"fueltruck", 5},
        {"harasser", 7}, {"heavyapc", 5}, {"hellcat2", 0}, {"hetzer", 11}, {"hunter", 12}, {"jeep", 5},
        {"lrmcarrier", 14}, {"minelayer", 15}, {"mobilehq", 2}, {"mog1", 5}, {"motorcycle", 5}, {"ordnancetruck", 5},
        {"partisan", 17}, {"repairtruck", 19}, {"scout", 20}, {"shilone", 0}, {"swarmlrmc", 14}, {"tankk", 5},
        {"truck", 5}, {"vedette", 23}};
    constexpr long kInfantryCell = 24;
    for (int width : {640, 800, 1024}) {
        // The salvage row (VehicleIcon::init) blits hudSheet(true) = hudIconSource(..., true).sheet at the mover's IconIndex;
        // blit and apply both end in sheetCellPick. A registry holding the strip, the mech sheet and the install's bay pictures:
        const std::string strip = canonical(hudIconSource(width, width, true).sheet);
        const std::string mechSheet = canonical(hudIconSource(width, width, false).sheet);
        CHECK(isVehicleStrip(strip));
        CHECK_FALSE(isVehicleStrip(mechSheet));
        const auto has = [&](const std::string& key) {
            return key.starts_with(strip + ":") || key.starts_with(mechSheet + ":") || key.starts_with("mech/");
        };
        for (const auto& v : stock) {
            CAPTURE(v.stem);
            CAPTURE(width);
            // Storage: the chassis' own sheet (kVehicleStrip) and IconIndex. The salvage row: hudSheet(true) and the same index.
            const std::string storage = sheetCellPick(unitSheet(kVehicleStrip, width, width), v.index, v.stem, false, false, has);
            const std::string salvage = sheetCellPick(strip, v.index, v.stem, false, false, has);
            CHECK(storage == salvage);
            CHECK(storage == unitCellKey(kVehicleStrip, v.index, width, width));
            CHECK(storage != legacyKey(strip, kInfantryCell));
            CHECK(storage != legacyKey(mechSheet, v.index));   // never the template's mech cell
            CHECK(storage != "mech/" + std::string(v.stem));   // a stock bay picture its source does not rank for the strip
        }
        // A cell past the strip: a bay picture ranked for the sheet, else the mc2x_mechicons cell, else none (the silhouette).
        const auto noStrip = [&](const std::string& key) { return key == "mech/bulldog" || key == legacyKey("data/art/mc2x_mechicons.tga", 27); };
        CHECK(sheetCellPick(strip, 27, "bulldog", false, true, noStrip) == "mech/bulldog");
        CHECK(sheetCellPick(strip, 27, "bulldog", false, false, noStrip) == legacyKey("data/art/mc2x_mechicons.tga", 27));
        CHECK(sheetCellPick(strip, 26, "bulldog", false, false, noStrip).empty());
        // A pack replacing the strip without the cell: the install's stock cell.
        const auto stockOnly = [&](const std::string& key) { return key == legacyKey("stock/" + strip, 14); };
        CHECK(sheetCellPick(strip, 14, "lrmcarrier", true, false, stockOnly) == legacyKey("stock/" + strip, 14));
        CHECK(sheetCellPick(strip, 14, "lrmcarrier", false, false, stockOnly).empty());
    }
    // Cell 0 is a real cell (Alacorn, Shilone); a negative index or no sheet names none.
    CHECK_FALSE(unitCellKey(kVehicleStrip, 0, 1024, 1024).empty());
    CHECK(unitCellKey(kVehicleStrip, -1, 1024, 1024).empty());
    CHECK(unitCellKey("", 14, 1024, 1024).empty());
    CHECK(sheetCellPick("", 14, "lrmcarrier", true, true, [](const std::string&) { return true; }).empty());
    CHECK(sheetCellPick(unitSheet(kVehicleStrip, 1024, 1024), -1, "lrmcarrier", true, true, [](const std::string&) { return true; }).empty());
}

TEST_CASE("unit icons: a stock vehicle with an install mech/<stem> picture draws its strip cell in storage, as its salvage row does") {
    using namespace unit_icons;
    // unlocks.fit [Vehicles] stems the install ships a loose data/art/mechicons/<stem>.png for: helicopters cut from the mech sheet.
    for (const char* stem : {"bulldog", "rommel", "schrek", "condor", "pegasus", "call4strike"}) {
        CAPTURE(stem);
        Art art;
        const std::string strip = unitSheet(kVehicleStrip, 1024, 1024);
        const std::string mechSheet = canonical(hudIconSource(1024, 1024, false).sheet);
        const Icon* own = art.cell(strip, 3);
        art.cell(mechSheet, 3);
        const std::string bay = "mech/" + std::string(stem);
        art.icon(bay, kBaseRank);   // loose in the install
        const auto has = [&](const std::string& key) { return art.registry.find(key) != nullptr; };
        Query query{stem, stem, mechSheet, 3, 1000000, 1000000, {}};
        query.vehicle = true;
        const bool bayServes = bayPictureServes(true, art.priority.at(bay), 1000000);
        CHECK_FALSE(bayServes);
        // Storage, purchase and deployment (apply -> vehicleArt) and the salvage row (blit -> sheetCellPick): the same strip cell.
        const Pick storage = art.registry.vehicleArt(art.priority, vehicleHudKeys(stem, "mcui_high7", "mcui_high8"), strip, query.index, stem, false, bayServes, 1000000);
        CHECK(storage.icon == own);
        CHECK_FALSE(storage.named);
        CHECK(art.registry.find(sheetCellPick(strip, 3, stem, false, bayServes, has)) == storage.icon);
        // Past the strip: neither draws the install picture; both fall to the silhouette.
        query.index = 30;
        CHECK(art.registry.vehicleArt(art.priority, vehicleHudKeys(stem, "mcui_high7", "mcui_high8"), strip, query.index, stem, false, bayServes, 1000000).icon == nullptr);
        CHECK(sheetCellPick(strip, 30, stem, false, bayServes, has).empty());
        // A mech of that stem keeps the install picture.
        query.vehicle = false;
        CHECK(art.registry.select(art.priority, query).named);
    }
    // An MC2X transport's own bay picture (the active mod's, at or above the strip) still serves both.
    Art mod;
    const std::string strip = unitSheet(kVehicleStrip, 1024, 1024);
    mod.cell(strip, 0);
    const Icon* bay = mod.icon("mech/igor_lifter", 0);
    Query query{"igor_lifter", "igor_lifter", strip, 30, 0, 1000000, {}};
    query.vehicle = true;
    CHECK(bayPictureServes(true, 0, 1000000));
    CHECK(bayPictureServes(false, kBaseRank, 1000000));   // a mech keeps the install's loose picture past its sheet
    CHECK(mod.registry.vehicleArt(mod.priority, vehicleHudKeys("igor_lifter", "mcui_high7", "mcui_high8"), strip, query.index, "igor_lifter", false, true, 1000000).icon == bay);
    CHECK(mod.registry.find(sheetCellPick(strip, 30, "igor_lifter", false, true, [&](const std::string& k) { return mod.registry.find(k) != nullptr; })) == bay);
    // Inside the strip its own cell comes first in both, as the salvage row orders them: storage never shows the picture instead.
    query.index = 0;
    const Icon* own = mod.registry.find(legacyKey(strip, 0));
    CHECK(mod.registry.vehicleArt(mod.priority, vehicleHudKeys("igor_lifter", "mcui_high7", "mcui_high8"), strip, query.index, "igor_lifter", false, true, 1000000).icon == own);
    CHECK(mod.registry.find(sheetCellPick(strip, 0, "igor_lifter", false, true, [&](const std::string& k) { return mod.registry.find(k) != nullptr; })) == own);
    CHECK_FALSE(bayPictureServes(true, 3, 1));   // a dependency's picture under the active mod's sheet
}

TEST_CASE("unit icons: a vehicle skips a named HUD picture no mod owns (the install's bulldog is a helicopter)") {
    using namespace unit_icons;
    CHECK_FALSE(namedHudServesVehicle(true, kBaseRank));       // loose pak (the install's own)
    CHECK_FALSE(namedHudServesVehicle(true, 999999));          // kit
    CHECK_FALSE(namedHudServesVehicle(true, 1000000));         // stock
    CHECK(namedHudServesVehicle(true, 0));                     // the active mod's own picture
    CHECK(namedHudServesVehicle(true, 3));                     // a dependency's
    CHECK(namedHudServesVehicle(false, kBaseRank));            // mechs keep the install's named art
}

TEST_CASE("unit icons: a vehicle's named art is one lookup for storage and the salvage row, cooker strips included") {
    using namespace unit_icons;
    // tools/bt2018_mechs/mod_icons.py cooks <stem>_hud_<W>x<H> for an MCO chassis (the AssaultCopter); registry init files it under the
    // mech HUD strip (mcui_high7), not the vehicle's own (mcui_high8). Both screens search the same key list.
    Art art;
    const std::string strip = unitSheet(kVehicleStrip, 1024, 1024);
    art.cell(strip, 3);
    const auto keys = vehicleHudKeys("assaultcopter", "mcui_high7", "mcui_high8");
    CHECK(std::find(keys.begin(), keys.end(), "hud/mcui_high7/front/assaultcopter") != keys.end());
    CHECK(std::find(keys.begin(), keys.end(), "hud/mcui_high8/front/assaultcopter") != keys.end());
    CHECK(std::find(keys.begin(), keys.end(), "hud/front/assaultcopter") != keys.end());
    const auto artOf = [&](long index, int sheetRank = 1000000) {
        return art.registry.vehicleArt(art.priority, keys, strip, index, "assaultcopter", false, false, sheetRank);
    };
    CHECK(artOf(3).icon == art.registry.find(legacyKey(strip, 3)));            // no named art: the strip cell
    const Icon* loose = art.icon("hud/front/assaultcopter", kBaseRank);          // the install's own picture: never a vehicle's
    CHECK(artOf(3).icon == art.registry.find(legacyKey(strip, 3)));
    const Icon* cooked = art.icon("hud/mcui_high7/front/assaultcopter", 0);      // the mod's cooked strip
    CHECK(artOf(3).icon == cooked);
    CHECK(artOf(3).icon != loose);
    CHECK(artOf(3).hud == cooked);                                               // full colour, like the salvage row's picture
    // The better rank wins whichever strip it sits in; a tie keeps the first key.
    const Icon* vehicleStripArt = art.icon("hud/mcui_high8/front/assaultcopter", 0, 32);
    CHECK(artOf(3).icon == cooked);
    art.priority["hud/mcui_high7/front/assaultcopter"] = 2;
    CHECK(artOf(3).icon == vehicleStripArt);
    // A picture ranked below the sheet's source does not serve (rank 2 under a sheet at rank 1); the strip's rank-0 one still does.
    CHECK(artOf(3, 1).icon == vehicleStripArt);
    art.priority["hud/mcui_high8/front/assaultcopter"] = 3;
    CHECK(artOf(3, 1).icon == art.registry.find(legacyKey(strip, 3)));
    // The bt2018_ spelling of the same chassis finds the same cooked strip.
    art.priority["hud/mcui_high8/front/assaultcopter"] = 0;
    CHECK(art.registry.vehicleNamed(art.priority, vehicleHudKeys("bt2018_assaultcopter", "mcui_high7", "mcui_high8"), 1000000) == vehicleStripArt);
}

TEST_CASE("unit icons: a helicopter takes a mech's lookup, a ground vehicle the vehicle rules") {
    using namespace unit_icons;
    // Stock ScoutCopter / LightCopter ship data/art/mechicons/hud/front/<stem>.png (loose, base rank) and the mission draws them as mechs
    // (BATTLEMECH_TYPE, MechIcon); storage must show that picture. A ground vehicle never takes the install's named pictures (helicopters).
    const Subject copter{"data/objects/scoutcopter.csv", "Scout Copter", 30.f, true, "", false, true};
    const Subject tank{"data/objects/lrmcarrier.csv", "LRM Carrier", 50.f, true, std::string(kVehicleStrip), false, false};
    CHECK_FALSE(groundVehicleRules(copter));
    CHECK(groundVehicleRules(tank));
    CHECK(namedHudServesVehicle(groundVehicleRules(copter), kBaseRank));
    CHECK_FALSE(namedHudServesVehicle(groundVehicleRules(tank), kBaseRank));
    Art art;
    const Icon* shipped = art.icon("hud/front/scoutcopter", kBaseRank);
    Query query{"scoutcopter", "scout copter", "data/art/mechicons/hud/mcui_high7.tga", 26, 1000000, 1000000, {"hud/front/scoutcopter"}};
    query.vehicle = groundVehicleRules(copter);
    CHECK(art.registry.select(art.priority, query).icon == shipped);   // what the mission's blit(hudSheet(false)) draws
}

TEST_CASE("a helicopter's front art is one pick for the mission's blit and for storage (hudFrontKey), sized, unsized and mod candidates competing") {
    using unit_icons::hudFrontKey;
    using unit_icons::hudIconSource;
    const auto rankOf = [](const std::map<std::string, int>& ranks) {
        return [&ranks](const std::string& key) { const auto it = ranks.find(key); return it == ranks.end() ? 1000001 : it->second; };
    };
    // The install ships hud/front/scoutcopter and hud/front/scoutcopter@32x38 at the base rank: the authored size wins at 32x38 only.
    const std::map<std::string, int> base{{"hud/front/scoutcopter", 1000000}, {"hud/front/scoutcopter@32x38", 1000000}};
    CHECK(hudFrontKey("front", "scoutcopter", 32, 38, rankOf(base)) == "hud/front/scoutcopter@32x38");
    CHECK(hudFrontKey("front", "scoutcopter", 34, 40, rankOf(base)) == "hud/front/scoutcopter");
    // A mod's single source (better rank) is not shadowed by the install's authored size; a mod's own authored size beats both.
    const std::map<std::string, int> modSingle{{"hud/front/scoutcopter", 10}, {"hud/front/scoutcopter@32x38", 1000000}};
    CHECK(hudFrontKey("front", "scoutcopter", 32, 38, rankOf(modSingle)) == "hud/front/scoutcopter");
    const std::map<std::string, int> modSized{{"hud/front/scoutcopter", 10}, {"hud/front/scoutcopter@32x38", 10}};
    CHECK(hudFrontKey("front", "scoutcopter", 32, 38, rankOf(modSized)) == "hud/front/scoutcopter@32x38");
    // The pick is Registry::front's, at the size MechIcon gives blit (hudIconSource), not the template's 25x30 rectangle: 25x30 at 640, 32x38 at 800, 40x48 from 1024
    const auto read = [](const char* name) {
        std::ifstream in(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "code" / name, std::ios::binary);
        REQUIRE(in.good());
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::string header = read("icon_registry.h");
    CHECK(header.find("hudFrontKey(\"front\", query.stem, ask.width, ask.height, frontRank)") != std::string::npos);
    for (const int width : {640, 800, 1024, 1920}) {
        const auto size = hudIconSource(width, width);
        INFO("width " << width);
        CHECK(size.width == (width == 640 ? 25 : width == 800 ? 32 : 40));
        CHECK(size.height == (width == 640 ? 30 : width == 800 ? 38 : 48));
    }
}

TEST_CASE("unit icons: storage, purchase, salvage and the mission give one sheet and cell for every helicopter and vehicle, in stock, MC2X-TCE and MCO data at 800x600 and 1920x1080") {
    using namespace unit_icons;
    constexpr int kStock = 1000000, kMod = 0;
    struct World { const char* name; int dataRank; };
    constexpr World worlds[] = {{"stock", kStock}, {"MC2X-TCE", kMod}, {"MCO", kMod}};
    struct Unit { const char* stem; const char* authored; long index; };
    constexpr Unit helicopters[] = {{"scoutcopter", "Scout Copter", 1}, {"lightcopter", "Light Copter", 2}, {"mediumcopter", "Medium Copter", 3}, {"heavycopter", "Heavy Copter", 4}};
    constexpr Unit vehicles[] = {{"lrmcarrier", "LRM Carrier", 6}, {"apc1", "APC", 1}, {"jeep", "Jeep", 5}, {"hunter", "Hunter", 4}, {"scout", "Scout", 3}, {"truck", "Truck", 5}};
    constexpr const char* modSheet = "data/art/mc2x_mechicons.tga";
    for (const int width : {800, 1920}) {
        const auto size = hudIconSource(width, width);
        const std::string mechSheet = canonical(size.sheet), strip = canonical(hudIconSource(width, width, true).sheet);
        const std::string mechStem = std::filesystem::path(size.sheet).stem().string(), vehicleStem = std::filesystem::path(hudIconSource(width, width, true).sheet).stem().string();
        for (const auto& world : worlds) {
            Art art;
            art.cell(mechSheet, 7);
            art.cell(strip, 7);
            art.cell(modSheet, 7);
            const bool mod = world.dataRank == kMod;
            // Both callers build their request with askFor from the chassis' Subject: storage (apply) from the chassis it holds, the mission
            // (blit) from the chassis the catalog finds by the appearance stem. Nothing is guessed from the sheet a screen draws.
            HudEnv env;
            env.width = size.width; env.height = size.height;
            env.mechSheet = mechSheet; env.vehicleSheet = strip; env.mechStrip = mechStem; env.vehicleStrip = vehicleStem;
            env.rank = [&](std::string_view path) { return path.starts_with("data/objects/") ? world.dataRank : path == modSheet && mod ? kMod : kStock; };
            env.stockServes = [](std::string_view, std::string_view) { return false; };
            env.bayServes = [&](std::string_view stem, std::string_view) {
                const std::string bay = "mech/" + std::string(stem);
                return art.priority.contains(bay) && bayPictureServes(true, art.priority.at(bay), kStock);
            };
            // The catalog: a mech's chassis file is its appearance's CSV; a ground vehicle's is buildings.csv's name (here <stem>_cat), the
            // object fit's AppearanceName being what the mission knows it by.
            struct Chassis { std::string appearance; const std::string& getAppearanceName() const { return appearance; } };
            struct Variant {
                std::string file; Chassis chassis; Subject subject;
                const std::string& getFileName() const { return file; }
                const Chassis* getChassis() const { return &chassis; }
            };
            const auto catalog = [&](const Unit& unit, bool ground) {
                const std::string file = std::string("data/objects/") + unit.stem + (ground ? "_cat" : "") + ".csv";
                return Subject{file, unit.authored, 30.f, true, ground ? std::string(kVehicleStrip) : std::string{}, false, !ground};
            };
            std::vector<std::unique_ptr<Variant>> variants;
            for (const auto& unit : helicopters) variants.push_back(std::make_unique<Variant>(Variant{catalog(unit, false).file, {""}, catalog(unit, false)}));
            for (const auto& unit : vehicles) variants.push_back(std::make_unique<Variant>(Variant{catalog(unit, true).file, {unit.stem}, catalog(unit, true)}));
            // The mission asks by the appearance stem alone, through the finder LogisticsData registers.
            const auto findByStem = [&](std::string_view stem) { return subjectByStem(variants, stem, [](const Variant& v) { return v.subject; }); };
            const auto storageAsk = [&](const Unit& unit, bool ground) { return askFor(catalog(unit, ground), unit.index, env); };
            const auto missionAsk = [&](const Unit& unit, bool ground) {
                const auto found = findByStem(unit.stem);
                REQUIRE(found.has_value());
                CHECK(found->file == catalog(unit, ground).file);   // the same chassis storage holds, whichever key names it
                return askFor(*found, unit.index, env);
            };
            for (const auto& unit : helicopters) {
                CAPTURE(world.name); CAPTURE(width); CAPTURE(unit.stem);
                const std::string stem = unit.stem;
                // The install ships every helicopter's picture loose (base rank), the scout's also at the 800 size; MCO cooks a strip per chassis.
                art.icon("hud/front/" + stem, kStock);
                if (stem == "scoutcopter") art.icon(std::format("hud/front/{}@{}x{}", stem, size.width, size.height), kStock);
                const Icon* cooked = std::string(world.name) == "MCO" ? art.icon("hud/" + mechStem + "/front/" + stem, kMod) : nullptr;
                const Pick storage = art.registry.front(art.priority, storageAsk(unit, false)), mission = art.registry.front(art.priority, missionAsk(unit, false));
                REQUIRE(storage.icon != nullptr);
                CHECK(storage.icon == mission.icon);
                CHECK(storage.hud == mission.hud);
                CHECK(storage.own == mission.own);
                CHECK(storage.named == mission.named);
                if (std::string(world.name) == "MC2X-TCE") {
                    // The control that makes the table red for the old split: the mission guessing the unit's kind from its sheet (a helicopter
                    // draws on the mech sheet: not a vehicle) picks another picture than the chassis' own cell.
                    Subject guessed = catalog(unit, false);
                    guessed.vehicle = guessed.mechObject = false;
                    CHECK(art.registry.front(art.priority, askFor(guessed, unit.index, env)).icon != storage.icon);
                }
                const std::string want = stem == "scoutcopter" ? std::format("{}@{}x{}", stem, size.width, size.height) : stem;   // the install authors the scout at this size
                if (cooked) CHECK(storage.icon == cooked);
                else if (std::string(world.name) == "MC2X-TCE") CHECK(storage.icon == art.registry.find(legacyKey(modSheet, unit.index)));   // the cell its CSV names in the mod's own sheet
                else CHECK(storage.icon == art.registry.find("hud/front/" + want));
            }
            for (const auto& unit : vehicles) {
                CAPTURE(world.name); CAPTURE(width); CAPTURE(unit.stem);
                if (mod) art.icon(std::string("mech/") + unit.stem, kMod);
                const Pick storage = art.registry.front(art.priority, storageAsk(unit, true)), mission = art.registry.front(art.priority, missionAsk(unit, true));
                REQUIRE(storage.icon != nullptr);
                CHECK(storage.icon == mission.icon);
                CHECK(storage.hud == mission.hud);
                CHECK(storage.own == mission.own);
                CHECK(storage.icon == art.registry.find(legacyKey(strip, unit.index)));   // inside the strip its own cell comes first
            }
        }
    }
}

namespace frozen_1b8726 {
using namespace unit_icons;
// The front-art choice of apply (storage, purchase, deployment) and of blit (the mission) as they stood at 1b8726c31e, before both asked
// Registry::front: two rules, copied here so the test itself shows where they parted. Widgets and the class silhouette are left out.
inline const Icon* apply(const Art& art, const HudEnv& env, const std::string& templateSheet, const Subject& subject, long index) {
    const auto& reg = art.registry;
    const auto& prio = art.priority;
    const bool ground = groundVehicleRules(subject);
    const std::string sheet = templateSheet;   // the sheet of the logistics template widget: it numbers the rectangle, not the cells the mission draws
    const std::string ownSheet = ground && index >= 0 ? (subject.sheet == kVehicleStrip ? env.vehicleSheet : canonical(subject.sheet)) : std::string{};
    if (subject.vehicle && subject.sheet.empty() && index <= 0) index = -1;
    const auto vehicleArt = [&](std::string_view key) {
        const auto found = prio.find(canonical(std::string(key)));
        return namedHudServesVehicle(ground, found == prio.end() ? kBaseRank : found->second);
    };
    Query query;
    query.stem = stemOf(subject.file);
    query.name = canonical(subject.name);
    query.sheet = sheet;
    query.index = index;
    query.dataRank = env.rank(dataKeyOf(subject.file));
    query.sheetRank = env.rank(sheet);
    const auto tiered = [&](std::string_view stem, bool vehicle) { return std::format("hud/{}/front/{}", vehicle ? env.vehicleStrip : env.mechStrip, stem); };
    const auto frontRank = [&](std::string_view key) -> int {
        const auto found = prio.find(canonical(std::string(key)));
        if (found == prio.end() || !reg.find(std::string(key))) return 1000001;
        return namedHudServesVehicle(ground, found->second) ? found->second : 1000001;
    };
    query.hud = {hudFrontKey("front", query.stem, env.width, env.height, frontRank), tiered(query.stem, false), tiered(query.stem, true)};
    std::erase_if(query.hud, [&](std::string_view key) { return !vehicleArt(key); });
    query.vehicle = ground;
    auto pick = ownSheet.empty() ? reg.select(prio, query)
        : reg.vehicleArt(prio, vehicleHudKeys(query.stem, env.mechStrip, env.vehicleStrip), ownSheet, index, query.stem,
                         env.stockServes(query.stem, ownSheet), env.bayServes(query.stem, ownSheet), env.rank(ownSheet));
    const Icon* icon = pick.icon;
    const auto byChassis = [&](std::string_view base) -> const Icon* {
        const std::string chassis(base);
        for (const auto& key : {"hud/front/" + chassis, tiered(base, false), tiered(base, true), tiered("bt2018_" + chassis, false), tiered("bt2018_" + chassis, true)})
            if (const Icon* found = vehicleArt(key) ? reg.find(key) : nullptr) return found;
        return nullptr;
    };
    if (!icon && ownSheet.empty()) {
        const std::string base = query.stem.starts_with("bt2018_") ? query.stem.substr(7) : query.stem;
        if ((icon = byChassis(base)) || (icon = byChassis(query.name))) pick.hud = icon;
    }
    if (!icon && !modOwned(query.dataRank) && modOwned(query.sheetRank) && !subject.vehicle) icon = reg.find(legacyKey("stock/" + sheet, index));
    if (!icon && ownSheet.empty() && modOwned(query.dataRank)) {
        const std::string modSheet = "data/art/mc2x_mechicons.tga";
        if ((modSheet != sheet || subject.vehicle) && modOwned(env.rank(modSheet))) icon = reg.find(legacyKey(modSheet, index));
    }
    return icon;
}
// The mission: the sheet it draws from (MechIcon's hudSheet) and the mover's own cell; the kind of unit is read off the sheet alone.
inline const Icon* blit(const Art& art, const HudEnv& env, const std::string& sheet, long index, const std::string& stem) {
    const auto& reg = art.registry;
    const auto& prio = art.priority;
    const bool vehicle = sheet == env.vehicleSheet;
    const auto rankOf = [&](const std::string& k) { return prio.contains(k) && reg.find(k) && namedHudServesVehicle(vehicle, prio.at(k)) ? prio.at(k) : 1000001; };
    if (vehicle)
        return reg.vehicleArt(prio, vehicleHudKeys(stem, env.mechStrip, env.vehicleStrip), sheet, index, stem, env.stockServes(stem, sheet), env.bayServes(stem, sheet), env.rank(sheet)).icon;
    const std::string frontKey = hudFrontKey("front", stem, env.width, env.height, rankOf);
    const std::string tiered = std::format("hud/{}/front/{}", std::filesystem::path(sheet).stem().string(), stem);
    const Icon* found = reg.lookupHud(frontKey, tiered, rankOf(frontKey), rankOf(tiered), legacyKey(sheet, index), env.rank(sheet));
    if (!found) {
        const auto bayRank = prio.find(std::format("mech/{}", stem));
        const bool bay = bayRank != prio.end() && bayPictureServes(false, bayRank->second, env.rank(sheet));
        const std::string key = sheetCellPick(sheet, index, stem, env.stockServes(stem, sheet), bay, [&](std::string_view k) { return reg.find(std::string(k)) != nullptr; });
        found = key.empty() ? nullptr : reg.find(key);
    }
    return found;
}
}

TEST_CASE("unit icons: the old apply and blit choice parts on 4 TCE helicopter types, the one choice on none (table at 1b8726c31e and at the tip)") {
    using namespace unit_icons;
    constexpr int kStock = 1000000, kMod = 0;
    struct World { const char* name; int dataRank; };
    constexpr World worlds[] = {{"stock", kStock}, {"MC2X-TCE", kMod}, {"MCO", kMod}};
    // csvCell: the cell of the chassis CSV, which the mission's BattleMech reads for a helicopter (a mech object); tableCell: what a
    // campaign table says (setTableCell), put back by readVehicleCell; fitCell: a ground vehicle's General IconIndex, which the mission's
    // GroundVehicle and readVehicleCell both read.
    struct Unit { const char* stem; const char* authored; bool copter; long csvCell, tableCell, fitCell; };
    constexpr Unit units[] = {
        {"scoutcopter", "Scout Copter", true, 1, 26, 0}, {"lightcopter", "Light Copter", true, 2, 27, 0}, {"mediumcopter", "Medium Copter", true, 3, 28, 0}, {"heavycopter", "Heavy Copter", true, 4, 29, 0},
        {"lrmcarrier", "LRM Carrier", false, 0, 31, 14}, {"apc1", "APC", false, 0, 32, 1}, {"jeep", "Jeep", false, 0, 33, 5}, {"hunter", "Hunter", false, 0, 34, 12}};
    constexpr const char* modSheet = "data/art/mc2x_mechicons.tga";
    struct Chassis { std::string appearance; const std::string& getAppearanceName() const { return appearance; } };
    struct Variant {
        std::string file; Chassis chassis; Subject subject;
        const std::string& getFileName() const { return file; }
        const Chassis* getChassis() const { return &chassis; }
    };
    std::set<std::string> oldHelicopters, oldVehicles, newHelicopters, newVehicles;   // the types that differ, over both sizes and all three data worlds
    std::string oldAt;
    for (const int width : {800, 1920}) {
        const auto size = hudIconSource(width, width);
        const std::string mechSheet = canonical(size.sheet), strip = canonical(hudIconSource(width, width, true).sheet);
        for (const auto& world : worlds) {
            Art art;
            art.cell(mechSheet, 40); art.cell(strip, 40); art.cell(modSheet, 40);
            const bool mod = world.dataRank == kMod;
            HudEnv env;
            env.width = size.width; env.height = size.height;
            env.mechSheet = mechSheet; env.vehicleSheet = strip;
            env.mechStrip = std::filesystem::path(size.sheet).stem().string(); env.vehicleStrip = std::filesystem::path(hudIconSource(width, width, true).sheet).stem().string();
            // MC2X-TCE ships its own HUD sheet for the mission (hud/mcui_high7) and its mc2x_mechicons; MCO cooks a strip per chassis instead.
            const bool modHud = std::string(world.name) == "MC2X-TCE";
            env.rank = [&](std::string_view path) { return path.starts_with("data/objects/") ? world.dataRank : (path == modSheet && mod) || (path == mechSheet && modHud) ? kMod : kStock; };
            env.stockServes = [](std::string_view, std::string_view) { return false; };
            env.bayServes = [&](std::string_view stem, std::string_view) {
                const std::string bay = "mech/" + std::string(stem);
                return art.priority.contains(bay) && bayPictureServes(true, art.priority.at(bay), kStock);
            };
            const std::string templateSheet = canonical("data/art/mcl_mechicons_template.tga");   // the install's template, not a sheet a mod ships
            art.cell(templateSheet, 40);
            std::vector<std::unique_ptr<Variant>> variants;
            for (const auto& unit : units) {
                const std::string stem = unit.stem;
                if (unit.copter) {
                    art.icon("hud/front/" + stem, kStock);   // the install ships every helicopter's picture loose
                    if (std::string(world.name) == "MCO") art.icon("hud/" + env.mechStrip + "/front/" + stem, kMod);
                } else if (mod) art.icon("mech/" + stem, kMod);
                const std::string file = "data/objects/" + stem + ".csv";
                const Subject subject{file, unit.authored, 30.f, true, unit.copter ? std::string{} : std::string(kVehicleStrip), false, unit.copter};
                variants.push_back(std::make_unique<Variant>(Variant{file, {unit.copter ? std::string{} : stem}, subject}));
            }
            for (size_t at = 0; at < std::size(units); ++at) {
                const auto& unit = units[at];
                const std::string stem = unit.stem;
                const Subject& subject = variants[at]->subject;
                // Storage holds the cell readVehicleCell leaves: a helicopter the CSV's, a vehicle the fit's; the mission's mover reads the
                // same two files, not storage.
                const long storageIndex = unit.copter ? unit.csvCell : unit.fitCell, moverIndex = unit.copter ? unit.csvCell : unit.fitCell;
                CHECK(unit.tableCell != storageIndex);
                const Icon* oldStorage = frozen_1b8726::apply(art, env, templateSheet, subject, storageIndex);
                const Icon* oldMission = frozen_1b8726::blit(art, env, unit.copter ? mechSheet : strip, moverIndex, stem);
                // The tip: one request from the chassis storage holds, one from the chassis the catalog finds by the mission's appearance stem.
                const Pick storage = art.registry.front(art.priority, askFor(subject, storageIndex, env));
                const auto found = subjectByStem(variants, stem, [](const Variant& v) { return v.subject; });
                REQUIRE(found.has_value());
                const Pick mission = art.registry.front(art.priority, askFor(*found, moverIndex, env));
                CAPTURE(world.name); CAPTURE(width); CAPTURE(stem);
                if (oldStorage != oldMission) {
                    (unit.copter ? oldHelicopters : oldVehicles).insert(stem);
                    oldAt += std::format("{}@{}:{} ", world.name, width, stem);
                }
                if (storage.icon != mission.icon) (unit.copter ? newHelicopters : newVehicles).insert(stem);
            }
        }
    }
    INFO("old rule parts at: " << oldAt);
    CHECK(oldHelicopters.size() == 4);
    CHECK(oldVehicles.empty());
    CHECK(newHelicopters.empty());
    CHECK(newVehicles.empty());
}

TEST_CASE("unit icons: apply and blit decide nothing of their own (one Registry::front, one frontPick)") {
    const auto read = [](const char* name) {
        std::ifstream in(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "code" / name, std::ios::binary);
        REQUIRE(in.good());
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::string src = read("icon_registry.cpp");
    const auto count = [&](const std::string& what) { size_t n = 0; for (size_t at = src.find(what); at != std::string::npos; at = src.find(what, at + 1)) ++n; return n; };
    CHECK(count("registry.front(") == 1);
    CHECK(count("frontPick(") == 3);              // the definition, apply, blit
    CHECK(count("askFor(") == 1);                 // the one builder of the request
    CHECK(count("registry.select(") == 0);        // only Registry::front selects
    CHECK(count("sheetCellPick(") == 0);
    CHECK(count("byChassis") == 0);
    CHECK(count("registry.silhouette(") == 2);    // apply and blit end in the one silhouette
    CHECK(count("mediumcopter") == 0);            // no class fallback of their own
    CHECK(count("lookupHud(") == 1);              // the back view only: storage draws none
    // storage numbers the sheet the mission draws, not the template's rectangle sheet
    CHECK(src.find("frontPick(subject, index)") != std::string::npos);
    const size_t blitAt = src.find("void blit(");
    REQUIRE(blitAt != std::string::npos);
    // the mission finds the unit's chassis in the catalog and asks as storage does; a kind guessed from the sheet only stands in for a unit the catalog lacks
    CHECK(src.find("subjectFinder(stem)", blitAt) != std::string::npos);
    CHECK(src.find("frontPick(subject, index)", blitAt) != std::string::npos);
}

TEST_CASE("unit icons: what a campaign sells is forgotten when the mod layers (and so missionInfo) are loaded anew") {
    const auto read = [](const char* name) {
        std::ifstream in(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "code" / name, std::ios::binary);
        REQUIRE(in.good());
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::string save = read("logisticsdata_save.cpp"), init = read("logisticsdata_init.cpp"), inventory = read("logisticsdata_inventory.cpp");
    const std::string clear = "campaignSoldKey.clear(); campaignSoldStems.clear();";
    const size_t reload = save.find("void LogisticsData::reloadForModLayers()");
    REQUIRE(reload != std::string::npos);
    const size_t end = save.find("\n}\n", reload);
    const size_t at = save.find(clear, reload);
    CHECK((at != std::string::npos && at < end));
    size_t rebuilds = 0;
    for (size_t from = init.find("missionInfo = std::make_unique_for_overwrite"); from != std::string::npos; from = init.find("missionInfo = std::make_unique_for_overwrite", from + 1), ++rebuilds) {
        const size_t line = init.find('\n', from);
        CHECK(init.find(clear, from) < line + clear.size() + 8);   // the line right after each rebuild
    }
    CHECK(rebuilds == 2);
    CHECK(inventory.find("reinterpret_cast<std::uintptr_t>") == std::string::npos);      // never a pointer as the key: a freed one is reused
}

TEST_CASE("unit icons: both screens end in one silhouette (Registry::silhouette): copter, foot, tank, weight class, back view") {
    using namespace unit_icons;
    Art art;
    const std::string strip = unitSheet(kVehicleStrip, 1024, 1024);
    const std::string stripCell0 = unitCellKey(kVehicleStrip, 0, 1024, 1024);
    art.cell(strip, 0);
    for (const char* name : {"mediumcopter", "jenner", "bushwacker", "catapult", "atlas", "infantry"}) {
        art.icon(std::string("hud/front/") + name, kBaseRank);
        art.icon(std::string("hud/back/") + name, kBaseRank);
    }
    const auto at = [&](const char* key) { return art.registry.find(key); };
    const Subject copter{"data/objects/scoutcopter.csv", "Scout Copter", 30.f, true, "", false, true};
    const Subject tank{"data/objects/lrmcarrier.csv", "LRM Carrier", 50.f, true, std::string(kVehicleStrip), false, false};
    const Subject foot{"data/objects/trooper.csv", "Trooper", 1.f, true, std::string(kVehicleStrip), true, false};
    const Subject light{"data/objects/x.csv", "X", 20.f}, heavy{"data/objects/y.csv", "Y", 90.f};
    CHECK(art.registry.silhouette(copter, "scoutcopter", false, stripCell0) == at("hud/front/mediumcopter"));
    CHECK(art.registry.silhouette(copter, "scoutcopter", true, stripCell0) == at("hud/back/mediumcopter"));
    CHECK(art.registry.silhouette(tank, "lrmcarrier", false, stripCell0) == art.registry.find(stripCell0));
    CHECK(art.registry.silhouette(foot, "trooper", false, stripCell0) == art.registry.find(stripCell0));   // no soldier cell mounted
    const Icon* soldier = art.icon(legacyKey("data/art/mc2x_mechicons.tga", 28), 0);   // the MC2X sheet's soldier
    CHECK(art.registry.silhouette(foot, "trooper", false, stripCell0) == soldier);
    CHECK(art.registry.silhouette(tank, "lrmcarrier", false, stripCell0) == art.registry.find(stripCell0));   // a tank never takes the soldier
    CHECK(art.registry.silhouette(tank, "lrmcarrier", true, stripCell0) == at("hud/back/bushwacker"));
    CHECK(art.registry.silhouette(foot, "trooper", true, stripCell0) == at("hud/back/infantry"));
    CHECK(art.registry.silhouette(light, "x", false, stripCell0) == at("hud/front/jenner"));
    CHECK(art.registry.silhouette(heavy, "y", false, stripCell0) == at("hud/front/atlas"));
}

TEST_CASE("unit icons: subjectByStem takes an exact file stem before another chassis' AppearanceName") {
    struct Chassis { std::string appearance; const std::string& getAppearanceName() const { return appearance; } };
    struct Variant {
        std::string file; Chassis chassis;
        const std::string& getFileName() const { return file; }
        const Chassis* getChassis() const { return &chassis; }
    };
    // The first chassis only shares the second one's appearance name; the second one's file stem is the stem the mission asks for.
    std::vector<std::unique_ptr<Variant>> variants;
    variants.push_back(std::make_unique<Variant>(Variant{"data/objects/first_cat.csv", {"shared"}}));
    variants.push_back(std::make_unique<Variant>(Variant{"data/objects/shared.csv", {"shared"}}));
    const auto find = [&](std::string_view stem) {
        const auto found = unit_icons::subjectByStem(variants, stem, [](const Variant& v) { return unit_icons::Subject{v.file, v.file}; });
        return found ? found->file : std::string("none");
    };
    CHECK(find("shared") == "data/objects/shared.csv");
    CHECK(find("first_cat") == "data/objects/first_cat.csv");
    CHECK(find("nothing") == "none");
}
