#include "toy_mech_anim.h"
#ifdef ENABLE_ASSIMP_IMPORTER
// Linked in place of mclib's importer object for this executable only.
#include "mclib/assimp_importer.cpp"
#include "code/sim_tick_clock.h"
#include "mclib/inifile.h"
#include "mclib/mech3d.h"
#include "gos_mech_batcher.h"
#include <SDL3/SDL.h>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <chrono>
#include <iomanip>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <thread>
#include <glm/gtc/quaternion.hpp>

extern float worldUnitsPerMeter;

namespace toy_anim {
namespace fs = std::filesystem;
namespace {
constexpr const char* names[] = {"walk", "run", "reverse", "turn", "stand"};
constexpr int gestures[] = {GestureWalk, GestureRun, GestureReverse, GestureStand, GestureStand};
constexpr float tick = mc2::sim::kTickSecondsF;
Options opt;
int gait, frames;
float requested;
std::vector<fs::path> files;
size_t current;
fs::path output;
std::vector<unsigned char> sheet;

bool fail(const char* message) {
    std::fprintf(stderr, "mech viewer: %s\n", message);
    return false;
}

struct Player {
    std::unique_ptr<Mech3DAppearanceType> stock;
    std::unique_ptr<TG_TypeMultiShape> model;
    std::unique_ptr<TG_MultiShape> shape;
    ImportedAnimEntry* entry = nullptr;
    DWORD texture = 0xffffffffu;
    float declared[MaxGestures]{};
    std::string clip;
    float speed{}, duration{}, cycle{}, travel{}, gain{}, height{};
    const mc2clip::DistanceCurve* curve = nullptr;
    mc2::sim::ImportedAnimState prev, sim;
    unsigned stamp = 0;
    int ticks = 0;
    float elapsed = 0;
    bool paused = false, step = false;
    Uint64 last = 0;

    ~Player() {
        if (texture != 0xffffffffu) mc2::textures::release(texture);
        if (model) mc2mechanim::UnregisterImportedType(model.get());
    }

    bool load(fs::path file, bool draw) {
        auto dir = file.parent_path();
        if (file.extension() == ".glb") {
            model = std::make_unique<TG_TypeMultiShape>();
            if (ImportGeometryFromFile(file.generic_string().c_str(), model.get()) != 0 ||
                !mc2mechanim::ImportedGpuTypeInfo(model.get(), nullptr, nullptr)) return fail("no skinned GPU model");
            for (auto& e : g_importedAnims) if (e.multi == model.get()) entry = &e;
            if (!entry || !entry->pinnedClip.empty()) return fail("missing animation or forced clip");
            auto ini = file;
            ini.replace_extension(".ini");
            if (!fs::exists(ini)) {
                ini = dir.parent_path() / (dir.filename().string() + "_" + ini.filename().string());
                dir = dir.parent_path();
            }
            FitIniFile fit;
            if (fit.open(ini.generic_string().c_str()) == NO_ERR) {
                for (int id : gestures)
                    if (fit.seekBlock(("Gestures" + std::to_string(id)).c_str()) == NO_ERR)
                        fit.readIdFloat("EndVel", declared[id]);
                fit.close();
            }
            if (declared[GestureWalk] == 0) {   // a variant pack (archer_BHA) shares its chassis' ini, and some chassis keep theirs in the archives
                const auto stem = file.stem().string();
                auto base = dir / (stem.substr(0, stem.find('_')) + ".ini");
                if (base != ini && fs::exists(base) && fit.open(base.generic_string().c_str()) == NO_ERR) {
                    for (int id : gestures)
                        if (fit.seekBlock(("Gestures" + std::to_string(id)).c_str()) == NO_ERR) fit.readIdFloat("EndVel", declared[id]);
                    fit.close();
                }
                if (declared[GestureWalk] == 0) {
                    Mech3DAppearanceType archived;
                    archived.init(stem.substr(0, stem.find('_')).c_str());
                    if (archived.mechShape[0]) for (int id : gestures) declared[id] = archived.getEndVel(id);
                }
            }
        } else {
            stock = std::make_unique<Mech3DAppearanceType>();
            stock->init(file.stem().string().c_str());
            if (!stock->mechShape[0]) return fail("missing stock shape");
            for (int id : gestures) declared[id] = stock->getEndVel(id);
        }
        auto* type = stock ? stock->mechShape[0].get() : model.get();
        shape.reset(type->CreateFrom());
        if (!shape) return false;
        if (!draw) return true;
        height = std::clamp(shape->GetMaxBox().y - shape->GetMinBox().y, 30.f, 110.f);
        char name[512]{};
        type->GetTextureName(0, name, sizeof(name));
        for (auto root : {dir / "128", dir, file.parent_path() / "128", file.parent_path()}) {
            auto path = root / name;
            auto cooked = path;
            cooked.replace_extension(".ktx2");
            if (fs::exists(cooked)) path = cooked;
            if (!stock && !fs::exists(path)) continue;
            texture = mc2::textures::load(path.generic_string().c_str(), gos_Texture_Solid, gosHint_DontShrink);
            if (texture != 0xffffffffu) break;
        }
        auto& batch = GpuMechBatcher::instance();
        if (model) batch.registerVehicleType(type);
        batch.finalizeGeometry();
        return true;
    }

    void advance() {
        prev = sim;
        mc2mechanim::MechMotion motion;
        motion.gestureId = gestures[gait];
        motion.gestureSpeed = speed;
        motion.py = (gait == 2 ? speed : -speed) * (ticks * tick);
        if (gait == 3) motion.legHeadingDeg = std::fmod(ticks * tick * 60.f, 360.f);
        mc2mechanim::TickImportedMechs(tick, ++stamp, motion, this, model.get(), true, &sim);
        ++ticks;
    }

    bool reset() {
        const int id = gestures[gait];
        speed = gait >= 3 ? 0 : requested > 0 ? requested : std::abs(declared[id]) * worldUnitsPerMeter;
        elapsed = 0;
        last = 0;
        gain = 1;
        curve = nullptr;
        if (stock) {
            stock->setAnimation(shape.get(), id);
            const float rate = std::abs(stock->getFrameRate(id));
            if (gait < 3 && (!stock->getNumFrames(id) || !rate)) return fail("missing stock gait");
            duration = rate && stock->getNumFrames(id) > 0 ? stock->getNumFrames(id) / rate : 1.f;
            clip = gait < 3 ? MechAnimationNames[id] : "Stand";
            travel = duration * (gait < 3 ? std::abs(declared[id]) * worldUnitsPerMeter : 0);
        } else {
            entry->actors.clear();
            sim = {};
            ticks = 0;
            // Let the selector settle, including its turn streak, debounce and fade.
            if (gait < 3 && speed == 0) {
                mc2clip::Phase ph;
                auto name = mc2clip::select(id, 2, 0, 0, false, false, "", ph).clip;
                if (entry->strideSpeed.contains(name)) speed = entry->strideSpeed.at(name);
            }
            for (int i = 0; i < 20; ++i) advance();
            if (sim.activeClip.empty() || (gait < 3 && !sim.locomotion)) return fail("no moving clip or speed");
            clip = sim.activeClip;
            duration = sim.durationSec;
            gain = entry->actors.at(this).strideGain;
            if (sim.locomotion && entry->distanceCurves.contains(clip))
                curve = &entry->distanceCurves.at(clip);
            travel = curve ? curve->distance.back() * entry->scale :
                entry->strideSpeed.contains(clip) ? entry->strideSpeed.at(clip) * duration : 0;
            // Start a fresh anchor history at phase zero with the settled choice.
            entry->actors.clear();
            sim.clipTimeSec = 0;
            sim.previousClip.clear();
            sim.fadeSourceLocals.clear();
            sim.prevPy = 0;
            sim.prevHeading = 0;
            ticks = 1;
        }
        cycle = duration;
        if (gait < 3) {
            if (!(speed > 0 && travel > 0)) return fail("missing stride or EndVel");
            cycle = entry && !curve ? duration / sim.playRate : travel * gain / speed;
        }
        if (!(cycle > 0 && cycle <= 60 && duration > 0 && duration <= 60)) return fail("invalid cycle");
        std::printf("%s %s %s speed=%.3f cycle_world=%.3f gain=%.3f cadence_hz=%.4f\n",
            files[current].stem().string().c_str(), names[gait], clip.c_str(), speed, travel, gain, 1 / cycle);
        return true;
    }

    // Map strip phase to game time by inverting the game's distance clock.
    float atPhase(float phase) const {
        if (!curve || !phase) return phase * cycle;
        mc2ground::PlantTrack clock;
        clock.distance = curve->distance;
        return clock.travelBetween(0, phase) * entry->scale * gain / speed;
    }

    bool sample(float t, bool raw) {
        float phase = std::fmod(t / (raw ? duration : cycle), 1.f);
        if (stock) {
            int n = stock->getNumFrames(gestures[gait]);
            if (n > 0) shape->SetFrameNum(stock->getFrameRate(gestures[gait]) < 0 ?
                n - 1.f - std::floor(phase * n) : std::floor(phase * n));
        } else if (raw) {
            auto& actor = entry->actors[shape.get()];
            if (!evaluateEntryClip(*entry, clip, phase * duration * 30, actor.lastGlobals)) return false;
            buildGpuModelDelta(*entry, actor, actor.lastGlobals);
        } else {
            const float f = t / tick;
            while (ticks <= int(f) + 1) advance();
            auto draw = sim;
            mc2::sim::presentImportedAnimation(prev, draw, f - std::floor(f));
            mc2mechanim::VisualGround flat{[](void*, const float*) { return 0.f; }, nullptr};
            mc2mechanim::CopyImportedActorPose(this, shape.get(), draw, 0, &flat);
        }
        return true;
    }
};
std::unique_ptr<Player> player;

bool report(Player& p, std::ostream& out) {
    if (!p.reset()) return false;
    auto& e = *p.entry;
    auto track = e.plants.find(p.clip);
    float low = 1e30f, high = -1e30f, drift = -1;
    glm::vec2 anchor[2]{};
    bool down[2]{};
    // Include wrap-around stances. Hip travel is peak-to-peak vertical excursion.
    for (int i = 0; i <= 120; ++i) {
        float t = p.cycle * i / 60;
        if (!p.sample(t, false)) return false;
        auto& actor = e.actors.at(p.shape.get());
        float phase = actor.clipTimeSec / p.duration;
        for (int k = 0; k < 2; ++k) {
            auto& leg = e.grounding.legs[k];
            if (size_t(leg.thigh) >= actor.lastGlobals.size() || size_t(leg.foot) >= actor.lastGlobals.size()) continue;
            float hip = actor.lastGlobals[leg.thigh].m[7] * e.scale;
            low = std::min(low, hip);
            high = std::max(high, hip);
            bool contact = track != e.plants.end() && track->second.stanceAt(phase, k) &&
                           !mc2ground::steppingAt(actor.anchors[k], phase);
            const auto& m = actor.lastGlobals[leg.foot].m;
            glm::vec2 foot = glm::vec2(m[3], m[11]) * e.scale;
            foot.y += (gait == 2 ? -1 : 1) * t * p.speed;
            if (contact && down[k]) drift = std::max(drift, glm::length(foot - anchor[k]));
            else anchor[k] = foot;
            down[k] = contact;
        }
    }
    const float stride = p.speed * p.cycle;
    out << files[current].generic_string() << '\t' << names[gait] << '\t' << p.clip << '\t'
        << p.speed << '\t' << p.duration << '\t' << p.cycle << '\t' << stride / 2 << '\t'
        << 1 / p.cycle << '\t' << p.gain << '\t';
    if (stride > 0 && drift >= 0) out << 200 * drift / stride;
    else out << "NA";
    out << '\t' << (high >= low ? std::to_string(high - low) : "NA") << '\n';
    return bool(out);
}

bool openPlayer() {
    player = std::make_unique<Player>();
    return player->load(files[current], true) && player->reset();
}
// ---- the all-mech check: every imported rig once, no window, 60 pictures a second, one table ------------------------------------
// Everything is read from the pose as drawn (mc2mechanim::DrawnPose). The references come from the clip itself (its own feet
// and joints), never from the engine's guess. Lengths are cm at the imported model's scale (mc2mechscale::worldUnitsPerMetre).
namespace check {
constexpr float kMetre = mc2mechscale::worldUnitsPerMetre;
constexpr float kCm = 100.0f / kMetre;
constexpr float kNear = 0.15f * kMetre;   // a sole point within 15 cm of the ground may be standing
// The first limits (astra review point 5 and the motion-helpers trial): a start to report against, never loosened to go green.
struct Limits {
    float slipCm = 5, slipPercent = 2;              // the flat standing sole against the ground
    float soleCm = 3;                               // the lowest standing sole, against the ground
    float stepMultiple = 1.5f, stepNoiseDeg = 2;    // largest joint step against the source clip's 99th percentile
    float loopCm = 1, loopDeg = 1;                  // the loop's two ends, every bone
    float rateLow = 0.8f, rateHigh = 1.25f, rateFlag = 1.6f;
    float ownSpeedPercent = 5;                      // the stored own speed against the flat foot of the clip
    float swingBelowCm = 10;                        // a swinging foot below the ground
    float flatCm = 6;                               // a foot is flat while its highest sole point is this near the ground
    float seconds = 120;                            // the whole roster
};
constexpr Limits kLimits;
constexpr const char* kMovements[] = {"walk", "run", "start", "stop", "accel", "reverse", "turn",
                                      "start+hit", "stop+hit", "accel+hit", "reverse+hit", "turn+hit"};

struct Frame {
    std::string clip;
    float phase = 0, seconds = 0, step = 0;   // step: the largest joint turn since the last picture (degrees)
    bool loop = false, finite = true;
    std::vector<float> sole[2];
};
struct Watch { std::vector<glm::quat> previous; bool have = false, got = false; Frame frame; } watch;

glm::quat jointTurn(const float* m) {
    glm::mat3 r;
    for (int c = 0; c < 3; ++c) {
        const glm::vec3 v(m[c], m[4 + c], m[8 + c]);
        const float l = glm::length(v);
        r[c] = l > 1e-8f ? v / l : glm::vec3(c == 0, c == 1, c == 2);
    }
    return glm::normalize(glm::quat_cast(r));
}
float turnDegrees(const glm::quat& a, const glm::quat& b) {
    return glm::degrees(2.0f * std::acos(std::min(1.0f, std::abs(glm::dot(a, b)))));
}
void observer(void*, const mc2mechanim::DrawnPose& d) {
    auto& f = watch.frame;
    watch.got = true;
    f.clip.assign(d.clip);
    f.phase = d.phase; f.seconds = d.clipSeconds; f.loop = d.loop; f.step = 0; f.finite = std::isfinite(d.phase) && std::isfinite(d.rootHeight);
    for (int side = 0; side < 2; ++side) {
        f.sole[side].assign(d.sole[side], d.sole[side] + 3 * d.soleCount[side]);
        for (float v : f.sole[side]) f.finite = f.finite && std::isfinite(v);
    }
    std::vector<glm::quat> now(static_cast<size_t>(d.jointCount));
    for (int i = 0; i < d.jointCount; ++i) {
        f.finite = f.finite && std::isfinite(d.joints[16 * i + 3]) && std::isfinite(d.joints[16 * i + 7]) && std::isfinite(d.joints[16 * i + 11]);
        now[static_cast<size_t>(i)] = jointTurn(d.joints + 16 * i);
        if (watch.have && watch.previous.size() == now.size()) f.step = std::max(f.step, turnDegrees(watch.previous[static_cast<size_t>(i)], now[static_cast<size_t>(i)]));
    }
    watch.previous = std::move(now);
    watch.have = true;
}

// What the clip itself says, measured on the source samples at 60 Hz (pelvis track included, as the loop is drawn).
struct Source {
    bool ok = false, cycle = false;
    std::string error;
    float stepP99 = 0;                  // degrees per 1/60 s, the largest joint of each picture
    float own = 0, stored = 0;          // flat foot speed (signed, world units/s) and the pack's own speed
    float swingLow = 0;                 // lowest point of a swinging foot, cm
    float loopCm = 0, loopDeg = 0;      // the loop's last picture against its first, worst bone
};
float percentile(std::vector<float> v, float q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, static_cast<size_t>(q * static_cast<float>(v.size())))];
}
Source measureSource(const ImportedAnimEntry& e, std::string_view clip) {
    Source s;
    const auto seconds = entryClipDurationSec(e, clip);
    if (!seconds || !(*seconds > 0)) { s.error = "clip " + std::string(clip) + " has no length"; return s; }
    const int n = std::max(2, static_cast<int>(std::ceil(*seconds * 60)));
    std::vector<mc2skel::GpuBone> g;
    std::vector<glm::quat> previous;
    std::vector<float> steps;
    for (int i = 0; i <= n; ++i) {
        if (!evaluateEntryClip(e, clip, std::min(i * 0.5f, *seconds * 30), g)) { s.error = "clip " + std::string(clip) + " cannot be read"; return s; }
        std::vector<glm::quat> now;
        for (const auto& b : g) now.push_back(jointTurn(b.m));
        float step = 0;
        if (previous.size() == now.size()) for (size_t j = 0; j < now.size(); ++j) step = std::max(step, turnDegrees(previous[j], now[j]));
        if (i) steps.push_back(step);
        previous = std::move(now);
    }
    s.stepP99 = percentile(steps, 0.99f);
    const auto found = e.cycles.find(clip);
    if (found == e.cycles.end()) { s.ok = true; return s; }
    s.cycle = true;
    mc2clip::Cycle c = found->second;
    c.left = 0;
    const std::string key(clip);
    s.stored = e.ownSpeed.contains(key) ? e.ownSpeed.at(key) * e.scale : 0.0f;
    if (e.grounding.legs[0].sole.empty() || e.grounding.legs[1].sole.empty()) { s.error = "no legs"; return s; }
    // Sole points of every picture of the loop: height above the lowest point of the clip when it has no pelvis track, else above the rest floor.
    std::vector<std::vector<glm::vec3>> pts[2];
    std::vector<mc2skel::GpuBone> first, last;
    float floorY = 1e30f;
    for (int i = 0; i < n; ++i) {
        if (!sampleCycle(e, {c, c}, float(i) / n, {}, g) || g.size() <= 1) { s.error = "loop cannot be sampled"; return s; }
        if (i == 0) first = g;
        for (int side = 0; side < 2; ++side) {
            auto& row = pts[side].emplace_back();
            for (const auto& p : e.grounding.legs[side].sole) {
                if (p.bone < 0 || size_t(p.bone) >= g.size()) continue;
                const float* m = g[size_t(p.bone)].m;
                row.emplace_back((m[0] * p.local.x + m[1] * p.local.y + m[2] * p.local.z + m[3]) * e.scale,
                                 (m[4] * p.local.x + m[5] * p.local.y + m[6] * p.local.z + m[7]) * e.scale,
                                 (m[8] * p.local.x + m[9] * p.local.y + m[10] * p.local.z + m[11]) * e.scale);
                floorY = std::min(floorY, row.back().y);
            }
        }
    }
    if (!sampleCycle(e, {c, c}, 0.9999f, {}, last) || last.size() != first.size()) { s.error = "loop end cannot be sampled"; return s; }
    for (size_t j = 0; j < first.size(); ++j) {
        const float* a = first[j].m; const float* b = last[j].m;
        s.loopCm = std::max(s.loopCm, std::sqrt((a[3] - b[3]) * (a[3] - b[3]) + (a[7] - b[7]) * (a[7] - b[7]) + (a[11] - b[11]) * (a[11] - b[11])) * e.scale * kCm);
        s.loopDeg = std::max(s.loopDeg, turnDegrees(jointTurn(a), jointTurn(b)));
    }
    const float lift = -floorY;   // the clip's own ground: its lowest sole point, not the engine's guess
    const float dt = *seconds / n, flat = kLimits.flatCm * 0.01f * kMetre;
    std::vector<float> speeds;
    struct Swing { float z, h; };
    std::vector<std::vector<Swing>> feet(2);
    for (int side = 0; side < 2; ++side)
        for (int i = 0; i < n; ++i) {
            float low = 1e30f, z = 0;
            for (const auto& p : pts[side][size_t(i)]) if (p.y + lift < low) { low = p.y + lift; z = p.z; }
            if (pts[side][size_t(i)].empty()) { s.error = "no sole points"; return s; }
            feet[side].push_back({z, low});
        }
    // The foot is on the ground while its lowest sole point is within the flat limit (a run never sets the whole sole down).
    std::vector<bool> flatFrame[2];
    for (int side = 0; side < 2; ++side)
        for (int i = 0; i < n; ++i) flatFrame[side].push_back(feet[side][size_t(i)].h <= flat);
    for (int side = 0; side < 2; ++side)
        for (int i = 0; i < n; ++i) {
            const int j = (i + 1) % n;
            if (flatFrame[side][size_t(i)] && flatFrame[side][size_t(j)]) speeds.push_back(-(feet[side][size_t(j)].z - feet[side][size_t(i)].z) / dt);
        }
    if (speeds.size() < 3) { s.error = "no flat foot in the clip"; return s; }
    s.own = percentile(speeds, 0.5f);
    s.swingLow = 1e30f;
    for (int side = 0; side < 2; ++side)
        for (int i = 0; i < n; ++i) {
            const int j = (i + 1) % n;
            const float back = -(feet[side][size_t(j)].z - feet[side][size_t(i)].z) / dt;
            const bool swinging = !flatFrame[side][size_t(i)] && (s.own >= 0 ? back < 0.5f * s.own : back > 0.5f * s.own);
            if (swinging) s.swingLow = std::min(s.swingLow, feet[side][size_t(i)].h * kCm);
        }
    if (s.swingLow > 1e29f) s.swingLow = 0;
    s.ok = true;
    return s;
}

struct Seg { int gesture; float speed; int dir; float turn, seconds; };
struct Row { const char* name; std::vector<Seg> segs; float hitAt, from, to; };
std::vector<Row> rowsFor(float w, float r, float b) {
    const Seg stand{GestureStand, 0, 0, 0, 0};
    auto S = [](Seg s, float seconds, float speed = 0, int dir = 0, float turn = 0) { s.seconds = seconds; s.speed = speed; s.dir = dir; s.turn = turn; return s; };
    const Seg walk{GestureWalk, 0, 0, 0, 0}, run{GestureRun, 0, 0, 0, 0}, back{GestureReverse, 0, 0, 0, 0};
    std::vector<Row> v;
    v.push_back({"walk", {S(stand, 1), S(walk, 5, w, 1)}, -1, 3, 6});
    v.push_back({"run", {S(stand, 1), S(run, 5, r, 1)}, -1, 3, 6});
    v.push_back({"start", {S(stand, 1.5f), S(walk, 3, w, 1)}, -1, 1, 4.5f});
    v.push_back({"stop", {S(walk, 3, w, 1), S(stand, 2)}, -1, 2.5f, 5});
    v.push_back({"accel", {S(walk, 2.5f, w, 1), S(run, 3, r, 1)}, -1, 2, 5.5f});
    v.push_back({"reverse", {S(walk, 2.5f, w, 1), S(back, 3, b, -1)}, -1, 2, 5.5f});
    v.push_back({"turn", {S(stand, 1), S(stand, 3, 0, 0, 60), S(stand, 1)}, -1, 0.5f, 5});
    const float changes[] = {1.5f, 3, 2.5f, 2.5f, 1};   // where start, stop, accel, reverse and turn change
    const size_t base[] = {2, 3, 4, 5, 6};
    for (int i = 0; i < 5; ++i) {
        Row row = v[base[size_t(i)]];
        row.hitAt = changes[i] + 0.2f;   // in the middle of the change
        row.name = kMovements[7 + i];
        v.push_back(row);
    }
    return v;
}

struct Pic { float t, z, heading; Frame frame; };

bool runRow(Player& p, const Row& row, std::vector<Pic>& pics, std::string& error) {
    auto& e = *p.entry;
    e.actors.clear();
    e.drift.clear();
    p.sim = {};
    p.prev = {};
    watch = {};
    float z = 0, heading = 0, total = 0;
    for (const auto& s : row.segs) total += s.seconds;
    const int ticks = static_cast<int>(std::ceil(total / tick));
    mc2mechanim::VisualGround flat{[](void*, const float*) { return 0.f; }, nullptr};
    for (int i = 0; i < ticks; ++i) {
        const float t = i * tick;
        float at = 0;
        const Seg* seg = &row.segs.back();
        for (const auto& s : row.segs) { if (t < at + s.seconds) { seg = &s; break; } at += s.seconds; }
        const float lastZ = z, lastHeading = heading;
        z += seg->dir * seg->speed * tick;
        heading += seg->turn * tick;
        mc2mechanim::MechMotion motion;
        motion.gestureId = row.hitAt >= 0 && t >= row.hitAt && t < row.hitAt + 0.6f ? mc2clip::kGestureHitFront : seg->gesture;
        motion.gestureSpeed = seg->speed;
        motion.py = -z;
        motion.legHeadingDeg = heading;
        p.prev = p.sim;
        mc2mechanim::TickImportedMechs(tick, ++p.stamp, motion, &p, p.model.get(), true, &p.sim);
        for (const float alpha : {0.5f, 1.0f}) {
            auto draw = p.sim;
            mc2::sim::presentImportedAnimation(p.prev, draw, alpha);
            watch.got = false;
            mc2mechanim::CopyImportedActorPose(&p, p.shape.get(), draw, 0, &flat);
            if (!watch.got) { error = "no drawn pose"; return false; }
            pics.push_back({(i + alpha) * tick, std::lerp(lastZ, z, alpha), std::lerp(lastHeading, heading, alpha), watch.frame});
        }
    }
    return true;
}

struct Measure {
    std::string clip = "-";
    double slipFlat = -1, slipPush = -1, low = 0, high = 0, step = 0, stepRef = 0, rate = 0, rateMax = 0, strideWu = 0;
    Source source;
    bool haveSource = false, standing = false;
    std::vector<std::string> errors, faults;
};

Measure analyse(const Row& row, const std::vector<Pic>& pics, const ImportedAnimEntry& e, std::map<std::string, Source>& cache) {
    Measure m;
    const float dt = tick / 2, flat = kLimits.flatCm * 0.01f * kMetre;
    size_t k0 = pics.size(), k1 = 0;
    for (size_t k = 0; k < pics.size(); ++k)
        if (pics[k].t >= row.from && pics[k].t <= row.to) { k0 = std::min(k0, k); k1 = k; }
    if (k0 >= k1) { m.errors.push_back("no pictures in the window"); return m; }
    std::map<std::string, int> loops;
    std::set<std::string> clips;
    std::vector<float> rates;
    for (size_t k = k0; k <= k1; ++k) {
        const auto& f = pics[k].frame;
        if (!f.finite || !std::isfinite(pics[k].z)) { m.errors.push_back("invalid number in a drawn pose"); return m; }
        clips.insert(f.clip);
        if (f.loop) ++loops[f.clip];
        if (k > k0 && f.loop && pics[k - 1].frame.loop && pics[k - 1].frame.clip == f.clip && f.seconds > 0) {
            float d = f.phase - pics[k - 1].frame.phase;
            d -= std::floor(d + 0.5f);
            rates.push_back(std::abs(d) * f.seconds / dt);
        }
        m.step = std::max<double>(m.step, f.step);
    }
    int best = 0;
    for (const auto& [name, count] : loops) if (count > best) { best = count; m.clip = name; }
    if (best == 0) m.clip = pics[k1].frame.clip;
    m.rate = rates.empty() ? 0 : percentile(rates, 0.5f);
    m.rateMax = rates.empty() ? 0 : *std::max_element(rates.begin(), rates.end());
    // The standing sole points: within 15 cm of the ground and moving back against the body with the body's speed (or still, when it is).
    struct Track { bool on = false; glm::vec2 start; };
    std::vector<Track> tracks[2];
    const auto at = [&](const Pic& pic, int side, size_t i) {
        const auto& s = pic.frame.sole[side];
        const glm::vec3 v = mc2ground::yawBody({s[3 * i], 0, s[3 * i + 2]}, pic.heading);
        return glm::vec2(v.x, v.z + pic.z);
    };
    m.low = 1e30; m.high = -1e30;
    for (size_t k = k0 + 1; k <= k1; ++k) {
        const auto &a = pics[k - 1], &b = pics[k];
        for (int side = 0; side < 2; ++side) {
            const size_t n = b.frame.sole[side].size() / 3;
            if (n == 0 || a.frame.sole[side].size() != b.frame.sole[side].size()) { m.errors.push_back("no sole points"); return m; }
            tracks[side].resize(n);
            float lowest = 1e30f, highest = -1e30f;
            bool any = false;
            std::vector<bool> stands(n);
            const float vb = (b.z - a.z) / dt;
            for (size_t i = 0; i < n; ++i) {
                const float ha = a.frame.sole[side][3 * i + 1], hb = b.frame.sole[side][3 * i + 1];
                lowest = std::min(lowest, hb); highest = std::max(highest, hb);
                bool st;
                if (std::abs(vb) > 0.1f * kMetre) st = (-(b.frame.sole[side][3 * i + 2] - a.frame.sole[side][3 * i + 2]) / dt) / vb >= 0.5f &&
                                                       (-(b.frame.sole[side][3 * i + 2] - a.frame.sole[side][3 * i + 2]) / dt) / vb <= 1.5f;
                else st = glm::length(at(b, side, i) - at(a, side, i)) / dt <= 0.3f * kMetre;
                stands[i] = st && ha <= kNear && hb <= kNear;
                any = any || stands[i];
            }
            const bool isFlat = highest <= flat;
            for (size_t i = 0; i < n; ++i) {
                auto& tr = tracks[side][i];
                if (!stands[i]) { tr.on = false; continue; }
                if (!tr.on) { tr.on = true; tr.start = at(a, side, i); }
                const double d = glm::length(at(b, side, i) - tr.start);
                (isFlat ? m.slipFlat : m.slipPush) = std::max(isFlat ? m.slipFlat : m.slipPush, d);
            }
            if (any) { m.standing = true; m.low = std::min<double>(m.low, lowest); m.high = std::max<double>(m.high, lowest); }
        }
    }
    if (!m.standing) { m.errors.push_back("no standing sole found"); m.low = m.high = 0; }
    m.slipFlat = std::max(0.0, m.slipFlat);
    m.slipPush = std::max(0.0, m.slipPush);
    // The references from the clips themselves.
    float ref = 0;
    for (const auto& name : clips) {
        if (!cache.contains(name)) cache[name] = measureSource(e, name);
        const auto& s = cache[name];
        if (!s.ok) { m.errors.push_back(s.error); continue; }
        ref = std::max(ref, s.stepP99);
    }
    m.stepRef = ref * std::max(1.0f, float(m.rate));
    if (cache.contains(m.clip)) { m.source = cache[m.clip]; m.haveSource = m.source.ok && m.source.cycle; }
    return m;
}

std::string number(double v, int digits = 2) {
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%.*f", digits, v);
    return buffer;
}

// Works one mech: every movement, then the limits. Returns the table rows (one per movement, errors and faults in the last columns).
std::vector<std::string> checkMech(const fs::path& file, int& passes) {
    std::vector<std::string> out;
    const std::string mech = file.parent_path().filename().string() + "/" + file.stem().string();
    const auto broken = [&](const std::string& why) {
        for (const char* name : kMovements) out.push_back(mech + "\t" + name + "\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\t-\tERROR\t" + why);
        return out;
    };
    Player p;
    if (!p.load(file, false) || !p.entry) return broken("unreadable pack");
    const float w = std::abs(p.declared[GestureWalk]) * worldUnitsPerMeter, r = std::abs(p.declared[GestureRun]) * worldUnitsPerMeter,
                b = std::abs(p.declared[GestureReverse]) * worldUnitsPerMeter;
    if (!(w > 0 && r > 0 && b > 0)) return broken("missing EndVel");
    const auto rows = rowsFor(w, r, b);
    std::map<std::string, Source> cache;
    std::vector<Measure> results;
    for (const auto& row : rows) {
        std::vector<Pic> pics;
        std::string error;
        if (!runRow(p, row, pics, error)) { Measure m; m.errors.push_back(error); results.push_back(m); continue; }
        results.push_back(analyse(row, pics, *p.entry, cache));
    }
    // The stride the percentages are against: the walk's own loop at the speed of the body.
    double stride = 0;
    for (size_t i = 0; i < 2 && stride <= 0; ++i)
        if (results[i].rate > 0 && results[i].source.ok) stride = (i ? r : w) * (p.entry->cycles.contains(results[i].clip) ? p.entry->cycles.at(results[i].clip).seconds : 0) / results[i].rate;
    bool clean = true;
    for (size_t i = 0; i < rows.size(); ++i) {
        auto& m = results[i];
        const std::string name = rows[i].name;
        const bool steady = name == "walk" || name == "run";
        const double slipPct = stride > 0 ? 100 * m.slipFlat / stride : -1;
        if (stride <= 0 && i == 0) m.errors.push_back("no stride to measure against");
        if (steady) {
            if (!m.haveSource) m.errors.push_back("no loop or source for " + m.clip);
            else {
                if (!(m.source.stored > 0)) m.errors.push_back("no stored own speed for " + m.clip);
                else if (std::abs(std::abs(m.source.own) - m.source.stored) / std::abs(m.source.own) * 100 > kLimits.ownSpeedPercent)
                    m.faults.push_back("own_speed " + number(100 * (m.source.stored / std::abs(m.source.own) - 1), 1) + "%");
                if (m.source.swingLow < -kLimits.swingBelowCm) m.faults.push_back("swing_below " + number(m.source.swingLow, 0) + "cm");
                if (m.source.loopCm > kLimits.loopCm || m.source.loopDeg > kLimits.loopDeg) m.faults.push_back("loop " + number(m.source.loopCm) + "cm/" + number(m.source.loopDeg) + "deg");
            }
            if (!(m.rate > 0)) m.errors.push_back("no playing rate");
            else if (m.rate < kLimits.rateLow || m.rate > kLimits.rateHigh) m.faults.push_back("rate " + number(m.rate));
            if (m.rateMax > kLimits.rateFlag) m.faults.push_back("rate_max " + number(m.rateMax));
        }
        if (m.errors.empty()) {
            if (m.slipFlat * kCm > kLimits.slipCm || slipPct > kLimits.slipPercent) m.faults.push_back("slip " + number(m.slipFlat * kCm, 1) + "cm/" + number(slipPct, 1) + "%");
            if (m.low * kCm < -kLimits.soleCm || m.high * kCm > kLimits.soleCm) m.faults.push_back("sole " + number(m.low * kCm, 1) + ".." + number(m.high * kCm, 1) + "cm");
            if (m.step > kLimits.stepMultiple * m.stepRef + kLimits.stepNoiseDeg) m.faults.push_back("joint_step " + number(m.step, 1) + "deg");
        }
        for (double v : {m.slipFlat, m.slipPush, m.low, m.high, m.step, m.stepRef, m.rate, m.rateMax})
            if (!std::isfinite(v)) { m.errors.push_back("invalid number"); break; }
        std::string status = !m.errors.empty() ? "ERROR" : !m.faults.empty() ? "FAIL" : "pass";
        std::string why;
        for (const auto& s : m.errors) why += (why.empty() ? "" : "; ") + s;
        for (const auto& s : m.faults) why += (why.empty() ? "" : "; ") + s;
        clean = clean && status == "pass";
        const bool src = m.haveSource;
        out.push_back(mech + "\t" + name + "\t" + m.clip + "\t" + number(m.slipFlat * kCm, 1) + "\t" + (slipPct >= 0 ? number(slipPct, 1) : "-") + "\t" +
            number(m.slipPush * kCm, 1) + "\t" + number(m.low * kCm, 1) + "\t" + number(m.high * kCm, 1) + "\t" + number(m.step, 1) + "\t" + number(m.stepRef, 1) + "\t" +
            (src ? number(m.source.loopCm) : "-") + "\t" + (src ? number(m.source.loopDeg) : "-") + "\t" + number(m.rate) + "\t" + number(m.rateMax) + "\t" +
            (src && m.source.stored > 0 ? number(100 * (m.source.stored / std::abs(m.source.own) - 1), 1) : "-") + "\t" + (src ? number(m.source.swingLow, 1) : "-") + "\t" + status + "\t" + why);
    }
    passes += clean;
    return out;
}

constexpr const char* kHeader = "mech\tmovement\tclip\tslip_flat_cm\tslip_pct_stride\tpushoff_cm\tsole_low_cm\tsole_high_cm\tjoint_step_deg\tjoint_step_ref_deg\tloop_cm\tloop_deg\trate\trate_max\town_speed_off_pct\tswing_low_cm\tstatus\tnotes";

std::vector<fs::path> packsIn(const std::string& root, bool& readable) {
    std::vector<fs::path> files;
    std::error_code ec;
    fs::recursive_directory_iterator it(root, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (name.size() > 13 && name.compare(name.size() - 13, 13, ".package.json") == 0)
            files.push_back(it->path().parent_path() / (name.substr(0, name.size() - 13) + ".glb"));
    }
    readable = !ec;
    std::sort(files.begin(), files.end());
    return files;
}
}  // namespace check
} // namespace

int checkAll(const Options& o, const char* argv0) {
    using clock = std::chrono::steady_clock;
    const auto began = clock::now();
    static mc2::gate::ScopedOverride<"MC2_MECH_IMPORT_GPU"> gpu("1");
    bool readable = false;
    auto files = check::packsIn(o.packs, readable);
    if (!readable || files.empty()) { fail("no readable mech pack"); return 1; }
    if (o.shards > 0) {   // a worker: its share of the mechs, one part file, flushed mech by mech
        mc2mechanim::SetPoseObserver(check::observer, nullptr);
        std::ofstream part(fs::path(o.out) / ("part-" + std::to_string(o.shard) + ".tsv"), std::ios::out | std::ios::noreplace);
        if (!part) { fail("cannot create a part file"); return 1; }
        int passes = 0;
        for (size_t i = size_t(o.shard); i < files.size(); i += size_t(o.shards)) {
            for (const auto& line : check::checkMech(files[i], passes)) part << line << '\n';
            part << "#mech\t" << files[i].parent_path().filename().string() << '/' << files[i].stem().string() << "\t" << passes << '\n' << std::flush;
            passes = 0;
        }
        return part ? 0 : 1;
    }
    // The command: up to 8 workers (threads, each waiting on one process), their parts merged into one table.
    const int workers = int(std::min<size_t>(8, files.size()));
    std::string exe = fs::absolute(argv0).string();
    if (fs::path(exe).extension().empty()) exe += ".exe";
    std::vector<std::thread> threads;
    std::vector<int> codes(size_t(workers), -1);
    for (int k = 0; k < workers; ++k)
        threads.emplace_back([&, k] {
            const std::string log = (fs::path(o.out) / ("worker-" + std::to_string(k) + ".log")).string();
            const std::string command = "\"\"" + exe + "\" --mech-check-all --packs \"" + o.packs + "\" --out \"" + o.out + "\" --shard " + std::to_string(k) + "/" +
                std::to_string(workers) + " > \"" + log + "\" 2>&1\"";
            codes[size_t(k)] = std::system(command.c_str());
        });
    for (auto& t : threads) t.join();
    std::set<std::string> seen;
    std::vector<std::string> rows, problems;
    int passing = 0;
    for (int k = 0; k < workers; ++k) {
        if (codes[size_t(k)] != 0) problems.push_back("worker " + std::to_string(k) + " exited " + std::to_string(codes[size_t(k)]));
        std::ifstream in(fs::path(o.out) / ("part-" + std::to_string(k) + ".tsv"));
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("#mech\t", 0) == 0) { if (line.size() > 1 && line.back() == '1' && line.find('\t', 6) != std::string::npos) ++passing; continue; }
            rows.push_back(line);
            const auto a = line.find('\t'), b = line.find('\t', a + 1);
            if (a != std::string::npos && b != std::string::npos) seen.insert(line.substr(0, b));
        }
    }
    // Every mech has every movement: a missing row is a failure.
    std::vector<std::string> expected;
    for (const auto& f : files)
        for (const char* name : check::kMovements) {
            const std::string key = f.parent_path().filename().string() + "/" + f.stem().string() + "\t" + name;
            if (!seen.contains(key)) problems.push_back("missing row " + key);
        }
    std::sort(rows.begin(), rows.end());
    int errors = 0, fails = 0;
    std::set<std::string> badMechs, errorMechs, speedOff;
    std::ostringstream off;
    for (const auto& line : rows) {
        std::vector<std::string> f;
        std::stringstream ss(line);
        for (std::string c; std::getline(ss, c, '\t');) f.push_back(c);
        if (f.size() < 17) { problems.push_back("malformed row " + line.substr(0, 60)); continue; }
        if (f[16] == "ERROR") { ++errors; errorMechs.insert(f[0]); }
        else if (f[16] == "FAIL") { ++fails; badMechs.insert(f[0]); }
        if (f[14] != "-" && (f[1] == "walk" || f[1] == "run") && std::abs(std::atof(f[14].c_str())) > check::kLimits.ownSpeedPercent)
            off << f[0] << '\t' << f[1] << '\t' << f[2] << '\t' << f[14] << "%\n";
    }
    const double seconds = std::chrono::duration<double>(clock::now() - began).count();
    if (seconds > check::kLimits.seconds) problems.push_back("the roster took " + std::to_string(seconds) + " s, limit " + std::to_string(int(check::kLimits.seconds)) + " s");
    std::ofstream table(fs::path(o.out) / "mech-check.tsv", std::ios::out | std::ios::noreplace);
    std::ofstream summary(fs::path(o.out) / "summary.txt", std::ios::out | std::ios::noreplace);
    if (!table || !summary) { fail("cannot create the table"); return 1; }
    table << "# packs " << o.packs << "; cm at the imported model scale " << check::kMetre << " world units per metre; limits in toy_mech_anim.cpp check::Limits\n" << check::kHeader << '\n';
    for (const auto& line : rows) table << line << '\n';
    const size_t mechCount = files.size();
    const size_t failing = badMechs.size() + [&] { size_t n = 0; for (const auto& m : errorMechs) n += !badMechs.contains(m); return n; }();
    std::ostringstream text;
    text << "mechs " << mechCount << " rows " << rows.size() << " of " << mechCount * std::size(check::kMovements) << "\n"
         << "mechs passing every row " << mechCount - failing << " of " << mechCount << " (limit failures in " << badMechs.size() << " mechs, errors in " << errorMechs.size() << ")\n"
         << "row errors " << errors << ", row limit failures " << fails << ", time " << std::fixed << std::setprecision(1) << seconds << " s with " << workers << " workers\n";
    for (const auto& p : problems) text << "PROBLEM " << p << '\n';
    text << "stored own speed off by more than " << check::kLimits.ownSpeedPercent << " % (mech, movement, clip, off):\n" << off.str();
    summary << text.str();
    std::printf("%s", text.str().c_str());
    std::printf("table %s\n", (fs::path(o.out) / "mech-check.tsv").generic_string().c_str());
    return !problems.empty() || errors ? 1 : fails ? 2 : 0;
}

bool configure(Options& o, std::string& ppm) {
    if (o.check) {
        std::error_code ec;
        if (o.packs.empty()) return fail("--packs is needed");
        if (o.shards == 0) {
            if (fs::exists(o.out, ec) || ec) return fail("--out must be a new folder");
            fs::create_directories(o.out, ec);
            if (ec) return fail("cannot create output directory");
        } else if (!fs::is_directory(o.out, ec)) return fail("a worker needs its folder");
        return true;
    }
    if (!o.table.empty()) o.pack = o.table;
    if (o.gait.empty()) o.gait = "walk";
    gait = int(std::find(std::begin(names), std::end(names), o.gait) - names);
    if (gait >= 5 || (o.play != "game" && o.play != "authored") ||
        (o.strip && o.film) || (!o.table.empty() && o.recording())) return false;
    if (o.speed != "own") {
        char* end;
        requested = std::strtof(o.speed.c_str(), &end);
        if (*end || !std::isfinite(requested) || requested <= 0) return false;
    }
    if (o.recording() || !o.table.empty()) {
        std::error_code ec;
        fs::create_directories(o.out, ec);
        if (ec) return fail("cannot create output directory");
        if (o.recording()) ppm = (fs::path(o.out) / ("frame-" + std::to_string(SDL_GetTicksNS()) + ".ppm")).string();
    }
    return true;
}

int start(const Options& o, std::string mech) {
    opt = o;
    static mc2::gate::ScopedOverride<"MC2_MECH_IMPORT_GPU"> gpu("1");
    fs::path path(mech);
    if (o.table.empty() && (path.has_parent_path() || path.extension() == ".glb")) {
        if (opt.pack.empty()) opt.pack = path.has_parent_path() ? path.parent_path().string() : ".";
        mech = path.stem().string();
    }
    std::error_code ec;
    fs::recursive_directory_iterator it(opt.pack.empty() ? "data/tgl" : opt.pack, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        auto file = it->path();
        if (opt.pack.empty()) {
            if (file.extension() != ".ini") continue;
            FitIniFile fit;
            long feet = 0;
            if (fit.open(file.generic_string().c_str()) != NO_ERR) continue;
            if (fit.seekBlock("Nodes") == NO_ERR && fit.readIdLong("NumFeet", feet) == NO_ERR && feet == 2)
                files.push_back(file);
            fit.close();
        } else if (file.extension() == ".glb" && fs::exists(fs::path(file).replace_extension(".package.json")))
            files.push_back(file);
    }
    if (ec || files.empty()) { fail("no readable mech pack"); return 1; }
    std::sort(files.begin(), files.end());
    if (!o.table.empty()) {
        // Every run writes its own new file (a random number in the name, never an existing file), so no run can touch another's table.
        std::error_code canonicalEc;
        auto packPath = fs::weakly_canonical(opt.pack, canonicalEc);
        if (packPath.filename().empty()) packPath = packPath.parent_path();
        const fs::path tablePath = fs::path(o.out) / ("gaits-" + packPath.filename().string() + "-" + std::to_string(SDL_GetTicksNS()) + "-" + std::to_string(std::random_device{}()) + ".tsv");
        std::ofstream out(tablePath, std::ios::out | std::ios::noreplace);
        if (!out) { fail("cannot create the table"); return 1; }
        std::printf("table %s\n", tablePath.generic_string().c_str());
        out << "# pack " << packPath.generic_string() << '\n';
        out << "model\tgait\tclip\tWU/s\tclip_s\tcycle_s\tstep_WU\tHz\tgain\tdrift_pct\thip_WU\n";
        bool ok = true;
        for (current = 0; current < files.size(); ++current) {
            Player p;
            if (!p.load(files[current], false)) { ok = false; continue; }
            for (gait = 0; gait < 5; ++gait) if (!report(p, out)) ok = false;
        }
        out.close();
        return ok && out ? 0 : 1;
    }
    if (mech == "auto" && opt.pack.empty()) mech = "atlas";
    if (mech != "auto") {
        while (current < files.size()) {
            auto& file = files[current];
            auto alias = file.parent_path().filename().string() + "_" + file.stem().string();
            if (!SDL_strcasecmp(file.stem().string().c_str(), mech.c_str()) ||
                !SDL_strcasecmp(alias.c_str(), mech.c_str())) break;
            ++current;
        }
    }
    if (current == files.size()) { fail("unknown mech stem"); return 1; }
    if (!openPlayer()) { stop(); return 1; }
    output = fs::path(o.out) / ((opt.pack.empty() ? std::string() : files[current].parent_path().filename().string() + "-") + files[current].stem().string() + "-" + names[gait] + "-" + opt.play);
    frames = std::max(1, int(std::ceil(60 * (o.play == "game" ? player->cycle : player->duration))));
    return 0;
}

int count() { return opt.strip ? 2 * opt.strip : frames * (opt.film ? 2 : 1); }

void grid(std::vector<uint8_t>& pixels, int& side) {
    side = 1024;
    pixels.resize(side * side * 4);
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        uint8_t c = x % 64 == 0 || y % 64 == 0 ? 210 : x % 16 == 0 || y % 16 == 0 ? 125 : 74;
        auto* p = pixels.data() + 4 * (y * side + x);
        p[0] = c; p[1] = c + 5; p[2] = c + 8; p[3] = 255;
    }
}

void key(uint32_t code) {
    if (!player) return;
    auto& p = *player;
    switch (code) {
    case SDLK_M:
        GpuMechBatcher::instance().onMapUnload();
        player.reset();
        current = (current + 1) % files.size();
        if (!openPlayer()) player.reset();
        return;
    case SDLK_C: gait = (gait + 1) % 5; break;
    case SDLK_UP: requested = p.speed + 5; break;
    case SDLK_DOWN: requested = std::max(2.f, p.speed - 5); break;
    case SDLK_O: requested = 0; break;
    case SDLK_G: opt.play = opt.play == "game" ? "authored" : "game"; break;
    case SDLK_SPACE: p.paused = !p.paused; return;
    case SDLK_PERIOD: p.paused = p.step = true; return;
    default: return;
    }
    if (!p.reset()) player.reset();
}

bool pose(int index, toy_scene::OrbitCamera& camera, float aspect) {
    if (!player) return false;
    auto& p = *player;
    const bool raw = opt.strip ? index >= opt.strip : opt.play == "authored";
    const float period = raw ? p.duration : p.cycle;
    const int i = std::max(0, index);
    float t = period * i / frames;
    if (opt.strip) {
        float phase = float(i % opt.strip) / opt.strip;
        t = raw ? phase * period : p.atPhase(phase);
    } else if (opt.show && !opt.film) {
        Uint64 now = SDL_GetTicksNS();
        if (p.step) p.elapsed += 1.f / 60;
        else if (!p.paused && p.last) p.elapsed += float(now - p.last) * 1e-9f;
        p.last = now;
        p.step = false;
        t = p.elapsed;
    }
    if (!p.sample(t, raw)) return false;
    float distance = t * (raw ? p.travel / p.duration : p.speed);
    float span = opt.follow ? 512.f : 128.f;
    float y = (gait == 2 ? 1 : -1) * (std::fmod(distance + span / 2, span) - span / 2);
    glm::vec3 pos(0, 0, y);
    auto rot = glm::angleAxis(gait == 3 ? glm::radians(60.f * t) : 0.f, glm::vec3(0, 1, 0));
    p.shape->TransformMultiShape_HierarchyOnly(&pos, &rot);
    camera.yaw = 1.57079633f;
    camera.elevation = 8;
    camera.distance = std::max(opt.follow ? 150.f : 220.f, p.height * 3.2f);   // the whole mech in frame, head to feet
    camera.target = {0, opt.follow ? y : 0, p.height * .5f};
    return true;
}

bool submit() {
    GpuMechSubmitDesc d{};
    d.mechShape = player->shape.get();
    d.mechType = player->stock.get();
    d.slot0TexHandle = player->texture;
    return GpuMechBatcher::instance().submitActor(d);
}

bool capture(int index, const std::string& ppm, Encoder encode) {
    // The present rewrites the dump every frame: wait for a new write that has stopped growing.
    static fs::file_time_type written;
    std::error_code waitEc;
    bool fresh = false;
    uintmax_t seen = 0;
    for (int tries = 0; tries < 1000; ++tries) {
        const bool here = fs::exists(ppm, waitEc);
        const auto stamp = here ? fs::last_write_time(ppm, waitEc) : written;
        const auto now = here ? fs::file_size(ppm, waitEc) : 0;
        if (stamp != written && now && now == seen) {
            written = stamp;
            fresh = true;
            break;
        }
        seen = now;
        SDL_Delay(10);
    }
    auto save = [&]() -> bool {
        if (index < 0) return true;
        if (!fresh) return fail("capture: no new dump arrived");
        if (opt.film) {
            char suffix[24];
            std::snprintf(suffix, sizeof(suffix), "-%04d.png", index);
            return encode(ppm, output.string() + suffix);
        }
        std::ifstream in(ppm, std::ios::binary);
        std::string magic;
        int w, h, maxval;
        if (!(in >> magic >> w >> h >> maxval) || magic != "P6" || maxval != 255 ||
            w <= 0 || h <= 0 || w > 16384 || h > 16384) return fail("capture: bad ppm header");
        in.get();
        const size_t width = size_t(w) * opt.strip, bytes = width * h * 6;
        if (bytes > 512u * 1024 * 1024) return fail("reduce --res or strip length");
        if (!index) sheet.resize(bytes);
        if (sheet.size() != bytes) return fail("capture: sheet size");
        // Both PPMs are bottom-up. Game above authored, phase increases to the right.
        for (int y = 0; y < h; ++y) {
            size_t row = y + (index < opt.strip ? h : 0);
            auto* dest = sheet.data() + 3 * (row * width + (index % opt.strip) * w);
            if (!in.read(reinterpret_cast<char*>(dest), 3 * w)) return fail(("capture: short read at index " + std::to_string(index)).c_str());
        }
        if (index + 1 < count()) return true;
        in.close();
        std::ofstream out(ppm, std::ios::binary);
        out << "P6\n" << width << ' ' << 2 * h << "\n255\n";
        out.write(reinterpret_cast<const char*>(sheet.data()), bytes);
        out.close();
        if (!out) return fail("capture: sheet write");
        return encode(ppm, output.string() + "-strip.png") || fail("capture: png encode");
    };
    bool saved = save();
    std::error_code ec;
    if (!saved || index + 1 >= count()) fs::remove(ppm, ec);
    return (saved && !ec) || fail("capture failed");
}

void stop() { player.reset(); }
} // namespace toy_anim
#else
namespace toy_anim {
bool configure(Options&, std::string&) { return false; }
int start(const Options&, std::string) { return 1; }
int checkAll(const Options&, const char*) { return 1; }
void grid(std::vector<uint8_t>&, int&) {}
void key(uint32_t) {}
bool pose(int, toy_scene::OrbitCamera&, float) { return false; }
bool submit() { return false; }
bool capture(int, const std::string&, Encoder) { return false; }
int count() { return 0; }
void stop() {}
}
#endif
