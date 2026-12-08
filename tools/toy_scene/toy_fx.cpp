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
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace toy_fx {
namespace {
struct Preset { const char* name; int packet; };
// Stock beam bolts (data/effects.csv rows 12/13/15/16 -> object2.pak packets); packet 888 is the blue one.
constexpr Preset kPresets[] = {
    {"mlaser", 456}, {"laser", 457}, {"mpulse", 463}, {"pulse", 465}, {"blue", 888},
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
        for (const auto& p : kPresets) {
            if (!all && name != p.name) continue;
            Shot s;
            s.name = p.name;
            s.packet = p.packet;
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

void drawFrame(const std::vector<Shot>& shots, float time) {
    mc2::render_view::RenderList list;
    gos_vfx_native_batch_begin();   // gamecam's order: the frame batch opens, beams queue, the deferred tube flush appends, the batch closes into one pass
    for (const auto& s : shots) {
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
    gos_vfx_native_batch_end();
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
