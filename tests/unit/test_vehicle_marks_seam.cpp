// tests/unit/test_vehicle_marks_seam.cpp
// A vehicle chassis' marks as loadVariants reads them from its object fit: LogisticsChassis::readFoot and readVehicleCell compile
// verbatim from code/logisticsvariant_stats.cpp (the vehicle_marks slice in CMakeLists.txt) and read in-memory fits through the real
// FitIniFile. Storage, purchase and deployment draw the vehicle strip at this cell, the cell the salvage row draws.

#include "doctest.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "economy_rules.h"
#include "icon_registry.h"
#include "dobjtype.h"
#include "inifile.h"

namespace {

struct LogisticsChassis {
    long iconPictureIndex = -1;
    bool bMechObject = false;
    long csvIconIndex = -1;
    void setTableCell(long icon);
    std::string iconSheet;
    static bool readFoot(FitIniFile& file, float tons, bool vehicle);
    void readVehicleCell(FitIniFile& file);
};

#include "vehicle_marks.inc"

std::string fit(const std::string& general) { return "FITini\r\n[General]\r\n" + general + "[Control]\r\nul DataType = 1\r\nFITend\r\n"; }

LogisticsChassis cell(std::string text, LogisticsChassis chassis = {}) {
    FitIniFile file;
    REQUIRE(file.open(text.data(), static_cast<int>(text.size())) == NO_ERR);
    chassis.readVehicleCell(file);
    return chassis;
}

bool foot(std::string text, float tons) {
    FitIniFile file;
    REQUIRE(file.open(text.data(), static_cast<int>(text.size())) == NO_ERR);
    return LogisticsChassis::readFoot(file, tons, true);
}

}

TEST_CASE("vehicle marks seam: a vehicle's IconIndex is its vehicle strip cell, no key is cell 0") {
    const auto lrm = cell(fit("f CurTonnage = 50\r\nl IconIndex = 14\r\n"));
    CHECK(lrm.iconPictureIndex == 14);
    CHECK(lrm.iconSheet == unit_icons::kVehicleStrip);
    const auto alacorn = cell(fit("f CurTonnage = 95\r\n"));
    CHECK(alacorn.iconPictureIndex == 0);
    CHECK(alacorn.iconSheet == unit_icons::kVehicleStrip);
    // MC2X packets write the key with a tab run before '='.
    CHECK(cell(fit("l IconIndex\t\t\t\t\t\t= 118\r\n")).iconPictureIndex == 118);
}

TEST_CASE("vehicle marks seam: the foot marks read as GroundVehicle reads them") {
    // mc2x-compat object2.pak #242 PoweredArmor and #243 forklift: the forklift's PathLocks line is a comment, so PathLocks is TRUE.
    CHECK(foot(fit("b IsSensorContact\t\t= TRUE\r\nb PathLocks\t \t\t\t\t= FALSE\r\n"), 2));
    CHECK_FALSE(foot(fit("b MineSweeper\t\t\t\t\t=FALSE\r\n//b PathLocks\t\t\t\t\t\t\t=FALSE\r\n"), 2));
    CHECK(foot(fit("b IsSensorContact = FALSE\r\nb PathLocks = FALSE\r\n"), 5));   // stock PoweredArmor
    CHECK_FALSE(foot(fit("b IsSensorContact = TRUE\r\nb PathLocks = FALSE\r\n"), 5));   // stock Jeep
    CHECK_FALSE(foot(fit("b IsSensorContact = FALSE\r\n"), 70));   // IceRunner
}

TEST_CASE("vehicle marks seam: a helicopter (a mech object) takes its chassis CSV's cell back from the campaign table") {
    // MCO AssaultCopter: ObjectTypeNum 2 (BATTLEMECH_TYPE), no General IconIndex, CSV MechParts cell 26 (what the mission's BattleMech draws),
    // and an unlocks.fit [Vehicles] entry whose Icon is 0 (stock lightcopter, supplycopter) or 27 on the MC2X sheet (aerospotter).
    const std::string tail = "[Control]\r\nul DataType = 1\r\nFITend\r\n";
    const auto typed = [&](int type, const std::string& general, LogisticsChassis chassis) {
        return cell("FITini\r\n[ObjectClass]\r\nl ObjectTypeNum = " + std::to_string(type) + "\r\n[General]\r\n" + general + tail, chassis);
    };
    const auto parsed = [] { LogisticsChassis c; c.iconPictureIndex = 26; return c; };   // LogisticsChassis::init: the CSV's cell
    // Table Icon = 0: the table's cell is 0; the object takes 26 back, on the template's (mech) sheet.
    auto table0 = parsed(); table0.setTableCell(0);
    CHECK(table0.iconPictureIndex == 0);
    const auto copter0 = typed(2, "f CurTonnage = 30\r\n", table0);
    CHECK(copter0.bMechObject);
    CHECK(copter0.iconPictureIndex == 26);
    CHECK(copter0.iconSheet.empty());
    // Table Icon = 27 forces the MC2X sheet: also taken back.
    auto table27 = parsed(); table27.setTableCell(27);
    CHECK(table27.iconSheet == "data/art/mc2x_mechicons.tga");
    const auto copter27 = typed(2, "l IconIndex = 14\r\n", table27);   // a mech object never reads General IconIndex
    CHECK(copter27.iconPictureIndex == 26);
    CHECK(copter27.iconSheet.empty());
    // No table entry: the CSV's cell was never replaced and stays.
    const auto plain = typed(2, "f CurTonnage = 30\r\n", parsed());
    CHECK(plain.bMechObject);
    CHECK(plain.iconPictureIndex == 26);
    // A second table call does not lose the CSV's cell.
    auto twice = parsed(); twice.setTableCell(5); twice.setTableCell(0);
    CHECK(typed(2, "", twice).iconPictureIndex == 26);
    // A ground vehicle (ObjectTypeNum 3) reads its fit's IconIndex (0 when absent) on the vehicle strip, whatever the table says.
    const auto tank = typed(3, "f CurTonnage = 30\r\n", table27);
    CHECK_FALSE(tank.bMechObject);
    CHECK(tank.iconPictureIndex == 0);
    CHECK(tank.iconSheet == unit_icons::kVehicleStrip);
    CHECK(typed(3, "l IconIndex = 14\r\n", parsed()).iconPictureIndex == 14);
}

TEST_CASE("vehicle marks seam: LogisticsChassis::init reaches the campaign table's cell only through setTableCell") {
    // init is not compiled into a test; a source scan keeps the table call from going back to a bare iconPictureIndex write
    // (that drops a helicopter's CSV cell).
    std::ifstream in(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "code" / "logisticsvariant.cpp", std::ios::binary);
    REQUIRE(in.good());
    const std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(src.find("if ( tableVehicle ) setTableCell( tableVehicle->icon );") != std::string::npos);
    CHECK(src.find("iconPictureIndex = tableVehicle->icon") == std::string::npos);
}
