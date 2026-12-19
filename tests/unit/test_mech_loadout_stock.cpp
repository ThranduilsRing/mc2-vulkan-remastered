// M3 review (P1-2): the real BattleMech::resetComponents and destroyBodyLocation on a STOCK variant (no lab-authored
// location) keep the legacy sequential mount and per-item damage; a location-mounted variant force-disables the lost
// location. Trigger: code/mech_loadout.cpp, code/mech_damage.cpp, code/mech_location_table.h, code/mech_weapons.cpp.
#include "doctest.h"
#include "mech.h"
#include "contact.h"
#include "warrior.h"
#include "mech_value_codec.h"
#include "mech_location_table.h"
#include <cstring>
#include <memory>
#include <vector>

extern char MechHitLocationTable[NUM_MECH_HIT_SECTIONS * NUM_MECH_HIT_ARCS * NUM_MECH_ARMOR_LOCATIONS]; // mech_internal.h clashes with mech_location_table.h

namespace loadout_stock_test {
template <class Tag, auto Member> struct Peek { friend constexpr decltype(Member) peek(Tag) { return Member; } };
struct TagForm { friend constexpr ComponentFormType MasterComponent::* peek(TagForm); };
struct TagHealth { friend constexpr char MasterComponent::* peek(TagHealth); };
struct TagDisable { friend constexpr char MasterComponent::* peek(TagDisable); };
template struct Peek<TagForm, &MasterComponent::form>;
template struct Peek<TagHealth, &MasterComponent::health>;
template struct Peek<TagDisable, &MasterComponent::disableLevel>;

enum : long { ENGINE = 1, LASER = 2, AC = 3, AC_AMMO = 4, SRM = 5, SRM_AMMO = 6, kMasters = 7 };

struct Fixture {
    MasterComponent masters[kMasters];
    MasterComponent* oldMasters = MasterComponent::masterList;
    bool oldInitialize = GameObject::initialize;
    std::unique_ptr<SensorSystemManager> oldSensors = std::move(SensorManager);
    MechWarrior* oldPilot = MechWarrior::warriorList[0];
    MechWarrior pilot;
    Fixture() {
        GameObject::initialize = true;
        SensorManager = std::make_unique<SensorSystemManager>();
        SensorManager->init(false);
        auto set = [&](long id, ComponentFormType form) {
            masters[id].*peek(TagForm{}) = form;
            masters[id].*peek(TagHealth{}) = 5;
            masters[id].*peek(TagDisable{}) = 3; // two hits do not disable; the third does (health stays above 0)
            masters[id].setWeaponDamage(5.0f);
            masters[id].setWeaponRecycleTime(1.0f);
            masters[id].setWeaponRange(0);
        };
        masters[0].setSensorRange(0);
        set(ENGINE, COMPONENT_FORM_ENGINE);
        set(LASER, COMPONENT_FORM_WEAPON_ENERGY);
        set(AC, COMPONENT_FORM_WEAPON_BALLISTIC);
        set(AC_AMMO, COMPONENT_FORM_AMMO);
        set(SRM, COMPONENT_FORM_WEAPON_MISSILE);
        set(SRM_AMMO, COMPONENT_FORM_AMMO);
        masters[AC].setWeaponAmmoMasterId(AC_AMMO);
        masters[SRM].setWeaponAmmoMasterId(SRM_AMMO);
        MasterComponent::masterList = masters;
        MechWarrior::warriorList[0] = &pilot;
    }
    ~Fixture() {
        MechWarrior::warriorList[0] = oldPilot;
        MasterComponent::masterList = oldMasters;
        SensorManager = std::move(oldSensors);
        GameObject::initialize = oldInitialize;
    }
};

struct StubAppearance : Appearance {
    void setObjectParameters(const glm::vec3&, float, long, long, long) override {}
};

struct Mech : BattleMech {
    BattleMechType type;
    Mech() { type.setAppearanceTypeName("loadout-stock-test-missing"); }
    ObjectTypePtr getObjectType() override { return &type; }
    void start() {
        mc2::save::MechRecord seed;
        seed.value.teamId = -1;
        seed.value.screenPos = Stuff::Vector4D(0, 0, 0, 0);
        seed.load(*this);
        SensorManager->freeSensor(sensorSystem); sensorSystem = nullptr;
        adoptAppearance(std::make_unique<StubAppearance>());
    }
    bool load(std::vector<long> items, std::vector<int> locations) {
        setPendingComponentLocations(locations);
        return resetComponents(static_cast<long>(items.size()), items.data());
    }
    ~Mech() { releaseAppearance(); }
};
}

TEST_CASE("mech loadout/rejects exhaustion without changing the deployed equipment") {
    using namespace loadout_stock_test;
    using namespace mc2::loadout;
    Fixture fixture;
    Mech mech;
    mech.start();
    REQUIRE(mech.load({ENGINE, LASER}, {-1, HEAD}));
    CHECK(mech.inventory[mech.numOther].bodyLocation == HEAD);
    // A full placed location spills (MECH-NO-DROP, #60); only exhausting every weapon/ammo slot rejects the loadout.
    CHECK_FALSE(mech.load(std::vector<long>(28, AC), std::vector<int>(28, LARM)));
    CHECK(mech.numWeapons == 1);
    CHECK(mech.inventory[mech.numOther].bodyLocation == HEAD);
    REQUIRE(mech.load(std::vector<long>(27, AC), {}));
    CHECK_FALSE(mech.load(std::vector<long>(28, AC), {}));
    CHECK(mech.numWeapons == 27);
    CHECK(mech.numAmmos == 27);
}

TEST_CASE("mech loadout/stock variant mounts weapons sequentially from slot 17 in table order") {
    using namespace loadout_stock_test;
    Fixture fixture;
    Mech mech;
    mech.start();
    mech.load({ENGINE, LASER, AC, SRM, LASER}, {-1, -1, -1, -1, -1});
    CHECK_FALSE(mech.weaponsMountedByLocation);

    // Legacy reference: the k-th weapon-or-ammo entry (a weapon's own ammo follows it) takes table slot 17+k.
    std::vector<long> byTable; // master id per slot offset from 17
    for (const long id : {long(LASER), long(AC), long(AC_AMMO), long(SRM), long(SRM_AMMO), long(LASER)}) byTable.push_back(id);
    CHECK(mech.numWeapons == 4);
    CHECK(mech.numAmmos == 2);
    long weaponOrdinal = 0, ammoOrdinal = 0;
    for (long k = 0; k < static_cast<long>(byTable.size()); ++k) {
        const long slot = 17 + k;
        const bool ammo = byTable[k] == AC_AMMO || byTable[k] == SRM_AMMO;
        const long inv = mech.ItemLocationToInvLocation[slot];
        REQUIRE(inv < 0xff);
        const long expect = ammo ? mech.numOther + mech.numWeapons + ammoOrdinal++ : mech.numOther + weaponOrdinal++;
        CHECK(inv == expect);
        CHECK(mech.inventory[inv].masterID == byTable[k]);
        CHECK(mech.inventory[inv].bodyLocation == mc2::loadout::kLogisticsTable[slot].bodyLocation);
    }
    CHECK(static_cast<unsigned char>(mech.ItemLocationToInvLocation[17 + byTable.size()]) == 0xff);
}

// GitHub #60 (0.1.4): a lab-edited stock mech maps its weapons round-robin from table slot 17 (mapLegacyLocations:
// LLEG4, LLEG5, RLEG3, RLEG4, RLEG5, ...), but a weapon's implicit ammo mounts in the weapon's own location. A
// weapon with ammo on the last right-leg entry asks RLEG for a fourth slot; with the chassis's fixed equipment
// (13 items: engine, gyro, actuators, cockpit, life support, shoulders, hips, sensors) holding the low table
// indices there is none, and 0.1.4 removed the whole mech from the mission. It must deploy, the ammo spilling over.
TEST_CASE("mech loadout/issue 60: a weapon's ammo past a full leg location spills instead of dropping the mech") {
    using namespace loadout_stock_test;
    using namespace mc2::loadout;
    Fixture fixture;
    Mech mech;
    mech.start();
    for (auto& slot : mech.ItemLocationToInvLocation) slot = 0xff;
    for (long i = 0; i < 13; ++i) mech.inventory[i].masterID = ENGINE;
    mech.numOther = 13;
    mech.numWeapons = mech.numAmmos = 0;
    REQUIRE(mech.load({ENGINE, LASER, LASER, LASER, LASER, AC, LASER}, {-1, LLEG, LLEG, RLEG, RLEG, RLEG, LARM}));
    CHECK(mech.weaponsMountedByLocation);
    CHECK(mech.numWeapons == 6);
    CHECK(mech.numAmmos == 1);
    long inRightLeg = 0;
    for (long i = mech.numOther; i < mech.numOther + mech.numWeapons + mech.numAmmos; ++i)
        if (mech.inventory[i].bodyLocation == RLEG) ++inRightLeg;
    CHECK(inRightLeg == 3);
}

TEST_CASE("mech loadout/destroyBodyLocation: stock keeps the per-item hit, location-mounted force-disables, empty location is safe") {
    using namespace loadout_stock_test;
    using namespace mc2::loadout;
    Fixture fixture;
    {   // Stock: the ammo bin in the left arm takes one hit, never the force-disable.
        Mech mech;
        mech.start();
        mech.load({ENGINE, AC_AMMO, AC_AMMO, AC_AMMO, AC_AMMO, AC_AMMO, AC_AMMO}, {-1, -1, -1, -1, -1, -1, -1});
        REQUIRE_FALSE(mech.weaponsMountedByLocation);
        const long armBin = mech.ItemLocationToInvLocation[22]; // table slot 22 = left arm, space 4
        REQUIRE(armBin < 0xff);
        REQUIRE(mech.inventory[armBin].bodyLocation == LARM);
        mech.destroyBodyLocation(MECH_BODY_LOCATION_LARM);
        CHECK(mech.inventory[armBin].health == 4);
        CHECK_FALSE(mech.inventory[armBin].disabled);
    }
    {   // Location-mounted: everything mounted in the lost location is disabled, other locations are untouched.
        Mech mech;
        mech.start();
        mech.load({ENGINE, AC_AMMO, AC_AMMO}, {-1, LARM, RARM});
        REQUIRE(mech.weaponsMountedByLocation);
        const long armBin = mech.ItemLocationToInvLocation[22];
        const long rightBin = mech.ItemLocationToInvLocation[26];
        REQUIRE(armBin < 0xff);
        REQUIRE(rightBin < 0xff);
        mech.destroyBodyLocation(MECH_BODY_LOCATION_LARM);
        CHECK(mech.inventory[armBin].disabled);
        CHECK_FALSE(mech.inventory[rightBin].disabled);
        CHECK(mech.inventory[rightBin].health == 5);
    }
    {   // A location with nothing mounted: no crash, nothing disabled.
        Mech mech;
        mech.start();
        mech.load({ENGINE, AC_AMMO}, {-1, LARM});
        const long armBin = mech.ItemLocationToInvLocation[22];
        mech.destroyBodyLocation(MECH_BODY_LOCATION_RTORSO);
        CHECK_FALSE(mech.inventory[armBin].disabled);
        CHECK(mech.inventory[armBin].health == 5);
    }
}

TEST_CASE("mech loadout/a one-leg loss with no pilot yet reports the status and keeps the radio call pending") {
    using namespace loadout_stock_test;
    Fixture fixture;
    Mech mech;
    mech.start();
    mech.pilot = nullptr;
    mech.body[MECH_BODY_LOCATION_RLEG].damageState = IS_DAMAGE_DESTROYED;
    CHECK(mech.calcLegStatus() == LEG_STATUS_IMPAIRED_RIGHT);
    CHECK_FALSE(mech.sentCrippledMsg);
    mech.legStatus = LEG_STATUS_NORMAL;
    mech.body[MECH_BODY_LOCATION_RLEG].damageState = IS_DAMAGE_NONE;
    mech.body[MECH_BODY_LOCATION_LLEG].damageState = IS_DAMAGE_DESTROYED;
    CHECK(mech.calcLegStatus() == LEG_STATUS_IMPAIRED_LEFT);
    CHECK_FALSE(mech.sentCrippledMsg);
}

TEST_CASE("mech loadout/a hit table row that totals under 100 yields no hit location, not index 11") {
    using namespace loadout_stock_test;
    Fixture fixture;
    Mech mech;
    mech.start();
    char saved[sizeof(MechHitLocationTable)];
    std::memcpy(saved, MechHitLocationTable, sizeof(saved));
    std::memset(MechHitLocationTable, 0, sizeof(MechHitLocationTable));
    const long hit = mech.calcHitLocation(nullptr, -1, ATTACKSOURCE_WEAPONFIRE, 0);
    std::memcpy(MechHitLocationTable, saved, sizeof(saved));
    CHECK(hit == -1);
}
