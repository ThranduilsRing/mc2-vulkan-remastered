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

// 974: exercise the production FIT repair loader, not just setLoadout. This target
// links the game objects (mc2_authored_order_seam); no window or mounted assets.
#include "logisticsdata.h"
#include "logisticsvariant.h"
#include "rules_switch.h"
#include "inifile.h"
#include <filesystem>
#include <chrono>
#include <set>

namespace repair974 {
template<class Tag, auto Member> struct Peek { friend constexpr decltype(Member) peek(Tag) { return Member; } };
using Parts = std::deque<LogisticsComponent>;
using Variants = std::vector<std::unique_ptr<LogisticsVariant>>;
#define ACCESS974(Tag, Owner, Type, Member) \
    struct Tag { friend constexpr Type Owner::* peek(Tag); }; \
    template struct Peek<Tag, &Owner::Member>;
ACCESS974(PartList, LogisticsData, Parts, components)
ACCESS974(VariantList, LogisticsData, Variants, variants)
ACCESS974(PartId, LogisticsComponent, int, ID)
ACCESS974(PartType, LogisticsComponent, int, Type)
ACCESS974(PartW, LogisticsComponent, int, iconX)
ACCESS974(PartH, LogisticsComponent, int, iconY)
ACCESS974(PartWeight, LogisticsComponent, float, weight)
ACCESS974(PartHeat, LogisticsComponent, float, heat)
ACCESS974(PartDamage, LogisticsComponent, float, damage)
ACCESS974(PartCost, LogisticsComponent, int, cost)
ACCESS974(ChassisId, LogisticsChassis, long, ID)
ACCESS974(ChassisFile, LogisticsChassis, std::string, fileName)
ACCESS974(GridW, LogisticsChassis, long, componentAreaWidth)
ACCESS974(GridH, LogisticsChassis, long, componentAreaHeight)
ACCESS974(Cooling, LogisticsChassis, long, maxHeat)
ACCESS974(MaxWeight, LogisticsChassis, float, maxWeight)
ACCESS974(BaseArmor, LogisticsChassis, long, baseArmor)
ACCESS974(MaxArmor, LogisticsChassis, long, maxArmor)
ACCESS974(HasECM, LogisticsChassis, bool, canHaveECM)
ACCESS974(LayoutCache, LogisticsChassis, std::optional<mc2pkg::ChassisLayout>, layoutCache)
ACCESS974(LayoutLoaded, LogisticsChassis, bool, layoutCacheLoaded)
#undef ACCESS974
using LoadFn = std::expected<void, long> (LogisticsData::*)(FitIniFile&);
struct LoadVariant { friend constexpr LoadFn peek(LoadVariant); };
template struct Peek<LoadVariant, &LogisticsData::loadVariant>;

struct Fixture {
    LogisticsData* previous = std::exchange(LogisticsData::instance, nullptr);
    std::unique_ptr<LogisticsData> data = std::make_unique<LogisticsData>();
    std::vector<mc2pkg::PackageChassis>& registry = const_cast<std::vector<mc2pkg::PackageChassis>&>(packageChassisAll());
    std::vector<mc2pkg::PackageChassis> oldRegistry = std::exchange(registry, {});
    MasterComponent* oldMasters = MasterComponent::masterList;
    long oldCount = MasterComponent::numComponents;
    MasterComponent masters[64];
    bool oldRepair = mc2::rules_switch::state().repairLoad;
    LogisticsChassis* chassis = nullptr; // owned by the designer variant in data
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("mc2-rules974-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".fit");
    Fixture(bool pack = false) {
        MasterComponent::masterList = masters;
        MasterComponent::numComponents = 64;
        for (auto& master : masters) {
            master.setSize(1);
            master.setWeaponAmmoMasterId(0);
            for (int loc = 0; loc < 8; ++loc) master.setCriticalSpacesReq(loc, 1);
        }
        // Autocannons may only occupy a torso or arm, even on an unrestricted stock chassis.
        for (int loc : {0, 6, 7}) masters[3].setCriticalSpacesReq(loc, -1);
        add(2, COMPONENT_FORM_WEAPON_ENERGY, 1, 1);
        add(3, COMPONENT_FORM_WEAPON_BALLISTIC, 2, 2);
        add(5, COMPONENT_FORM_WEAPON_ENERGY, 2, 2);
        add(13, COMPONENT_FORM_SENSOR, 1, 1);
        add(38, COMPONENT_FORM_ECM, 1, 1);
        chassis = new LogisticsChassis;
        chassis->*peek(ChassisId{}) = 1;
        chassis->*peek(ChassisFile{}) = "rules974.csv";
        chassis->*peek(GridW{}) = 6;
        chassis->*peek(GridH{}) = 4;
        chassis->*peek(Cooling{}) = 100;
        chassis->*peek(MaxWeight{}) = 100;
        chassis->*peek(BaseArmor{}) = 0;
        chassis->*peek(MaxArmor{}) = 100;
        chassis->*peek(HasECM{}) = true;
        chassis->*peek(LayoutLoaded{}) = true;
        if (pack) {
            mc2pkg::PackageChassis pc;
            pc.chassisId = "test:rules974"; pc.modId = "test"; pc.stem = "rules974";
            pc.payload = 100; pc.layoutRev = 2;
            pc.regions.push_back({"CenterTorso", 0, 0, 6, 4}); // MW5 packing region != physical body part
            for (int i = 0; i < 8; ++i) {
                const auto id = "CenterTorso." + std::to_string(i);
                pc.hardpoints.push_back({id, "CenterTorso", mc2pkg::Mount::Energy, {}, mc2pkg::hardpointKey(id)});
            }
            registry.push_back(pc);
            auto layout = mc2pkg::stockWeaponLayout({}, true);
            layout.payload = 100;
            chassis->*peek(LayoutCache{}) = layout;
        }
        auto designer = std::make_unique<LogisticsVariant>(chassis, true);
        designer->setName("974 designer");
        (data.get()->*peek(VariantList{})).push_back(std::move(designer));
    }
    ~Fixture() {
        mc2::rules_switch::state().repairLoad = oldRepair;
        LogisticsData::instance = previous; // avoid destroying another fixture's UI singleton
        data.reset();
        registry = std::move(oldRegistry);
        MasterComponent::masterList = oldMasters;
        MasterComponent::numComponents = oldCount;
        std::error_code ec; std::filesystem::remove(path, ec);
    }
    void add(int id, int type, int w, int h) {
        auto& parts = data.get()->*peek(PartList{});
        parts.emplace_back(); auto& c = parts.back();
        c.*peek(PartId{}) = id; c.*peek(PartType{}) = type;
        c.*peek(PartW{}) = w; c.*peek(PartH{}) = h;
        c.*peek(PartWeight{}) = 1; c.*peek(PartHeat{}) = 0;
        c.*peek(PartDamage{}) = 0; c.*peek(PartCost{}) = 100;
        c.setDisplayName("974 test part");
    }
    LogisticsVariant& load(const mc2pkg::LocationVariant& record, bool repair = true, int rev = 1) {
        { FitIniFile out; REQUIRE(out.create(path.string().c_str()) == 0);
          out.writeBlock("Variant0"); out.writeIdString("Chassis", "rules974.csv");
          out.writeIdString("VariantName", "974 saved"); out.writeIdLong("LayoutRev", rev);
          REQUIRE(mc2pkg::writeLocationVariant(out, record)); out.close(); }
        return read(repair);
    }
    LogisticsVariant& read(bool repair) {
        mc2::rules_switch::state().repairLoad = repair;
        FitIniFile in; REQUIRE(in.open(path.string().c_str()) == 0);
        REQUIRE(in.seekBlock("Variant0") == 0);
        REQUIRE(((*data).*peek(LoadVariant{}))(in).has_value());
        return *(data.get()->*peek(VariantList{})).back();
    }
    LogisticsVariant& roundtrip(LogisticsVariant& variant) {
        { FitIniFile out; REQUIRE(out.create(path.string().c_str()) == 0);
          REQUIRE(variant.save(out, 0) == 0); out.close(); }
        return read(false);
    }
};
mc2pkg::LocationVariant seed(std::vector<mc2pkg::VariantItem> items) {
    mc2pkg::LocationVariant r; r.version = 2; r.edited = true; r.electronicsExplicit = true;
    r.armorExplicit = true; r.armor[4] = 7; r.items = std::move(items); return r;
}
void samePlace(const mc2pkg::VariantItem& a, const mc2pkg::VariantItem& b) {
    CHECK(a.id == b.id); CHECK(a.x == b.x); CHECK(a.y == b.y);
    CHECK(a.location == b.location); CHECK(a.slot == b.slot); CHECK(a.hardpoint == b.hardpoint);
}
void sameRecord(LogisticsVariant& variant, const mc2pkg::LocationVariant& expected) {
    const auto actual = variant.locationRecord(); REQUIRE(actual.items.size() == expected.items.size());
    CHECK(actual.edited == expected.edited); CHECK(actual.electronicsExplicit == expected.electronicsExplicit);
    CHECK(actual.armorExplicit == expected.armorExplicit); CHECK(actual.armor == expected.armor);
    int locations[54]{}; long count = 54; REQUIRE(variant.getComponentLocations(count, locations) == 0);
    for (size_t i = 0; i < actual.items.size(); ++i) {
        samePlace(actual.items[i], expected.items[i]);
        CHECK(locations[i] == (expected.edited || variant.getChassis()->getPackage() ? expected.items[i].location : -1));
    }
}
}

TEST_CASE("974 repair keeps stock and MW5 body places and explicit flags through save/load") {
    using namespace repair974;
    for (bool pack : {false, true}) {
        for (unsigned hardpoint : {0u, mc2pkg::hardpointKey("LeftArm.0")}) {
            CAPTURE(pack); CAPTURE(hardpoint); Fixture f(pack);
            auto saved = seed({{2, 0, 0, 1, 4, 7, hardpoint}});
            auto& loaded = f.load(saved, true, pack ? 2 : 1);
            sameRecord(loaded, saved);
            CHECK(loaded.hasExplicitElectronics()); CHECK_FALSE(loaded.getECM());
            CHECK(f.data->takeLayoutNotes().empty()); // moved 0, dropped 0
            sameRecord(f.roundtrip(loaded), saved);
        }
    }
}
TEST_CASE("974 repair preserves surviving places when another component disappears") {
    using namespace repair974; Fixture f;
    auto saved = seed({{2, 0, 0, 1, 4, 7, mc2pkg::hardpointKey("LeftArm.0")}, {60, 4, 0, 1, 5, 0, 0}});
    auto& loaded = f.load(saved); saved.items.pop_back();
    sameRecord(loaded, saved);
    const auto notes = f.data->takeLayoutNotes(); REQUIRE(notes.size() == 1);
    CHECK(notes[0].report.moved == 0); REQUIRE(notes[0].report.dropped.size() == 1);
    CHECK(notes[0].report.dropped[0].id == 60);
    sameRecord(f.roundtrip(loaded), saved);
}
TEST_CASE("974 repair replaces a removed pack sensor without resurrecting removed ECM") {
    using namespace repair974;
    for (bool retainedSensor : {false, true}) {
        Fixture f;
        auto saved = seed({{2, 0, 0, 1, 4, 7, mc2pkg::hardpointKey("LeftArm.0")}, {16, -3, -19, 0, 0, 2, 0}});
        if (retainedSensor) saved.items.push_back({13, -3, -16, 0, 0, 2, 0});
        auto& loaded = f.load(saved);
        REQUIRE(loaded.getSensorID()); CHECK(*loaded.getSensorID() == 13);
        CHECK(loaded.hasExplicitElectronics()); CHECK_FALSE(loaded.getECM());
        const auto record = loaded.locationRecord();
        REQUIRE(record.items.size() == 2); CHECK(record.items[1].id == 13);
        CHECK(record.items[1].location == 0); CHECK(record.items[1].slot == 2);
        sameRecord(f.roundtrip(loaded), record);
    }
}
TEST_CASE("974 repair does not add a sensor that the player deliberately removed") {
    using namespace repair974; Fixture f;
    auto& loaded = f.load(seed({{2, 0, 0, 1, 4, 7, mc2pkg::hardpointKey("LeftArm.0")}}));
    CHECK(loaded.hasExplicitElectronics()); CHECK_FALSE(loaded.getSensorID()); CHECK_FALSE(loaded.getECM());
}
TEST_CASE("974 repair reserves unchanged cells before moving a grown autocannon") {
    using namespace repair974; Fixture f;
    auto saved = seed({{2, 0, 1, 1, 6, 4, mc2pkg::hardpointKey("LeftLeg.0")},
                       {3, 0, 0, 1, 4, 0, mc2pkg::hardpointKey("LeftArm.0")},
                       {5, 2, 0, 1, 5, 7, mc2pkg::hardpointKey("RightArm.0")}});
    auto& loaded = f.load(saved); const auto actual = loaded.locationRecord();
    REQUIRE(actual.items.size() == 3);
    samePlace(actual.items[0], saved.items[0]); samePlace(actual.items[2], saved.items[2]);
    CHECK(actual.items[1].id == 3); CHECK(actual.items[1].x == 4); CHECK(actual.items[1].y == 0);
    CHECK(actual.items[1].location >= 1); CHECK(actual.items[1].location <= 5);
    std::set<std::pair<int,int>> places;
    for (const auto& item : actual.items) CHECK(places.emplace(item.location, item.slot).second);
    loaded.setOffGridPlacement(true); CHECK(loaded.mechLabSaveRefusal() == nullptr);
    const auto notes = f.data->takeLayoutNotes(); REQUIRE(notes.size() == 1);
    CHECK(notes[0].report.moved == 1); CHECK(notes[0].report.kept == 2); CHECK(notes[0].report.dropped.empty());
    sameRecord(f.roundtrip(loaded), actual);
}
TEST_CASE("974 repair keeps off-grid locations and can repack into virtual rows") {
    using namespace repair974;
    for (bool grow : {false, true}) {
        Fixture f; f.chassis->*peek(GridW{}) = 2; f.chassis->*peek(GridH{}) = 1;
        auto saved = seed({{2, 0, 0, 1, 4, 4, mc2pkg::hardpointKey("LeftArm.0")},
                           {2, 1, 0, 1, 4, 5, mc2pkg::hardpointKey("LeftArm.1")},
                           {2, 0, 1, 1, 5, 4, mc2pkg::hardpointKey("RightArm.0")}});
        if (grow) saved.items.push_back({3, 1, 1, 1, 5, 5, mc2pkg::hardpointKey("RightArm.1")});
        auto& loaded = f.load(saved); const auto actual = loaded.locationRecord();
        REQUIRE(actual.items.size() == saved.items.size());
        for (size_t i = 0; i < 3; ++i) samePlace(actual.items[i], saved.items[i]);
        const auto notes = f.data->takeLayoutNotes();
        if (grow) { REQUIRE(notes.size() == 1); CHECK(notes[0].report.moved == 1); CHECK(notes[0].report.dropped.empty()); CHECK(actual.items[3].y >= 2); }
        else CHECK(notes.empty());
        sameRecord(f.roundtrip(loaded), actual);
    }
}
TEST_CASE("974 old pack revision derives body places from installed regions") {
    using namespace repair974; Fixture f(true);
    auto& pc = f.registry.front();
    pc.regions = {{"RightArm", 0, 0, 3, 4}, {"LeftArm", 3, 0, 3, 4}};
    pc.hardpoints = {{"ra", "RightArm", mc2pkg::Mount::Energy, {}, mc2pkg::hardpointKey("ra")},
                     {"la", "LeftArm", mc2pkg::Mount::Energy, {}, mc2pkg::hardpointKey("la")}};
    auto saved = seed({{2, 0, 0, 1, 4, 7, mc2pkg::hardpointKey("old-unknown-mount")},
                       {2, 3, 0, 1, 5, 7, mc2pkg::hardpointKey("old-unknown-mount-2")}});
    // This was already green on main: it must not regress when Restore starts carrying keys.
    auto& loaded = f.load(saved, false, 1); const auto actual = loaded.locationRecord();
    REQUIRE(actual.items.size() == 2); CHECK(actual.items[0].location == 5); CHECK(actual.items[1].location == 4);
    CHECK(actual.items[0].hardpoint != saved.items[0].hardpoint);
    CHECK_FALSE(actual.grandfathered);
}
TEST_CASE("974 repair leaves unedited stock deployment in saved list order") {
    using namespace repair974; Fixture f;
    auto saved = seed({{2, 0, 0, 1, 4, 7, mc2pkg::hardpointKey("LeftArm.0")}}); saved.edited = false;
    auto& loaded = f.load(saved); sameRecord(loaded, saved); sameRecord(f.roundtrip(loaded), saved);
}

TEST_CASE("974 pack repair keeps pinned body places while relocating a grown weapon legally") {
    using namespace repair974; Fixture f(true);
    auto saved = seed({{2, 0, 1, 1, 6, 4, mc2pkg::hardpointKey("LeftLeg.0")},
                       {5, 5, 0, 1, 4, 0, mc2pkg::hardpointKey("LeftArm.0")},
                       {5, 2, 0, 1, 5, 7, mc2pkg::hardpointKey("RightArm.0")}});
    auto& loaded = f.load(saved, true, 2); const auto actual = loaded.locationRecord();
    REQUIRE(actual.items.size() == 3);
    samePlace(actual.items[0], saved.items[0]); samePlace(actual.items[2], saved.items[2]);
    CHECK(actual.items[1].id == 5);
    std::set<std::pair<int,int>> places;
    for (const auto& item : actual.items) CHECK(places.emplace(item.location, item.slot).second);
    CHECK(loaded.mechLabSaveRefusal() == nullptr);
    const auto notes = f.data->takeLayoutNotes(); REQUIRE(notes.size() == 1);
    CHECK(notes[0].report.moved == 1); CHECK(notes[0].report.dropped.empty());
    sameRecord(f.roundtrip(loaded), actual);
}

TEST_CASE("974 repair drops a moved weapon only when no legal body mount remains") {
    using namespace repair974; Fixture f;
    f.chassis->stockMountsKnown = true;
    f.chassis->stockWeaponSlots[6] = {mc2pkg::Energy};
    auto saved = seed({{2, 0, 1, 1, 6, 4, mc2pkg::hardpointKey("LeftLeg.0")},
                       {3, 0, 0, 1, 4, 0, mc2pkg::hardpointKey("LeftArm.0")}});
    auto& loaded = f.load(saved); const auto record = loaded.locationRecord();
    REQUIRE(record.items.size() == 1); samePlace(record.items[0], saved.items[0]);
    const auto notes = f.data->takeLayoutNotes(); REQUIRE(notes.size() == 1);
    CHECK(notes[0].report.moved == 0); REQUIRE(notes[0].report.dropped.size() == 1);
    CHECK(notes[0].report.dropped[0].id == 3);
    CHECK(notes[0].report.dropped[0].reason == "no-legal-location");
    sameRecord(f.roundtrip(loaded), record);
}
