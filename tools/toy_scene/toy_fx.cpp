#include "toy_fx.h"
#include "code/fx_packet_derive.h"
#include "code/render_view.h"
#include "code/weaponbolt.h"
#include "code/carnage.h"
#include "code/missile_model.h"
#include "gos_particle_bridge.h"
#include "mclib/inifile.h"
#include "mclib/packet.h"
#include "beam_vfx.h"
#include "beam_lights.h"
#include "gos_terrain_lighting.h"
#include "visual_tuning_profile.h"
#include "Gates/preferences_legacy.h"
#include "code/missile_presentation.h"
#include "mclib/effect_resources.h"
#include "mclib/weaponfx.h"
#include "mclib/mathfunc.h"
#include "mclib/file.h"
#include "mclib/paths.h"
#include "mclib/fx_def_registry.h"
#include "mclib/fx/fx_render.h"
#include "mclib/particles/batcher.h"
#include "mclib/particles/spec_library.h"
#include "mclib/particles/light_manager.h"
#include "gos_vfx_mesh_bridge.h"
#include "gameos.hpp"
#include "gos_smoke.h"
#include "appearance_rng.h"
#include <gosfx/gosfxheaders.hpp>
#include <mlr/mlr.hpp>
#include <memory>
#include <vector>
extern MidLevelRenderer::MLRClipper* theClipper;
extern Stuff::MemoryStream* effectStream;
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace toy_fx {
namespace {
struct Preset { const char* name; int packet; int row; };
// Stock beam bolts (data/effects.csv rows 12/13/15/16 -> object2.pak packets); packet 888 is the blue one.
constexpr Preset kPresets[] = {
    {"mlaser", 456, 12}, {"laser", 457, 15}, {"mpulse", 463, 13}, {"pulse", 465, 16}, {"blue", 888, -1},
};

// Single effects (no beam), named by --fx but never part of "all": effects.csv row 39 Mech_Explosion, row 48 Mech_Smoking (weaponfx.h).
// ppc / missile: effects.csv rows 4 (ppc_trail / PPC_flare / ppc_hit) and 8 (srm_trail / Missile_flare / missile_hit); a projectile that flies `flight` s.
// A projectile's flight time is the game's (weaponbolt_update.cpp): distance / Velocity (a missile bolt travels at twice the type's velocity).
// boltPacket is the effects.csv "Object Number" (467 PPC, 14 SRM).
struct StaticPreset { const char* name; int row; bool loop; float period; float flight; int boltPacket; const char* missileWeapon; };
constexpr StaticPreset kStaticPresets[] = {
    {"explosion", MECH_EXPLOSION_ID, false, 3.0f, 0, 0, nullptr}, {"smoke", MECH_SMOKE_ID, true, 1000.0f, 0, 0, nullptr},
    {"ppc", 4, false, 3.0f, 1.0f, 467, nullptr}, {"missile", 8, false, 3.5f, 1.0f, 14, "SRM6 Pack"},
    {"streak", 8, false, 3.5f, 1.0f, 14, "Streak SRM Pack"},
    {"mg", 11, false, 3.5f, 1.0f, 192, nullptr},
};

unsigned bgrToRgb(unsigned c) { return ((c & 0x00ff0000u) >> 16) + (c & 0x0000ff00u) + ((c & 0x000000ffu) << 16); }   // the game's bgrTorgb

// BoltProjectileData (a non-beam projectile type), as WeaponBoltType::init reads it.
bool readBolt(Shot& s) {
    PacketFile pak;
    if (pak.open("data/objects/object2.pak") != NO_ERR || pak.seekPacket(s.boltPacket) != NO_ERR) return false;
    FitIniFile fit;
    if (fit.open(&pak, pak.getPacketSize()) != NO_ERR || fit.seekBlock("BoltProjectileData") != NO_ERR) return false;
    float f = 0;
    unsigned long u = 0;
    unsigned char c = 0;
    if (fit.readIdFloat("ProjectileLength", f) == NO_ERR) s.projLength = f;
    if (fit.readIdFloat("BulgeLength", f) == NO_ERR) s.bulgeLength = f;
    if (fit.readIdFloat("BulgeWidth", f) == NO_ERR) s.bulge = f;
    if (fit.readIdFloat("Velocity", f) == NO_ERR) s.velocity = f;
    if (fit.readIdFloat("AfterHitTime", f) == NO_ERR) s.afterHit = f;
    bool arcing = false;
    if (fit.readIdBoolean("ArcEffect", arcing) == NO_ERR && arcing && fit.readIdFloat("ArcHeight", f) == NO_ERR) s.arcHeight = f;
    if (fit.readIdULong("FrontRGB", u) == NO_ERR) s.frontRGB = bgrToRgb(unsigned(u));
    if (fit.readIdULong("MidEdgeRGB", u) == NO_ERR) s.midEdge = bgrToRgb(unsigned(u));
    if (fit.readIdULong("MiddleRGB", u) == NO_ERR) s.middle = bgrToRgb(unsigned(u));
    if (fit.readIdULong("BackRGB", u) == NO_ERR) s.backRGB = bgrToRgb(unsigned(u));
    if (fit.readIdUChar("EdgeAlpha", c) == NO_ERR) s.edgeAlpha = c;
    if (fit.readIdUChar("BoltAlpha", c) == NO_ERR) s.boltAlpha = c;
    return true;
}

// Seconds from fire to the bolt's arrival (hitTarget): the beam's duration, or the projectile's distance over its speed (WeaponBolt::update, MissileModels flight).
float hitSeconds(const Shot& s) {
    if (s.beam) return s.duration;
    if (s.flight <= 0) return 0.0f;
    const float dist = glm::length(s.target - s.launch);
    const float speed = s.velocity * (s.missileCount > 0 ? 2.0f : 1.0f);
    return dist / std::max(speed, 1.0f);
}

float shotAge(const Shot& s, float time) {
    return s.oneShot ? time : std::fmod(time, s.period);
}

bool readShot(Shot& s) {
    PacketFile pak;
    if (pak.open("data/objects/object2.pak") != NO_ERR || pak.seekPacket(s.packet) != NO_ERR) return false;
    FitIniFile fit;
    if (fit.open(&pak, pak.getPacketSize()) != NO_ERR || fit.seekBlock("BeamProjectileData") != NO_ERR) return false;
    float f = 0;
    unsigned long u = 0;
    unsigned char c = 0;
    char tex[256] = "NONE";
    if (fit.readIdFloat("BeamDuration", f) == NO_ERR) s.duration = f;
    if (fit.readIdFloat("BeamWiggle", f) == NO_ERR) s.wiggle = f;
    if (fit.readIdFloat("UVAnimRate", f) == NO_ERR) s.uvRate = f;
    if (fit.readIdFloat("UVRepeat", f) == NO_ERR) s.uvRepeat = f;
    if (fit.readIdFloat("UnitLength", f) == NO_ERR && f > 1e-4f) s.unitLength = f;
    if (fit.readIdFloat("BulgeWidth", f) == NO_ERR) s.bulge = f;
    if (fit.readIdULong("MidEdgeRGB", u) == NO_ERR) s.midEdge = unsigned(u);
    if (fit.readIdULong("MiddleRGB", u) == NO_ERR) s.middle = unsigned(u);
    if (fit.readIdUChar("EdgeAlpha", c) == NO_ERR) s.edgeAlpha = c;
    if (fit.readIdUChar("BoltAlpha", c) == NO_ERR) s.boltAlpha = c;
    if (fit.readIdString("TextureName", tex, 255) == NO_ERR) s.texture = tex;
    return true;
}
}  // namespace

std::vector<Shot> loadShots(const std::string& list) {
    std::vector<Shot> out;
    const bool all = list == "all";
    size_t at = 0;
    int row = 0;
    while (at <= list.size()) {
        size_t comma = list.find(',', at);
        if (comma == std::string::npos) comma = list.size();
        const std::string name = list.substr(at, comma - at);
        at = comma + 1;
        for (const auto& p : kStaticPresets) {
            if (name != p.name) continue;
            Shot s;
            s.name = p.name;
            s.lineIndex = row;
            s.beam = false;
            s.loop = p.loop;
            s.period = p.period;
            s.effectRow = p.row;
            s.flight = p.flight;
            s.boltPacket = p.boltPacket;
            s.missileWeapon = p.missileWeapon;
            if (s.missileWeapon) s.missileCount = mc2::missile_model::rocketCountForName(s.missileWeapon);
            if (p.boltPacket && !readBolt(s)) { std::fprintf(stderr, "toy_fx: bolt packet %d (%s) unreadable\n", p.boltPacket, p.name); continue; }
            if (p.flight > 0) { s.muzzle.y += 28.0f * float(row); s.target.y += 28.0f * float(row); }   // a projectile flies across its lane like a beam
            else s.muzzle = s.target = {0, 28.0f * float(row), 6};
            ++row;
            out.insert(out.end(), std::max(s.missileCount, 1), s);
        }
        for (const auto& p : kPresets) {
            if (!all && name != p.name) continue;
            Shot s;
            s.name = p.name;
            s.lineIndex = row;
            s.packet = p.packet;
            s.effectRow = p.row;
            if (!readShot(s)) { std::fprintf(stderr, "toy_fx: packet %d (%s) unreadable\n", p.packet, p.name); continue; }
            s.muzzle.y += 28.0f * float(row);   // several shots stack as parallel lanes
            s.target.y += 28.0f * float(row);
            ++row;
            out.push_back(s);
        }
        if (comma >= list.size()) break;
    }
    // Centre the lanes about y = 0.
    const float mid = 14.0f * float(std::max(0, row - 1));
    for (auto& s : out) { s.muzzle.y -= mid; s.target.y -= mid; }
    return out;
}

void queueLights(const std::vector<Shot>& shots, float time, bool night) {
    // The glow a beam throws on the ground: the game's own sampler (beam_lights.h), fed through the terrain pool like its extract does
    // (gos_terrain_lighting.cpp appendFrameLights), with the same night-only gain.
    mc2::beam_lights::Pool pool;
    const float gain = night ? visualTuning_environment().legacyTuning.at("beamNightLightScale") : 1.0f;
    const auto visible = [](const float*) { return true; };
    for (const auto& s : shots) {
        if (!s.beam) continue;
        const float phase = shotAge(s, time);
        if (phase >= s.duration) continue;
        const float left = s.duration - phase;
        const uint32_t rgb = s.middle ? s.middle : 0x80bfffu;
        pool.add({{s.muzzle.x, s.muzzle.y, s.muzzle.z}, {s.target.x, s.target.y, s.target.z}, rgb, left, false, gain, 1.0f}, visible);
        pool.add({{s.target.x, s.target.y, s.target.z}, {s.target.x, s.target.y, s.target.z}, rgb,
                  mc2::beam_lights::kImpactDuration - (s.duration - left), true, gain, 1.0f}, visible);
    }
    for (unsigned i = 0; i < pool.count; ++i) gos_terrain_lighting::QueueBeaconLight(pool.lights[i]);
}


// ---- gosFX effect layer: muzzle flare, impact sparks, water-miss puffs ---------------------------------------------------------------
// The game builds these in WeaponBolt (weaponbolt.cpp: names from effects.csv through the EffectLibrary), starts them at the hardpoint /
// hit point and draws them into the MLR clipper (weaponbolt_update.cpp / weaponbolt_render.cpp). The toy does the same per shot per cycle.
namespace {
bool g_effectsReady = false;
WeaponEffects g_weaponEffects;

struct ShotFx {
    int cycle = -1;
    double last = 0;
    // The five effects of a WeaponBolt (weaponbolt.cpp createPresentationResources), same order as FxPacket::effects: gos (the trail / beam
    // end effect), muzzle, hit, miss, water miss. `carnage` is the single effect of an explosion / smoke (Carnage::drawPacket).
    gosFX::EffectPtr gos, muzzle, hit, miss, water, carnage;
    bool hitFired = false;                    // hitTarget: the beam ended / the projectile arrived (the impact effect started)
    glm::vec3 head{}, wiggle{};
    float arcVelocity = 0, uv = 0;
    glm::mat4 gosOrigin{1.0f}, muzzleOrigin{1.0f}, impactOrigin{1.0f};
};
std::vector<ShotFx> g_shotFx;
float g_rootSeed = -1.0f, g_muzzleSeed = -1.0f;

gosFX::EffectPtr makeEffect(const char* name, unsigned flags = gosFX::Effect::ExecuteFlag) {
    if (!name || !std::strcmp(name, "NONE") || !gosFX::EffectLibrary::Instance) return nullptr;
    auto* spec = gosFX::EffectLibrary::Instance->Find(name);
    if (!spec) { std::fprintf(stderr, "toy_fx: effect '%s' not in mc2.fx\n", name); return nullptr; }
    auto effect = gosFX::EffectLibrary::Instance->MakeEffect(spec->m_effectID, flags);
    MidLevelRenderer::MLRTexturePool::Instance->LoadImages();
    return effect;
}
void retire(gosFX::EffectPtr& e) { if (e) { e->Kill(); e.reset(); } }

// The matrices of weaponbolt_update.cpp: a muzzle flash sits on the hardpoint turned to the firing heading; impacts sit on the hit point.
glm::mat4 muzzleOrigin(const Shot& s) {
    const auto frame = muzzlePresentationFrame(s.live ? &s.liveAt : nullptr, s.muzzle, s.target, 0.0f);
    glm::vec3 at;
    mc2ToRender(at, frame.at);
    glm::mat4 origin(1.0f);
    mc2::math::buildRotation(origin, mc2::math::Euler(0.0f, 0.0f, 0.0f));
    mc2::math::buildTranslation(origin, at);
    const glm::quat rot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f, frame.yawDeg * DEGREES_TO_RADS, 0.0f));
    return mc2::math::multiply(gosFX::Effect_Into_Motion, rot) * origin;
}
glm::mat4 impactOrigin(const Shot& s) {
    glm::vec3 at;
    if (s.water) at = glm::vec3(-s.target.x, s.target.z, s.target.y);   // the puff sits on the water surface (target.z is the water elevation)
    else mc2ToRender(at, s.target);
    glm::mat4 origin(1.0f);
    mc2::math::buildRotation(origin, mc2::math::Euler(0.0f, 0.0f, 0.0f));
    mc2::math::buildTranslation(origin, at);
    return origin;
}

// The gosEffect's matrix, weaponbolt_update.cpp's: a beam's end effect sits on the target, a projectile's trail at the projectile, both turned against
// the heading (Effect_Against_Motion, -angle).
glm::mat4 flightOrigin(const Shot& s, glm::vec3 head) {
    glm::vec3 target = s.target;
    const glm::vec3 at = s.beam ? target : head;
    glm::vec3 render;
    mc2ToRender(render, at);
    glm::mat4 origin(1.0f);
    mc2::math::buildRotation(origin, mc2::math::Euler(0.0f, 0.0f, 0.0f));
    mc2::math::buildTranslation(origin, render);
    const float rotation = -world_angle_between(head, target);
    const glm::quat rot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f, rotation * DEGREES_TO_RADS, 0.0f));
    return mc2::math::multiply(gosFX::Effect_Against_Motion, rot) * origin;
}

bool isBolt(const Shot& s) { return s.beam || s.flight > 0; }

void advanceBolt(const Shot& shot, ShotFx& state, float dt, bool firstFrame) {
    const bool missile = shot.missileCount > 0;
    glm::vec3 delta = shot.target - state.head;
    bool arcing = false;
    if (state.arcVelocity > 0) {
        state.arcVelocity -= shot.arcHeight * 10.0f * (missile ? 0.5f : 1.0f) * dt;
        arcing = state.arcVelocity >= 0;
        if (arcing) delta.z = state.arcVelocity;
    }
    state.head += mc2::fx_packet::flightStep(delta, shot.velocity * dt * (missile ? 2.0f : 1.0f), dt, arcing, firstFrame);
    if (shot.beam) {
        state.uv += shot.uvRate * dt;
        state.wiggle = WeaponBolt::beamWiggleOffset(shot.wiggle);
    }
}

// The game's presentation timeline per shot (weaponbolt_update.cpp): at fire the trail / beam-end effect and the muzzle flash start; at hitTarget
// (the beam's duration, or the projectile's arrival) the trail ends and the miss spark (ground) or the water-miss puff (water) starts at the target.
// The toy has no target mech, so the hit effect (against a mech) is never the one drawn: the game's fire-at-point fixtures do the same.
void stepEffects(const std::vector<Shot>& shots, float time) {
    if (g_shotFx.size() != shots.size()) {
        for (auto& f : g_shotFx) { retire(f.gos); retire(f.muzzle); retire(f.hit); retire(f.miss); retire(f.water); retire(f.carnage); }
        g_shotFx.clear();
        g_shotFx.resize(shots.size());
    }
    const float dt = SmokeMode::fixedFrameSeconds();
    for (size_t i = 0; i < shots.size(); ++i) {
        const Shot& s = shots[i];
        auto& st = g_shotFx[i];
        // A bolt without an effects.csv row (the blue beam) still flies: drawFrame reads its head and UV phase; only the effects need the row.
        if (s.effectRow < 0 && !isBolt(s)) continue;
        const bool hasRow = s.effectRow >= 0;
        const int cycle = s.oneShot ? 0 : int(std::floor(time / s.period));
        const double cycleStart = double(cycle) * s.period;
        const float hitAt = hitSeconds(s);
        bool firstSample = cycle != st.cycle;
        if (firstSample) {
            retire(st.gos); retire(st.muzzle); retire(st.hit); retire(st.miss); retire(st.water); retire(st.carnage);
            st.hitFired = false;
            st.cycle = cycle;
            st.last = cycleStart;
            st.muzzleOrigin = muzzleOrigin(s);
            st.impactOrigin = impactOrigin(s);
            if (isBolt(s)) {   // WeaponBolt::createPresentationResources: the same five effects, from the same effects.csv names
                st.head = s.launch;
                st.arcVelocity = s.arcHeight * 10.0f * (s.missileCount > 0 ? 0.25f : 1.0f);
                st.uv = 0.0f;
                advanceBolt(s, st, dt, true);
                st.gosOrigin = flightOrigin(s, st.head);
                if (hasRow) {
                st.gos = makeEffect(g_weaponEffects.GetEffectName(s.effectRow), gosFX::Effect::ExecuteFlag | gosFX::Effect::LoopFlag);
                st.muzzle = makeEffect(g_weaponEffects.GetEffectMuzzleFlashName(s.effectRow));
                st.hit = makeEffect(g_weaponEffects.GetEffectHitName(s.effectRow));
                st.miss = makeEffect(g_weaponEffects.GetEffectMissName(s.effectRow));
                }
                if (hasRow && s.effectRow != 11) st.water = makeEffect(g_weaponEffects.GetEffectName(WATER_MISS_FX));   // no water miss for machine guns
                glm::vec3 at;
                mc2ToRender(at, st.head);
                glm::mat4 origin(1.0f);
                mc2::math::buildTranslation(origin, at);
                gosFX::Effect::ExecuteInfo info(cycleStart, &origin, nullptr, g_rootSeed);
                if (st.gos) st.gos->Start(&info);
                if (st.muzzle) {
                    mc2ToRender(at, s.live ? s.liveAt : s.muzzle);
                    mc2::math::buildTranslation(origin, at);
                    info.m_seed = g_muzzleSeed;
                    st.muzzle->Start(&info);
                }
            } else {   // explosion / smoke: the game's carnage and Mech3DAppearance::startSmoking start the named effect at the object (smoke loops)
                st.carnage = makeEffect(g_weaponEffects.GetEffectName(s.effectRow),
                                        s.loop ? (gosFX::Effect::ExecuteFlag | gosFX::Effect::LoopFlag) : gosFX::Effect::ExecuteFlag);
                if (st.carnage) { gosFX::Effect::ExecuteInfo info(cycleStart, &st.impactOrigin, nullptr, g_rootSeed); st.carnage->Start(&info); }
            }
        }
        // Catch the effects up to the scene clock in frame-sized steps (a still at --time T has the effects T seconds old).
        for (double t = st.last; firstSample || t < time;) {
            const double next = firstSample ? t : std::min(t + dt, double(time));
            firstSample = false;
            const float elapsed = float(next - t);
            t = next;
            mc2::math::Obb bounds{};
            if (isBolt(s)) {
                if (!st.hitFired && t - cycleStart >= hitAt) {   // hitTarget: the trail ends, the ground / water impact starts at the target
                    st.hitFired = true;
                    retire(st.gos);
                    retire(st.hit);
                    gosFX::EffectPtr& pick = s.water ? st.water : st.miss;
                    gosFX::EffectPtr& drop = s.water ? st.miss : st.water;
                    retire(drop);
                    if (pick) { gosFX::Effect::ExecuteInfo info(t, &st.impactOrigin, nullptr); pick->Start(&info); }
                }
                if (!st.hitFired && elapsed > 0) advanceBolt(s, st, elapsed, false);
                if (st.gos) {
                    st.gosOrigin = flightOrigin(s, st.head);
                    gosFX::Effect::ExecuteInfo info(t, &st.gosOrigin, &bounds);
                    if (!st.gos->Execute(&info)) retire(st.gos);
                }
                if (s.live) st.muzzleOrigin = muzzleOrigin(s);   // the flash rides the moving gun
                if (st.muzzle) { gosFX::Effect::ExecuteInfo info(t, &st.muzzleOrigin, &bounds); if (!st.muzzle->Execute(&info)) retire(st.muzzle); }
                for (gosFX::EffectPtr* e : {&st.miss, &st.water})
                    if (*e && st.hitFired) { gosFX::Effect::ExecuteInfo info(t, &st.impactOrigin, &bounds); if (!(*e)->Execute(&info)) retire(*e); }
            } else if (st.carnage) {
                gosFX::Effect::ExecuteInfo info(t, &st.impactOrigin, &bounds);
                if (!st.carnage->Execute(&info)) retire(st.carnage);
            }
        }
        st.last = time;
    }
}

}  // namespace

bool initEffects() {
    if (g_effectsReady) return true;
    Stuff::InitializeClasses();
    Stuff::Random::Reseed(SmokeMode::state().seed);
    mc2_appearance_rng::reseed(SmokeMode::state().seed);
    MidLevelRenderer::InitializeClasses(8192 * 4, 8192, 0, 0, true);
    gosFX::InitializeClasses();
    auto* pool = new MidLevelRenderer::TGAFilePool("data" PATH_SEPARATOR "tgl" PATH_SEPARATOR "128" PATH_SEPARATOR);
    MidLevelRenderer::MLRTexturePool::Instance = new MidLevelRenderer::MLRTexturePool(pool);
    theClipper = new MidLevelRenderer::MLRClipper(nullptr, new MidLevelRenderer::MLRSortByOrder(MidLevelRenderer::MLRTexturePool::Instance));
    gosFX::EffectLibrary::Instance = new gosFX::EffectLibrary();
    FullPathFileName effectsName;
    effectsName.init(effectsPath, "mc2.fx", "");
    File effectFile;
    if (effectFile.open(effectsName) != NO_ERR) { std::fprintf(stderr, "toy_fx: mc2.fx not found\n"); return false; }
    static std::vector<unsigned char> effectsData;
    effectsData.resize(size_t(effectFile.fileSize()));
    effectFile.read(effectsData.data(), long(effectsData.size()));
    effectFile.close();
    InstallEffectStream(effectsData.data(), effectsData.size());
    gosFX::EffectLibrary::Instance->Load(effectStream);
    mc2fxdefs::EffectDefRegistry::instance().applyAll(mc2::particles::SpecLibrary::Instance());
    gosFX::LightManager::Instance = new gosFX::LightManager();
    g_weaponEffects.init("Effects");
    weaponEffects = &g_weaponEffects;
    useNonWeaponEffects = true;   // the game's graphics option "extra effects": muzzle flashes and miss effects are gated on it
    g_effectsReady = true;
    std::printf("toy_fx effects ready: library specs, effects.csv rows loaded\\n");
    return true;
}

void shutdownEffects() {
    if (!g_effectsReady) return;
    for (auto& f : g_shotFx) { retire(f.gos); retire(f.muzzle); retire(f.hit); retire(f.miss); retire(f.water); retire(f.carnage); }
    g_shotFx.clear();
    ReleaseEffectStream();
    delete gosFX::LightManager::Instance;
    gosFX::LightManager::Instance = nullptr;
    gosFX::TerminateClasses();
    MidLevelRenderer::TerminateClasses();
    Stuff::TerminateClasses();
    weaponEffects = nullptr;
    g_effectsReady = false;
}

namespace {
// The FxPacket WeaponBolt::extractFxPacket would record for this shot at `time`, with the geometry WeaponBolt::update writes (weaponbolt_update.cpp):
// a beam's edges straddle its axis by the bulge width; a projectile is a head, a bulge and a tail along its flight.
void recordBolt(mc2::render_view::RenderList& list, const Shot& s, size_t index, int place, float time, const ShotFx* fx) {
    namespace rv = mc2::render_view;
    const float phase = shotAge(s, time);
    const float hitAt = hitSeconds(s);
    const bool hit = phase >= hitAt;
    rv::FxPacket packet;
    packet.kind = rv::FxPacket::Kind::Bolt;
    packet.watchId = 1000u + unsigned(index);
    packet.flags = rv::Visible | rv::BoltGeometry | (hit ? rv::HitTarget : 0u);
    packet.position = s.live ? s.liveAt : s.muzzle;
    packet.aux[1] = packet.aux[2] = s.target;
    const auto frame = muzzlePresentationFrame(s.live ? &s.liveAt : nullptr, s.muzzle, s.target, 0.0f);
    glm::vec3 from = s.muzzle, to = s.target;
    if (fx) from = fx->head;
    packet.value[0] = -world_angle_between(from, to);
    packet.value[1] = frame.yawDeg;                                // the owner's facing: the toy shooter faces its aim
    if (fx) {
        gosFX::Effect* const e[5] = {fx->gos.get(), fx->muzzle.get(), fx->hit.get(), fx->miss.get(), fx->water.get()};
        for (int k = 0; k < 5; ++k) {
            packet.effects[k] = list.retain(e[k]);
            if (e[k] && e[k]->IsExecuted()) packet.flags |= rv::EffectLive0 << k;
        }
    }
    auto& b = packet.bolt;
    b.isBeam = s.beam;
    b.middleRGB = s.middle;
    b.midEdgeRGB = s.midEdge;
    b.frontRGB = s.frontRGB;
    b.backRGB = s.backRGB;
    b.boltAlpha = s.boltAlpha;
    b.edgeAlpha = s.edgeAlpha;
    b.uvRepeat = s.uvRepeat;
    b.unitLength = s.unitLength;
    b.startUV = fx ? fx->uv : (s.beam ? s.uvRate * phase : 0.0f);
    const float beamTimerAge = phase + SmokeMode::fixedFrameSeconds();
    b.lightRemaining = hit ? 0.0f : (s.beam ? s.duration - beamTimerAge : mc2::beam_lights::kImpactDuration);
    b.impactLightRemaining = s.beam ? mc2::beam_lights::kImpactDuration - beamTimerAge
                                   : (hit ? mc2::beam_lights::kImpactDuration - (phase - hitAt) : 0.0f);
    if (s.beam) {
        packet.aux[0] = from;
        glm::vec3 dir = s.target - from;
        const float len = std::max(glm::length(dir), 1e-4f);
        dir /= len;
        const glm::vec3 wiggle = fx ? fx->wiggle : glm::vec3(0);
        mc2::fx_packet::buildBeamVertices(b.laserVertices, b.laserSide, s.live ? s.liveAt : s.muzzle, s.target + wiggle, dir, s.bulge);
        b.beamPayload = mc2::fx_packet::beamPayload(s.texture, b.startUV, s.unitLength, s.uvRepeat, b.laserVertices[0] + s.missionOrigin);
        b.energyLight = true;
    } else {
        const float f = hit ? 1.0f : std::clamp(phase / std::max(hitAt, 1e-3f), 0.0f, 1.0f);
        const glm::vec3 head = hit ? s.target : (fx ? fx->head : s.muzzle + (s.target - s.muzzle) * f);
        packet.aux[0] = head;
        glm::vec3 dir = s.target - head;
        if (glm::length(dir) > 0.0f) dir = glm::normalize(dir);
        mc2::fx_packet::buildProjectileVertices(b.laserVertices, head, dir, s.bulge, s.bulgeLength, s.projLength);
        b.ppcArcs = s.missileCount == 0 && s.effectRow == 4;   // gpu_trail_kind PpcBolt: effects.csv ppc_trail (row 4 PPC)
        b.energyLight = s.missileCount == 0;
        if (s.missileCount > 0 && !hit && mc2::missile_model::enabled()) {   // the salvo of stock rocket models
            const auto kind = mc2::missile_model::kindForMissileWeapon(s.missileWeapon);
            if (mc2::missile_model::load(kind)) {
                packet.missileLaunch = s.launch;
                packet.missileFlight = mc2::fx_packet::missileFlightSeconds(s.launch, s.target, s.velocity);
                packet.missileLanded = 0.0f;
                packet.missileKind = static_cast<int8_t>(kind);
                packet.missileCount = static_cast<uint8_t>(s.missileCount);
                packet.flags |= rv::MissileModels;
            }
        } else if (s.missileCount > 0 && hit) {
            packet.missileLanded = std::max(phase - hitAt, 0.0f);
        }
    }
    if (packet.has(rv::MissileModels)) {   // the stamp WeaponBolt::splitSalvo writes: one salvo per authored line, the copy's place in it
        packet.salvoId = 1u + static_cast<uint32_t>(s.lineIndex);
        packet.salvoSize = s.missileCount;
        packet.salvoPlace = place;
    }
    list.fx.push_back(packet);
}
}  // namespace

void drawFrame(const std::vector<Shot>& shots, float time, const EffectView* view) {
    mc2::render_view::RenderList list;
    const bool effects = view && g_effectsReady && view->cameraOrigin && view->cameraToClip;
    MidLevelRenderer::MLRState mlrState;
    mlrState.SetBackFaceOn();
    mlrState.SetDitherOn();
    mlrState.SetTextureCorrectionOn();
    mlrState.SetZBufferCompareOn();
    mlrState.SetZBufferWriteOn();
    mlrState.SetFilterMode(MidLevelRenderer::MLRState::BiLinearFilterMode);
    if (effects) {   // gamecam's order: clipper starts the frame, the packets deposit effects into it, the GPU particle batcher resolves and flushes
        stepEffects(shots, time);
        float z = 1.0f;
        Stuff::RGBAColor fog;
        fog.red = float((view->fogColor >> 16) & 0xff); fog.green = float((view->fogColor >> 8) & 0xff); fog.blue = float(view->fogColor & 0xff);
        MidLevelRenderer::PerspectiveMode = true;
        theClipper->StartDraw(*view->cameraOrigin, *view->cameraToClip, fog, &fog, mlrState, &z);
        const auto& clip = *view->cameraToClip;
        MidLevelRenderer::GOSVertex::farClipReciprocal = (1.0f - clip[2][2]) / clip[2][3];
    }
    // The extract's packets, in the game's order (weapon bolts, then carnage), drawn by the game's own drawPacket functions (objmgr.cpp).
    for (size_t i = 0; i < shots.size(); ++i) {
        const Shot& s = shots[i];
        const ShotFx* fx = effects && i < g_shotFx.size() ? &g_shotFx[i] : nullptr;
        if (!isBolt(s)) continue;
        int place = 0;
        while (place < int(i) && isBolt(shots[i - place - 1]) && shots[i - place - 1].lineIndex == s.lineIndex) ++place;
        recordBolt(list, s, i, place, time, fx);
    }
    if (effects)
        for (size_t i = 0; i < shots.size() && i < g_shotFx.size(); ++i) {
            if (isBolt(shots[i]) || !g_shotFx[i].carnage) continue;
            mc2::render_view::FxPacket packet;
            packet.kind = shots[i].effectRow == MECH_SMOKE_ID ? mc2::render_view::FxPacket::Kind::MechSmoke
                                                            : mc2::render_view::FxPacket::Kind::Carnage;
            packet.position = shots[i].target;
            packet.flags = mc2::render_view::Visible;
            packet.effects[0] = list.retain(g_shotFx[i].carnage.get());
            if (g_shotFx[i].carnage->IsExecuted()) packet.flags |= mc2::render_view::EffectLive0;
            list.fx.push_back(packet);
        }
    gos_SetHudScaleExempt(true);
    gos_SetRenderState(gos_State_IsHUD, 1);
    for (const auto& p : list.fx)
        (p.kind == mc2::render_view::FxPacket::Kind::Bolt ? WeaponBolt::drawPacket : Carnage::drawPacket)(p, list);
    gos_SetRenderState(gos_State_IsHUD, 0);
    gos_SetHudScaleExempt(false);
    if (effects) {
        const float right[3] = {view->right.x, view->right.y, view->right.z}, up[3] = {view->up.x, view->up.y, view->up.z};
        gos_SetActiveCamera(right, up);
        mc2::particles::Batcher::Instance().ResolveTextures();
        mc2::particles::Batcher::Instance().Flush();
    }
    gos_vfx_native_batch_begin();   // gamecam's order: the frame batch opens, the particle batcher appends, the deferred tube flush appends, the batch closes into one pass
    if (effects) {
        mc2::fx::FrameView fxView;
        if (view->worldToClip) std::copy_n(view->worldToClip, 16, &fxView.world_to_clip[0][0]);
        fxView.right = view->right; fxView.up = view->up; fxView.width = view->width; fxView.height = view->height;
        mc2::particles::Batcher::Instance().FlushNative(fxView);
    }
    gos_tube_ribbon_flush_deferred();
    if (effects) gos_vfx_mesh_flush_deferred();
    gos_vfx_native_batch_end();
    if (effects) {   // the deferred MLR geometry (flare cards, spark sprites) hits the draw path here, as gamecam's RenderNow does
        gos_ClearActiveCamera();
        gos_SetRenderState(gos_State_IsHUD, 1);
        theClipper->RenderNow();
        gos_SetRenderState(gos_State_IsHUD, 0);
    }
}

bool setTuning(const std::string& key, float v) {
    if (key == "shot.root_seed" || key == "shot.muzzle_seed") {
        if (!(v == -1.0f || (v >= 0.0f && v <= 1.0f))) return false;
        (key == "shot.root_seed" ? g_rootSeed : g_muzzleSeed) = v;
        for (auto& state : g_shotFx) state.cycle = -1;
    }
    else if (key == "shot.random_draws") {
        // The mission has already consumed this many legacy draws at shot birth.
        if (!(v >= 0.0f && v <= 10000000.0f && std::floor(v) == v)) return false;
        Stuff::Random::Reseed(SmokeMode::state().seed);
        for (int remaining = static_cast<int>(v); remaining > 0; --remaining) Stuff::Random::GetInt();
        for (auto& state : g_shotFx) state.cycle = -1;
    }
    else if (key == "vfx.brightness") gos_vfx_setBrightness(v);
    else if (key == "vfx.additive") gos_vfx_setAdditiveBrightness(v);
    else if (key == "vfx.alpha") gos_vfx_setAlphaScale(v);
    else if (key == "vfx.agefade") gos_vfx_setAgeFade(v);
    else if (key == "vfx.soft") gos_vfx_setSoftEnabled(v > 0.5f);
    else if (key == "vfx.softdist") gos_vfx_setSoftDistance(v);
    else if (key == "vfx.lit") gos_vfx_setLitEnabled(v > 0.5f);
    else if (key == "vfx.litstrength") gos_vfx_setLitStrength(v);
    else return false;
    return true;
}

}  // namespace toy_fx
