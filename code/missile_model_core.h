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

enum class Kind : int8_t { None = -1, Lrm, ClanLrm, SwarmLrm, Srm, Streak, ClanStreak, Thunderbolt, Arrow, Count };

// Stock model for a launcher: the stock shipped mech-lab component .ase, cut by connected component (ids ordered by face count,
// ties by first appearance; -1 terminated, empty = the whole model), scaled so the rocket length matches the bolt's length intent.
struct ModelDesc { const char* componentName; const char* aseBase; const char* texBase; std::array<int, 4> components; float scale; };
inline constexpr ModelDesc kModels[] = {
    {"LRM5 Rack",              "mcl_mc_lrmrack",           "mcl_mc_lrmrack",           {-1, -1, -1, -1},  2.0f},
    {"Clan LRM5 Rack",         "mcl_mc_clanlrmrack",       "mcl_mc_clanlrmrack",       {-1, -1, -1, -1}, 2.0f},
    {"Swarm LRM5 Rack",        "mcl_mc_swarmlrmrack",      "mcl_mc_swarmlrmrack",      {-1, -1, -1, -1}, 2.0f},
    {"SRM2 Pack",              "mcl_mc_srmpack",           "mcl_mc_srmpack",           {-1, -1, -1, -1}, 2.0f},
    {"Streak SRM2 Pack",       "mcl_mc_streaksrmpack",     "mcl_mc_streaksrmpack",     {-1, -1, -1, -1}, 2.4f},
    {"Clan Streak SRM2 Pack",  "mcl_mc_clanstreaksrmpack", "mcl_mc_clanstreaksrmpack", {-1, -1, -1, -1}, 2.4f},
    {"Thunderbolt Missile",    "mcl_mc_thunderboltmissile","mcl_mc_thunderboltmissile",{-1, -1, -1, -1}, 1.5f},
    {"Arrow IV",               "mcl_mc_thunderboltmissile","mcl_mc_thunderboltmissile",{-1, -1, -1, -1}, 2.2f},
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
    const auto has = [&](std::string_view w) { return s.find(w) != std::string::npos; };
    // Clan stock names start "Clan "; the short mod names start "C " ("C SR Missile/6", "C ST-SR Missile/6").
    const bool clan = s.rfind("clan", 0) == 0 || (name.size() > 1 && (name[0] == 'C' || name[0] == 'c') && name[1] == ' ');
    if (has("arrow") || has("artillery")) return Kind::Arrow;
    if (has("thunder")) return Kind::Thunderbolt;
    if (has("swarm")) return Kind::SwarmLrm;
    if (has("lrm") || has("mrm")) return clan ? Kind::ClanLrm : Kind::Lrm;
    if (has("streak") || has("st-sr")) return clan ? Kind::ClanStreak : Kind::Streak;
    if (has("srm")) return Kind::Srm;
    return Kind::None;
}
// Real rack size shown per salvo: the number in the name (LRM10 -> 10), else the canon default for the family.
// The launcher family for a weapon of MISSILE form: every missile weapon gets a model. A name this table does not know flies as
// an SRM pack; only an anti-missile defence (it shoots missiles down, it is not one) keeps the classic look.
inline Kind kindForMissileWeapon(std::string_view name) {
    const Kind k = kindForComponentName(name);
    if (k != Kind::None) return k;
    const std::string s = lowerNoSpace(name);
    if (s.find("anti") != std::string::npos || s.find("ams") != std::string::npos) return Kind::None;
    return Kind::Srm;
}
inline int rocketCountForName(std::string_view name) {
    const std::string s = lowerNoSpace(name);
    for (size_t i = 0; i < s.size(); ++i)
        if (std::isdigit(static_cast<unsigned char>(s[i]))) {
            int v = 0;
            for (; i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) && v < 1000; ++i) v = v * 10 + (s[i] - '0');
            return std::clamp(v, 1, 20);
        }
    const auto has = [&](std::string_view w) { return s.find(w) != std::string::npos; };
    if (has("thunder") || has("arrow") || has("artillery")) return 1;
    if (has("mrm")) return 10;
    if (has("lrm")) return 5;
    return 2;   // SRM / Streak packs
}
// Rocket models one bolt of a salvo draws (MECHS-FX-09). splitSalvo launches rocketCountForName bolts per pull, so one per
// bolt is the true count; the legacy look drew the rack size on every bolt (min(rack^2, kMaxRockets) per salvo).
inline int rocketsPerBolt(std::string_view name, bool perBolt) { return perBolt ? 1 : rocketCountForName(name); }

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
        const auto is = [&](std::string_view tag) { return std::strncmp(s, tag.data(), tag.size()) == 0 && std::isspace(static_cast<unsigned char>(s[tag.size()])); };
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
        struct WeldKey { std::array<long, 3> pos; int vert; };
        std::vector<WeldKey> keys; keys.reserve(nV);
        for (int v = 0; v < nV; ++v)
            keys.push_back({{std::lround(V[v].x * 1000.0f), std::lround(V[v].y * 1000.0f), std::lround(V[v].z * 1000.0f)}, v});
        std::stable_sort(keys.begin(), keys.end(), [](const WeldKey& l, const WeldKey& r) { return l.pos < r.pos; });
        for (size_t k = 0; k < keys.size();) {
            size_t m = k; int first = keys[k].vert;
            while (m < keys.size() && keys[m].pos == keys[k].pos) first = std::min(first, keys[m++].vert);
            for (size_t j = k; j < m; ++j) rep[keys[j].vert] = first;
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
    out.diameter = std::min(hi.y - lo.y, hi.z - lo.z) * scale;   // the body: a Thunderbolt's fins span far wider than its tube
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
    const int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy), x1 = std::clamp(x0 + 1, 0, im.w - 1), y1 = std::clamp(y0 + 1, 0, im.h - 1);
    const float tx = fx - x0, ty = fy - y0;
    const auto at = [&](int x, int y) { return im.px[static_cast<size_t>(y) * im.w + x]; };
    return glm::mix(glm::mix(at(x0, y0), at(x1, y0), tx), glm::mix(at(x0, y1), at(x1, y1), tx), ty);
}
inline void bakeAlbedo(Mesh& m, const Image& im) { for (auto& v : m.tris) v.albedo = sampleImage(im, v.uv); }

// ---- salvo geometry (MC2 world: x, y ground, z up) ----
inline constexpr int kMaxRockets = 24;
inline constexpr int kMaxPuffs = 189;             // the puffs one rocket leaves in 2.1 s of flight (then a sentinel)
// One rocket leaves the launcher every 30 ms, and the whole salvo is out of the rack by kRippleWindow of the flight (owner
// 2026-12-08: "the lrms need to fire faster ... they are still firing when the first are hitting"; was 65 ms and 0.7).
inline constexpr float kRippleSeconds = 0.030f;
inline constexpr float kRippleWindow = 0.40f;
inline constexpr float kSmokeSeconds = 1.5f;      // a puff is gone this long after the rocket passed it (round 6: was 2 s)
inline constexpr float kMuzzleSeconds = 0.3f;     // a rocket's launch bloom lasts this long after it left the rack
// Ages along a rocket's own flight (seconds) at which it leaves a smoke puff: every 1.25 puff radii (3 ms at the nozzle;
// a missile flies about 500 m/s), so the puffs overlap into one rope instead of a line of beads.
inline constexpr float kPuffAge[kMaxPuffs + 1] = {
    0.0000f, 0.0035f, 0.0071f, 0.0108f, 0.0145f, 0.0184f, 0.0223f, 0.0264f, 0.0305f, 0.0347f, 0.0391f, 0.0435f,
    0.0480f, 0.0527f, 0.0574f, 0.0623f, 0.0672f, 0.0723f, 0.0774f, 0.0827f, 0.0881f, 0.0936f, 0.0992f, 0.1049f,
    0.1107f, 0.1166f, 0.1227f, 0.1289f, 0.1352f, 0.1416f, 0.1481f, 0.1547f, 0.1615f, 0.1684f, 0.1754f, 0.1825f,
    0.1897f, 0.1971f, 0.2045f, 0.2121f, 0.2198f, 0.2277f, 0.2356f, 0.2437f, 0.2519f, 0.2602f, 0.2686f, 0.2771f,
    0.2858f, 0.2945f, 0.3034f, 0.3124f, 0.3215f, 0.3307f, 0.3401f, 0.3495f, 0.3590f, 0.3687f, 0.3785f, 0.3883f,
    0.3983f, 0.4084f, 0.4186f, 0.4288f, 0.4392f, 0.4497f, 0.4603f, 0.4710f, 0.4817f, 0.4926f, 0.5035f, 0.5146f,
    0.5257f, 0.5369f, 0.5482f, 0.5596f, 0.5711f, 0.5826f, 0.5943f, 0.6060f, 0.6178f, 0.6296f, 0.6416f, 0.6536f,
    0.6657f, 0.6778f, 0.6900f, 0.7023f, 0.7147f, 0.7271f, 0.7395f, 0.7521f, 0.7647f, 0.7773f, 0.7900f, 0.8028f,
    0.8156f, 0.8285f, 0.8414f, 0.8544f, 0.8674f, 0.8805f, 0.8936f, 0.9068f, 0.9200f, 0.9332f, 0.9465f, 0.9598f,
    0.9732f, 0.9866f, 1.0001f, 1.0136f, 1.0271f, 1.0406f, 1.0542f, 1.0679f, 1.0815f, 1.0952f, 1.1089f, 1.1227f,
    1.1364f, 1.1502f, 1.1641f, 1.1779f, 1.1918f, 1.2057f, 1.2196f, 1.2336f, 1.2476f, 1.2616f, 1.2756f, 1.2896f,
    1.3037f, 1.3178f, 1.3319f, 1.3460f, 1.3601f, 1.3743f, 1.3885f, 1.4027f, 1.4169f, 1.4311f, 1.4453f, 1.4596f,
    1.4738f, 1.4881f, 1.5024f, 1.5167f, 1.5310f, 1.5453f, 1.5597f, 1.5740f, 1.5884f, 1.6028f, 1.6171f, 1.6315f,
    1.6459f, 1.6603f, 1.6748f, 1.6892f, 1.7036f, 1.7181f, 1.7325f, 1.7470f, 1.7615f, 1.7759f, 1.7904f, 1.8049f,
    1.8194f, 1.8339f, 1.8484f, 1.8629f, 1.8775f, 1.8920f, 1.9065f, 1.9211f, 1.9356f, 1.9502f, 1.9647f, 1.9793f,
    1.9938f, 2.0084f, 2.0230f, 2.0375f, 2.0521f, 2.0667f, 2.0813f, 2.0959f, 2.1105f, 1e9f
};
// Birth age of puff j: the table, then the last spacing, so a flight longer than the table still leaves a trail.
inline float puffAgeAt(int j) { return j < kMaxPuffs ? kPuffAge[j] : kPuffAge[kMaxPuffs - 1] + 0.0146f * static_cast<float>(j - (kMaxPuffs - 1)); }
// Per-class presentation: trail length, trail width (times the rocket body diameter) and extra lingering.
struct Style { float smokeSeconds; float trailWidth; };
inline constexpr Style kStyles[] = {
    {kSmokeSeconds, 1.00f},          // Lrm: the accepted look (rounds 5 and 6)
    {kSmokeSeconds, 1.00f},          // ClanLrm
    {kSmokeSeconds, 1.00f},          // SwarmLrm
    {1.05f, 1.10f},                  // Srm: short range, slightly fatter, shorter trail
    {1.05f, 1.10f},                  // Streak
    {1.05f, 1.10f},                  // ClanStreak
    {2.00f, 1.35f},                  // Thunderbolt: one large missile, heavier trail
    {2.40f, 1.60f},                  // Arrow: one large artillery missile, the heaviest trail
};
static_assert(sizeof(kStyles) / sizeof(kStyles[0]) == static_cast<size_t>(Kind::Count));
inline const Style& styleFor(Kind k) { return kStyles[std::clamp(static_cast<int>(k), 0, static_cast<int>(Kind::Count) - 1)]; }

// Puff radius: two rocket diameters across where it is born, eight across (LRM) two seconds later.
inline constexpr float kPuffGrowth = 3.2f;   // the stock look; the player's trail option picks a slimmer one (trailLook)
inline float puffRadius(float since, float diameter, float growth = kPuffGrowth) {
    return diameter * (1.0f + growth * (1.0f - std::exp(-since / 0.45f)));
}

// Player options (RenderOptions MissileTrail / MissileArc). Trail: how wide the smoke grows, how long it lasts and how wide the
// salvo fans out. Arc: how high the salvo lofts. Index 0 is the look the owner had on 2026-12-08.
struct TrailLook { float growth; float smokeScale; float fan; };
inline constexpr TrailLook kTrailLooks[] = {{kPuffGrowth, 1.0f, 1.0f}, {1.3f, 0.75f, 0.55f}, {0.6f, 0.55f, 0.3f}};
inline const TrailLook& trailLook(int option) { return kTrailLooks[std::clamp(option, 0, 2)]; }
// How a launcher family flies (visual only; the sim's hit time and point are fixed): the arc's apex as a fraction of the launch->aim
// distance (clamped in world units), the part of the flight spent boosting off the rail, and the sideways launch scatter that the
// guidance then steers out. SRMs stay flat and direct; arcOption 1 lofts the LRM family.
struct FlightStyle { float apexFrac, apexMin, apexMax, boost, fan; };
inline FlightStyle flightFor(int kind, int arcOption) {
    switch (kind) {
        case static_cast<int>(Kind::Srm): case static_cast<int>(Kind::Streak): case static_cast<int>(Kind::ClanStreak):
            return {0.02f, 1.5f, 6.0f, 0.07f, 0.6f};
        case static_cast<int>(Kind::Thunderbolt): case static_cast<int>(Kind::Arrow):
            return {0.08f, 6.0f, 40.0f, 0.15f, 0.0f};
        default:
            return arcOption > 0 ? FlightStyle{0.17f, 10.0f, 90.0f, 0.12f, 1.0f} : FlightStyle{0.05f, 4.0f, 20.0f, 0.12f, 1.0f};
    }
}

struct SalvoInput {
    uint32_t seed = 0;            // bolt watch id
    glm::vec3 launch{0.0f};       // where the salvo left the launcher (fixed at launch)
    glm::vec3 aim{0.0f};          // the sim's aim point, locked at launch: the straight chord every rocket is flown along
    glm::vec3 target{0.0f};       // the live hit point on the target: the guidance steers the last of the flight onto it
    glm::vec3 current{0.0f};      // the bolt's sim position: only its progress along the chord is read (the visual path lands with it)
    int count = 1;                // rockets in the whole salvo
    int firstRocket = 0;          // index of this bolt's first rocket (the bolts of one salvo ripple as one)
    int ownCount = 0;             // > 0: this bolt draws only that many rockets from firstRocket (one bolt = one rocket); 0 = the rest of the salvo
    float extraProgress = 0.0f;   // flight fraction added to the bolt's progress: a rocket finishing its path after its bolt hit
    float flight = 0.0f;          // seconds the bolt flies launch->target; 0 = every rocket leaves with it
    float fan = 1.0f;             // scale of the sideways launch scatter (flight style x trail option)
    float apex = 0.0f;            // height of the arc's top over the chord, world units
    float boost = 0.0f;           // fraction of the flight spent accelerating off the rail
};
// flight: the rocket's own flight seconds (later rockets fly faster so the salvo lands together); age: seconds since it left.
struct Rocket { glm::vec3 pos{0.0f}; glm::vec3 dir{1.0f, 0.0f, 0.0f}; float launched = 0.0f; float flight = 0.0f; float age = 0.0f; int index = 0; };

inline uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16; return x; }
inline float hash01(uint32_t x) { return static_cast<float>(hash32(x) & 0xFFFFFF) / 16777216.0f; }

// Flight fraction of the salvo centre along launch->target (ground distance, like missilePresentationPosition).
inline float salvoProgress(const SalvoInput& in) {
    const glm::vec2 chord(in.aim.x - in.launch.x, in.aim.y - in.launch.y);
    const float len = glm::length(chord);
    if (len < 0.001f) return 1.0f;
    return std::clamp(glm::length(glm::vec2(in.current.x - in.launch.x, in.current.y - in.launch.y)) / len + in.extraProgress, 0.0f, 1.0f);
}

// Ripple fire: the bolt fraction between two rockets leaving the launcher. The last rocket still leaves with time to fly.
inline float rippleStep(const SalvoInput& in, int n) {
    if (in.flight <= 0.0f || n < 2) return 0.0f;
    return std::min(kRippleSeconds / in.flight, kRippleWindow / static_cast<float>(n - 1));
}

// Distance flown along the path (0..1) after the fraction tau (0..1) of the flight time: the rocket leaves the rail at 30 % of its
// cruise speed and accelerates over the first `boost` of the flight, then cruises. It still arrives at tau = 1, so the sim's impact
// time is untouched.
inline float boostWarp(float tau, float boost) {
    const float tb = std::clamp(boost, 0.0f, 0.5f);
    if (tb <= 1e-4f) return tau;
    const float vc = 1.0f / (1.0f - 0.35f * tb);
    return tau < tb ? vc * (0.3f * tau + 0.35f * tau * tau / tb) : vc * (tau - 0.35f * tb);
}

// Position of rocket i when it has flown fraction q of its flight time (q < 0: not yet launched). Visual only. Every rocket starts
// at the launcher and ends on the live hit point, along the sim's locked chord: it climbs out on a launch arc, leaves the rail at a
// small angle off the chord (per-rocket scatter), and the guidance curves it back onto the target (the scatter decays as
// s (1 - s)^2, so the path turns toward the target and arrives head-on); the last of the flight also steers onto the live hit point.
inline glm::vec3 rocketAt(const SalvoInput& in, int i, float q) {
    const glm::vec3 chord = in.aim - in.launch;
    const float clen = std::max(glm::length(chord), 1.0f);
    const glm::vec3 d = chord / clen;
    glm::vec3 r = glm::cross(d, glm::vec3(0.0f, 0.0f, 1.0f));
    r = glm::length(r) < 1e-4f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::normalize(r);
    const glm::vec3 u = glm::cross(r, d);
    const float tau = std::clamp(q, 0.0f, 1.0f);
    const float s = boostWarp(tau, in.boost);
    const float radius = std::clamp(0.03f * clen, 5.0f, 18.0f) * (0.45f + 0.55f * hash01(in.seed * 131u + i * 7u + 1u)) * in.fan;
    const float bulge = 6.75f * s * (1.0f - s) * (1.0f - s);              // 1 at a third of the way, 0 at both ends
    const float ang = 6.2831853f * (static_cast<float>(i) / static_cast<float>(std::max(in.count, 1)) + hash01(in.seed * 17u));
    // A faint weave so a volley's trails are not parallel ruler lines (was 1.6, which read as the missiles "moving around").
    const float weave = 0.3f * std::sin(7.0f * tau + 6.2831853f * hash01(in.seed * 29u + i * 13u)) * bulge * in.fan;
    const glm::vec3 arc(0.0f, 0.0f, 4.0f * in.apex * s * (1.0f - s));
    const glm::vec3 steer = (in.target - in.aim) * (s * s * s);
    return in.launch + chord * s + arc + steer + (r * std::cos(ang) + u * std::sin(ang)) * (radius * bulge) + (u * 0.6f + r * 0.8f) * weave;
}

// Fills out[] with the rockets that have left the launcher. Ripple fire is presentation only: rocket i leaves at bolt fraction
// i * step and lands with the bolt, so the salvo's last rocket arrives with the stock impact. Returns the count.
inline int salvoRockets(const SalvoInput& in, Rocket* out, int maxOut) {
    const int total = std::clamp(in.count, 1, kMaxRockets);
    const int first = std::clamp(in.firstRocket, 0, total - 1);
    const int span = total - first;
    const int want = in.ownCount > 0 ? in.ownCount : span;   // one bolt = ownCount rockets, else the rest of the salvo
    const int n = std::clamp(want, 1, std::min(span, std::min(kMaxRockets, maxOut)));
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
        const glm::vec3 chord = in.aim - in.launch;
        const glm::vec3 d = glm::length(ahead) > 1e-3f ? ahead : chord;
        r.dir = glm::length(d) > 1e-6f ? glm::normalize(d) : glm::vec3(1.0f, 0.0f, 0.0f);
        r.launched = q;
        r.flight = in.flight * (1.0f - start);
        r.age = q * r.flight;
        r.index = i;
    }
    return w;
}
// Smoke trail without a stored history: one puff per entry of kPuffAge along a rocket's own flight, born where the rocket
// was and left there. Its age (seconds since the rocket passed) sets size, fade and drift, so the trail is a pure function of the bolt.
struct Puff { glm::vec3 pos{0.0f}; glm::vec3 drift{0.0f}; float radius = 0.0f; float alpha = 0.0f; float warm = 0.0f; uint32_t id = 0u; };

// The puffs behind a rocket of age seconds (its own flight time, plus the time since it landed): newest first, every
// stride-th of them, at most maxOut. out == nullptr only counts them (the draw's budget pass: no puff is built).
inline int trailPuffs(const SalvoInput& in, const Rocket& r, float age, float diameter, int stride, Puff* out, int maxOut, float smoke = kSmokeSeconds, float growth = kPuffGrowth) {
    if (r.flight <= 0.0f || age < 0.0f) return 0;
    const float flown = std::min(age, r.flight);
    int j = 0;
    while (puffAgeAt(j + 1) <= flown) ++j;            // the newest puff already born
    int n = 0;
    for (; j >= 0 && n < maxOut; j -= stride) {
        const float since = age - puffAgeAt(j);
        if (since >= smoke) break;
        if (!out) { ++n; continue; }
        const uint32_t k = in.seed * 7919u + static_cast<uint32_t>(r.index) * 613u + static_cast<uint32_t>(j) * 31u;
        const uint32_t g = in.seed * 7919u + static_cast<uint32_t>(r.index) * 613u + static_cast<uint32_t>(j / 5) * 131u;   // five puffs in a row billow together
        const glm::vec3 h(hash01(k), hash01(g + 104729u), hash01(g + 1299709u));
        Puff& p = out[n++];
        p.pos = rocketAt(in, r.index, puffAgeAt(j) / r.flight);
        p.radius = puffRadius(since, diameter, growth) * (0.8f + 0.4f * hash01(g)) * (0.92f + 0.16f * h.x);
        p.alpha = std::pow(1.0f - since / smoke, 1.5f);
        // Lit warm only in the flare's reach: under ripple fire every point of the path is passed again every 65 ms, so a
        // longer warm zone paints the whole trail orange.
        p.warm = std::max(0.0f, 1.0f - since / 0.03f);
        p.id = k;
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
        p.id = k;
        p.drift = glm::vec3(h.y - 0.5f, h.z - 0.5f, 0.6f) * (3.0f * age) + r.dir * (6.0f * age);
    }
    return n;
}

}  // namespace mc2::missile_model
