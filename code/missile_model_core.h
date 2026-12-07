// Missile salvo presentation core: which stock mech-lab model flies for which launcher, how its mesh is cut out of that model,
// and where each rocket of a salvo is. Pure and render-only: nothing here touches simulation state.
// WHY: a salvo is ONE WeaponBolt (damage scales by rocket count); the player-visible rockets are derived from the bolt's id,
// path and rocket count so replays and determinism are untouched and no sim objects are added.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include "../mclib/math/glm_config.h"

namespace mc2::missile_model {

enum class Kind : int8_t { None = -1, Lrm, ClanLrm, SwarmLrm, Srm, Streak, ClanStreak, Thunderbolt, Count };

// Stock model for a launcher: the stock shipped mech-lab component .ase, cut by connected component (ids ordered by face count,
// ties by first appearance; -1 terminated, empty = the whole model), scaled so the rocket length matches the bolt's length intent.
struct ModelDesc { const char* componentName; const char* aseBase; const char* texBase; std::array<int, 4> components; float scale; };
inline constexpr ModelDesc kModels[] = {
    {"LRM5 Rack",              "mcl_mc_lrmrack",           "mcl_mc_lrmrack",           {-1, -1, -1, -1},  2.0f},
    {"Clan LRM5 Rack",         "mcl_mc_clanlrmrack",       "mcl_mc_clanlrmrack",       {-1, -1, -1, -1}, 2.0f},
    {"Swarm LRM5 Rack",        "mcl_mc_swarmlrmrack",      "mcl_mc_swarmlrmrack",      {-1, -1, -1, -1}, 2.0f},
    {"SRM2 Pack",              "mcl_mc_srmpack",           "mcl_mc_srmpack",           {-1, -1, -1, -1}, 1.9f},
    {"Streak SRM2 Pack",       "mcl_mc_streaksrmpack",     "mcl_mc_streaksrmpack",     {-1, -1, -1, -1}, 1.9f},
    {"Clan Streak SRM2 Pack",  "mcl_mc_clanstreaksrmpack", "mcl_mc_clanstreaksrmpack", {-1, -1, -1, -1}, 1.9f},
    {"Thunderbolt Missile",    "mcl_mc_thunderboltmissile","mcl_mc_thunderboltmissile",{-1, -1, -1, -1}, 1.0f},
};
static_assert(sizeof(kModels) / sizeof(kModels[0]) == static_cast<size_t>(Kind::Count));

inline bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}
// Launcher family from the data name (compbas.csv column 3, not localised): stock names map exactly, mod racks (LRM10/20, MRM,
// SRM6, Clan variants) reuse the nearest stock model. Unknown names stay on the classic look.
inline std::string lowerNoSpace(std::string_view name) {
    std::string s;
    for (char c : name) if (c != ' ') s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
inline Kind kindForComponentName(std::string_view name) {
    const std::string s = lowerNoSpace(name);
    const auto has = [&](const char* w) { return s.find(w) != std::string::npos; };
    const bool clan = s.rfind("clan", 0) == 0;
    if (has("thunder")) return Kind::Thunderbolt;
    if (has("swarm")) return Kind::SwarmLrm;
    if (has("lrm") || has("mrm")) return clan ? Kind::ClanLrm : Kind::Lrm;
    if (has("streak")) return clan ? Kind::ClanStreak : Kind::Streak;
    if (has("srm")) return Kind::Srm;
    return Kind::None;
}
// Real rack size shown per salvo: the number in the name (LRM10 -> 10), else the canon default for the family.
inline int rocketCountForName(std::string_view name) {
    const std::string s = lowerNoSpace(name);
    for (size_t i = 0; i < s.size(); ++i)
        if (std::isdigit(static_cast<unsigned char>(s[i]))) {
            int v = 0;
            for (; i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) && v < 1000; ++i) v = v * 10 + (s[i] - '0');
            return std::clamp(v, 1, 20);
        }
    const auto has = [&](const char* w) { return s.find(w) != std::string::npos; };
    if (has("thunder")) return 1;
    if (has("mrm")) return 10;
    if (has("lrm")) return 5;
    return 2;   // SRM / Streak packs
}

struct MeshVertex { glm::vec3 pos; glm::vec3 nrm; glm::vec2 uv; glm::vec3 albedo{1.0f}; };
// Triangle soup, three vertices per face, centred on the rocket, nose along -X (the authored axis), scaled to world units.
struct Mesh { std::vector<MeshVertex> tris; float length = 0.0f; float diameter = 0.0f; };

// Parses the first mesh of a 3ds-max ASE and keeps the faces of the listed connected components (vertices welded by position).
inline Mesh buildMesh(std::string_view ase, const std::array<int, 4>& wanted, float scale) {
    std::vector<glm::vec3> V, N; std::vector<glm::vec3> TV; std::vector<std::array<int, 3>> F, TF;
    size_t pos = 0;
    while (pos < ase.size()) {
        size_t e = ase.find('\n', pos); if (e == std::string_view::npos) e = ase.size();
        std::string line(ase.substr(pos, e - pos)); pos = e + 1;
        const char* s = line.c_str(); while (*s == ' ' || *s == '\t') ++s;
        int i = 0, a = 0, b = 0, c = 0; float x = 0, y = 0, z = 0;
        const auto is = [&](const char* tag) { const size_t n = std::strlen(tag); return std::strncmp(s, tag, n) == 0 && std::isspace(static_cast<unsigned char>(s[n])); };
        if (is("*MESH_VERTEX")) {
            if (std::sscanf(s + 12, "%d %f %f %f", &i, &x, &y, &z) == 4) V.push_back({x, y, z});
        } else if (is("*MESH_FACE")) {
            if (std::sscanf(s + 10, "%d: A: %d B: %d C: %d", &i, &a, &b, &c) == 4) F.push_back({a, b, c});
        } else if (is("*MESH_TVERT")) {
            if (std::sscanf(s + 11, "%d %f %f %f", &i, &x, &y, &z) == 4) TV.push_back({x, y, z});
        } else if (is("*MESH_TFACE")) {
            if (std::sscanf(s + 11, "%d %d %d %d", &i, &a, &b, &c) == 4) TF.push_back({a, b, c});
        } else if (is("*MESH_VERTEXNORMAL")) {
            if (std::sscanf(s + 18, "%d %f %f %f", &i, &x, &y, &z) == 4) N.push_back({x, y, z});
        }
    }
    Mesh out;
    if (V.empty() || F.empty() || TF.size() != F.size() || N.size() != F.size() * 3) return out;
    const int nV = static_cast<int>(V.size());
    std::vector<int> rep(nV);
    {   // weld by position (millimetre grid), as the analysis that fixed the component ids did
        std::vector<std::pair<std::array<long, 3>, int>> keys; keys.reserve(nV);
        for (int v = 0; v < nV; ++v)
            keys.push_back({{std::lround(V[v].x * 1000.0f), std::lround(V[v].y * 1000.0f), std::lround(V[v].z * 1000.0f)}, v});
        std::stable_sort(keys.begin(), keys.end(), [](auto& l, auto& r) { return l.first < r.first; });
        for (size_t k = 0; k < keys.size();) {
            size_t m = k; int first = keys[k].second;
            while (m < keys.size() && keys[m].first == keys[k].first) first = std::min(first, keys[m++].second);
            for (size_t j = k; j < m; ++j) rep[keys[j].second] = first;
            k = m;
        }
    }
    std::vector<int> parent(nV); for (int i = 0; i < nV; ++i) parent[i] = i;
    auto find = [&](int a) { while (parent[a] != a) { parent[a] = parent[parent[a]]; a = parent[a]; } return a; };
    for (auto& f : F) for (int k = 0; k < 2; ++k) {
        if (f[0] < 0 || f[1] < 0 || f[2] < 0 || f[0] >= nV || f[1] >= nV || f[2] >= nV) return out;
        parent[find(rep[f[k]])] = find(rep[f[k + 1]]);
    }
    std::vector<int> rootOrder; std::vector<std::vector<int>> groups;
    for (int fi = 0; fi < static_cast<int>(F.size()); ++fi) {
        const int r = find(rep[F[fi][0]]);
        auto it = std::find(rootOrder.begin(), rootOrder.end(), r);
        size_t g = static_cast<size_t>(it - rootOrder.begin());
        if (it == rootOrder.end()) { rootOrder.push_back(r); groups.emplace_back(); }
        groups[g].push_back(fi);
    }
    std::vector<int> order(groups.size()); for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
    std::stable_sort(order.begin(), order.end(), [&](int l, int r) { return groups[l].size() > groups[r].size(); });
    std::vector<int> faces;
    if (wanted[0] < 0) { for (int fi = 0; fi < static_cast<int>(F.size()); ++fi) faces.push_back(fi); }
    else for (int w : wanted) if (w >= 0 && w < static_cast<int>(order.size())) for (int fi : groups[order[w]]) faces.push_back(fi);
    if (faces.empty()) return out;
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (int fi : faces) for (int k = 0; k < 3; ++k) { lo = glm::min(lo, V[F[fi][k]]); hi = glm::max(hi, V[F[fi][k]]); }
    const glm::vec3 centre = (lo + hi) * 0.5f;
    for (int fi : faces) for (int k = 0; k < 3; ++k) {
        const int ti = TF[fi][k];
        const glm::vec3 t = (ti >= 0 && ti < static_cast<int>(TV.size())) ? TV[ti] : glm::vec3(0.0f);
        out.tris.push_back({(V[F[fi][k]] - centre) * scale, N[fi * 3 + k], {t.x, 1.0f - t.y}});
    }
    out.length = (hi.x - lo.x) * scale;
    out.diameter = std::max(hi.y - lo.y, hi.z - lo.z) * scale;
    return out;
}

// Stock texture decoded on the CPU (top-down rows, RGB 0..1): the immediate triangle path takes vertex colours, so the 64x64 art is baked per vertex.
struct Image { int w = 0, h = 0; std::vector<glm::vec3> px; };
inline Image decodeTga(std::string_view d) {
    Image im;
    const auto* b = reinterpret_cast<const uint8_t*>(d.data());
    if (d.size() < 18) return im;
    const int idLen = b[0], cmapType = b[1], type = b[2], w = b[12] | (b[13] << 8), h = b[14] | (b[15] << 8), bpp = b[16], desc = b[17];
    if (cmapType != 0 || (type != 2 && type != 10) || (bpp != 24 && bpp != 32) || w <= 0 || h <= 0 || w > 4096 || h > 4096) return im;
    const int bytes = bpp / 8; size_t at = 18 + static_cast<size_t>(idLen);
    std::vector<uint8_t> raw(static_cast<size_t>(w) * h * bytes);
    if (type == 2) { if (d.size() < at + raw.size()) return im; std::memcpy(raw.data(), b + at, raw.size()); }
    else for (size_t o = 0; o < raw.size();) {
        if (at >= d.size()) return im;
        const int hdr = b[at++], n = (hdr & 127) + 1;
        for (int i = 0; i < n && o < raw.size(); ++i) {
            if ((hdr & 128) ? (i == 0) : true) { if (at + bytes > d.size()) return im; std::memcpy(&raw[o], b + at, bytes); at += bytes; }
            else std::memcpy(&raw[o], &raw[o - bytes], bytes);
            o += bytes;
        }
    }
    im.w = w; im.h = h; im.px.resize(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y) {
        const int srcRow = (desc & 0x20) ? y : h - 1 - y;     // bit 5 set: rows already top-down
        for (int x = 0; x < w; ++x) { const uint8_t* p = &raw[(static_cast<size_t>(srcRow) * w + x) * bytes]; im.px[static_cast<size_t>(y) * w + x] = {p[2] / 255.0f, p[1] / 255.0f, p[0] / 255.0f}; }
    }
    return im;
}
inline glm::vec3 sampleImage(const Image& im, glm::vec2 uv) {
    if (im.px.empty()) return glm::vec3(1.0f);
    const float fx = std::clamp(uv.x - std::floor(uv.x), 0.0f, 1.0f) * (im.w - 1), fy = std::clamp(uv.y - std::floor(uv.y), 0.0f, 1.0f) * (im.h - 1);
    const int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy), x1 = std::min(x0 + 1, im.w - 1), y1 = std::min(y0 + 1, im.h - 1);
    const float tx = fx - x0, ty = fy - y0;
    const auto at = [&](int x, int y) { return im.px[static_cast<size_t>(y) * im.w + x]; };
    return glm::mix(glm::mix(at(x0, y0), at(x1, y0), tx), glm::mix(at(x0, y1), at(x1, y1), tx), ty);
}
inline void bakeAlbedo(Mesh& m, const Image& im) { for (auto& v : m.tris) v.albedo = sampleImage(im, v.uv); }

// ---- salvo geometry (MC2 world: x, y ground, z up) ----
inline constexpr int kMaxRockets = 24;
inline constexpr int kMaxPuffs = 127;             // the puffs one rocket leaves in 2.1 s of flight (then a sentinel)
inline constexpr float kRippleSeconds = 0.065f;   // one rocket leaves the launcher every 65 ms (owner 2026-12-06: 40-80 ms)
inline constexpr float kSmokeSeconds = 2.0f;      // a puff is gone this long after the rocket passed it
inline constexpr float kMuzzleSeconds = 0.3f;     // a rocket's launch bloom lasts this long after it left the rack
// TEMP(missile-models-5 tuning): scale the puff radius and lifetime; the draw sets them from MC2_TMP_TRAIL.
inline float tmpRadius = 1.0f, tmpLife = 1.0f;
// Ages along a rocket's own flight (seconds) at which it leaves a smoke puff: 3.5 m apart at the nozzle, then two puff
// radii apart (a missile flies about 500 m/s), so a trail is a rope of about 75 puffs per second of flight at any range.
inline constexpr float kPuffAge[kMaxPuffs + 1] = {
    0.0000f, 0.0070f, 0.0140f, 0.0210f, 0.0280f, 0.0351f, 0.0425f, 0.0502f, 0.0580f, 0.0662f, 0.0745f, 0.0832f,
    0.0921f, 0.1012f, 0.1106f, 0.1203f, 0.1303f, 0.1405f, 0.1509f, 0.1617f, 0.1727f, 0.1839f, 0.1955f, 0.2073f,
    0.2193f, 0.2316f, 0.2442f, 0.2570f, 0.2700f, 0.2833f, 0.2969f, 0.3107f, 0.3247f, 0.3390f, 0.3534f, 0.3681f,
    0.3831f, 0.3982f, 0.4135f, 0.4291f, 0.4448f, 0.4608f, 0.4769f, 0.4932f, 0.5096f, 0.5263f, 0.5431f, 0.5601f,
    0.5772f, 0.5945f, 0.6119f, 0.6295f, 0.6472f, 0.6650f, 0.6830f, 0.7011f, 0.7193f, 0.7376f, 0.7560f, 0.7745f,
    0.7931f, 0.8118f, 0.8306f, 0.8495f, 0.8685f, 0.8876f, 0.9067f, 0.9259f, 0.9452f, 0.9646f, 0.9840f, 1.0034f,
    1.0230f, 1.0426f, 1.0622f, 1.0819f, 1.1017f, 1.1215f, 1.1413f, 1.1612f, 1.1811f, 1.2011f, 1.2211f, 1.2411f,
    1.2611f, 1.2812f, 1.3014f, 1.3215f, 1.3417f, 1.3619f, 1.3822f, 1.4024f, 1.4227f, 1.4430f, 1.4633f, 1.4837f,
    1.5040f, 1.5244f, 1.5448f, 1.5652f, 1.5857f, 1.6061f, 1.6266f, 1.6470f, 1.6675f, 1.6880f, 1.7085f, 1.7290f,
    1.7496f, 1.7701f, 1.7906f, 1.8112f, 1.8318f, 1.8523f, 1.8729f, 1.8935f, 1.9141f, 1.9347f, 1.9553f, 1.9759f,
    1.9965f, 2.0171f, 2.0378f, 2.0584f, 2.0790f, 2.0997f, 2.1203f, 1e9f
};
// Puff radius: about two rocket diameters across where it is born, four times that (LRM) two seconds later.
inline float puffRadius(float since, float diameter) {
    return diameter * (1.1f + 2.6f * (1.0f - std::exp(-since / 0.4f)));
}

struct SalvoInput {
    uint32_t seed = 0;            // bolt watch id
    glm::vec3 launch{0.0f};       // bolt sim position (launcher hard point)
    glm::vec3 target{0.0f};       // resolved aim point
    glm::vec3 current{0.0f};      // the bolt's drawn position (centre of the salvo)
    int count = 1;                // rockets in the whole salvo
    int first = 0;                // index of this bolt's first rocket (the bolts of one salvo ripple as one)
    float flight = 0.0f;          // seconds the bolt flies launch->target; 0 = every rocket leaves with it
};
// flight: the rocket's own flight seconds (later rockets fly faster so the salvo lands together); age: seconds since it left.
struct Rocket { glm::vec3 pos{0.0f}; glm::vec3 dir{1.0f, 0.0f, 0.0f}; float launched = 0.0f; float flight = 0.0f; float age = 0.0f; int index = 0; };

inline uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16; return x; }
inline float hash01(uint32_t x) { return static_cast<float>(hash32(x) & 0xFFFFFF) / 16777216.0f; }

// Flight fraction of the salvo centre along launch->target (ground distance, like missilePresentationPosition).
inline float salvoProgress(const SalvoInput& in) {
    const glm::vec2 chord(in.target.x - in.launch.x, in.target.y - in.launch.y);
    const float len = glm::length(chord);
    if (len < 0.001f) return 1.0f;
    return std::clamp(glm::length(glm::vec2(in.current.x - in.launch.x, in.current.y - in.launch.y)) / len, 0.0f, 1.0f);
}

// Ripple fire: the bolt fraction between two rockets leaving the launcher. The last rocket still leaves with time to fly.
inline float rippleStep(const SalvoInput& in, int n) {
    if (in.flight <= 0.0f || n < 2) return 0.0f;
    return std::min(kRippleSeconds / in.flight, 0.7f / static_cast<float>(n - 1));
}

// Position of rocket i when it has flown fraction q of the chord (q < 0: not yet launched).
inline glm::vec3 rocketAt(const SalvoInput& in, int i, float q) {
    const glm::vec3 chord = in.target - in.launch;
    const float clen = std::max(glm::length(chord), 1.0f);
    const glm::vec3 d = chord / clen;
    glm::vec3 r = glm::cross(d, glm::vec3(0.0f, 0.0f, 1.0f));
    r = glm::length(r) < 1e-4f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::normalize(r);
    const glm::vec3 u = glm::cross(r, d);
    const glm::vec3 lift = in.current - (in.launch + chord * salvoProgress(in));   // the arc / visual-target correction at the centre
    const float qc = std::clamp(q, 0.0f, 1.0f);
    const float radius = std::clamp(0.03f * clen, 5.0f, 18.0f) * (0.45f + 0.55f * hash01(in.seed * 131u + i * 7u + 1u));
    const float env = std::min(1.0f, qc * 6.0f) * (1.0f - qc);          // spread out of the launcher, converge on the target
    const float ang = 6.2831853f * (static_cast<float>(i) / static_cast<float>(std::max(in.count, 1)) + hash01(in.seed * 17u));
    // A slight weave per rocket, zero at both ends: a volley's trails are not parallel ruler lines.
    const float weave = (1.6f * std::sin(7.0f * qc + 6.2831853f * hash01(in.seed * 29u + i * 13u))) * env;
    return in.launch + chord * q + lift + (r * std::cos(ang) + u * std::sin(ang)) * (radius * env) + (u * 0.6f + r * 0.8f) * weave;
}

// Fills out[] with the rockets that have left the launcher. Ripple fire is presentation only: rocket i leaves at bolt fraction
// i * step and lands with the bolt, so the salvo's last rocket arrives with the stock impact. Returns the count.
inline int salvoRockets(const SalvoInput& in, Rocket* out, int maxOut) {
    const int total = std::clamp(in.count, 1, kMaxRockets);
    const int first = std::clamp(in.first, 0, total - 1);
    const int n = std::clamp(total - first, 1, std::min(kMaxRockets, maxOut));
    const float p = salvoProgress(in);
    const float step = rippleStep(in, total);
    int w = 0;
    for (int k = 0; k < n; ++k) {
        const int i = first + k;
        const float start = step * static_cast<float>(i);
        const float q = (p - start) / std::max(1.0f - start, 1e-4f);
        if (q <= 0.0f) continue;
        Rocket& r = out[w++];
        r.pos = rocketAt(in, i, q);
        const glm::vec3 ahead = rocketAt(in, i, std::min(q + 0.004f, 1.0f)) - r.pos;
        const glm::vec3 chord = in.target - in.launch;
        const glm::vec3 d = glm::length(ahead) > 1e-3f ? ahead : chord;
        r.dir = glm::length(d) > 1e-6f ? glm::normalize(d) : glm::vec3(1.0f, 0.0f, 0.0f);
        r.launched = q;
        r.flight = in.flight * (1.0f - start);
        r.age = q * r.flight;
        r.index = i;
    }
    return w;
}
// Smoke trail without a stored history: one puff every kPuffSeconds of a rocket's own flight, born where the rocket was
// and left there. Its age (seconds since the rocket passed) sets size, fade and drift, so the trail is a pure function of the bolt.
struct Puff { glm::vec3 pos{0.0f}; glm::vec3 drift{0.0f}; float radius = 0.0f; float alpha = 0.0f; float warm = 0.0f; };

// The puffs behind a rocket of age seconds (its own flight time, plus the time since it landed): newest first, at most maxOut.
inline int trailPuffs(const SalvoInput& in, const Rocket& r, float age, float diameter, Puff* out, int maxOut) {
    if (r.flight <= 0.0f || age < 0.0f) return 0;
    const float flown = std::min(age, r.flight);
    int j = 0;
    while (kPuffAge[j + 1] <= flown) ++j;            // the newest puff already born
    int n = 0;
    for (; j >= 0 && n < maxOut; --j) {
        const float since = age - kPuffAge[j];
        if (since >= kSmokeSeconds * tmpLife) break;
        const uint32_t k = in.seed * 7919u + static_cast<uint32_t>(r.index) * 613u + static_cast<uint32_t>(j) * 31u;
        const glm::vec3 h(hash01(k), hash01(k + 104729u), hash01(k + 1299709u));
        Puff& p = out[n++];
        p.pos = rocketAt(in, r.index, kPuffAge[j] / r.flight);
        p.radius = puffRadius(since, diameter) * (0.85f + 0.3f * h.x) * tmpRadius;
        p.alpha = std::pow(1.0f - since / (kSmokeSeconds * tmpLife), 1.5f);
        p.warm = std::max(0.0f, 1.0f - since / 0.15f);
        p.drift = glm::vec3(1.0f - 2.0f * h.y, 1.0f - 2.0f * h.z, 0.55f) * since;
    }
    return n;
}

// Launch bloom: three smoke puffs around the rack mouth while the rocket is younger than kMuzzleSeconds.
inline int muzzlePuffs(const SalvoInput& in, const Rocket& r, float age, float diameter, Puff* out, int maxOut) {
    if (age < 0.0f || age >= kMuzzleSeconds) return 0;
    int n = 0;
    for (int j = 0; j < 3 && n < maxOut; ++j) {
        const uint32_t k = in.seed * 31u + static_cast<uint32_t>(r.index) * 613u + static_cast<uint32_t>(j) * 7919u;
        const glm::vec3 h(hash01(k), hash01(k + 7u), hash01(k + 13u));
        Puff& p = out[n++];
        p.pos = in.launch + glm::vec3(h.x - 0.5f, h.y - 0.5f, (h.z - 0.5f) * 0.5f) * diameter;
        p.radius = diameter * (0.9f + 4.0f * age / kMuzzleSeconds) * (0.8f + 0.4f * h.x);
        p.alpha = 1.0f - age / kMuzzleSeconds;
        p.warm = std::max(0.0f, 1.0f - age / 0.08f);
        p.drift = glm::vec3(h.y - 0.5f, h.z - 0.5f, 0.6f) * (3.0f * age) + r.dir * (6.0f * age);
    }
    return n;
}

}  // namespace mc2::missile_model
