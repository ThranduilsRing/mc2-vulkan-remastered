// Trigger: code/career_state.h, code/career_archive.h, LogisticsData::save/load career block (code/logisticsdata_save.cpp).
// Everything below goes through the REAL FitIniFile (disk parse and write), not a stand-in.
#include "doctest.h"
#include "career_archive.h"
#include "career_travel.h"
#include "inifile.h"
#include <cstdio>
#include <format>
#include <fstream>
#include <iterator>
#include <algorithm>
#include <string>

using namespace mc2::career;

namespace {
const std::array<MissionSource, 1> catalog{{{"fixture-mod", "fixture_mission", "fixture-sha256",
    "Ember Quay Cooperative", "Reach extraction", 25000, true}}};

// Stand-in for the rest of a logistics save: blocks the career code must never touch.
void legacyBody(FitIniFile& f) {
    f.writeBlock("Version"); f.writeIdLong("VersionNumber", 10005);
    f.writeBlock("General"); f.writeIdLong("PilotCount", 3); f.writeIdString("ActiveMod", "-");
    f.writeBlock("VehicleStockpile"); f.writeIdLong("Kinds", 0);
}
struct Scratch {
    std::string path;
    explicit Scratch(const char* name) : path(std::string("career_scratch_") + name + ".fit") { std::remove(path.c_str()); }
    ~Scratch() { std::remove(path.c_str()); }
    std::string bytes() const { std::ifstream in(path, std::ios::binary); return {std::istreambuf_iterator<char>(in), {}}; }
};
// Writes legacyBody then `tail(file)`; returns the file's bytes.
template<class Tail> std::string build(const char* name, Tail tail) {
    Scratch s(name);
    {
        FitIniFile f; REQUIRE(f.create(s.path.c_str()) == NO_ERR);
        legacyBody(f); tail(f); f.close();
    }
    return s.bytes();
}
// Opens bytes as a FIT file and runs fn on it.
template<class Fn> void withFile(const char* name, const std::string& bytes, Fn fn) {
    Scratch s(name);
    { std::ofstream out(s.path, std::ios::binary); out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())); }
    FitIniFile f; REQUIRE(f.open(s.path.c_str()) == NO_ERR);
    fn(f); f.close();
}
std::string replaceOnce(std::string text, const std::string& from, const std::string& to) {
    const auto at = text.find(from); REQUIRE(at != std::string::npos);
    return text.replace(at, from.size(), to);
}
// What a load keeps of an unreadable [Career] block, and the next save with the career inactive (the production load/save pair).
struct Kept { std::string raw; bool lost = false; };
Kept capture(FitIniFile& f) { auto raw = captureRaw(f); return raw ? Kept{std::move(*raw), false} : Kept{{}, true}; }
Save resave(FitIniFile& f, const Kept& k) { return save(f, State{}, k.raw, k.lost); }
// The [Career] body exactly as written to `bytes` (after its header line, up to the next block), found without the archive code.
std::string careerBody(const std::string& bytes, const char* nextBlock) {
    const auto head = bytes.find("[Career]\r\n"); REQUIRE(head != std::string::npos);
    const auto from = head + 10, to = bytes.find(nextBlock, from); REQUIRE(to != std::string::npos);
    return bytes.substr(from, to - from);
}
// Plain FIT lines, at least `size` bytes of them.
std::string padLines(std::size_t size) {
    std::string pad;
    for (long i = 0; pad.size() < size; ++i) pad += std::format("l Pad{} = {}\r\n", i, i);
    return pad;
}
// The caller's side of a settle (LogisticsData::settleCareer): pay the contract's own delta into the ledger once, then mirror it.
// Here the ledger is the career's own mirror (no logistics in a unit test).
bool payAndSettle(State& s, long id) { return s.settle(id, s.funds + s.settlementDelta()); }
State rosterCompany() {
    State s; REQUIRE(s.start("Test Company", 100000));
    s.pilots.push_back({"pilot-a", 0}); s.pilots.push_back({"pilot-b", 2});
    s.mechs.push_back({"mech-a", "pilot-a", 0}); s.mechs.push_back({"mech-b", "", 1});
    s.completed = {"acb_carver_01", "acb_carver_02"};
    return s;
}
// The same block as an older (v1) build wrote it: no Order / Completed lines, Version 1.
std::string asV1(const std::string& v2) {
    const auto at = v2.find("l Order = "); REQUIRE(at != std::string::npos);
    const auto end = v2.find("FITend", at);
    return replaceOnce(v2.substr(0, at) + (end == std::string::npos ? std::string{} : v2.substr(end)), "l Version = 3", "l Version = 1");
}
}

TEST_CASE("Career v2: order and the won-mission list survive a real FIT round trip") {
    State company = rosterCompany();
    company.order = Order::random;
    const auto bytes = build("v2_rt", [&](FitIniFile& f) { REQUIRE(save(f, company, "") == Save::wrote); });
    CHECK(bytes.find("l Version = 3") != std::string::npos);
    State back;
    withFile("v2_rtr", bytes, [&](FitIniFile& f) { REQUIRE(read(f, back) == Read::ok); });
    CHECK(back.order == Order::random);
    CHECK(back.completed == company.completed);
    const auto again = build("v2_rt2", [&](FitIniFile& f) { REQUIRE(save(f, back, "") == Save::wrote); });
    CHECK(again == bytes);   // write(read(x)) == x
}

TEST_CASE("Career travel: a jump survives a save v2 round trip; a reload keeps the location, day and funds") {
    State company = rosterCompany();
    const auto route = *findRoute(company.location, "glassmere");
    REQUIRE(travelRefusal(company, "glassmere", company.funds).empty());
    REQUIRE(travel(company, "glassmere", company.funds - route.cost));
    const auto bytes = build("travel_rt", [&](FitIniFile& f) { REQUIRE(save(f, company, "") == Save::wrote); });
    State back;
    withFile("travel_rtr", bytes, [&](FitIniFile& f) { REQUIRE(read(f, back) == Read::ok); });
    CHECK(back.location == "glassmere");
    CHECK(back.day == company.day);
    CHECK(back.funds == company.funds);
    CHECK(valid(back));
    const auto again = build("travel_rt2", [&](FitIniFile& f) { REQUIRE(save(f, back, "") == Save::wrote); });
    CHECK(again == bytes);
}

TEST_CASE("Career v2: a v1 block (career B saves) still reads, as campaign order with nothing completed") {
    State company = rosterCompany();
    company.completed.clear();
    const auto v1 = asV1(build("v1_src", [&](FitIniFile& f) { REQUIRE(save(f, company, "") == Save::wrote); }));
    CHECK(v1.find("Order") == std::string::npos);
    State back; back.order = Order::random;
    withFile("v1_r", v1, [&](FitIniFile& f) { REQUIRE(read(f, back) == Read::ok); });
    CHECK(back.order == Order::campaign);
    CHECK(back.completed.empty());
    CHECK(back.company == "Test Company");
    CHECK(back.pilots.size() == 2);
    // The next save upgrades it to v3.
    const auto upgraded = build("v1_up", [&](FitIniFile& f) { REQUIRE(save(f, back, "") == Save::wrote); });
    CHECK(upgraded.find("l Version = 3") != std::string::npos);
}

TEST_CASE("Career v3: the save name, the pack key, ALL MAPS and the contract's title survive a real FIT round trip") {
    State company; REQUIRE(company.start("Round Trip", 5000, Order::allMaps));
    company.saveName = "Career_Round_Trip";
    company.completed = {"mc2_05", "some-pack/mc2_05"};                       // the same map name in the base game and in a pack are two wins
    MissionSource source{"", "mc2_07", "cv1-0123456789abcdef", "Marsh Weather Service", "Complete the main objectives", 25000, true, "Seven", "mc2career"};
    REQUIRE(company.accept({company.nextId, source, 2}));
    const auto bytes = build("v3_rt", [&](FitIniFile& f) { REQUIRE(save(f, company, "") == Save::wrote); });
    State back;
    withFile("v3_rtr", bytes, [&](FitIniFile& f) { REQUIRE(read(f, back) == Read::ok); });
    CHECK(back.order == Order::allMaps);
    CHECK(back.saveName == company.saveName);
    CHECK(back.completed == company.completed);
    REQUIRE(back.contract);
    CHECK(back.contract->source.title == "Seven");
    CHECK(back.contract->source.campaign == "mc2career");
    const auto again = build("v3_rt2", [&](FitIniFile& f) { REQUIRE(save(f, back, "") == Save::wrote); });
    CHECK(again == bytes);
    // A name that is no plain file name, and ALL MAPS in a version 2 block, are refused as damage: the block is kept raw.
    State state;
    withFile("v3_path", replaceOnce(bytes, "\"Career_Round_Trip\"", "\"..\\\\After_Mission\""), [&](FitIniFile& f) { CHECK(read(f, state) == Read::bad); });
    withFile("v3_as2", replaceOnce(bytes, "l Version = 3", "l Version = 2"), [&](FitIniFile& f) { CHECK(read(f, state) == Read::bad); });
}

TEST_CASE("Career v3: win 257 settles and drops the oldest win") {
    State s; REQUIRE(s.start("Long Company", 0, Order::allMaps));
    MissionSource source{"", "m", "cv1-1", "e", "o", 0, true};
    for (long i = 0; i <= maxCompleted; ++i) {
        source.mission = "map" + std::to_string(i);
        REQUIRE(s.accept({s.nextId, source, 1}));
        REQUIRE(s.launch(source));
        REQUIRE(s.finish(s.contract->id, {true, 0}));
        REQUIRE(s.settle(s.contract->id, 0));
    }
    CHECK(std::ssize(s.completed) == maxCompleted);
    CHECK(s.completed.front() == "map1");
    CHECK(s.completed.back() == "map256");
    CHECK(valid(s));
}

TEST_CASE("Career v2: settle records a won mission once; a loss records nothing") {
    State s; REQUIRE(s.start("Rec Company", 50000));
    CatalogGenerator generator(catalog);
    REQUIRE(s.accept(generator.offers(s).at(0)));
    REQUIRE(s.launch(catalog[0]));
    REQUIRE(s.finish(s.contract->id, {false, 0}));
    REQUIRE(payAndSettle(s, s.contract->id));
    CHECK(s.completed.empty());
    for (int i = 0; i < 2; ++i) {
        REQUIRE(s.accept(generator.offers(s).at(0)));
        REQUIRE(s.launch(catalog[0]));
        REQUIRE(s.finish(s.contract->id, {true, 0}));
        REQUIRE(payAndSettle(s, s.contract->id));
    }
    CHECK(s.completed == std::vector<std::string>{"fixture_mission"});
    CHECK(valid(s));
    State dup = s; dup.completed.push_back("fixture_mission");
    CHECK_FALSE(valid(dup));
    State badOrder = s; badOrder.order = static_cast<Order>(5);
    CHECK_FALSE(valid(badOrder));
}

TEST_CASE("Career: finish settle save accept second contract, through a real FIT file") {
    State company = rosterCompany();
    CatalogGenerator generator(catalog);
    REQUIRE(company.accept(generator.offers(company).at(0)));
    const auto id = company.contract->id;
    CHECK_FALSE(payAndSettle(company, id));
    REQUIRE(company.launch(catalog[0]));
    REQUIRE(company.finish(id, {true, 3000}));
    // Interrupted at debrief: save, reload, settle, save, reload.
    const auto first = build("loop1", [&](FitIniFile& f) { REQUIRE(save(f, company, "") == Save::wrote); });
    State restored;
    withFile("loop1r", first, [&](FitIniFile& f) { REQUIRE(read(f, restored) == Read::ok); });
    REQUIRE(payAndSettle(restored, id));
    CHECK(restored.funds == 122000);
    CHECK(restored.day == 1);
    CHECK(restored.reputation == 1);
    CHECK_FALSE(payAndSettle(restored, id));
    const auto second = build("loop2", [&](FitIniFile& f) { REQUIRE(save(f, restored, "") == Save::wrote); });
    State again;
    withFile("loop2r", second, [&](FitIniFile& f) { REQUIRE(read(f, again) == Read::ok); });
    CHECK(again.pilots.at(0).id == "pilot-a");
    CHECK(again.pilots.at(1).readyDay == 2);
    CHECK(again.mechs.at(0).pilot == "pilot-a");
    CHECK(again.mechs.at(1).pilot.empty());
    CHECK_FALSE(payAndSettle(again, id));
    REQUIRE(again.accept(generator.offers(again).at(0)));
    CHECK(again.contract->id == id + 1);
    REQUIRE(again.launch(catalog[0]));
    REQUIRE(again.finish(id + 1, {false, 5000}));
    REQUIRE(payAndSettle(again, id + 1));
    CHECK(again.funds == 117000);
    CHECK(again.reputation == 0);
}

TEST_CASE("Career: a save taken in debrief reloads in debrief and settles exactly once, funds equal to the ledger") {
    // Astra HIGH (312 r3): MissionResults::end() autosaves at debrief; the load must hand the player the settle step, not a lost contract.
    State company = rosterCompany();
    CatalogGenerator generator(catalog);
    REQUIRE(company.accept(generator.offers(company).at(0)));
    const auto id = company.contract->id;
    REQUIRE(company.launch(catalog[0]));
    REQUIRE(company.finish(id, {true, 3000}));
    long ledger = company.funds;   // the logistics C-bills the career mirrors
    const auto bytes = build("debrief_reload", [&](FitIniFile& f) { REQUIRE(save(f, company, "") == Save::wrote); });
    State loaded;
    withFile("debrief_reloadr", bytes, [&](FitIniFile& f) { REQUIRE(read(f, loaded) == Read::ok); });
    CHECK(loaded.phase == Phase::debrief);
    CHECK(loaded.funds == ledger);
    const long delta = loaded.settlementDelta();
    ledger += delta;   // the ledger is paid once ...
    REQUIRE(loaded.settle(id, ledger));
    CHECK(loaded.funds == ledger);   // ... and the mirror equals it
    CHECK_FALSE(loaded.settle(id, ledger + delta));   // a second settle is refused: no double payout
    CHECK(loaded.funds == ledger);
}

TEST_CASE("Career: an inactive career writes nothing (a no-career save is byte-identical)") {
    const auto without = build("none_a", [](FitIniFile&) {});
    const auto withCall = build("none_b", [](FitIniFile& f) { CHECK(save(f, State{}, "") == Save::nothing); });
    CHECK(without == withCall);
    CHECK(without.find("[Career]") == std::string::npos);
    State untouched; untouched.company = "keep"; untouched.funds = 7;
    withFile("none_r", without, [&](FitIniFile& f) { CHECK(read(f, untouched) == Read::absent); });
    CHECK(untouched.company == "keep");   // a legacy save with no block leaves the caller's state to the caller
    CHECK(untouched.funds == 7);
}

TEST_CASE("Career: an unreadable block never fails the load, is kept raw, and is written back verbatim") {
    const State company = rosterCompany();
    const auto good = build("bad_good", [&](FitIniFile& f) { REQUIRE(save(f, company, "") == Save::wrote); });
    const std::vector<std::pair<const char*, std::string>> damaged{
        {"future version", replaceOnce(good, "l Version = 3", "l Version = 4")},
        {"old version", replaceOnce(good, "l Version = 3", "l Version = 0")},
        {"bad order", replaceOnce(good, "l Order = 0", "l Order = 7")},
        {"duplicate win", replaceOnce(good, "st Completed1 = \"acb_carver_02\"", "st Completed1 = \"acb_carver_01\"")},
        {"negative count", replaceOnce(good, "l PilotCount = 2", "l PilotCount = -1")},
        {"missing key", replaceOnce(good, "l Funds = 100000", "l Fundz = 100000")},
        {"dangling pilot", replaceOnce(good, "st MechPilot0 = \"pilot-a\"", "st MechPilot0 = \"nobody\"")},
        {"unknown sector", replaceOnce(good, "ember_quay", "nowhere")},
    };
    for (const auto& [why, bytes] : damaged) {
        CAPTURE(why);
        State state; state.company = "untouched";
        std::string raw;
        withFile("bad_r", bytes, [&](FitIniFile& f) {
            CHECK(read(f, state) == Read::bad);
            const auto kept = capture(f);
            CHECK_FALSE(kept.lost);
            raw = kept.raw;
        });
        CHECK(state.company == "untouched");          // transactional: nothing half-applied
        REQUIRE_FALSE(raw.empty());
        CHECK(raw.find("[") == std::string::npos);     // the body only, ends before any next block
        CHECK(raw.find("FITend") == std::string::npos);
        // Next save with the career inactive re-emits the kept block; the file after that still carries every original line.
        const auto resaved = build("bad_w", [&](FitIniFile& f) { CHECK(save(f, State{}, raw) == Save::kept_raw); });
        State viaResave;
        withFile("bad_rr", resaved, [&](FitIniFile& f) { CHECK(read(f, viaResave) == Read::bad); });   // still unreadable, not "healed" or dropped
        std::string raw2;
        withFile("bad_rc", resaved, [&](FitIniFile& f) { raw2 = capture(f).raw; });
        CHECK(raw2 == raw);
    }
}

TEST_CASE("Career: a small unreadable block survives a large block after it") {
    const State company = rosterCompany();
    const auto bytes = replaceOnce(build("big_after", [&](FitIniFile& f) {
        REQUIRE(save(f, company, "") == Save::wrote);
        REQUIRE(f.writeBlock("Padding") == 13);
        const auto pad = padLines(3u << 20);
        REQUIRE(f.write(reinterpret_cast<unsigned char*>(const_cast<char*>(pad.data())), pad.size()) == static_cast<long>(pad.size()));
    }), "l Version = 3", "l Version = 4");
    const std::string original = careerBody(bytes, "[Padding]");
    Kept kept;
    withFile("big_after_r", bytes, [&](FitIniFile& f) {
        State state;
        CHECK(read(f, state) == Read::bad);
        kept = capture(f);
    });
    CHECK_FALSE(kept.lost);
    CHECK(kept.raw == original);                       // every original byte, compared with the file, not with another capture
    const auto resaved = build("big_after_w", [&](FitIniFile& f) { CHECK(resave(f, kept) == Save::kept_raw); });
    CHECK(careerBody(resaved, "FITend") == original);
}

TEST_CASE("Career: an unreadable block too large to keep is never silently dropped by the next save") {
    const State company = rosterCompany();
    // An unknown-version career body past the keep bound: the load cannot keep it, so the next save must refuse rather than omit it.
    const auto bytes = replaceOnce(build("big_body", [&](FitIniFile& f) {
        REQUIRE(save(f, company, "") == Save::wrote);
        const auto pad = padLines(maxRawBytes + 1);
        REQUIRE(f.write(reinterpret_cast<unsigned char*>(const_cast<char*>(pad.data())), pad.size()) == static_cast<long>(pad.size()));
    }), "l Version = 3", "l Version = 4");
    Kept kept;
    withFile("big_body_r", bytes, [&](FitIniFile& f) {
        State state;
        CHECK(read(f, state) == Read::bad);
        kept = capture(f);
    });
    CHECK(kept.raw.empty());
    Save outcome = Save::wrote;
    build("big_body_w", [&](FitIniFile& f) { outcome = resave(f, kept); });
    CHECK(outcome != Save::nothing);                   // the save that would replace the only copy is refused
    CHECK(outcome != Save::wrote);
    CHECK(outcome != Save::kept_raw);
}

TEST_CASE("Career: invariants are checked before the first byte is written") {
    State bad = rosterCompany();
    bad.mechs.push_back({"mech-c", "pilot-a", 0});     // one pilot, two mechs
    CHECK_FALSE(valid(bad));
    const auto baseline = build("inv_a", [](FitIniFile&) {});
    const auto attempt = build("inv_b", [&](FitIniFile& f) { CHECK(save(f, bad, "") == Save::invalid); });
    CHECK(attempt == baseline);                         // no partial block, nothing at all
    State dup = rosterCompany(); dup.pilots.push_back({"pilot-a", 0});
    CHECK_FALSE(valid(dup));
    State dangling = rosterCompany(); dangling.mechs[1].pilot = "ghost";
    CHECK_FALSE(valid(dangling));
    State many = rosterCompany();
    for (int i = 0; i < 300; ++i) many.pilots.push_back({"p" + std::to_string(i), 0});
    CHECK_FALSE(valid(many));
    State quote = rosterCompany(); quote.company = "Bad \"Name\"";
    CHECK_FALSE(valid(quote));
    State later = rosterCompany(); later.pilots.back().id = "ok\nnot";   // a late bad string must not leave a half block
    CHECK_FALSE(valid(later));
    CHECK(valid(rosterCompany()));
}

TEST_CASE("Career: mutators keep the state inside what the archive accepts") {
    State s;
    CHECK_FALSE(s.start("bad\"name", 1));
    CHECK_FALSE(s.start("", 1));
    s.day = 40; s.reputation = 9; s.pilots.push_back({"stale", 0});
    REQUIRE(s.start("Fresh", 5));                       // a start never leaks earlier fields
    CHECK(s.day == 0); CHECK(s.reputation == 0); CHECK(s.pilots.empty());
    Contract c{1, catalog[0], 1};
    auto unapproved = c; unapproved.source.approved = false;
    CHECK_FALSE(s.accept(unapproved));                  // an unqualified source can never be frozen
    auto badText = c; badText.source.employer = "two\nlines";
    CHECK_FALSE(s.accept(badText));
    REQUIRE(s.accept(c));
    REQUIRE(s.launch(catalog[0]));
    REQUIRE(s.finish(1, {true, 0}));
    s.reputation = maxReputation;
    CHECK_FALSE(payAndSettle(s, 1));                           // a settle that would pass the archive bound is refused
    s.reputation = 0;
    REQUIRE(payAndSettle(s, 1));
    CHECK(valid(s));
}

TEST_CASE("Career: catalog offers filter approval and fingerprint, and rotate deterministically") {
    MissionSource a{"m", "one", "fp1", "e", "o", 1, true}, b{"m", "two", "fp2", "e", "o", 2, true};
    MissionSource unapproved{"m", "three", "fp3", "e", "o", 3, false}, nofp{"m", "four", "", "e", "o", 4, true};
    const std::array<MissionSource, 4> all{{a, unapproved, b, nofp}};
    State board; REQUIRE(board.start("Co", 0));
    const auto offers = CatalogGenerator(all).offers(board);
    REQUIRE(offers.size() == 2);                          // only approved + fingerprinted
    CHECK(offers[0].source.mission == "two");             // seed 1 + nextId 1 - 1 = 1 -> offset 1 of 2
    CHECK(offers[1].source.mission == "one");
    board.seed = 2;
    CHECK(CatalogGenerator(all).offers(board)[0].source.mission == "one");
    CHECK(CatalogGenerator(std::span(&reduxPreview, 1)).offers(board).empty());   // the preview source is unapproved with no fingerprint
    CHECK(CatalogGenerator(all).offers(State{}).empty());                         // phase gate
}

// SAVE-SPECIAL-AREA-STRIDE-1216 (Fable save review M2). Production pin, RED on base: LogisticsData::save logged an invalid career
// and returned 0, so saveStaged replaced the previous save with one that has no [Career] block.
TEST_CASE("Career: LogisticsData::save refuses the whole save when the career is invalid") {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/code/logisticsdata_save.cpp", std::ios::binary);
    REQUIRE(in.good());
    const std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const size_t at = src.find("case mc2::career::Save::invalid:");
    REQUIRE(at != std::string::npos);
    const size_t end = src.find("case ", at + 5);
    const size_t dflt = src.find("default:", at);
    const std::string arm = src.substr(at, std::min(end, dflt) - at);
    CHECK(arm.find("return BAD_WRITE_ERR") != std::string::npos);
    CHECK(arm.find("break") == std::string::npos);
    // The quicksave embeds the logistics FIT: its writer must fail the staged save on that error, not ignore it.
    std::ifstream q(std::string(MC2_REPO_ROOT) + "/code/saveload.cpp", std::ios::binary);
    REQUIRE(q.good());
    const std::string qs((std::istreambuf_iterator<char>(q)), std::istreambuf_iterator<char>());
    CHECK(qs.find("\tLogisticsData::instance->save(tmpSaveFile);") == std::string::npos);
    CHECK(qs.find("logisticsResult = LogisticsData::instance->save(tmpSaveFile)") != std::string::npos);
    CHECK(qs.find("&& logisticsResult == 0") != std::string::npos);
}

TEST_CASE("Career r4: a frozen contract is dropped back to the board, through a real FIT file, and picked again") {
    State company = rosterCompany();
    CatalogGenerator generator(catalog);
    const auto offer = generator.offers(company).at(0);
    REQUIRE(company.accept(offer));
    const auto frozen = build("cancel_a", [&](FitIniFile& f) { REQUIRE(save(f, company, "") == Save::wrote); });
    State restored;
    withFile("cancel_ar", frozen, [&](FitIniFile& f) { REQUIRE(read(f, restored) == Read::ok); });
    REQUIRE(restored.phase == Phase::ready);
    REQUIRE(restored.cancel());                                                 // a loaded frozen contract can be dropped too
    CHECK(restored.phase == Phase::board);
    CHECK_FALSE(restored.contract.has_value());
    CHECK(restored.nextId == offer.id);                                         // the same board is offered again
    CHECK_FALSE(restored.cancel());                                             // nothing left to drop
    const auto dropped = build("cancel_b", [&](FitIniFile& f) { REQUIRE(save(f, restored, "") == Save::wrote); });
    State back;
    withFile("cancel_br", dropped, [&](FitIniFile& f) { REQUIRE(read(f, back) == Read::ok); });
    REQUIRE(back.accept(generator.offers(back).at(0)));
    CHECK(back.contract->id == offer.id);
    REQUIRE(back.launch(catalog[0]));
    CHECK_FALSE(back.cancel());                                                 // a deployed contract cannot be dropped
}
