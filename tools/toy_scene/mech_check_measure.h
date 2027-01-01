// tools/toy_scene/mech_check_measure.h
//
// The pure measuring of the all-mech check (toy_mech_anim.cpp): plain numbers in, plain numbers and errors out, no window, no engine.
// A measurement that could not be made is an error, never a number: the callers check only what these return.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace mc2check {

struct P2 {
    float x = 0, y = 0;
};
inline P2 operator-(P2 a, P2 b) { return {a.x - b.x, a.y - b.y}; }
inline float length(P2 a) { return std::sqrt(a.x * a.x + a.y * a.y); }

inline float percentile(std::vector<float> v, float q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, static_cast<size_t>(q * static_cast<float>(v.size())))];
}

// ---- the source clip's feet: lowest sole point of each foot at every picture of the loop (raw height, fore-aft position) ----------
struct FootSample {
    float z, h;
};
struct SourceFeet {
    float ground = 0;     // the height the supporting feet stand on, from the clip's own contact plateau
    float own = 0;        // flat foot speed (signed, units/s)
    float swingLow = 0;   // lowest height of a swinging foot above that ground (signed: negative is under the ground)
    std::string error;
};

// The ground is where the feet stand: the height most pictures share among those that move the way a standing foot moves. A foot
// stands moving against the body's travel and swings moving with it; the travel is the clip's gesture (+1 forward, -1 backward),
// never read from the heights, so a foot that dwells or swings under the ground cannot be taken for the support however long it
// stays there. Taken from the samples and not from their minimum: a foot that swings under the ground stays under it.
struct Plateau {
    float height = 0;
    size_t count = 0;
};
inline Plateau plateauOf(const std::vector<float>& heights, float band) {
    Plateau best;
    for (float c : heights) {
        size_t count = 0;
        float sum = 0;
        for (float h : heights) if (std::abs(h - c) <= band) { ++count; sum += h; }
        const float mean = sum / static_cast<float>(count);
        if (count > best.count || (count == best.count && mean < best.height)) best = {mean, count};
    }
    return best;
}

inline SourceFeet measureSourceFeet(const std::vector<FootSample> feet[2], float dt, float flat, int travel) {
    SourceFeet r;
    if (feet[0].size() < 3 || feet[0].size() != feet[1].size() || !(dt > 0)) { r.error = "no feet samples"; return r; }
    if (travel == 0) { r.error = "no direction of travel"; return r; }
    const size_t n = feet[0].size();
    const auto back = [&](int side, size_t i) { return -(feet[side][(i + 1) % n].z - feet[side][i].z) / dt; };
    const bool supportBack = travel > 0;   // the body goes +z: the standing foot moves back (-z) against it
    std::vector<float> heights;
    for (int side = 0; side < 2; ++side)
        for (size_t i = 0; i < n; ++i) if (back(side, i) != 0 && (back(side, i) > 0) == supportBack) heights.push_back(feet[side][i].h);
    const Plateau support = plateauOf(heights, flat / 6);
    if (support.count == 0) { r.error = "no supporting foot in the clip"; return r; }
    r.ground = support.height;
    const auto height = [&](int side, size_t i) { return feet[side][i].h - r.ground; };
    const auto onGround = [&](int side, size_t i) { return std::abs(height(side, i)) <= flat; };
    std::vector<float> speeds;
    for (int side = 0; side < 2; ++side)
        for (size_t i = 0; i < n; ++i)
            if (onGround(side, i) && onGround(side, (i + 1) % n) && (back(side, i) > 0) == supportBack && back(side, i) != 0)
                speeds.push_back(back(side, i));
    if (speeds.size() < 3) { r.error = "no flat foot in the clip"; return r; }
    r.own = percentile(speeds, 0.5f);
    // A swinging picture is one that does not move back with the ground: judged by its speed, whatever its height.
    float low = 1e30f;
    for (int side = 0; side < 2; ++side)
        for (size_t i = 0; i < n; ++i) {
            const bool swinging = !onGround(side, i) && (r.own >= 0 ? back(side, i) < 0.5f * r.own : back(side, i) > 0.5f * r.own);
            if (swinging) low = std::min(low, height(side, i));
        }
    if (low > 1e29f) { r.error = "no swinging foot in the clip"; return r; }
    r.swingLow = low;
    return r;
}

// ---- the drawn feet: the standing sole points against the ground -----------------------------------------------------------------
struct Contacts {
    double slipFlat = -1, slipPush = -1;   // -1: no such contact was observed
    double low = 0, high = 0;              // lowest standing sole height of the window (min, max over the pictures)
    bool standing = false;
    int touchdowns = 0;                    // a foot that was up and stands again; the first plant of a window is not one
    std::vector<std::string> errors;
};

// Pic needs .z (body travel), .frame.sole[2] (x, y, z per point, y the height) and is read through at(pic, side, i) -> P2.
// requireFlat: a walk sets the whole sole down, so flat contact must have been observed; a run never does, so its push-off
// contact must have been observed instead.
template <class Pic, class At>
Contacts trackContacts(const std::vector<Pic>& pics, size_t k0, size_t k1, float dt, float flat, float nearLimit, float metre,
                       bool requireFlat, At at) {
    struct Track { bool on = false; P2 start; };
    Contacts m;
    std::vector<Track> tracks[2];
    bool up[2] = {false, false};   // the foot showed no standing point since it last stood
    m.low = 1e30; m.high = -1e30;
    for (size_t k = k0 + 1; k <= k1; ++k) {
        const auto &a = pics[k - 1], &b = pics[k];
        for (int side = 0; side < 2; ++side) {
            const size_t n = b.frame.sole[side].size() / 3;
            if (n == 0 || a.frame.sole[side].size() != b.frame.sole[side].size()) { m.errors.push_back("no sole points"); m.low = m.high = 0; return m; }
            tracks[side].resize(n);
            float lowest = 1e30f, highest = -1e30f;
            bool any = false;
            std::vector<bool> stands(n);
            const float vb = (b.z - a.z) / dt;
            for (size_t i = 0; i < n; ++i) {
                const float ha = a.frame.sole[side][3 * i + 1], hb = b.frame.sole[side][3 * i + 1];
                lowest = std::min(lowest, hb); highest = std::max(highest, hb);
                const float back = -(b.frame.sole[side][3 * i + 2] - a.frame.sole[side][3 * i + 2]) / dt;
                bool st;
                if (std::abs(vb) > 0.1f * metre) st = back / vb >= 0.5f && back / vb <= 1.5f;
                else st = length(at(b, side, i) - at(a, side, i)) / dt <= 0.3f * metre;
                stands[i] = st && ha <= nearLimit && hb <= nearLimit;
                any = any || stands[i];
            }
            if (any && up[side]) ++m.touchdowns;
            up[side] = !any;
            const bool isFlat = highest <= flat;
            for (size_t i = 0; i < n; ++i) {
                auto& tr = tracks[side][i];
                if (!stands[i]) { tr.on = false; continue; }
                if (!tr.on) { tr.on = true; tr.start = at(a, side, i); }
                const double d = length(at(b, side, i) - tr.start);
                double& slip = isFlat ? m.slipFlat : m.slipPush;
                slip = std::max(slip, d);
            }
            if (any) { m.standing = true; m.low = std::min<double>(m.low, lowest); m.high = std::max<double>(m.high, lowest); }
        }
    }
    if (!m.standing) { m.errors.push_back("no standing sole found"); m.low = m.high = 0; return m; }
    if (requireFlat && m.slipFlat < 0) m.errors.push_back("no flat-foot contact observed");
    if (!requireFlat && m.slipFlat < 0 && m.slipPush < 0) m.errors.push_back("no foot contact observed");
    return m;
}

// ---- no false pass: a number without a standing sample, a step without a touchdown ------------------------------------------------
// A walk, run, start or reverse sets a foot down again; a turn or a stand may rest on both feet throughout.
inline bool movementTouchesDown(const std::string& movement) {
    return movement == "walk" || movement == "run" || movement == "start" || movement == "reverse";
}
struct ContactRow {
    std::string name;
    double slipFlat = -1, slipPush = -1;   // -1: no such contact was observed
    bool soleReported = false;             // a sole height was printed for the row
    bool standing = false;
    int touchdowns = 0;
};
// One line per fault; empty = every row measured something. A slip of 0 is a number: contact with no slip passes.
inline std::vector<std::string> requireContact(const std::vector<ContactRow>& rows) {
    std::vector<std::string> faults;
    for (const auto& r : rows) {
        const bool numbers = r.slipFlat >= 0 || r.slipPush >= 0 || r.soleReported;
        if (numbers && !r.standing) faults.push_back(r.name + ": slip or sole number without a standing sample");
        if (movementTouchesDown(r.name) && r.touchdowns <= 0) faults.push_back(r.name + ": no touchdown");
    }
    return faults;
}

}  // namespace mc2check
