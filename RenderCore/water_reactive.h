#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mdspan>
#include <span>
#include <vector>

namespace mc2::waterreactive {
constexpr uint32_t kCapacity = 128;
constexpr uint32_t kTileSide = 32;
constexpr uint32_t kTiles = kTileSide * kTileSide;
// 3 standing mechs put ~18 live stamps into one tile. With 8 slots the oldest (widest) rings were dropped per tile, so a
// ring ended in a straight line along the tile edge where the neighbouring tile still had it (owner 2026-11-10).
constexpr uint32_t kPerTile = 32;
constexpr float kTileWidth = 256.0f;
constexpr float kReach = 224.0f;
constexpr float kLifetime = 3.0f;
constexpr float kClockSlack = 0.25f;     // a clock that steps back by less than this is the frame order of the passes, not a reset
constexpr float kStepLifetime = 1.25f;   // 1087: a step's rings are gone then (wr_stepRing), so a foot plant leaves the tiles

// std430, binding 13 of the water material. XY is MC2 east/north (Z up).
struct alignas(16) Stamp {
    std::array<float, 4> positionRadiusAge{};
    std::array<float, 4> velocityType{};
};
// WATER-SHORE-REDO: a rock or wreck standing in the water (water_rocks.h finds them). Rocks have places of their own, so no wake, step or impact
// can push one out, and a tile's list is as long as it needs to be, so a tile is never full.
constexpr uint32_t kRockCapacity = 1024;     // rocks in reach of the view; 942 installed maps have 865 at most (cratejob, counted offline), stock mc2_08 has 68
// 1082: the rocks have a finer grid than the stamps. Every pixel walks its tile's whole list, and that walk, not the foam, was the cost of a
// rock: with tiles of 256 wu and 96 wu around every rock 20 of them cost 0.5 ms in a close view.
constexpr uint32_t kRockTileSide = 64;
constexpr uint32_t kRockGrid = kRockTileSide * kRockTileSide;
constexpr float kRockTileWidth = 128.0f;
constexpr uint32_t kRockTiles = 16;          // tiles that one rock reaches into at most
constexpr float kRockLargest = 60.0f;        // wu, its largest radius (water_rocks.h kMaxRadius)
namespace shader {
constexpr float min(float a, float b) { return b < a ? b : a; }
#include "../shaders/include/water_rock_reach.hglsl"
}
using shader::ssRockReach;                   // how far past its waterline the shader still draws something of a rock
constexpr float kRockFar = 3500.0f;          // from the view: past it a rock has no effect,
constexpr float kRockFadeFrom = 2900.0f / kRockFar;   // and from this share of the limit on it fades
struct alignas(16) Rock {
    float x = 0, y = 0, radius = 0;
    float keep = 1;                          // 0..1: how much of its effect there is
    float seed = 0;                          // 0..1: tells its noise from its neighbours'
    std::array<float, 3> unused{};
};
struct alignas(16) GpuFrame {
    std::array<Stamp, kCapacity> stamps{};
    std::array<uint32_t, kTiles> counts{};
    std::array<uint32_t, kTiles * kPerTile> indices{};
    std::array<Rock, kRockCapacity> rocks{};
    std::array<uint32_t, kRockGrid> rockRanges{};  // the rocks that reach into this tile: first entry in rockIndices | their number << 16
    std::array<uint32_t, kRockCapacity * kRockTiles> rockIndices{};
};
static_assert(sizeof(Stamp) == 32 && offsetof(Stamp, velocityType) == 16);
static_assert(sizeof(Rock) == 32 && offsetof(Rock, keep) == 12 && offsetof(Rock, seed) == 16);
static_assert(offsetof(GpuFrame, counts) == 4096 && offsetof(GpuFrame, indices) == 8192);
static_assert(offsetof(GpuFrame, rocks) == 8192 + kTiles * kPerTile * 4 && offsetof(GpuFrame, rockRanges) == offsetof(GpuFrame, rocks) + kRockCapacity * 32);
static_assert(offsetof(GpuFrame, rockIndices) == offsetof(GpuFrame, rockRanges) + kRockGrid * 4);
static_assert(kRockCapacity * kRockTiles < 0x10000);   // a range keeps its first entry in 16 bits
static_assert(2.0f * (kRockLargest + ssRockReach(kRockLargest)) + 1.0f <= 3.0f * kRockTileWidth && kRockTiles == 4 * 4);   // so a rock reaches into four tiles each way at most
// The tile grid wraps: every tile of every rock in reach must fit into it once.
static_assert(2.0f * (kRockFar + kRockLargest + ssRockReach(kRockLargest)) / kRockTileWidth + 2.0f <= static_cast<float>(kRockTileSide));

inline Rock rockAt(float x, float y, float radius, float keep = 1.0f) {
    const uint32_t h = (static_cast<uint32_t>(std::lround(x)) * 73856093u) ^ (static_cast<uint32_t>(std::lround(y)) * 19349663u);
    return {x, y, radius, keep, static_cast<float>(((h * 2654435761u) >> 16) & 0xffffu) * (1.0f / 65536.0f)};
}

inline uint32_t tile(int x, int y) {
    return (static_cast<uint32_t>(y) & (kTileSide - 1)) * kTileSide
         + (static_cast<uint32_t>(x) & (kTileSide - 1));
}
inline uint32_t rockTile(int x, int y) {
    return (static_cast<uint32_t>(y) & (kRockTileSide - 1)) * kRockTileSide
         + (static_cast<uint32_t>(x) & (kRockTileSide - 1));
}

// Main presentation thread only. Clock/mission resets discard cosmetic history.
class Buffer {
    struct Event { Stamp stamp{}; uintptr_t owner = 0; };
    struct Source {
        uintptr_t key = 0;
        float x = 0, y = 0, seen = 0, emitted = -10;
        // WATER-WAKE B/C: smoothed velocity (EMA), its heading and a smoothed turn rate in [-1, 1] (+ = left).
        float vx = 0, vy = 0, theta = 0, turn = 0, radius = 0;
        bool hasTheta = false, vehicle = false;
    };
    // Stable per-mover value in [0, 1): offsets the wake's noise so two movers do not share one wake.
    static float seedOf(uintptr_t key) {
        const uint32_t h = static_cast<uint32_t>((key >> 4) * 2654435761u);
        return static_cast<float>((h >> 8) & 0xffffu) * (1.0f / 65536.0f);
    }
    std::array<Event, kCapacity> events_{};
    std::array<Source, kCapacity> sources_{};
    uint32_t count_ = 0;
    float time_ = -1;
    int mode_ = 0; // MC2_WATER_WAKE: 0 = A (legacy stamps), 1 = B (head V + trail + foot plants), 2 = C (smoothed velocity only)
    uint32_t submits_ = 0, wetVisible_ = 0, emitted_ = 0, wet_ = 0, vis_ = 0;
    float firstX_ = 0, firstY_ = 0, firstVx_ = 0, firstVy_ = 0;

    struct Near { float distance; uint32_t rock; auto operator<=>(const Near&) const = default; };
    std::vector<Near> near_;   // this frame's rocks in reach, nearest first
    std::vector<uint32_t> nearTiles_, nearRocks_;   // each tile that a placed rock reaches into, and that rock's place

    // The rocks nearest to the view. Nothing switches when the view moves: a rock has faded out when it reaches kRockFar and, when more rocks than
    // kRockCapacity are in reach, when it is as far away as the first one left out. So two rocks change places where neither can be seen.
    void placeRocks(GpuFrame& out, std::span<const Rock> rocks, float viewX, float viewY) {
        near_.clear(); nearTiles_.clear(); nearRocks_.clear();
        for (uint32_t r = 0; r < rocks.size(); ++r) {
            const float d = std::max(std::abs(rocks[r].x - viewX), std::abs(rocks[r].y - viewY));
            if (d < kRockFar) near_.push_back({d, r});
        }
        std::ranges::sort(near_);
        const float limit = near_.size() > kRockCapacity ? near_[kRockCapacity].distance : kRockFar;
        std::array<uint32_t, kRockGrid> counts{}, ranges{};   // local: the frame's memory is write-combined
        for (uint32_t k = 0; k < std::min(near_.size(), size_t{kRockCapacity}); ++k) {
            Rock rock = rocks[near_[k].rock];
            const float f = std::clamp((limit - near_[k].distance) / std::max(limit * (1.0f - kRockFadeFrom), 1.0e-3f), 0.0f, 1.0f);
            rock.keep *= f * f * (3.0f - 2.0f * f);
            out.rocks[k] = rock;
            if (!(rock.keep > 0.0f)) continue;
            const float radius = std::min(rock.radius, kRockLargest), reach = radius + ssRockReach(radius) + 0.01f;   // 0.01: rounding far from the origin
            const auto cell = [](float v) { return static_cast<int>(std::floor(v / kRockTileWidth)); };
            const auto gap = [](float v, int c) { const float low = static_cast<float>(c) * kRockTileWidth; return std::max({low - v, v - low - kRockTileWidth, 0.0f}); };
            for (int y = cell(rock.y - reach); y <= cell(rock.y + reach); ++y)
                for (int x = cell(rock.x - reach); x <= cell(rock.x + reach); ++x) {
                    if (std::hypot(gap(rock.x, x), gap(rock.y, y)) > reach) continue;   // only a corner of the square around the rock
                    nearTiles_.push_back(rockTile(x, y)); nearRocks_.push_back(k);
                    ++counts[rockTile(x, y)];
                }
        }
        for (uint32_t t = 0, first = 0; t < kRockGrid; first += counts[t++]) ranges[t] = first | counts[t] << 16;
        out.rockRanges = ranges;
        for (uint32_t& r : ranges) r &= 0xffffu;   // from here on: the next free entry of the tile's list
        for (size_t i = 0; i < nearTiles_.size(); ++i) out.rockIndices[ranges[nearTiles_[i]]++] = nearRocks_[i];
    }

public:
    void setMode(int mode) { mode_ = std::clamp(mode, 0, 2); }
    void clear() { count_ = 0; time_ = -1; sources_ = {}; }
    uint32_t size() const { return count_; }
    // Diagnostics for the once-per-second [WATER_REACTIVE v1] log; reset by takeStats.
    struct Stats { uint32_t submits, wetVisible, emitted, wet, vis; float x, y, vx, vy; };
    Stats takeStats() { Stats s{submits_, wetVisible_, emitted_, wet_, vis_, firstX_, firstY_, firstVx_, firstVy_}; submits_ = wetVisible_ = emitted_ = wet_ = vis_ = 0; return s; }
    void advance(float now) {
        if (!std::isfinite(now)) return;
        // 1167: the movers submit with the frame's clock and the water pass with a later one, so the time steps back by a frame or two
        // again and again. That is no reset: clearing here wiped every wake and ring every few frames (they flickered). Only a real
        // reset (the mission or replay clock back by more than kClockSlack) discards the history; a small step back changes nothing.
        if (time_ >= 0 && (now < time_ - kClockSlack || now - time_ > 5.0f)) clear();
        const float dt = time_ < 0 ? 0 : std::max(now - time_, 0.0f);
        time_ = time_ < 0 ? now : std::max(time_, now);
        uint32_t live = 0;
        for (uint32_t i = 0; i < count_; ++i) {
            auto& stamp = events_[i].stamp;
            stamp.positionRadiusAge[3] += dt;
            const bool step = events_[i].owner == 0 && std::floor(stamp.velocityType[2] + 0.5f) == 0.0f;   // a foot plant
            if (stamp.positionRadiusAge[3] < (step ? kStepLifetime : kLifetime))
                events_[live++] = events_[i];
        }
        count_ = live;
    }

    void submit(uintptr_t key, float now, float x, float y, float radius,
                bool wet, bool visible, bool vehicle) {
        if (!key || !std::isfinite(now) || !std::isfinite(x) || !std::isfinite(y)
            || !std::isfinite(radius)) return;
        advance(now);
        ++submits_; wet_ += wet; vis_ += visible;
        auto source = std::find_if(sources_.begin(), sources_.end(),
            [key](const Source& s) { return s.key == key; });
        if (!visible) {
            uint32_t live = 0;
            for (uint32_t i = 0; i < count_; ++i)
                if (events_[i].owner != key) events_[live++] = events_[i];
            count_ = live;
        }
        if (!wet || !visible) {
            if (source != sources_.end()) *source = {};
            return;
        }
        if (source == sources_.end()) {
            source = std::min_element(sources_.begin(), sources_.end(),
                [](const Source& a, const Source& b) { return a.seen < b.seen; });
            // Prefer an empty entry even when time is zero.
            const auto empty = std::find_if(sources_.begin(), sources_.end(),
                [](const Source& s) { return s.key == 0; });
            if (empty != sources_.end()) source = empty;
            *source = {key, x, y, now, -10};
        }
        ++wetVisible_;
        const float dt = now - source->seen;
        const float dx = x - source->x, dy = y - source->y;
        const bool discontinuity = dt > 0.5f || dx * dx + dy * dy > 256.0f * 256.0f;
        float vx = 0, vy = 0;
        if (dt > 0 && !discontinuity) {
            vx = dx / dt; vy = dy / dt;
            const float scale = std::clamp(200.0f / std::max(std::hypot(vx, vy), 0.001f), 0.0f, 1.0f);
            vx *= scale; vy *= scale;
        }
        float turn = 0;
        if (mode_ != 0) {
            // The presented position can step at the sim tick: a one-frame difference alternates 0 and spikes. Smooth it
            // over ~0.3 s so the wake shape is steady, and derive the turn rate from the smoothed heading.
            if (discontinuity) { source->vx = source->vy = source->turn = 0; source->hasTheta = false; }
            else if (dt > 0) {
                const float a = 1.0f - std::exp(-dt / 0.3f);
                source->vx += (vx - source->vx) * a; source->vy += (vy - source->vy) * a;
                const float speed = std::hypot(source->vx, source->vy);
                const float b = 1.0f - std::exp(-dt / 0.4f);
                if (speed > 8.0f) {
                    const float th = std::atan2(source->vy, source->vx);
                    if (source->hasTheta) {
                        float d = th - source->theta;
                        while (d > 3.14159265f) d -= 6.2831853f;
                        while (d < -3.14159265f) d += 6.2831853f;
                        source->turn += (std::clamp(d / dt, -1.0f, 1.0f) - source->turn) * b;
                    }
                    source->theta = th; source->hasTheta = true;
                } else { source->turn -= source->turn * b; source->hasTheta = false; }
            }
            vx = source->vx; vy = source->vy; turn = source->turn;
            source->radius = radius; source->vehicle = vehicle;
        }
        source->x = x; source->y = y; source->seen = now;
        if (discontinuity) source->emitted = now; // No connecting wake on teleport/reappearance.
        if (now - source->emitted < (vehicle ? 0.25f : 0.55f)) return;
        source->emitted = now;
        ++emitted_; firstX_ = x; firstY_ = y; firstVx_ = vx; firstVy_ = vy;
        if (count_ == kCapacity) {
            for (uint32_t i = 1; i < count_; ++i) events_[i - 1] = events_[i];
            --count_;
        }
        // Type 1 = legacy full wake; B emits a trail stamp (type 4 + 0.4 turn: churn and foam only, no V). Type 0 = weak rings.
        const float type = !vehicle ? 0.4f * seedOf(key) : mode_ == 1 ? 4.0f + 0.4f * turn : 1.0f;
        events_[count_++] = {Stamp{{x, y, std::clamp(radius, 8.0f, 40.0f), 0},
                                  {vx, vy, type, !vehicle ? 0.3f : mode_ == 1 ? seedOf(key) : 0.0f}}, key};
    }

    // Look B: a foot-down while wading puts rings at the foot (the walking rhythm). How hard the foot comes down follows the mech's
    // gait, not its speed (a Werewolf walks at 50 wu/s, a heavy chassis runs slower): a walk is weak, a run strong, and a landing
    // (a jump, a fall, getting up, or a foot with no mover wading near it) is strong too.
    enum class Gait : uint8_t { Walk, Run, Land };
    // The mech gesture (mclib/mech3d.h Gesture*) a foot comes down in: 6 walk-to-run and 7 run; 14, 15 falls, 20 jump, 21 rollover,
    // 22 get up, 23, 24 fallen; every other (walk, reverse, limp, stand, hit) is a walk.
    static constexpr Gait gaitOfGesture(int gesture) {
        switch (gesture) {
            case 6: case 7: return Gait::Run;
            case 14: case 15: case 20: case 21: case 22: case 23: case 24: return Gait::Land;
            default: return Gait::Walk;
        }
    }
    static constexpr float stepStrength(Gait gait) { return gait == Gait::Walk ? 0.55f : 1.0f; }
    void submitFootPlant(float now, float x, float y, float radius, Gait gait) {
        if (mode_ != 1 || !std::isfinite(now) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(radius)) return;
        advance(now);
        bool wading = false;
        for (const auto& s : sources_)
            wading |= s.key && s.vehicle && now - s.seen < 0.3f && (s.x - x) * (s.x - x) + (s.y - y) * (s.y - y) < 96.0f * 96.0f;
        const float strength = wading ? stepStrength(gait) : stepStrength(Gait::Land);
        if (count_ == kCapacity) {
            for (uint32_t i = 1; i < count_; ++i) events_[i - 1] = events_[i];
            --count_;
        }
        // Type 0 + 0.4 * seed: the step's own seed breaks its rings apart from the next step's (wr_profile); w = strength.
        const uint32_t h = (static_cast<uint32_t>(std::lround(x)) * 73856093u) ^ (static_cast<uint32_t>(std::lround(y)) * 19349663u);
        const float seed = static_cast<float>(((h * 2654435761u) >> 16) & 0xffffu) * (1.0f / 65536.0f);
        events_[count_++] = {Stamp{{x, y, std::clamp(radius, 8.0f, 40.0f), 0}, {0, 0, 0.4f * seed, strength}}, 0};
    }

    // A weapon hit on water (stamp type 2: the splash crown). One-shot, not tied to a mover.
    void submitImpact(float now, float x, float y, float radius) {
        if (!std::isfinite(now) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(radius)) return;
        advance(now);
        if (count_ == kCapacity) {
            for (uint32_t i = 1; i < count_; ++i) events_[i - 1] = events_[i];
            --count_;
        }
        events_[count_++] = {Stamp{{x, y, std::clamp(radius, 8.0f, 40.0f), 0}, {0, 0, 2.0f, 0}}, 0};
    }

    // rocks: the mission's rocks in the water, seen from (viewX, viewY). They and the movers' stamps never touch each other's places.
    void snapshot(float now, GpuFrame& out, std::span<const Rock> rocks = {}, float viewX = 0, float viewY = 0) {
        advance(now);
        // water_geom.frag:109-110 reads only indices below counts[tile], then their live stamps.
        // Keep counts local for write-combined frame-ring memory; inactive indices/stamps are unread.
        std::array<uint32_t, kTiles> counts{};
        std::mdspan<uint32_t, std::extents<std::size_t, kTiles, kPerTile>> lists(out.indices.data());
        // Look B: one steady head stamp per live mover (the Kelvin V in the mover frame), after the trail events.
        std::array<Stamp, kCapacity> heads{};
        uint32_t nHeads = 0;
        if (mode_ == 1) {
            for (const auto& s : sources_) {
                if (!s.key || !s.vehicle || count_ + nHeads >= kCapacity || time_ - s.seen > 0.3f) continue;
                heads[nHeads++] = Stamp{{s.x, s.y, std::clamp(s.radius, 8.0f, 40.0f), 0.5f},
                                        {s.vx, s.vy, 3.0f + 0.4f * s.turn, seedOf(s.key)}};
            }
        }
        for (uint32_t i = 0; i < count_ + nHeads; ++i) {
            const Stamp& st = i < count_ ? events_[i].stamp : heads[i - count_];
            out.stamps[i] = st; // write-only: the frame-ring memory is write-combined
            const auto& p = st.positionRadiusAge;
            const int x0 = static_cast<int>(std::floor((p[0] - kReach) / kTileWidth));
            const int x1 = static_cast<int>(std::floor((p[0] + kReach) / kTileWidth));
            const int y0 = static_cast<int>(std::floor((p[1] - kReach) / kTileWidth));
            const int y1 = static_cast<int>(std::floor((p[1] + kReach) / kTileWidth));
            for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
                const auto t = tile(x, y);
                auto& n = counts[t];
                if (n == kPerTile) {
                    for (uint32_t j = 1; j < n; ++j)
                        lists[t, j - 1] = lists[t, j];
                    --n;
                }
                lists[t, n++] = i;
            }
        }
        placeRocks(out, rocks, viewX, viewY);
        out.counts = counts;
    }
};

inline Buffer& buffer() { static Buffer value; return value; }
} // namespace mc2::waterreactive
