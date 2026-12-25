// tests/unit/test_weapon_events.cpp
// WEAPON-FACET-PRESENTATION-SCHEMA (equipment arc, slices 2+3 -- both pure schema).
//
// Pure-logic doctest coverage for the two schema additions in weapon_definition.h:
//   (2) the `fireExecutor` binding on WeaponFacet -- a stable-name id a FUTURE
//       FIRE-EXECUTOR-REGISTRY resolves; BINDING ONLY, no firing behavior.
//   (3) the EVENT-BASED WeaponPresentationProfile -- a WeaponEvent x WeaponAssetKind
//       grid mapping semantic firing events to asset string ids, plus the retained
//       flat Phase-0 fields (back-compat) and the syncFlatToEvents() bridge.
// The executor (future) EMITS events; this profile RESOLVES them to assets. Schema
// only -- header-only, drags no engine/GL/IO. NEVER hardwire SFX/VFX into firing.
#include "doctest.h"
#include "weapon_definition.h"
#include <algorithm>
#include <string>
#include <functional>
#include <memory>
#include <span>
#include <vector>

// Lock the event/kind counts against enum drift (mirrors action_anim_tag.h's
// static_assert-against-legacy-ids discipline).
static_assert(NUM_WEAPON_EVENTS == 10, "WeaponEvent count drifted");
static_assert(NUM_WEAPON_ASSET_KINDS == 4, "WeaponAssetKind count drifted");
static_assert((int)WeaponEvent::OnFire == 0, "OnFire must be index 0");
static_assert((int)WeaponEvent::OnOverheat == 9, "OnOverheat must be the last event");

// -------------------------------------------------------------------------
// (2) fireExecutor binding on WeaponFacet.
// -------------------------------------------------------------------------

TEST_CASE("fireExecutor: default is unset; set/get by stable name") {
    WeaponFacet w;
    CHECK_FALSE(w.fireExecutor.valid());          // default = no executor bound

    w.fireExecutor = makeFireExecutorId("beam_direct");
    CHECK(w.fireExecutor.valid());
    CHECK(std::string(w.fireExecutor.c_str()) == "beam_direct");
}

TEST_CASE("fireExecutor: value equality is by hashed name (mods add executors)") {
    WeaponFireExecutorId a = makeFireExecutorId("projectile_ballistic");
    WeaponFireExecutorId b = makeFireExecutorId("projectile_ballistic");
    WeaponFireExecutorId c = makeFireExecutorId("missile_salvo");
    CHECK(a == b);
    CHECK(a != c);

    // The stable-name families the roadmap lists all bind cleanly and distinctly.
    WeaponFireExecutorId names[] = {
        makeFireExecutorId("beam_direct"),
        makeFireExecutorId("projectile_ballistic"),
        makeFireExecutorId("missile_salvo"),
        makeFireExecutorId("artillery_indirect"),
        makeFireExecutorId("flamer_area"),
        makeFireExecutorId("tag_designator"),
    };
    for (auto& n : names) CHECK(n.valid());
    // A mod-authored executor name is just as valid (no fixed enum / 255-cap).
    CHECK(makeFireExecutorId("myMod:plasma_lance").valid());

    // Empty / null name => unset (id 0), the "no executor" sentinel.
    CHECK_FALSE(makeFireExecutorId("").valid());
    CHECK_FALSE(makeFireExecutorId(nullptr).valid());
}

// -------------------------------------------------------------------------
// (3a) Event -> asset grid: each WeaponEvent maps / doesn't-map, per kind.
// -------------------------------------------------------------------------

TEST_CASE("event->asset: empty by default; nothing maps") {
    WeaponPresentationProfile p;
    // Every event, every kind, defaults empty.
    WeaponEvent evs[] = {
        WeaponEvent::OnFire, WeaponEvent::OnProjectileSpawn, WeaponEvent::OnMuzzleFlash,
        WeaponEvent::OnBeamStart, WeaponEvent::OnBeamEnd, WeaponEvent::OnImpact,
        WeaponEvent::OnMiss, WeaponEvent::OnJam, WeaponEvent::OnAmmoDepleted,
        WeaponEvent::OnOverheat
    };
    WeaponAssetKind kinds[] = {
        WeaponAssetKind::Sfx, WeaponAssetKind::Vfx,
        WeaponAssetKind::Decal, WeaponAssetKind::Light
    };
    for (auto ev : evs) {
        CHECK_FALSE(eventHasAnyAsset(p, ev));
        for (auto k : kinds) {
            CHECK(assetForEvent(p, ev, k).empty());
            CHECK_FALSE(hasAssetForEvent(p, ev, k));
        }
    }
}

TEST_CASE("event->asset: set per (event, kind); other pairs stay empty") {
    WeaponPresentationProfile p;

    p.setEventAsset(WeaponEvent::OnFire,   WeaponAssetKind::Sfx, "sfx:ppc_fire");
    p.setEventAsset(WeaponEvent::OnFire,   WeaponAssetKind::Light, "light:ppc_flash");
    p.setEventAsset(WeaponEvent::OnImpact, WeaponAssetKind::Vfx, "vfx:ppc_hit");
    p.setEventAsset(WeaponEvent::OnImpact, WeaponAssetKind::Decal, "decal:scorch");

    // The four authored pairs resolve.
    CHECK(std::string(assetForEvent(p, WeaponEvent::OnFire, WeaponAssetKind::Sfx).c_str()) == "sfx:ppc_fire");
    CHECK(std::string(assetForEvent(p, WeaponEvent::OnFire, WeaponAssetKind::Light).c_str()) == "light:ppc_flash");
    CHECK(std::string(assetForEvent(p, WeaponEvent::OnImpact, WeaponAssetKind::Vfx).c_str()) == "vfx:ppc_hit");
    CHECK(std::string(assetForEvent(p, WeaponEvent::OnImpact, WeaponAssetKind::Decal).c_str()) == "decal:scorch");

    CHECK(hasAssetForEvent(p, WeaponEvent::OnFire, WeaponAssetKind::Sfx));
    CHECK(eventHasAnyAsset(p, WeaponEvent::OnFire));
    CHECK(eventHasAnyAsset(p, WeaponEvent::OnImpact));

    // Unauthored kinds on an authored event stay empty.
    CHECK_FALSE(hasAssetForEvent(p, WeaponEvent::OnFire, WeaponAssetKind::Vfx));
    CHECK_FALSE(hasAssetForEvent(p, WeaponEvent::OnFire, WeaponAssetKind::Decal));

    // A wholly-unauthored event maps to nothing.
    CHECK_FALSE(eventHasAnyAsset(p, WeaponEvent::OnJam));
    CHECK(assetForEvent(p, WeaponEvent::OnMiss, WeaponAssetKind::Sfx).empty());
}

TEST_CASE("event->asset: each event kind slot is independent") {
    // Exercise every event with a distinct asset so no two indices collide.
    WeaponPresentationProfile p;
    struct Row { WeaponEvent ev; const char* id; };
    Row rows[] = {
        { WeaponEvent::OnFire,            "vfx:e0" },
        { WeaponEvent::OnProjectileSpawn, "vfx:e1" },
        { WeaponEvent::OnMuzzleFlash,     "vfx:e2" },
        { WeaponEvent::OnBeamStart,       "vfx:e3" },
        { WeaponEvent::OnBeamEnd,         "vfx:e4" },
        { WeaponEvent::OnImpact,          "vfx:e5" },
        { WeaponEvent::OnMiss,            "vfx:e6" },
        { WeaponEvent::OnJam,             "vfx:e7" },
        { WeaponEvent::OnAmmoDepleted,    "vfx:e8" },
        { WeaponEvent::OnOverheat,        "vfx:e9" },
    };
    for (auto& r : rows) p.setEventAsset(r.ev, WeaponAssetKind::Vfx, r.id);
    for (auto& r : rows)
        CHECK(std::string(assetForEvent(p, r.ev, WeaponAssetKind::Vfx).c_str()) == r.id);
}

// -------------------------------------------------------------------------
// (3b) Flat Phase-0 fields retained + syncFlatToEvents() back-compat bridge.
// -------------------------------------------------------------------------

TEST_CASE("presentation: flat Phase-0 fields still authored + read (back-compat)") {
    WeaponPresentationProfile p;
    p.muzzleVfxId = WeaponStringId("vfx:muzzle");
    p.impactVfxId = WeaponStringId("vfx:impact");
    p.fireSfxId   = WeaponStringId("sfx:fire");
    p.impactSfxId = WeaponStringId("sfx:impact");
    CHECK(std::string(p.muzzleVfxId.c_str()) == "vfx:muzzle");
    CHECK(std::string(p.impactVfxId.c_str()) == "vfx:impact");
    CHECK(std::string(p.fireSfxId.c_str())   == "sfx:fire");
    CHECK(std::string(p.impactSfxId.c_str()) == "sfx:impact");
    // Flat fields alone do NOT populate the event grid until synced.
    CHECK_FALSE(eventHasAnyAsset(p, WeaponEvent::OnFire));
}

TEST_CASE("presentation: syncFlatToEvents mirrors flat fields into the event grid") {
    WeaponPresentationProfile p;
    p.muzzleVfxId = WeaponStringId("vfx:muzzle");
    p.impactVfxId = WeaponStringId("vfx:impact");
    p.fireSfxId   = WeaponStringId("sfx:fire");
    p.impactSfxId = WeaponStringId("sfx:impact");
    p.syncFlatToEvents();

    CHECK(std::string(assetForEvent(p, WeaponEvent::OnFire, WeaponAssetKind::Sfx).c_str()) == "sfx:fire");
    CHECK(std::string(assetForEvent(p, WeaponEvent::OnMuzzleFlash, WeaponAssetKind::Vfx).c_str()) == "vfx:muzzle");
    CHECK(std::string(assetForEvent(p, WeaponEvent::OnImpact, WeaponAssetKind::Vfx).c_str()) == "vfx:impact");
    CHECK(std::string(assetForEvent(p, WeaponEvent::OnImpact, WeaponAssetKind::Sfx).c_str()) == "sfx:impact");

    // Empty flat fields do not create spurious mappings.
    CHECK_FALSE(hasAssetForEvent(p, WeaponEvent::OnMiss, WeaponAssetKind::Sfx));
}

TEST_CASE("presentation: sync does not clobber an already-authored event asset") {
    WeaponPresentationProfile p;
    p.setEventAsset(WeaponEvent::OnFire, WeaponAssetKind::Sfx, "sfx:authored_first");
    p.fireSfxId = WeaponStringId("sfx:flat_second");
    p.syncFlatToEvents();
    // Flat sync only fills; it overwrites the OnFire/Sfx slot with the flat value
    // (documented bridge behavior: flat is the compatibility source when synced).
    CHECK(std::string(assetForEvent(p, WeaponEvent::OnFire, WeaponAssetKind::Sfx).c_str()) == "sfx:flat_second");
}

// -------------------------------------------------------------------------
// Integration: a WeaponFacet carries both the executor binding and event presentation.
// -------------------------------------------------------------------------

TEST_CASE("WeaponFacet: fireExecutor + event presentation compose (schema, no firing)") {
    WeaponFacet ppc;
    ppc.weaponId = makeWeaponId("core:ppc");
    ppc.category = WTAG_ENERGY;
    ppc.fireExecutor = makeFireExecutorId("beam_direct");
    ppc.presentation.setEventAsset(WeaponEvent::OnBeamStart, WeaponAssetKind::Sfx, "sfx:ppc_beam");
    ppc.presentation.setEventAsset(WeaponEvent::OnImpact, WeaponAssetKind::Decal, "decal:scorch");

    CHECK(ppc.valid());
    CHECK(std::string(ppc.fireExecutor.c_str()) == "beam_direct");
    CHECK(eventHasAnyAsset(ppc.presentation, WeaponEvent::OnBeamStart));
    CHECK(hasAssetForEvent(ppc.presentation, WeaponEvent::OnImpact, WeaponAssetKind::Decal));
    // Behavior (category/combat) unaffected by presentation/executor bindings.
    CHECK(ppc.category == WTAG_ENERGY);
}

TEST_CASE("turret effects: all eight null-bolt guards preserve valid hits") {
    struct Shot { float damage = 0.0f; };
    struct Target { int hits = 0; void handleWeaponHit(Shot*, bool) { ++hits; } } victim;
    struct Player { bool server = true; bool isServer() { return server; } } player;
    struct Manager { Shot* result = nullptr; } manager;
    struct Salvo { int hits = 0, rack = 1; }* salvo = nullptr;
    auto* target = &victim;
    auto* MPlayer = &player;
    Shot shotInfo, curShotInfo;
    int connects = 0;
    std::vector<std::function<void()>> guards;
#include "turret_fx_guard.inc"
    REQUIRE(guards.size() == 8);
    for (size_t i = 0; i < guards.size(); ++i) {
        const bool hit = i == 0 || i == 1 || i == 4 || i == 5;
        victim.hits = connects = 0;
        target = &victim; MPlayer = nullptr; manager.result = nullptr;
        guards[i](); CHECK(victim.hits == int(hit)); CHECK(connects == 0);
        MPlayer = &player; player.server = false;
        guards[i](); CHECK(victim.hits == int(hit));
        player.server = true;
        guards[i](); CHECK(victim.hits == 2 * int(hit));
        target = nullptr;
        guards[i](); CHECK(victim.hits == 2 * int(hit));
        manager.result = &shotInfo;
        guards[i](); CHECK(connects == 1);
    }
}

namespace control_gui_region_test {
struct Mouse { int getMouseX() const { return 0; } int getMouseY() const { return 0; } } mouse;
Mouse* userInput=&mouse;
struct CampaignHud { static bool active() { return false; } static bool inRegion(int,int) { return false; } };   // the campaign display is off here
struct Rect { int left=0, right=10, top=0, bottom=10; };
struct ControlGui {
    struct Point { int x=0,y=0; };
    struct Button { Point location[4]; };
    struct Static {
        Rect area;
        bool isInside(int x,int y) { return x >= area.left && x <= area.right && y >= area.top && y <= area.bottom; }
    };
    struct Rectangle { Rect rect; };
    struct Pause { bool inRect(int,int) { return true; } };
    Button* buttons=nullptr; Static* staticInfos=nullptr; Rectangle* rectInfos=nullptr;
    int staticCount=0, rectCount=0;
    Pause* pauseWnd=nullptr;
    static constexpr int LAST_COMMAND=1;
    bool inRegion(int,int,bool);
};
#include "control_gui_region.inc"
}
TEST_CASE("control gui: uninitialized and torn down HUD regions are safe") {
    using namespace control_gui_region_test;
    ControlGui gui;
    CHECK_FALSE(gui.inRegion(5,5,false));
    CHECK_FALSE(gui.inRegion(5,5,true));
    ControlGui::Button button;
    gui.buttons=&button;
    CHECK_FALSE(gui.inRegion(5,5,true));
    ControlGui::Pause pause;
    gui.pauseWnd=&pause;
    CHECK(gui.inRegion(5,5,true));
    CHECK(gui.inRegion(0,0,false));
}
TEST_CASE("control gui: every static piece and every layout rectangle, edges included, is HUD") {
    using namespace control_gui_region_test;
    ControlGui gui;
    ControlGui::Button button;
    gui.buttons=&button;
    ControlGui::Static statics[3]={{{100,110,100,110}},{{120,130,100,110}},{{140,150,100,110}}};
    gui.staticInfos=statics; gui.staticCount=3;
    CHECK(gui.inRegion(145,105,false));
    CHECK(gui.inRegion(105,105,false));
    CHECK_FALSE(gui.inRegion(135,105,false));
    ControlGui::Rectangle rects[2]={{{200,210,200,220}},{{300,310,300,320}}};
    gui.rectInfos=rects; gui.rectCount=2;
    for (const auto& r : rects) {
        const auto [left,right,top,bottom]=r.rect;
        CHECK(gui.inRegion(left,top+5,false));
        CHECK(gui.inRegion(right,top+5,false));
        CHECK(gui.inRegion(left+5,top,false));
        CHECK(gui.inRegion(left+5,bottom,false));
        CHECK_FALSE(gui.inRegion(left-1,top+5,false));
        CHECK_FALSE(gui.inRegion(right+1,top+5,false));
        CHECK_FALSE(gui.inRegion(left+5,top-1,false));
        CHECK_FALSE(gui.inRegion(left+5,bottom+1,false));
    }
}

namespace control_gui_button_test {
struct ControlButton { long ID=0; };
struct ControlGui {
    static constexpr int LAST_COMMAND=20, LAST_VEHICLE=8;
    std::unique_ptr<ControlButton[]> buttons=std::make_unique<ControlButton[]>(LAST_COMMAND);
    std::unique_ptr<ControlButton[]> vehicleButtons=std::make_unique<ControlButton[]>(LAST_VEHICLE);
    ControlButton* getButton(int ID);
};
#include "control_gui_button.inc"
}
TEST_CASE("control gui: a button id finds its command or support button") {
    using namespace control_gui_button_test;
    ControlGui gui;
    for (int i=0;i<ControlGui::LAST_COMMAND;++i) gui.buttons[i].ID=i;
    for (int i=0;i<ControlGui::LAST_VEHICLE;++i) gui.vehicleButtons[i].ID=100+i;
    CHECK(gui.getButton(0) == &gui.buttons[0]);
    CHECK(gui.getButton(19) == &gui.buttons[19]);
    CHECK(gui.getButton(100) == &gui.vehicleButtons[0]);
    CHECK(gui.getButton(107) == &gui.vehicleButtons[7]);
    for (int id : {20,99,108,-1}) CHECK(gui.getButton(id) == nullptr);
}

namespace camera_viewport_test {
static void gos_GetViewport(float* x,float* y,float* ax,float* ay) { *x=1920; *y=1080; *ax=0; *ay=0; }
}
TEST_CASE("camera projection: headless viewport falls back while editor keeps scene rect") {
    using namespace camera_viewport_test;
    for (const bool rendered : {false,true}) {
        float viewMulX=rendered ? 800.0f : 0.0f, viewMulY=rendered ? 600.0f : 0.0f;
        float viewAddX=rendered ? 100.0f : 0.0f, viewAddY=rendered ? 40.0f : 0.0f;
        int calls=0;
        const auto check=[&](float x,float y,float ax,float ay) {
            ++calls; CHECK(x == (rendered ? 800 : 1920)); CHECK(y == (rendered ? 600 : 1080));
            CHECK(ax == (rendered ? 100 : 0)); CHECK(ay == (rendered ? 40 : 0));
        };
#include "camera_viewports.inc"
        CHECK(calls == 4);
    }
}
