// Trigger: code/career_salvage.h, VehicleStockpile::take (code/economy_rules.h), LogisticsData::careerVehicleSales / careerSpareMechs /
// sellCareerVehicle / sellCareerMech (code/logisticsdata_career.cpp), drawSalvage (code/career_preview.h).
// GAMEPLAY-18.15 career C7: the salvage economy between contracts; every sale paid into the C-bills once, funds mirror.
#include "doctest.h"
#include "career_launch.h"
#include "career_salvage.h"
#include <fstream>
#include <iterator>
#include <string>

using namespace mc2::career;

namespace {
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + rel, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
std::string function(const std::string& src, const char* head) {
    const auto at = src.find(head);
    REQUIRE(at != std::string::npos);
    return src.substr(at, src.find("\n}\n", at) - at);
}
}

TEST_CASE("Career salvage: a vehicle sells for half its salvage cost under the game's salvage rule") {
    CHECK(vehicleSalePrice(100000, mc2::rules::kSalvageMC2) == 40000);        // 0.8 x 1/2
    CHECK(vehicleSalePrice(100000, mc2::rules::kSalvageGenerous) == 30000);   // 0.6 x 1/2
    CHECK(vehicleSalePrice(100000, mc2::rules::kSalvageScarce) == 50000);     // 1.0 x 1/2
    CHECK(vehicleSalePrice(0, mc2::rules::kSalvageMC2) == 0);
    CHECK(vehicleSalePrice(-5, mc2::rules::kSalvageMC2) == 0);
    CHECK(vehicleSalePrice(2000000000, mc2::rules::kSalvageScarce) == maxFee);
}

TEST_CASE("Career salvage: the stockpile gives up one unit per sale and drops an empty kind") {
    mc2::rules::VehicleStockpile stock;
    stock.add("Harasser", 2); stock.add("Swiftwind");
    CHECK(stock.take("Harasser"));
    CHECK(stock.held.at("Harasser") == 1);
    CHECK(stock.take("Harasser"));
    CHECK_FALSE(stock.held.contains("Harasser"));
    CHECK_FALSE(stock.take("Harasser"));
    CHECK_FALSE(stock.take("Nothing"));
    CHECK(stock.total() == 1);
}

TEST_CASE("Career salvage: sales are refused mid-contract, for what the company does not hold, and past the save bound") {
    State s; REQUIRE(s.start("Salvage Company", 1000));
    CHECK(saleRefusal(s, true, 40000, s.funds).empty());
    CHECK(saleRefusal(s, false, 40000, s.funds) == "the company does not hold this");
    CHECK(saleRefusal(s, true, -1, s.funds) == "the price is out of range");
    CHECK(saleRefusal(s, true, 40000, maxMoney - 10) == "the C-bills would pass the save bound");
    CHECK(saleRefusal(State{}, true, 1, 0) == "no career is running");
    const std::array<MissionSource, 1> catalog{{{"fixture-mod", "fixture_mission", "fp", "Ember Quay Cooperative", "Hold", 0, true}}};
    REQUIRE(s.accept(CatalogGenerator(catalog).offers(s).at(0)));
    CHECK(saleRefusal(s, true, 1, s.funds) == "finish or settle the contract before selling");
}

TEST_CASE("Career salvage: the adapter pays once and mirrors; mechs sell only through the stock sellMech, never from the force group") {
    const std::string src = readSource("/code/logisticsdata_career.cpp");
    const std::string vehicle = function(src, "std::string LogisticsData::sellCareerVehicle(");
    const auto refusal = vehicle.find("cr::saleRefusal(");
    const auto take = vehicle.find("vehicleStock.take( name )");
    const auto pay = vehicle.find("addCBills( static_cast<int>( price ) )");
    const auto mirror = vehicle.find("cr::mirrorFunds( career, getCBills() )");
    REQUIRE(refusal != std::string::npos); REQUIRE(take != std::string::npos); REQUIRE(pay != std::string::npos);
    REQUIRE(mirror != std::string::npos);
    CHECK(refusal < take); CHECK(take < pay); CHECK(pay < mirror);
    const std::string mech = function(src, "std::string LogisticsData::sellCareerMech(");
    CHECK(mech.find("for ( LogisticsMech* m : careerSpareMechs() )") != std::string::npos);
    CHECK(mech.find("sellMech( spare )") != std::string::npos);
    CHECK(mech.find("addCBills") == std::string::npos);      // sellMech pays; nothing is paid twice
    const std::string spares = function(src, "std::vector<LogisticsMech*> LogisticsData::careerSpareMechs(");
    CHECK(spares.find("!mech->getForceGroup() && !isVehicleUnit( mech.get() ) && mech.get() != currentlyModifiedMech") != std::string::npos);
    const std::string hub = function(readSource("/code/career_preview.h"), "inline void drawSalvage(");
    CHECK(hub.find("data.sellCareerVehicle(v.name)") != std::string::npos);
    CHECK(hub.find("data.sellCareerMech(name)") != std::string::npos);
    CHECK(hub.find("break;") != std::string::npos);           // stale inventory pointers are never touched after a sale
    CHECK(hub.find("sellMech(") == std::string::npos);        // only the adapter's sellCareerMech, never the bare stock sale
}
