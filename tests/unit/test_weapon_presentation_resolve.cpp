// tests/unit/test_weapon_presentation_resolve.cpp
// ONE-WEAPON-PRESENTATION-PROOF-1 (equipment arc, engine slice E8) -- pure doctest.
//
// Covers the ONE pure resolution rule E8 introduces (weapon_presentation_resolve.h):
// resolve the OnFire/OnMuzzleFlash VFX asset id from a data-side
// WeaponPresentationProfile, falling back to the legacy effect id when the data
// profile carries no (numeric) presentation asset. This is the ASSET CHOICE only:
// no firing / damage / heat / ammo / timing is modeled here (nor could be -- pure).
#include "doctest.h"
#include "weapon_presentation_resolve.h"
#include "missile_presentation.h"
#include <string>
#include <vector>
#include <algorithm>
#include <map>

TEST_CASE("missile presentation: moving target correction leaves flight and timing unchanged") {
    const glm::vec3 launch(0, 0, 10), aim(100, 0, 10), moved(100, 40, 20);
    const glm::vec3 flight(50, 0, 30);
    CHECK(missilePresentationPosition(launch, launch, aim, moved) == launch);
    CHECK(missilePresentationPosition(flight, launch, aim, moved) == glm::vec3(50, 20, 35));
    CHECK(missilePresentationPosition(aim, launch, aim, moved) == moved);
    CHECK(missilePresentationPosition(flight, launch, aim, aim) == flight);
    CHECK(flight == glm::vec3(50, 0, 30));
    CHECK(missilePresentationPosition(launch, launch, launch, moved) == moved);
}

TEST_CASE("muzzle presentation: the flash rides the live hardpoint of a walking, turning mech") {
    const glm::vec3 spawn(0, 0, 5);
    for (int frame = 0; frame < 30; ++frame) {   // owner walks 2 units a frame and turns 3 deg a frame
        const float r = 3.0f * frame;
        const glm::vec3 gun(2.0f * frame, 0, 5);
        const glm::vec3 aim = gun + 100.0f * glm::vec3(std::sin(glm::radians(r)), -std::cos(glm::radians(r)), 0);
        const auto m = muzzlePresentationFrame(&gun, spawn, aim, -1.0f);
        CHECK(glm::length(m.at - gun) == 0.0f);
        CHECK(m.yawDeg == doctest::Approx(r).epsilon(1e-4));
    }
    const auto gone = muzzlePresentationFrame(nullptr, spawn, spawn + glm::vec3(-10, 0, 0), 0.0f);
    CHECK(gone.at == spawn);
    CHECK(gone.yawDeg == doctest::Approx(-90.0f));
    CHECK(muzzlePresentationFrame(&spawn, spawn, spawn, 42.0f).yawDeg == 42.0f);
}

TEST_CASE("muzzle presentation: the machine gun flash ends 0.15 s after its shot, the others keep their own length") {
    CHECK_FALSE(muzzleFlashOver("mg_flare", 0.1));
    CHECK(muzzleFlashOver("MG_flare", 0.16));
    CHECK_FALSE(muzzleFlashOver("PPC_flare", 1.0));
    CHECK_FALSE(muzzleFlashOver("mg_flare2", 1.0));
}

// ---- weaponPresentationAssetToEffectId: string -> effect id parse ----
TEST_CASE("asset->effectId: empty and non-numeric -> absent; numeric -> value") {
    CHECK_FALSE(weaponPresentationAssetToEffectId(WeaponStringId()));        // empty
    CHECK_FALSE(weaponPresentationAssetToEffectId(WeaponStringId("")));      // empty
    CHECK_FALSE(weaponPresentationAssetToEffectId(WeaponStringId("laser"))); // non-numeric
    CHECK_FALSE(weaponPresentationAssetToEffectId(WeaponStringId("4x")));    // trailing junk
    CHECK_FALSE(weaponPresentationAssetToEffectId(WeaponStringId("-1")));    // negative rejected
    CHECK(weaponPresentationAssetToEffectId(WeaponStringId("0")) == 0);
    CHECK(weaponPresentationAssetToEffectId(WeaponStringId("4")) == 4);
    CHECK(weaponPresentationAssetToEffectId(WeaponStringId("255")) == 255);
}

// ---- data-ABSENT -> legacy fallback (the stock / byte-identical path) ----
TEST_CASE("resolve: empty profile falls back to legacy effect id (fromData=false)") {
    WeaponPresentationProfile p;   // stock shape: nothing mapped
    bool fromData = true;
    int id = resolveWeaponFireEffectType(p, /*legacy=*/4, fromData);
    CHECK(id == 4);                // legacy asset preserved exactly
    CHECK_FALSE(fromData);         // proves it fell back to legacy
}

// ---- data-PRESENT -> data asset drives it (the proof path) ----
TEST_CASE("resolve: OnMuzzleFlash Vfx present -> data asset drives (fromData=true)") {
    WeaponPresentationProfile p;
    p.setEventAsset(WeaponEvent::OnMuzzleFlash, WeaponAssetKind::Vfx, "4");
    bool fromData = false;
    // Parity-safe proof: data id == legacy id (4). Data drives it, value identical.
    int id = resolveWeaponFireEffectType(p, /*legacy=*/4, fromData);
    CHECK(id == 4);
    CHECK(fromData);               // proves the DATA path selected the asset
}

TEST_CASE("resolve: OnFire Vfx used when OnMuzzleFlash unmapped") {
    WeaponPresentationProfile p;
    p.setEventAsset(WeaponEvent::OnFire, WeaponAssetKind::Vfx, "7");
    bool fromData = false;
    int id = resolveWeaponFireEffectType(p, /*legacy=*/4, fromData);
    CHECK(id == 7);                // data value != legacy -> data authoritative for ASSET
    CHECK(fromData);
}

TEST_CASE("resolve: OnMuzzleFlash preferred over OnFire when both mapped") {
    WeaponPresentationProfile p;
    p.setEventAsset(WeaponEvent::OnFire, WeaponAssetKind::Vfx, "7");
    p.setEventAsset(WeaponEvent::OnMuzzleFlash, WeaponAssetKind::Vfx, "9");
    bool fromData = false;
    int id = resolveWeaponFireEffectType(p, /*legacy=*/4, fromData);
    CHECK(id == 9);               // muzzle-flash cue wins
    CHECK(fromData);
}

TEST_CASE("resolve: non-numeric data asset -> legacy fallback (unresolvable)") {
    WeaponPresentationProfile p;
    p.setEventAsset(WeaponEvent::OnMuzzleFlash, WeaponAssetKind::Vfx, "muzzle_ppc");
    bool fromData = true;
    int id = resolveWeaponFireEffectType(p, /*legacy=*/4, fromData);
    CHECK(id == 4);              // can't parse -> keep legacy
    CHECK_FALSE(fromData);
}

TEST_CASE("resolve: zero effect id is present and invalid muzzle falls back to OnFire") {
    WeaponPresentationProfile p;
    p.setEventAsset(WeaponEvent::OnMuzzleFlash, WeaponAssetKind::Vfx, "0");
    bool fromData = false;
    CHECK(resolveWeaponFireEffectType(p, 4, fromData) == 0);
    CHECK(fromData);

    p.setEventAsset(WeaponEvent::OnMuzzleFlash, WeaponAssetKind::Vfx, "-1");
    p.setEventAsset(WeaponEvent::OnFire, WeaponAssetKind::Vfx, "7");
    CHECK(resolveWeaponFireEffectType(p, 4, fromData) == 7);
    CHECK(fromData);
}

TEST_CASE("a weapon node the shape lacks is drawn from a node of the same side, then the torso, never the ground") {
    const std::vector<std::string> bushwacker = {"weapon_rightarm", "weapon_leftarm", "weapon_righttorso", "weapon_centertorso",
        "weapon_lefttorso", "weapon_centertorso2", "weapon_lefttorso2"};
    const auto has = [](std::vector<std::string> in) { return [in](const std::string& n) { return std::find(in.begin(), in.end(), n) != in.end(); }; };
    const auto shape = has({"weapon_rightarm", "weapon_leftarm", "weapon_righttorso", "weapon_centertorso", "weapon_lefttorso", "joint_torso"});
    CHECK(weaponNodeFallback("weapon_lefttorso2", bushwacker, shape) == "weapon_lefttorso");
    CHECK(weaponNodeFallback("weapon_centertorso2", bushwacker, shape) == "weapon_centertorso");
    CHECK(weaponNodeFallback("weapon_leftwing", {"weapon_leftarm", "weapon_leftwing"}, shape) == "weapon_leftarm");
    CHECK(weaponNodeFallback("weapon_belly", {"weapon_belly"}, shape) == "joint_torso");
    CHECK(weaponNodeFallback("weapon_belly", {"weapon_belly"}, has({})).empty());
}

TEST_CASE("a weapon place keeps good mounts and replaces missing, low or behind ones by side and slot") {
    const std::vector<std::string> declared = {"weapon_leftleg", "weapon_rightback", "weapon_centertorso", "weapon_belly",
        "weapon_rightarm", "weapon_leftarm"};
    const std::vector<std::string> shape = {"joint_torso", "weapon_leftleg", "weapon_rightback", "weapon_rightarm", "weapon_leftarm"};
    const std::map<std::string, glm::vec3> pos = {{"joint_torso", {0, 20, 0}}, {"weapon_leftleg", {-2, 4, 0}},
        {"weapon_rightback", {2, 22, 5}}, {"weapon_rightarm", {3, 25, -4}}, {"weapon_leftarm", {-3, 25, -4}}};
    const auto has = [&](const std::string& n) { return pos.count(n) != 0; };
    const auto at = [&](const std::string& n, glm::vec3& out) { auto it = pos.find(n); if (it == pos.end()) return false; out = it->second; return true; };
    CHECK(weaponNodePlace("weapon_rightarm", declared, shape, has, at, 4) == "weapon_rightarm");
    CHECK(weaponNodePlace("weapon_leftleg", declared, shape, has, at, 0) == "weapon_leftarm");
    CHECK(weaponNodePlace("weapon_rightback", declared, shape, has, at, 1) == "weapon_rightarm");
    CHECK(weaponNodePlace("weapon_centertorso", declared, shape, has, at, 2) == "weapon_rightarm");
    CHECK(weaponNodePlace("weapon_belly", declared, shape, has, at, 3) == "weapon_leftarm");
    CHECK(weaponNodePlace("weapon_absent", {"weapon_absent"}, {"joint_torso", "weapon_absent"}, has, at, 0) == "joint_torso");
    CHECK(weaponNodePlace("weapon_absent", {"weapon_absent"}, {"weapon_absent"}, has, at, 0).empty());
}

TEST_CASE("the launch offset fades out along the course") {
    const glm::vec3 off(0, 0, 30), launch(0, 0, 0), aim(100, 0, 0);
    CHECK(launchOffsetRemaining(off, launch, launch, aim).z == doctest::Approx(30));
    CHECK(launchOffsetRemaining(off, glm::vec3(50, 0, 0), launch, aim).z == doctest::Approx(15));
    CHECK(launchOffsetRemaining(off, aim, launch, aim).z == doctest::Approx(0));
}
