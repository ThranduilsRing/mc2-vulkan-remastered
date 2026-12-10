#include "toy_fx.h"
#include "code/render_view.h"
#include "code/weaponbolt.h"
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
struct StaticPreset { const char* name; int row; bool loop; float period; float flight; };
constexpr StaticPreset kStaticPresets[] = {
    {"explosion", MECH_EXPLOSION_ID, false, 3.0f, 0}, {"smoke", MECH_SMOKE_ID, true, 1000.0f, 0},
    {"ppc", 4, false, 3.0f, 0.6f}, {"missile", 8, false, 3.5f, 1.1f},
};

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
            s.beam = false;
            s.loop = p.loop;
            s.period = p.period;
            s.effectRow = p.row;
            s.flight = p.flight;
            if (p.flight > 0) { s.muzzle.y += 28.0f * float(row); s.target.y += 28.0f * float(row); }   // a projectile flies across its lane like a beam
            else s.muzzle = s.target = {0, 28.0f * float(row), 6};
            ++row;
            out.push_back(s);
        }
        for (const auto& p : kPresets) {
            if (!all && name != p.name) continue;
            Shot s;
            s.name = p.name;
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
    const float mid = 14.0f * float(std::max(0, int(out.size()) - 1));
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
        const float phase = std::fmod(time, s.period);
        if (phase > std::max(s.duration, 0.05f)) continue;
        const float left = std::max(s.duration, 0.05f) - phase;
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
    gosFX::EffectPtr muzzle, impact, trail;   // trail: the flying PPC / missile effect (flight shots only)
    bool impactStarted = false;               // the impact effect is live (flight shots start it at arrival)   // impact = the ground miss spark, or the water-miss puff over water
    glm::mat4 muzzleOrigin{1.0f}, impactOrigin{1.0f}, trailOrigin{1.0f};
};
std::vector<ShotFx> g_shotFx;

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
    const auto frame = muzzlePresentationFrame(nullptr, s.muzzle, s.target, 0.0f);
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

// The flying effect's matrix, weaponbolt_update.cpp's: at the projectile, turned against the heading (Effect_Against_Motion, -angle).
glm::mat4 flightOrigin(const Shot& s, float f) {
    glm::vec3 muzzle = s.muzzle, target = s.target;
    const glm::vec3 at = muzzle + (target - muzzle) * f;
    glm::vec3 render;
    mc2ToRender(render, at);
    glm::mat4 origin(1.0f);
    mc2::math::buildRotation(origin, mc2::math::Euler(0.0f, 0.0f, 0.0f));
    mc2::math::buildTranslation(origin, render);
    const float rotation = -world_angle_between(muzzle, target);
    const glm::quat rot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f, rotation * DEGREES_TO_RADS, 0.0f));
    return mc2::math::multiply(gosFX::Effect_Against_Motion, rot) * origin;
}

void stepEffects(const std::vector<Shot>& shots, float time) {
    if (g_shotFx.size() != shots.size()) { for (auto& f : g_shotFx) { retire(f.muzzle); retire(f.impact); retire(f.trail); } g_shotFx.clear(); g_shotFx.resize(shots.size()); }
    for (size_t i = 0; i < shots.size(); ++i) {
        const Shot& s = shots[i];
        auto& st = g_shotFx[i];
        if (s.effectRow < 0) continue;
        const int cycle = int(std::floor(time / s.period));
        const double cycleStart = double(cycle) * s.period;
        const float seed = 0.25f + 0.1f * float(i);   // fixed per shot: two runs of one command draw the same sparks
        if (cycle != st.cycle) {   // a new shot: the weapon fires, the muzzle flash starts, the beam lands and its impact effect starts
            retire(st.muzzle); retire(st.impact); retire(st.trail);
            st.impactStarted = false;
            st.cycle = cycle;
            st.last = cycleStart;
            if (s.flight > 0) {   // PPC / missile: the weapon fires (muzzle flash), the trail flies, the hit effect starts at arrival (weaponbolt_update.cpp presentation)
                st.muzzle = makeEffect(g_weaponEffects.GetEffectMuzzleFlashName(s.effectRow));
                st.trail = makeEffect(g_weaponEffects.GetEffectName(s.effectRow), gosFX::Effect::ExecuteFlag | gosFX::Effect::LoopFlag);
                st.impact = makeEffect(g_weaponEffects.GetEffectHitName(s.effectRow));
            } else if (!s.beam) {   // explosion / smoke: the game's carnage and Mech3DAppearance::startSmoking start the named effect at the object (smoke loops)
                st.muzzle = nullptr;
                st.impact = makeEffect(g_weaponEffects.GetEffectName(s.effectRow),
                                       s.loop ? (gosFX::Effect::ExecuteFlag | gosFX::Effect::LoopFlag) : gosFX::Effect::ExecuteFlag);
            } else {
                st.muzzle = makeEffect(g_weaponEffects.GetEffectMuzzleFlashName(s.effectRow));
                st.impact = s.water ? makeEffect(g_weaponEffects.GetEffectName(WATER_MISS_FX)) : makeEffect(g_weaponEffects.GetEffectMissName(s.effectRow));
            }
            st.muzzleOrigin = muzzleOrigin(s);
            st.impactOrigin = impactOrigin(s);
            mc2::math::Obb bounds{};
            if (st.muzzle) { gosFX::Effect::ExecuteInfo info(cycleStart, &st.muzzleOrigin, &bounds, seed); st.muzzle->Start(&info); }
            if (st.impact && s.flight <= 0) { gosFX::Effect::ExecuteInfo info(cycleStart, &st.impactOrigin, &bounds, seed); st.impact->Start(&info); st.impactStarted = true; }
            if (st.trail) { st.trailOrigin = flightOrigin(s, 0.0f); gosFX::Effect::ExecuteInfo info(cycleStart, &st.trailOrigin, &bounds, seed); st.trail->Start(&info); }
        }
        // Catch the effects up to the scene clock in frame-sized steps (a still at --time T has the effects T seconds old).
        for (double t = st.last; t < time;) {
            t = std::min(t + 1.0 / 60.0, double(time));
            mc2::math::Obb bounds{};
            if (st.trail) {
                const float f = float((t - cycleStart) / s.flight);
                if (f >= 1.0f) {   // arrival: the trail ends, the hit effect starts at the target
                    retire(st.trail);
                    if (st.impact) { gosFX::Effect::ExecuteInfo info(t, &st.impactOrigin, &bounds, seed); st.impact->Start(&info); st.impactStarted = true; }
                } else {
                    st.trailOrigin = flightOrigin(s, f);
                    gosFX::Effect::ExecuteInfo info(t, &st.trailOrigin, &bounds);
                    if (!st.trail->Execute(&info)) retire(st.trail);
                }
            }
            if (st.muzzle) { gosFX::Effect::ExecuteInfo info(t, &st.muzzleOrigin, &bounds); if (!st.muzzle->Execute(&info)) retire(st.muzzle); }
            if (st.impact && st.impactStarted) { gosFX::Effect::ExecuteInfo info(t, &st.impactOrigin, &bounds); if (!st.impact->Execute(&info)) retire(st.impact); }
        }
        st.last = time;
    }
}

void drawEffects(const MidLevelRenderer::MLRState& state) {
    gosFX::Effect::DrawInfo draw;
    draw.m_clipper = theClipper;
    draw.m_state = state;
    draw.m_clippingFlags = 0x0;
    for (auto& st : g_shotFx) {
        if (st.muzzle) { draw.m_parentToWorld = &st.muzzleOrigin; st.muzzle->Draw(&draw); }
        if (st.trail) { draw.m_parentToWorld = &st.trailOrigin; st.trail->Draw(&draw); }
        if (st.impact && st.impactStarted) { draw.m_parentToWorld = &st.impactOrigin; st.impact->Draw(&draw); }
    }
}
}  // namespace

bool initEffects() {
    if (g_effectsReady) return true;
    Stuff::InitializeClasses();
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
    for (auto& f : g_shotFx) { retire(f.muzzle); retire(f.impact); retire(f.trail); }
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
    if (effects) {   // gamecam's order: clipper starts the frame, effects deposit into it, the GPU particle batcher resolves and flushes
        stepEffects(shots, time);
        float z = 1.0f;
        Stuff::RGBAColor fog;
        fog.red = float((view->fogColor >> 16) & 0xff); fog.green = float((view->fogColor >> 8) & 0xff); fog.blue = float(view->fogColor & 0xff);
        MidLevelRenderer::PerspectiveMode = true;
        theClipper->StartDraw(*view->cameraOrigin, *view->cameraToClip, fog, &fog, mlrState, &z);
        drawEffects(mlrState);
        const float right[3] = {view->right.x, view->right.y, view->right.z}, up[3] = {view->up.x, view->up.y, view->up.z};
        gos_SetActiveCamera(right, up);
        mc2::particles::Batcher::Instance().ResolveTextures();
        mc2::particles::Batcher::Instance().Flush();
    }
    gos_vfx_native_batch_begin();   // gamecam's order: the frame batch opens, beams queue, the deferred tube flush appends, the batch closes into one pass
    if (effects) {
        mc2::fx::FrameView fxView;
        if (view->worldToClip) std::copy_n(view->worldToClip, 16, &fxView.world_to_clip[0][0]);
        fxView.right = view->right; fxView.up = view->up; fxView.width = view->width; fxView.height = view->height;
        mc2::particles::Batcher::Instance().FlushNative(fxView);
    }
    for (const auto& s : shots) {
        if (!s.beam) continue;
        // The beam is on for its duration at the top of each period, as a fired weapon is.
        const float phase = std::fmod(time, s.period);
        if (phase > std::max(s.duration, 0.05f)) continue;
        mc2::render_view::FxPacket packet;
        packet.kind = mc2::render_view::FxPacket::Kind::Bolt;
        packet.flags = mc2::render_view::Visible;
        packet.position = s.muzzle;
        packet.aux[0] = s.muzzle;
        packet.aux[1] = s.target;
        packet.aux[2] = s.target;
        // Geometry as WeaponBolt::update builds it (weaponbolt_update.cpp): the edges straddle the axis by the bolt's bulge width.
        glm::vec3 dir = s.target - s.muzzle;
        dir.z = 0;
        const float len = std::max(glm::length(dir), 1e-4f);
        dir /= len;
        glm::vec3 wiggle(0);
        if (s.wiggle > 0) {   // deterministic per-frame wiggle: a hash of the frame, so captures repeat
            unsigned h = unsigned(time * 60.0f) * 2654435761u;
            const auto r = [&] { h ^= h << 13; h ^= h >> 17; h ^= h << 5; return (float(h & 0xffff) / 65535.0f - 0.5f) * 2.0f * s.wiggle; };
            wiggle = {r(), r(), r()};
        }
        auto& b = packet.bolt;
        const glm::vec3 end = s.target + wiggle;
        for (int e = 0; e < 2; ++e) {
            const float sgn = e == 0 ? 1.0f : -1.0f;
            const glm::vec3 side(-dir.y * s.bulge * sgn, dir.x * s.bulge * sgn, 0);
            b.laserVertices[e] = s.muzzle + side;
            b.laserVertices[2 + e] = end + side;
            b.laserSide[e] = s.muzzle + glm::vec3(0, 0, s.bulge * sgn);
            b.laserSide[2 + e] = end + glm::vec3(0, 0, s.bulge * sgn);
        }
        b.startUV = s.uvRate * time;
        b.uvRepeat = s.uvRepeat;
        b.unitLength = s.unitLength;
        b.middleRGB = s.middle;
        b.midEdgeRGB = s.midEdge;
        b.boltAlpha = s.boltAlpha;
        b.edgeAlpha = s.edgeAlpha;
        b.isBeam = true;
        const unsigned profile = mc2::beam_vfx::profileForTexture(s.texture);
        b.beamPayload = profile ? mc2::beam_vfx::packPayload(profile, b.startUV, s.unitLength, s.uvRepeat,
                                                              mc2::beam_vfx::beamSeed(&b.laserVertices[0].x)) : 0u;
        WeaponBolt::drawPacket(packet, list);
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
    if (key == "vfx.brightness") gos_vfx_setBrightness(v);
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
