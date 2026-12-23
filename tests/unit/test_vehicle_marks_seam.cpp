// tests/unit/test_vehicle_marks_seam.cpp
// A vehicle chassis' marks as loadVariants reads them from its object fit: LogisticsChassis::readFoot and readVehicleCell compile
// verbatim from code/logisticsvariant_stats.cpp (the vehicle_marks slice in CMakeLists.txt) and read in-memory fits through the real
// FitIniFile. Storage, purchase and deployment draw the vehicle strip at this cell, the cell the salvage row draws.

#include "doctest.h"

#include <string>

#include "economy_rules.h"
#include "icon_registry.h"
#include "dobjtype.h"
#include "inifile.h"

namespace {

struct LogisticsChassis {
    long iconPictureIndex = -1;
    bool bMechObject = false;
    std::string iconSheet;
    static bool readFoot(FitIniFile& file, float tons, bool vehicle);
    void readVehicleCell(FitIniFile& file);
};

#include "vehicle_marks.inc"

std::string fit(const std::string& general) { return "FITini\r\n[General]\r\n" + general + "[Control]\r\nul DataType = 1\r\nFITend\r\n"; }

LogisticsChassis cell(std::string text) {
    FitIniFile file;
    REQUIRE(file.open(text.data(), static_cast<int>(text.size())) == NO_ERR);
    LogisticsChassis chassis;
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

TEST_CASE("vehicle marks seam: a helicopter (a mech object) keeps the cell and sheet its chassis CSV gave it") {
    // MCO AssaultCopter, stock ScoutCopter: ObjectTypeNum 2 (BATTLEMECH_TYPE), no General IconIndex. The mission draws them as mechs, from the
    // CSV's MechParts cell on the mech strip, so the vehicle strip cell is never assigned.
    const std::string tail = "[Control]\r\nul DataType = 1\r\nFITend\r\n";
    const auto typed = [&](int type, const std::string& general) {
        return cell("FITini\r\n[ObjectClass]\r\nl ObjectTypeNum = " + std::to_string(type) + "\r\n[General]\r\n" + general + tail);
    };
    const auto copter = typed(2, "f CurTonnage = 30\r\n");
    CHECK(copter.bMechObject);
    CHECK(copter.iconPictureIndex == -1);   // untouched (the stub's starting value)
    CHECK(copter.iconSheet.empty());
    CHECK(typed(2, "l IconIndex = 14\r\n").iconPictureIndex == -1);   // a mech object never reads General IconIndex
    // A ground vehicle (ObjectTypeNum 3) reads it, cell 0 when absent, on the vehicle strip.
    const auto tank = typed(3, "f CurTonnage = 30\r\n");
    CHECK_FALSE(tank.bMechObject);
    CHECK(tank.iconPictureIndex == 0);
    CHECK(tank.iconSheet == unit_icons::kVehicleStrip);
    CHECK(typed(3, "l IconIndex = 14\r\n").iconPictureIndex == 14);
}
