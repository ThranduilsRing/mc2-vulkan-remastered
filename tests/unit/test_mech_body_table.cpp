#include "doctest.h"
#include "mech_body_table.h"
#include <fstream>
#include <set>
#include <sstream>

using namespace mc2::bodies;

#ifndef MC2_REPO_ROOT
#error "MC2_REPO_ROOT must be defined by the build"
#endif

namespace {
std::map<std::string, std::string> realNames() {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/data/defs/bodies/names.fit", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return parseNames(ss.str());
}
Body body(const std::map<std::string, std::string>& n, Source s, const char* id, const char* stem, float tons = 75) {
    return {s, stem, canonOf(n, id), tons};
}
Mech mech(const std::map<std::string, std::string>& n, const char* stem, float tons = 75) { return {stem, canonOf(n, stem), tons}; }
const Wish kNewest{WishKind::Newest};
std::string stemOf(const Body* b) { return b ? b->stem : "stays"; }
}

TEST_CASE("bodies: names, newest, exact canon") {
    const auto n = realNames();
    std::vector<Body> t{body(n, Source::MW5, "mw5:madcat", "mw5_madcat"), body(n, Source::MW2, "mw2:timbrwlf", "mw2_timbrwlf")};
    CHECK(choose(t, mech(n, "madcat"), {}, "", "m", 1) == nullptr);
    CHECK(stemOf(choose(t, mech(n, "madcat"), kNewest, "", "m", 1)) == "mw5_madcat");
    t.push_back(body(n, Source::Clans, "mw5:timberwolf", "mw5_timberwolf"));
    CHECK(stemOf(choose(t, mech(n, "madcat"), kNewest, "", "m", 1)) == "mw5_timberwolf");
    // a name that only contains the other is another mech
    CHECK(choose({body(n, Source::MW4, "aa_mw4:madcat_mkii", "mkii")}, mech(n, "madcat"), kNewest, "", "m", 1) == nullptr);
    CHECK(choose(t, mech(n, "anubis"), kNewest, "", "m", 1) == nullptr);
}

TEST_CASE("bodies: one game, original, pick") {
    const auto n = realNames();
    std::vector<Body> t{body(n, Source::MW1, "aa_mw1:mar", "mw1_mar", 75), body(n, Source::MW1, "aa_mw1:loc", "mw1_loc", 20)};
    const Wish mw1{WishKind::OneGame, Source::MW1};
    CHECK(stemOf(choose(t, mech(n, "madcat"), mw1, "", "m", 1)) == "mw1_mar");
    t.erase(t.begin());
    CHECK(choose(t, mech(n, "madcat"), mw1, "", "m", 1) == nullptr);
    std::vector<Body> o{body(n, Source::Original, "madcat", "madcat")};
    CHECK(stemOf(choose(o, mech(n, "mw5_madcat"), {WishKind::Original}, "", "m", 1)) == "madcat");
    std::vector<Body> p{body(n, Source::MW1, "aa_mw1:mar", "mw1_mar"), body(n, Source::MW5, "mw5:marauder", "mw5_marauder")};
    CHECK(stemOf(choose(p, mech(n, "marauder"), kNewest, "mw1_mar", "m", 1)) == "mw1_mar");
    CHECK(stemOf(choose(p, mech(n, "marauder"), kNewest, "gone_pack", "m", 1)) == "mw5_marauder");
}

TEST_CASE("bodies: surprise does not depend on the order of the rows") {
    const auto n = realNames();
    std::vector<Body> a{body(n, Source::MW5, "mw5:madcat", "mw5_madcat"), body(n, Source::MW4, "aa_mw4:madcat", "mw4_madcat"),
                        body(n, Source::MW2, "mw2:timbrwlf", "mw2_timbrwlf")};
    std::vector<Body> b(a.rbegin(), a.rend());
    std::set<std::string> seen;
    for (int part = 1; part <= 40; ++part) {
        const auto r = stemOf(choose(a, mech(n, "madcat"), {WishKind::Surprise}, "", "m1", part));
        CHECK(r == stemOf(choose(b, mech(n, "madcat"), {WishKind::Surprise}, "", "m1", part)));
        seen.insert(r);
    }
    CHECK(seen.size() == 4);
    CHECK(stemOf(choose(a, mech(n, "madcat"), {WishKind::Surprise}, "", "m1", 1)) == "mw2_timbrwlf");
}

TEST_CASE("bodies: at most eight distinct types, failed loads do not count") {
    Body bodies[10];
    for (int i = 0; i < 10; ++i) bodies[i].stem = "b" + std::to_string(i + 1);
    std::vector<Want> list;
    for (int i : {4, 9, 0, 7, 2, 5, 8, 1, 6, 3}) list.push_back({i + 1, &bodies[i]});
    int tried = 0, dressed = 0;
    auto all = admit(list, [&](const Body&) { ++tried; return true; });
    for (auto& w : all) dressed += w.body != nullptr && w.part <= 8;
    CHECK(dressed == 8);
    CHECK(all[8].body == nullptr);
    CHECK(all[9].body == nullptr);
    tried = dressed = 0;
    all = admit(list, [&](const Body& b) { ++tried; return b.stem != "b3"; });
    for (auto& w : all) dressed += w.body != nullptr;
    CHECK(tried == 9);
    CHECK(dressed == 8);
    Body two[2] = {{Source::MW5, "x"}, {Source::MW5, "y"}};
    std::vector<Want> twelve;
    for (int i = 0; i < 12; ++i) twelve.push_back({i + 1, &two[i % 2]});
    dressed = 0;
    for (auto& w : admit(twelve, [](const Body&) { return true; })) dressed += w.body != nullptr;
    CHECK(dressed == 12);
}

TEST_CASE("bodies: stock mechs survive an overlay or a stock pack, vehicles and float tons are read right") {
    CHECK(csvSource(105, true, false) == Source::Original);
    CHECK(csvSource(-1, true, false) == std::nullopt);   // stock vehicle, or a table that is no chassis
    CHECK(csvSource(105, false, true) == Source::Community);
    CHECK(csvSource(105, false, false) == std::nullopt);   // a mod's own chassis is not stock
    CHECK(packageVehicle(3, std::nullopt) == true);
    CHECK(packageVehicle(2, std::nullopt) == false);
    CHECK(packageVehicle(2, true) == true);
    CHECK(packageVehicle(7, false) == std::nullopt);
    const std::vector<Body> t{{Source::MW1, "mw1_x", "x", 27.5f}};
    CHECK(choose(t, {"y", "y", 20.0f}, {WishKind::OneGame, Source::MW1}, "", "m", 1) != nullptr);   // 7.5 t apart, within 10
    const std::vector<Body> far{{Source::MW1, "mw1_x", "x", 30.005f}};
    CHECK(choose(far, {"y", "y", 20.0f}, {WishKind::OneGame, Source::MW1}, "", "m", 1) == nullptr);   // just over 10 t
    float tons = 0;
    int house = 0;
    CHECK(chassisCsv("HouseID,105\r\nMechName,Atlas,,Tonnage,52.5\r\nDescIndex,1\r\n", house, tons));
    CHECK(tons == 52.5f);
}

TEST_CASE("catalogue excludes non-chassis CSVs and reads the object class like the loader") {
    int house = 0;
    float tons = 0;
    CHECK(!chassisCsv("Component,Name\nAC2,x\n", house, tons));   // stock tables without a chassis header
    CHECK(!chassisCsv("Variant,Name\nAtlas,x\n", house, tons));   // a variant-only overlay
    CHECK(chassisCsv("HouseID,-1\nMechName,Tank,,Tonnage,20\n", house, tons));
    CHECK(house == -1);   // a vehicle: csvSource refuses it
    const std::string atlas = "HouseID,105\nMechName,Atlas,,Tonnage,100\nDescIndex,1\n";
    const std::string variants = "Variant,Name\nAtlas,x\n";
    const std::string tank = "HouseID,-1\nMechName,Tank,,Tonnage,20\n";
    // a mod's own header on top must not hide the stock mech; a variant-only or stock-vehicle stack is no body
    CHECK(csvBodySource({{false, false, "HouseID,1\nMechName,Atlas,,Tonnage,100\n"}, {true, false, atlas}}, tons) == Source::Original);
    CHECK(csvBodySource({{false, false, variants}, {true, false, atlas}}, tons) == Source::Original);
    CHECK(tons == 100.0f);
    CHECK(csvBodySource({{false, false, variants}, {true, false, tank}}, tons) == std::nullopt);
    CHECK(csvBodySource({{true, false, "Component,Name\nAC2,x\n"}}, tons) == std::nullopt);
    CHECK(csvBodySource({{false, true, atlas}}, tons) == Source::Community);
    CHECK(packageObjectType(true, false, 0) == 2);   // block without ObjectTypeNum
    CHECK(packageObjectType(false, false, 0) == 2);  // no block
    CHECK(packageObjectType(true, true, 3) == 3);
    CHECK(packageVehicle(packageObjectType(true, false, 0), std::nullopt) == false);
    CHECK(packageVehicle(packageObjectType(true, true, 3), std::nullopt) == true);
    CHECK(packageVehicle(packageObjectType(true, true, 3), false) == false);
    CHECK(packageVehicle(packageObjectType(true, true, 7), false) == std::nullopt);
}
