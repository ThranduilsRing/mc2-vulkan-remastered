// M3 review (P1-2): the real BattleMech::resetComponents and destroyBodyLocation on a STOCK variant (no lab-authored
// location) keep the legacy sequential mount and per-item damage; a location-mounted variant force-disables the lost
// location. Trigger: code/mech_loadout.cpp, code/mech_damage.cpp, code/mech_location_table.h, code/mech_weapons.cpp.
#include "doctest.h"
#include "mech.h"
#include "bdactor.h"
#include "mech3d.h"
#include "gvactor.h"
#include "msl.h"
#include "turret.h"
#include "objmgr.h"
#include "multplyr.h"
#include "save_sections.h"
#include "unit_anim_state.h"
#include <array>
#include "contact.h"
#include "warrior.h"
#include "mech_value_codec.h"
#include "mech_location_table.h"
#include <cstring>
#include <string>
#include <memory>
#include <vector>

extern char MechHitLocationTable[NUM_MECH_HIT_SECTIONS * NUM_MECH_HIT_ARCS * NUM_MECH_ARMOR_LOCATIONS]; // mech_internal.h clashes with mech_location_table.h

namespace loadout_stock_test {
template <class Tag, auto Member> struct Peek { friend constexpr decltype(Member) peek(Tag) { return Member; } };
struct TagForm { friend constexpr ComponentFormType MasterComponent::* peek(TagForm); };
struct TagHealth { friend constexpr char MasterComponent::* peek(TagHealth); };
struct TagDisable { friend constexpr char MasterComponent::* peek(TagDisable); };
struct TagMechType { friend constexpr Mech3DAppearanceTypePtr Mech3DAppearance::* peek(TagMechType); };
struct TagMechShape { friend constexpr TG_MultiShapePtr Mech3DAppearance::* peek(TagMechShape); };
struct TagStats { friend constexpr ComponentStats MasterComponent::* peek(TagStats); };
template struct Peek<TagForm, &MasterComponent::form>;
template struct Peek<TagHealth, &MasterComponent::health>;
template struct Peek<TagDisable, &MasterComponent::disableLevel>;
template struct Peek<TagMechType, &Mech3DAppearance::mechType>;
template struct Peek<TagMechShape, &Mech3DAppearance::mechShape>;
template struct Peek<TagStats, &MasterComponent::stats>;

enum : long { ENGINE = 1, LASER = 2, AC = 3, AC_AMMO = 4, SRM = 5, SRM_AMMO = 6, ER_PPC = 7, X_PULSE = 8, kMasters = 9 };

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
            masters[id].*peek(TagStats{}) = {};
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
        set(ER_PPC, COMPONENT_FORM_WEAPON_ENERGY);   // compbas 154 Clan ER PPC: energy, no ammo, allowed CT LT RT LA RA
        set(X_PULSE, COMPONENT_FORM_WEAPON_ENERGY);  // compbas 148 Large X Pulse Laser: same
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

// GitHub #60: two Clan ER PPC (compbas 154) and two Large X Pulse (148), energy weapons without ammo, on the chassis the report names. The fixed
// items are the non-weapon table indices of each chassis' fullest stock variant; every placement of the four in CT LT RT LA RA must deploy there.
TEST_CASE("mech loadout/issue 60: two Clan ER PPC and two Large X Pulse lasers mount on Mad Cat, Mad Dog and Summoner") {
    using namespace loadout_stock_test;
    using namespace mc2::loadout;
    struct Chassis { const char* name; std::vector<long> fixed; };
    const Chassis chassis[] = {
        {"Mad Cat (Knight)", {0,1,2,3,4,5,6,7,8,9,10,11,12,13,38,50,62,63,64,65,66,67,68,69,70,71}},
        {"Mad Dog (Mad Dragon II)", {0,1,2,3,4,5,6,7,8,9,10,11,12,13,52,53,55,56,64,65,66,67,68,69}},
        {"Summoner (Prime)", {0,1,2,3,4,5,6,7,8,9,10,11,12,16,62,63,64}},
    };
    const long allowed[] = {CTORSO, LTORSO, RTORSO, LARM, RARM};
    for (const auto& c : chassis) {
        Fixture fixture;
        for (long code = 0; code < 625; ++code) {
            Mech mech;
            mech.start();
            for (auto& slot : mech.ItemLocationToInvLocation) slot = 0xff;
            long inv = 0;
            for (const long t : c.fixed) { mech.inventory[inv].masterID = ENGINE; mech.ItemLocationToInvLocation[t] = static_cast<unsigned char>(inv++); }
            mech.numOther = inv;
            mech.numWeapons = mech.numAmmos = 0;
            const long where[4] = {allowed[code % 5], allowed[code / 5 % 5], allowed[code / 25 % 5], allowed[code / 125 % 5]};
            CAPTURE(std::string(c.name) + " placement " + std::to_string(code));
            REQUIRE(mech.load({ENGINE, ER_PPC, ER_PPC, X_PULSE, X_PULSE}, {-1, (int)where[0], (int)where[1], (int)where[2], (int)where[3]}));
            REQUIRE(mech.numWeapons == 4);
            CHECK(mech.numAmmos == 0);
            for (long i = 0; i < 4; ++i) CHECK(mech.inventory[mech.numOther + i].bodyLocation == where[i]);
        }
    }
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

TEST_CASE("State972/legs follow damage after the crippled message and during recovery") {
    using namespace loadout_stock_test;
    Fixture fixture;
    Mech mech;
    mech.start();
    mech.pilot = nullptr;
    mech.sentCrippledMsg = true;
    const bool previousRecovery = mech.inRecoverUpdate;
    for (bool recovering : {false, true}) {
        mech.inRecoverUpdate = recovering;
        for (int leg : {MECH_BODY_LOCATION_RLEG, MECH_BODY_LOCATION_LLEG}) {
            mech.body[leg].damageState = IS_DAMAGE_DESTROYED;
            const auto impaired = leg == MECH_BODY_LOCATION_RLEG ? LEG_STATUS_IMPAIRED_RIGHT : LEG_STATUS_IMPAIRED_LEFT;
            CHECK(mech.calcLegStatus() == impaired);
            mech.body[leg].damageState = IS_DAMAGE_NONE;
            CHECK(mech.calcLegStatus() == LEG_STATUS_NORMAL);
            mech.body[leg].damageState = IS_DAMAGE_DESTROYED;
            CHECK(mech.calcLegStatus() == impaired);
            mech.body[leg].damageState = IS_DAMAGE_NONE;
        }
    }
    mech.inRecoverUpdate = previousRecovery;
}


TEST_CASE("State972/legs preserve the once-only message across repair and a second loss") {
    using namespace loadout_stock_test;
    struct RecoveryRestore {
        bool previous = Mover::inRecoverUpdate;
        ~RecoveryRestore() { Mover::inRecoverUpdate = previous; }
    } recoveryRestore;
    Fixture fixture;
    Mech mech;
    mech.start();
    mech.pilot = &fixture.pilot;
    mech.sentCrippledMsg = false;
    mech.inRecoverUpdate = true;
    mech.body[MECH_BODY_LOCATION_RLEG].damageState = IS_DAMAGE_DESTROYED;
    CHECK(mech.calcLegStatus() == LEG_STATUS_IMPAIRED_RIGHT);
    CHECK_FALSE(mech.sentCrippledMsg); // recovery does not consume the message
    mech.inRecoverUpdate = false;
    CHECK(mech.calcLegStatus() == LEG_STATUS_IMPAIRED_RIGHT);
    CHECK(mech.sentCrippledMsg);
    mech.body[MECH_BODY_LOCATION_RLEG].damageState = IS_DAMAGE_NONE;
    CHECK(mech.calcLegStatus() == LEG_STATUS_NORMAL);
    CHECK(mech.sentCrippledMsg);
    mech.body[MECH_BODY_LOCATION_LLEG].damageState = IS_DAMAGE_DESTROYED;
    CHECK(mech.calcLegStatus() == LEG_STATUS_IMPAIRED_LEFT);
    CHECK(mech.sentCrippledMsg);
    mech.pilot = nullptr;
    mech.sentCrippledMsg = false;
    CHECK(mech.calcLegStatus() == LEG_STATUS_IMPAIRED_LEFT);
    CHECK_FALSE(mech.sentCrippledMsg); // pilotless damage cannot consume it either
}


namespace state972 {
// CPU-only authored helper hierarchy. All selection, parenting, poses and firing
// below run production functions, with no textures, renderer or asset files.
struct NamedNode { const char* name; const char* parent; glm::vec3 center{0}; };
struct Shape : TG_TypeMultiShape {
    Shape(std::initializer_list<NamedNode> nodes) {
        numTG_TypeShapes = static_cast<int>(nodes.size());
        bindTypeNodes(numTG_TypeShapes);
        long i = 0;
        for (const auto& n : nodes) {
            auto node = std::make_unique<TG_TypeNode>();
            node->InitContentNode(n.name, n.parent, n.center, n.center);
            adoptTypeNode(i++, std::move(node));
        }
        minBox = glm::vec3(-1); maxBox = glm::vec3(1); extentRadius = 2;
    }
};
template<class T> struct Restore {
    T& slot; T value;
    explicit Restore(T& slot) : slot(slot), value(slot) {}
    ~Restore() { slot = value; }
};
struct Muzzles {
    BldgAppearanceType type;
    std::unique_ptr<BldgAppearance> owner = std::make_unique<BldgAppearance>();
    BldgAppearance& appearance = *owner;
    explicit Muzzles(const std::array<const char*, 4>& names) {
        type.bldgShape[0] = std::make_unique<Shape>(std::initializer_list<NamedNode>{
            {"body", "None"}, {"Weapon1", "body", {1, 5, 1}},
            {"Weapon2", "body", {2, 5, 1}}, {"Weapon3", "body", {3, 5, 1}},
            {"Weapon4", "body", {4, 5, 1}}});
        std::strcpy(type.rotationalNodeId, "NONE");
        type.numWeaponNodes = 4; // legacy animation save width, including absent nodes
        type.nodeDataStore = std::make_unique<NodeData[]>(4);
        type.nodeData = type.nodeDataStore.get();
        for (int i = 0; i != 4; ++i) type.nodeData[i].setNodeId(names[i]);
        appearance.init(&type, nullptr);
        appearance.registryGeneration = 0; // fixture type is not registry-owned
    }
};
struct FiringTurret : Turret {
    TurretType type;
    bool visible = true;
    FiringTurret(std::unique_ptr<Appearance> a) {
        adoptAppearance(std::move(a));
        watchID = 1;
        position = glm::vec3(0);
        type.weaponMasterId[0] = loadout_stock_test::LASER;
        type.pilotSkill = 1000; // every admitted shot hits, independent of RNG start
    }
    ObjectTypePtr getObjectType() override { return &type; }
    float getAppearRadius() override { return 0.0f; }
    bool lineOfSight(GameObjectPtr, float = 0.0f) override { return visible; }
};
struct Target : GameObject {
    FiringTurret& shooter;
    std::vector<glm::vec3> starts;
    explicit Target(FiringTurret& shooter) : shooter(shooter) {
        position = glm::vec3(100, 0, 0);
    }
    glm::vec3 getVelocity() override { return glm::vec3(0); }
    float relFacingTo(glm::vec3, long = -1) override { return 0.0f; }
    long handleWeaponHit(WeaponShotInfoPtr, bool = false) override {
        // Empty FX pool uses the real damage fallback. Ask the exact hotspot
        // interface WeaponBolt uses, including Turret's production implementation.
        starts.push_back(shooter.getPositionFromHS(shooter.currentWeaponNode));
        return NO_ERR;
    }
};
}

TEST_CASE("State972/arm flags come from each weapon node including nested joints") {
    using namespace state972;
    Shape sensors({{"sensor", "None"}});
    Restore triangle(GVAppearanceType::SensorTriangleShape);
    Restore circle(GVAppearanceType::SensorCircleShape);
    GVAppearanceType::SensorTriangleShape = GVAppearanceType::SensorCircleShape = &sensors;
    Mech3DAppearanceType type;
    type.mechShape[0] = std::make_unique<Shape>(std::initializer_list<NamedNode>{
        {"smoke", "None"}, {"joint_ruarm", "smoke"}, {"right_elbow", "joint_ruarm"},
        {"right_gun", "right_elbow"}, {"joint_luarm", "smoke"},
        {"left_gun", "joint_luarm"}, {"body_gun", "smoke"}});
    type.numSmokeNodes = 1;
    type.numWeaponNodes = 3;
    type.nodeDataStore = std::make_unique<NodeData[]>(4);
    type.nodeData = type.nodeDataStore.get();
    const char* names[] = {"smoke", "right_gun", "left_gun", "body_gun"};
    for (int i = 0; i != 4; ++i) {
        type.nodeData[i].setNodeId(names[i]);
        type.nodeData[i].weaponType = MECH3D_WEAPONTYPE_ANY;
    }
    Mech3DAppearance appearance;
    appearance.init(&type, nullptr);
    appearance.registryGeneration = 0;
    CHECK(type.nodeData[1].isRArmNode);
    CHECK_FALSE(type.nodeData[1].isLArmNode);
    CHECK(type.nodeData[2].isLArmNode);
    CHECK_FALSE(type.nodeData[2].isRArmNode);
    CHECK_FALSE(type.nodeData[3].isRArmNode);
    CHECK_FALSE(type.nodeData[3].isLArmNode);
    appearance.unitAnim().rightArmOff = true;
    CHECK(appearance.remapLostArmWeaponNode(1, MECH3D_WEAPONTYPE_ENERGY) == 2);
    appearance.unitAnim().leftArmOff = true;
    CHECK(appearance.remapLostArmWeaponNode(1, MECH3D_WEAPONTYPE_ENERGY) == 3);
}

TEST_CASE("State972/drawn weapon mounts avoid feet and back plate and do not collapse onto one point") {
    using namespace state972;
    Shape sensors({{"sensor", "None"}});
    Restore triangle(GVAppearanceType::SensorTriangleShape);
    Restore circle(GVAppearanceType::SensorCircleShape);
    GVAppearanceType::SensorTriangleShape = GVAppearanceType::SensorCircleShape = &sensors;
    Mech3DAppearanceType type;
    type.mechShape[0] = std::make_unique<Shape>(std::initializer_list<NamedNode>{
        {"joint_torso", "None", {0, 20, 0}}, {"weapon_rightarm", "None", {3, 25, -4}},
        {"weapon_leftarm", "None", {-3, 25, -4}}, {"weapon_leftleg", "None", {-2, 4, 0}},
        {"weapon_rightback", "None", {2, 22, 5}}});
    type.numSmokeNodes = 0;
    type.numWeaponNodes = 6;
    type.nodeDataStore = std::make_unique<NodeData[]>(6);
    type.nodeData = type.nodeDataStore.get();
    const char* names[] = {"weapon_leftleg", "weapon_rightback", "weapon_centertorso", "weapon_belly", "weapon_rightarm", "weapon_leftarm"};
    for (int i = 0; i != 6; ++i) { type.nodeData[i].setNodeId(names[i]); type.nodeData[i].weaponType = MECH3D_WEAPONTYPE_ANY; }
    Mech3DAppearance appearance;
    appearance.init(&type, nullptr);
    appearance.registryGeneration = 0;
    glm::vec3 origin(0.0f);
    glm::quat rot(1.0f, 0.0f, 0.0f, 0.0f);
    const auto shape = appearance.*peek(loadout_stock_test::TagMechShape{});
    shape->TransformMultiShape_HierarchyOnly(&origin, &rot);
    const auto at = [&](const char* n) { glm::vec3 p(0.0f); glm::quat q(1.0f, 0.0f, 0.0f, 0.0f); return shape->GetTransformedNodePosition(&p, &q, n); };
    const auto leg = appearance.getWeaponNodePosition(0), back = appearance.getWeaponNodePosition(1);
    const auto missingCenter = appearance.getWeaponNodePosition(2), missingNoSide = appearance.getWeaponNodePosition(3);
    CHECK(leg == at("weapon_leftarm"));
    CHECK(back == at("weapon_rightarm"));
    CHECK(leg.z >= 8.0f);
    CHECK(back.y <= 2.0f);
    CHECK(missingCenter == at("weapon_rightarm"));
    CHECK(missingNoSide == at("weapon_leftarm"));
    CHECK(missingCenter != missingNoSide);
}

TEST_CASE("State972/lost arm remap prefers ready then earliest recycle then least used") {
    Mech3DAppearanceType type;
    type.numSmokeNodes = 1;
    type.numWeaponNodes = 4;
    type.nodeDataStore = std::make_unique<NodeData[]>(5);
    type.nodeData = type.nodeDataStore.get();
    for (int i = 0; i != 5; ++i) {
        type.nodeData[i].setNodeId("body");
        type.nodeData[i].weaponType = MECH3D_WEAPONTYPE_ENERGY;
        type.nodeData[i].isRArmNode = type.nodeData[i].isLArmNode = false;
    }
    type.nodeData[1].isRArmNode = true;
    type.nodeData[4].isLArmNode = true;
    Mech3DAppearance appearance;
    appearance.*peek(loadout_stock_test::TagMechType{}) = &type;
    auto& anim = appearance.unitAnim();
    anim.rightArmOff = anim.leftArmOff = true;
    anim.nodeUsed = {0, 0, 5, 0};
    anim.nodeRecycle = {0, 1, 0, 0};
    CHECK(appearance.remapLostArmWeaponNode(1, MECH3D_WEAPONTYPE_ENERGY) == 3);
    anim.nodeRecycle[2] = 0.25f;
    CHECK(appearance.remapLostArmWeaponNode(1, MECH3D_WEAPONTYPE_ENERGY) == 3);
    anim.nodeRecycle[1] = 0.25f;
    CHECK(appearance.remapLostArmWeaponNode(1, MECH3D_WEAPONTYPE_ENERGY) == 2);
    anim.nodeUsed[1] = 5;
    CHECK(appearance.remapLostArmWeaponNode(1, MECH3D_WEAPONTYPE_ENERGY) == 2);
    // No fitting type: fall back to a body node, never the other missing arm.
    type.nodeData[2].weaponType = type.nodeData[3].weaponType = MECH3D_WEAPONTYPE_MISSILE;
    anim.nodeRecycle[2] = 0;
    CHECK(appearance.remapLostArmWeaponNode(1, MECH3D_WEAPONTYPE_ENERGY) == 3);
    // No body nodes either: retain the legacy node, with no invalid index.
    type.nodeData[2].isLArmNode = type.nodeData[3].isRArmNode = true;
    CHECK(appearance.remapLostArmWeaponNode(1, MECH3D_WEAPONTYPE_ENERGY) == 1);
    anim.rightArmOff = false;
    CHECK(appearance.remapLostArmWeaponNode(1, MECH3D_WEAPONTYPE_ENERGY) == 1);
    CHECK(appearance.remapLostArmWeaponNode(-1, MECH3D_WEAPONTYPE_ENERGY) == -1);
    // Imported models without a node table cannot classify an arm. Preserve
    // their existing index rather than inventing a hardpoint or indexing null.
    type.numSmokeNodes = type.numWeaponNodes = 0;
    CHECK(appearance.remapLostArmWeaponNode(0, MECH3D_WEAPONTYPE_ENERGY) == 0);
}

// A mech that lost its right arm, fired for 30 s through the production node rules (remapLostArmWeaponNode, getWeaponNodeRecycle,
// setWeaponNodeUsed, the per-step recycle decay of Mech3DAppearance::update). "Old" is the node table the old init built (no arm flags
// ever set for stock mechs), "new" the one this change builds. The weapon cooldown stands in for the component timer.
TEST_CASE("State972/one lost arm does not cut the shots in 30 s") {
    auto shots = [](bool armFlags, const std::vector<float>& cooldown) {
        Mech3DAppearanceType type;
        type.numSmokeNodes = 1;
        type.numWeaponNodes = 5;
        type.nodeDataStore = std::make_unique<NodeData[]>(6);
        type.nodeData = type.nodeDataStore.get();
        for (int i = 0; i != 6; ++i) {
            type.nodeData[i].setNodeId("body");
            type.nodeData[i].weaponType = MECH3D_WEAPONTYPE_ENERGY;
            type.nodeData[i].isRArmNode = type.nodeData[i].isLArmNode = false;
        }
        if (armFlags)
            type.nodeData[1].isRArmNode = type.nodeData[2].isRArmNode = true;
        Mech3DAppearance appearance;
        appearance.*peek(loadout_stock_test::TagMechType{}) = &type;
        auto& anim = appearance.unitAnim();
        anim.rightArmOff = true;
        anim.nodeUsed.assign(5, 0);
        anim.nodeRecycle.assign(5, 0.0f);
        std::vector<float> timer(cooldown.size(), 0.0f);
        long fired = 0;
        for (int step = 0; step != 30 * 30; ++step) {
            for (size_t w = 0; w != cooldown.size(); ++w) {
                if (timer[w] > 0.0f)
                    continue;
                const long node = appearance.remapLostArmWeaponNode(static_cast<long>(w) + 1, MECH3D_WEAPONTYPE_ENERGY);
                if (appearance.getWeaponNodeRecycle(node) > 0.0f)
                    continue;
                appearance.setWeaponNodeUsed(node);
                timer[w] = cooldown[w];
                ++fired;
            }
            for (auto& t : timer) t = std::max(t - 1.0f / 30.0f, 0.0f);
            for (auto& r : anim.nodeRecycle) r = std::max(r - 1.0f / 30.0f, 0.0f);
        }
        return fired;
    };
    // Two weapons on the lost arm (nodes 1, 2), two on the body (3, 4); node 5 is free.
    for (const auto& cooldown : {std::vector<float>{3.0f, 3.0f, 2.0f, 2.0f}, std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f},
                                 std::vector<float>{5.0f, 4.0f, 3.0f, 2.0f}}) {
        const long before = shots(false, cooldown), after = shots(true, cooldown);
        MESSAGE("shots in 30 s, one arm lost, cooldowns ", cooldown[0], "/", cooldown[1], "/", cooldown[2], "/", cooldown[3],
                " s: old ", before, " new ", after);
        CHECK(after >= before);
    }
}

TEST_CASE("State972/muzzles count valid indices and preserve the four-slot save") {
    using namespace state972;
    Muzzles fixture({"Weapon1", "Weapon2", "Weapon3", "Weapon4"});
    auto& appearance = fixture.appearance;
    for (long node = 0; node != 4; ++node) {
        CHECK(appearance.getWeaponNode(0) == node);
        appearance.setWeaponNodeUsed(node);
        CHECK(appearance.unitAnim().nodeUsed[node] == 1);
        CHECK(appearance.getWeaponNodeRecycle(node) > 0);
    }
    auto state = appearance.unitAnim();
    appearance.setWeaponNodeUsed(-1);
    appearance.setWeaponNodeUsed(4);
    CHECK(appearance.unitAnim().nodeUsed == state.nodeUsed);
    CHECK(appearance.unitAnim().nodeRecycle == state.nodeRecycle);
    REQUIRE(state.nodeUsed.size() == 4);
    REQUIRE(state.nodeRecycle.size() == 4);
    mc2::save::Archive output;
    output(state);
    REQUIRE(output.good());
    mc2::sim::UnitAnimState restored;
    mc2::save::Archive input(output.bytes());
    input(restored);
    REQUIRE(input.finish());
    CHECK(restored.nodeUsed == state.nodeUsed);
    CHECK(restored.nodeRecycle == state.nodeRecycle);
    appearance.unitAnim() = restored;
    CHECK(appearance.getWeaponNode(0) == 0);
}

TEST_CASE("State972/turret admitted shots use authored muzzles and rejected tries consume none") {
    using namespace state972;
    using namespace loadout_stock_test;
    extern float WeaponRanges[NUM_WEAPON_RANGE_TYPES][2];
    extern float metersPerWorldUnit;
    Restore oldManager(ObjectManager);
    Restore oldMultiplayer(MPlayer);
    Restore oldPresentation(simPresentationPass);
    MPlayer = nullptr;
    simPresentationPass = false;
    Restore oldScale(metersPerWorldUnit);
    const std::array<float, 2> oldRange{WeaponRanges[0][0], WeaponRanges[0][1]};
    struct RangeRestore {
        std::array<float, 2> range;
        ~RangeRestore() { WeaponRanges[0][0] = range[0]; WeaponRanges[0][1] = range[1]; }
    } rangeRestore{oldRange};
    Fixture components;
    GameObjectManager manager;
    manager.collisionSystem = nullptr;
    manager.moverLineOfSightTable = nullptr;
    manager.weapons = nullptr; // production no-FX damage path
    ObjectManager = &manager;
    metersPerWorldUnit = 1;
    WeaponRanges[0][0] = 0; WeaponRanges[0][1] = 1000;
    struct Case { std::array<const char*, 4> names; std::array<long, 4> expected; };
    const Case cases[] = {
        {{{"Weapon1", "Weapon2", "Weapon3", "Weapon4"}}, {{0, 1, 2, 3}}},
        {{{"Weapon1", "NONE", "NONE", "NONE"}}, {{0, 0, 0, 0}}},
        {{{"Weapon1", "NONE", "Weapon3", "missing"}}, {{0, 2, 0, 2}}},
        {{{"NONE", "NONE", "Weapon3", "NONE"}}, {{2, 2, 2, 2}}},
        {{{"NONE", "missing", "NONE", "NONE"}}, {{0, 0, 0, 0}}},
    };
    for (const auto& test : cases) {
        Muzzles fixture(test.names);
        auto& appearance = fixture.appearance;
        FiringTurret turret(std::move(fixture.owner));
        Target target(turret);
        turret.fireWeapon(nullptr, 0);
        CHECK(appearance.unitAnim().nodeUsed == std::vector<int32_t>(4, 0));
        // Both refusal paths must leave slot zero unconsumed.
        turret.visible = false;
        turret.fireWeapon(&target, 0);
        CHECK(appearance.unitAnim().nodeUsed == std::vector<int32_t>(4, 0));
        turret.visible = true;
        WeaponRanges[0][1] = 1;
        turret.fireWeapon(&target, 0);
        CHECK(appearance.unitAnim().nodeUsed == std::vector<int32_t>(4, 0));
        WeaponRanges[0][1] = 1000;
        CHECK(target.starts.empty());
        std::array<glm::vec3, 4> positions;
        for (int i = 0; i != 4; ++i) positions[i] = appearance.getWeaponNodePosition(i);
        for (size_t shot = 0; shot != 4; ++shot) {
            turret.fireWeapon(&target, 0);
            REQUIRE(target.starts.size() == shot + 1);
            CHECK(turret.currentWeaponNode == test.expected[shot]);
            CHECK(target.starts.back() == positions[test.expected[shot]]);
        }
        if (test.expected[3] == 3)
            for (int i = 0; i != 4; ++i)
                for (int j = i + 1; j != 4; ++j) CHECK(target.starts[i] != target.starts[j]);
        CHECK(appearance.unitAnim().nodeUsed.size() == 4);
        CHECK(appearance.unitAnim().nodeRecycle.size() == 4);
        // The target-side hit hotspot remains distinct from the shooter's muzzle.
        appearance.simPose->hitLeft = glm::vec3(9, 8, 7);
        CHECK(turret.getPositionFromHS(-1) == glm::vec3(9, 8, 7));
    }
}

TEST_CASE("State972/muzzle rotation ignores render LOD and damage shape changes") {
    using namespace state972;
    Muzzles fixture({"Weapon1", "Weapon2", "Weapon3", "Weapon4"});
    Shape farShape({{"body", "None"}});
    fixture.appearance.bldgShapeOwner_.reset(farShape.CreateFrom());
    fixture.appearance.bldgShape = fixture.appearance.bldgShapeOwner_.get();
    for (long node = 0; node != 4; ++node) {
        CHECK(fixture.appearance.getWeaponNode(0) == node);
        fixture.appearance.setWeaponNodeUsed(node);
    }
}

// A mech whose object type is an empty stand-in (Turkina, object 1203 past the end of Object2.pak) never had its type's chassis rows read:
// the chassis file read at placement must fill the torso limit and rate (rows 8, 9) and the structure (row 17) itself. Trigger: code/mech_loadout.cpp, code/mech.h.
#include "csvfile.h"
#include "paths.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <new>
#include <string>

namespace loadout_stock_test {
struct ChassisDir {
    std::string dir = "loadout_stock_chassis/";
    char savedPath[80];
    ChassisDir() {
        std::strcpy(savedPath, objectPath);
        std::filesystem::create_directories(dir);
        std::strcpy(objectPath, dir.c_str());
    }
    ~ChassisDir() {
        std::strcpy(objectPath, savedPath);
        std::filesystem::remove_all(dir);
    }
    // cells[(row,col)] = value, both 1-based like CSVFile; row 8 / 9 col 5 = torso rate / limit, rows 17 and 114 = structure per body location.
    // `chassis` = the MechName cell, row 3 col 2.
    void write(const char* stem, const std::map<std::pair<int, int>, int>& cells, const char* chassis = "") {
        int maxRow = 0;
        for (const auto& c : cells) maxRow = std::max(maxRow, c.first.first);
        std::ofstream f(dir + stem + ".csv", std::ios::binary);
        for (int row = 1; row <= maxRow; ++row) {
            for (int col = 1; col <= 14; ++col) {
                const auto it = cells.find({row, col});
                if (row == 3 && col == 2) f << chassis;
                else if (it != cells.end()) f << it->second;
                f << (col < 14 ? "," : "\r\n");
            }
        }
    }
};
constexpr int kSageColumns[8] = { 2, 7, 5, 6, 3, 4, 8, 9 };   // stupidNewSageColumns (mech.cpp)
std::map<std::pair<int, int>, int> turkinaCells() {
    std::map<std::pair<int, int>, int> c;
    c[{3, 5}] = 95;
    c[{8, 5}] = 360;
    c[{9, 5}] = 120;
    for (int row = 26; row < 26 + 72; ++row) c[{row, 5}] = 255;   // no equipment rows
    for (int loc = 0; loc < 8; ++loc) {
        for (int row = 102; row < 114; ++row) c[{row, kSageColumns[loc]}] = 255;   // no critical-space entries
        c[{17, kSageColumns[loc]}] = 20 + loc;
        c[{114, kSageColumns[loc]}] = 20 + loc;
    }
    return c;
}
}

TEST_CASE("mech loadout/a stand-in type's mech reads its torso limit and rate from the chassis file") {
    using namespace loadout_stock_test;
    Fixture fixture;
    ChassisDir dir;
    dir.write("turkina-test", turkinaCells());
    Mech mech;
    mech.start();
    CSVFile file; REQUIRE(file.open((dir.dir + "turkina-test.csv").c_str()) == NO_ERR);
    mech.readStandInTypeRows(&file);
    CHECK(mech.dynamics.max.mech.torsoYaw == 120);
    CHECK(mech.dynamics.max.mech.torsoYawRate == 360);
}

TEST_CASE("mech loadout/a stand-in mech loaded from a save as BASE dynamics gets its limit and rate back from the chassis file") {
    using namespace loadout_stock_test;
    Fixture fixture;
    ChassisDir dir;
    dir.write("turkina-test", turkinaCells());
    Mech mech;
    mech.start();
    mech.type.setAppearanceTypeName("turkina-test");
    mech.dynamics.init();   // what the reader restores for a record saved before the rows were read: BASE, zero limit and rate
    REQUIRE(mech.dynamics.max.mech.torsoYaw == 0);
    mech.rederiveHeatCapacity();   // the load path runs this for every restored mech
    CHECK(mech.dynamics.max.mech.torsoYaw == 120);
    CHECK(mech.dynamics.max.mech.torsoYawRate == 360);
}

TEST_CASE("mech loadout/a stand-in type's mech takes its structure from the chassis file") {
    using namespace loadout_stock_test;
    Fixture fixture;
    ChassisDir dir;
    dir.write("turkina-test", turkinaCells());
    Mech mech;
    mech.start();
    CSVFile file; REQUIRE(file.open((dir.dir + "turkina-test.csv").c_str()) == NO_ERR);
    mech.readStandInTypeRows(&file);
    for (int loc = 0; loc < 8; ++loc)
        CHECK(mech.body[loc].maxInternalStructure == 20 + loc);   // initFromChassis then divides row 114 by this: equal rows start every location undamaged
}

TEST_CASE("mech loadout/a pak type keeps the dynamics it already read (the chassis file is not read again)") {
    using namespace loadout_stock_test;
    Fixture fixture;
    ChassisDir dir;
    dir.write("turkina-test", turkinaCells());
    Mech mech;
    mech.start();
    mech.dynamics.setType(DYNAMICS_MECH);
    mech.dynamics.max.mech.torsoYaw = 45;
    mech.dynamics.max.mech.torsoYawRate = 90;
    mech.body[0].maxInternalStructure = 7;
    CSVFile file; REQUIRE(file.open((dir.dir + "turkina-test.csv").c_str()) == NO_ERR);
    mech.readStandInTypeRows(&file);
    CHECK(mech.body[0].maxInternalStructure == 7);
    CHECK(mech.dynamics.max.mech.torsoYaw == 45);
    CHECK(mech.dynamics.max.mech.torsoYawRate == 90);
}

TEST_CASE("mech loadout/a new mech type starts with zero structure, not heap garbage") {
    alignas(BattleMechType) unsigned char raw[sizeof(BattleMechType)];
    std::memset(raw, 0xCD, sizeof(raw));
    auto* type = new (raw) BattleMechType();
    for (int loc = 0; loc < NUM_BODY_LOCATIONS; ++loc) CHECK(type->maxInternalStructure[loc] == 0);
    type->~BattleMechType();
}

// A stand-in type (object 1203, past the end of Object2.pak) has no name in a freshly loaded mission, so the heat pass of BattleMech::Load built its
// chassis path from a null pointer and the load crashed. Trigger: code/mech.cpp, code/mech_loadout.cpp, code/objmgr_io.cpp, code/logisticsdata_save.cpp.
#include "logisticsdata.h"
#include "objmgr.h"
namespace loadout_stock_test {
struct TagPhaseA { friend constexpr bool LogisticsData::* peek(TagPhaseA); };
struct TagPhaseB { friend constexpr bool LogisticsData::* peek(TagPhaseB); };
template struct Peek<TagPhaseA, &LogisticsData::m_phaseAComplete>;
template struct Peek<TagPhaseB, &LogisticsData::m_phaseBComplete>;
struct NoLogistics {   // an empty catalogue whose data counts as read
    LogisticsData* old = LogisticsData::instance;
    std::unique_ptr<LogisticsData> empty;
    NoLogistics() {
        LogisticsData::instance = nullptr;
        empty = std::make_unique<LogisticsData>();
        (*empty).*peek(TagPhaseA{}) = true;
        (*empty).*peek(TagPhaseB{}) = true;
        LogisticsData::instance = empty.get();
    }
    ~NoLogistics() { empty.reset(); LogisticsData::instance = old; }
};
struct StandIn : BattleMech {
    BattleMechType type;   // no appearance name, as ObjectTypeManager::load leaves it
    ObjectTypePtr getObjectType() override { return &type; }
    void load(MechData& data) {
        Load(&data);
        SensorManager->freeSensor(sensorSystem); sensorSystem = nullptr;
    }
    ~StandIn() { releaseAppearance(); }
};
std::unique_ptr<MechData> savedStandIn(const char* appearance, const char* name) {
    auto data = std::make_unique<MechData>(mc2::save::MechRecord{}.value);
    data->teamId = -1;
    data->screenPos = Stuff::Vector4D(0, 0, 0, 0);
    data->objectTypeNum = 1203;
    std::strcpy(data->appearanceTypeID, appearance);
    std::strcpy(data->name, name);
    return data;
}
struct StandInTypes {   // ObjectManager->getObjectType(typeHandle), which the end of initFromChassis asks for
    GameObjectManager* old = ObjectManager;
    GameObjectManager* objects = new GameObjectManager;
    ObjectTypeManager* types = new ObjectTypeManager;
    ObjectTypePtr table[2];
    StandInTypes(ObjectTypePtr type) : table{nullptr, type} {
        types->table = table;
        types->numObjectTypes = 2;
        objects->objTypeManager = types;
        ObjectManager = objects;
    }
    ~StandInTypes() {
        objects->objTypeManager = nullptr;
        types->table = nullptr;
        delete types;
        delete objects;
        ObjectManager = old;
    }
};
}

TEST_CASE("mech loadout/BattleMech::Load of a stand-in mech from an old save (no name saved) finds the chassis by its own name and gets the torso rows") {
    using namespace loadout_stock_test;
    Fixture fixture;
    ChassisDir dir;
    dir.write("turkina-test", turkinaCells(), "Turkina-Test");
    auto data = savedStandIn("NONE", "Turkina-Test");
    StandIn mech;
    mech.load(*data);
    CHECK(mech.chassisStem == "turkina-test");
    CHECK(mech.dynamics.max.mech.torsoYaw == 120);
    CHECK(mech.dynamics.max.mech.torsoYawRate == 360);
}

TEST_CASE("mech loadout/an old save's mech name never picks a chassis file that belongs to another chassis") {
    using namespace loadout_stock_test;
    Fixture fixture;
    ChassisDir dir;
    dir.write("atlas-test", turkinaCells(), "Atlas II");   // the file is named like the saved mech, the chassis in it is another one
    StandIn mech;
    mech.load(*savedStandIn("NONE", "Atlas-Test"));
    CHECK(mech.chassisStem.empty());
}

TEST_CASE("mech loadout/BattleMech::Load of a stand-in mech whose chassis is not installed does not crash") {
    using namespace loadout_stock_test;
    Fixture fixture;
    ChassisDir dir;
    for (const char* name : {"", "gone-test"}) {
        auto data = savedStandIn(name, name);
        StandIn mech;
        mech.load(*data);
        CHECK(mech.chassisStem.empty());
        CHECK(mech.chassisHeatPoints == 0);
    }
}

TEST_CASE("mech loadout/a stand-in mech placed by initFromChassis has its chassis' torso rows and keeps them through a save and a load") {
    using namespace loadout_stock_test;
    Fixture fixture;
    NoLogistics logistics;
    ChassisDir dir;
    dir.write("turkina-test", turkinaCells());
    StandIn placed;
    StandInTypes types(&placed.type);
    placed.load(*savedStandIn("NONE", ""));   // defined members: a bare BattleMech is not initialised
    placed.typeHandle = 1;
    REQUIRE(placed.initFromChassis(0, "turkina-test") == NO_ERR);
    CHECK(placed.dynamics.max.mech.torsoYaw == 120);
    CHECK(placed.dynamics.max.mech.torsoYawRate == 360);
    if (placed.sensorSystem) { SensorManager->freeSensor(placed.sensorSystem); placed.sensorSystem = nullptr; }

    auto data = std::make_unique<MechData>(mc2::save::MechRecord{}.value);
    placed.CopyTo(data.get());
    CHECK(std::string(data->appearanceTypeID) == "turkina-test");
    std::strcpy(data->name, "Renamed");   // the saved stem decides, not the label
    data->teamId = -1;
    data->sensor = 255;   // this chassis file lists no equipment
    StandIn loaded;
    loaded.load(*data);
    CHECK(loaded.chassisStem == "turkina-test");
    CHECK(loaded.dynamics.max.mech.torsoYaw == 120);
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
using SpacesReq = char (MasterComponent::*)[NUM_BODY_LOCATIONS];
struct CriticalSpaces { friend constexpr SpacesReq peek(CriticalSpaces); };
template struct Peek<CriticalSpaces, &MasterComponent::criticalSpacesReq>;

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
            for (int loc = 0; loc < 8; ++loc) (master.*peek(CriticalSpaces{}))[loc] = 1;
        }
        // Autocannons may only occupy a torso or arm, even on an unrestricted stock chassis.
        for (int loc : {0, 6, 7}) (masters[3].*peek(CriticalSpaces{}))[loc] = -1;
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
            CAPTURE(pack);
            CAPTURE(hardpoint);
            Fixture f(pack);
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
    CHECK(actual.items[1].hardpoint != 0); // the moved weapon holds its mount: the lab must not show it free
    std::set<std::pair<int,int>> places;
    for (const auto& item : actual.items) CHECK(places.emplace(item.location, item.slot).second);
    CHECK(loaded.mechLabSaveRefusal() == nullptr);
    const auto notes = f.data->takeLayoutNotes(); REQUIRE(notes.size() == 1);
    CHECK(notes[0].report.moved == 1); CHECK(notes[0].report.dropped.empty());
    sameRecord(f.roundtrip(loaded), actual);
}

TEST_CASE("974 pack repair gives a displaced heat sink and a part without a place their own slots") {
    using namespace repair974; Fixture f(true);
    f.add(7, COMPONENT_FORM_HEATSINK, 1, 1);
    // The grown weapon (5) pushes the heat sink away; weapon 2 was saved without a body place.
    auto saved = seed({{5, 0, 0, 1, 1, 0, mc2pkg::hardpointKey("CenterTorso.0")}, {7, 1, 1, 1, 1, 1, 0}, {2, 5, 3, 1, -1, -1, 0}});
    auto& loaded = f.load(saved, true, 2); const auto actual = loaded.locationRecord();
    REQUIRE(actual.items.size() == 3);
    std::set<std::pair<int,int>> places;
    for (const auto& item : actual.items) {
        CHECK(item.location >= 0);
        CHECK(places.emplace(item.location, item.slot).second);
    }
    CHECK(loaded.mechLabSaveRefusal() == nullptr);
    CHECK(f.data->takeLayoutNotes()[0].report.dropped.empty());
}

TEST_CASE("974 a moved autocannon finds the ballistic mount beside a pinned part and at the heat limit") {
    using namespace repair974; Fixture f;
    f.chassis->stockMountsKnown = true;
    f.chassis->stockWeaponSlots[4] = {mc2pkg::Energy, mc2pkg::Ballistic, mc2pkg::Ballistic};
    f.chassis->*peek(Cooling{}) = 0;   // the mech is over its cooling: that says nothing about a place
    for (auto& part : f.data.get()->*peek(PartList{})) part.*peek(PartHeat{}) = 5;
    f.add(4, COMPONENT_FORM_WEAPON_BALLISTIC, 1, 1);
    // Part 4 carries the fallback key LeftArm.0, which is the energy mount in the typed table.
    auto saved = seed({{4, 1, 1, 1, 4, 0, mc2pkg::hardpointKey("LeftArm.0")}, {3, 0, 0, 1, 4, 1, mc2pkg::hardpointKey("LeftArm.1")}});
    auto& loaded = f.load(saved); const auto actual = loaded.locationRecord();
    REQUIRE(actual.items.size() == 2); samePlace(actual.items[0], saved.items[0]);
    CHECK(actual.items[1].id == 3); CHECK(actual.items[1].location == 4); CHECK(actual.items[1].slot == 1);
    CHECK(f.data->takeLayoutNotes()[0].report.dropped.empty());
}

TEST_CASE("974 a pack-only ECM that disappears does not bring back a sensor the player took out") {
    using namespace repair974; Fixture f;
    auto& loaded = f.load(seed({{2, 0, 0, 1, 4, 7, mc2pkg::hardpointKey("LeftArm.0")}, {42, -3, -45, 0, 0, 3, 0}}));
    CHECK(loaded.hasExplicitElectronics()); CHECK_FALSE(loaded.getSensorID()); CHECK_FALSE(loaded.getECM());
}

TEST_CASE("974 repair keeps a moved weapon that has no legal mount left") {
    using namespace repair974; Fixture f;
    f.chassis->stockMountsKnown = true;
    f.chassis->stockWeaponSlots[6] = {mc2pkg::Energy};
    auto saved = seed({{2, 0, 1, 1, 6, 4, mc2pkg::hardpointKey("LeftLeg.0")},
                       {3, 0, 0, 1, 4, 0, mc2pkg::hardpointKey("LeftArm.0")}});
    auto& loaded = f.load(saved); const auto record = loaded.locationRecord();
    REQUIRE(record.items.size() == 2); samePlace(record.items[0], saved.items[0]);
    // Never deleted: main moved it to free cells too. It gets a slot in a body part that allows an autocannon.
    CHECK(record.items[1].id == 3); CHECK(record.items[1].location >= 1); CHECK(record.items[1].location <= 5);
    const auto notes = f.data->takeLayoutNotes(); REQUIRE(notes.size() == 1);
    CHECK(notes[0].report.moved == 1); CHECK(notes[0].report.dropped.empty());
    sameRecord(f.roundtrip(loaded), record);
}

// 1001: the type at the mech's number can have a name that is not the chassis the player chose (a mod's own table, or a pak type that names another
// body). The mech then came back from a save with the type's body and heat base.
TEST_CASE("mech loadout/1001 a chosen chassis on a type with another name comes back from a save") {
    using namespace loadout_stock_test;
    Fixture fixture;
    NoLogistics logistics;
    ChassisDir dir;
    auto chosen = turkinaCells(), other = turkinaCells();
    chosen[{4, 5}] = 12;
    other[{4, 5}] = 3;
    dir.write("madcat-test", chosen);
    dir.write("other-test", other);
    StandIn placed;
    StandInTypes types(&placed.type);
    placed.load(*savedStandIn("NONE", ""));
    placed.type.setAppearanceTypeName("other-test");
    placed.typeHandle = 1;
    REQUIRE(placed.initFromChassis(0, "madcat-test") == NO_ERR);
    CHECK(placed.chassisStem == "madcat-test");
    const int heatBase = placed.chassisHeatPoints;
    CHECK(heatBase == 12);
    if (placed.sensorSystem) { SensorManager->freeSensor(placed.sensorSystem); placed.sensorSystem = nullptr; }
    StandIn same;   // the type names this chassis, only in other capitals: no other name to keep
    same.type.setAppearanceTypeName("MadCat-Test");
    same.typeHandle = 1;
    REQUIRE(same.initFromChassis(0, "madcat-test") == NO_ERR);
    CHECK(same.chassisStem.empty());
    if (same.sensorSystem) { SensorManager->freeSensor(same.sensorSystem); same.sensorSystem = nullptr; }

    auto data = std::make_unique<MechData>(mc2::save::MechRecord{}.value);
    placed.CopyTo(data.get());
    CHECK(std::string(data->appearanceTypeID) == "madcat-test");
    data->teamId = -1;
    data->sensor = 255;
    StandIn loaded;   // after a restart the same number is again the other mech
    loaded.type.setAppearanceTypeName("other-test");
    loaded.load(*data);
    CHECK(loaded.chassisStem == "madcat-test");
    CHECK(loaded.chassisHeatPoints == heatBase);
}

TEST_CASE("mech loadout/1001 the type's own chassis keeps no name, a saved name cannot leave the objects folder or run past its field, a missing file falls back") {
    using namespace loadout_stock_test;
    Fixture fixture;
    NoLogistics logistics;
    ChassisDir dir;
    dir.write("other-test", turkinaCells());
    for (const char* recorded : {"Other-Test", "NONE", ""}) {
        StandIn mech;
        mech.type.setAppearanceTypeName("other-test");
        mech.load(*savedStandIn(recorded, "Other"));
        CHECK(mech.chassisStem.empty());   // so its record is written from the type, byte for byte as before
    }
    auto data = savedStandIn("../loadout_stock_chassis/other-test.csv", "");
    CHECK(BattleMech::savedChassisStem(*data, nullptr) == "other-test");
    std::memset(data->appearanceTypeID, 'a', sizeof(data->appearanceTypeID));   // no end
    for (const char* typeName : {static_cast<const char*>(nullptr), "other-test"})
        CHECK(BattleMech::savedChassisStem(*data, typeName).empty());
    std::strcpy(data->appearanceTypeID, "gone-test");
    CHECK(BattleMech::savedChassisStem(*data, nullptr).empty());
    CHECK(BattleMech::savedChassisStem(*data, "other-test").empty());
}

#include <string>
TEST_CASE("g06 component range and critical location boundaries") {
    const char* ranges[] = {"Short", "MEDIUM", "long", "0"};
    const long expected[] = {0, 1, 2, 255};
    for (int i = 0; i < 4; ++i) {
        MasterComponent component;
        std::string row = std::string("1,EnergyWeapon,Test,1,1,1,1,1,1,1,") + ranges[i] +
            ",No,Yes,3,No,Yes,6,No,Yes,0,0,0,0";
        REQUIRE(component.initEXCEL(row.data(), 1.0f) == NO_ERR);
        CHECK(component.getWeaponRange() == expected[i]);
        const int spaces[] = {-1, 0, 3, -1, 0, 6, -1, 0};
        for (int location = 0; location < 8; ++location)
            CHECK(component.getCriticalSpacesReq(location) == spaces[location]);
        for (int location : {-1, 8, 9}) CHECK(component.getCriticalSpacesReq(location) == -1);
    }
}
