// SHADERIZE-00 (draft): the GPU salvo decomposition (code/missile_salvo_gpu.h, mirrored by shaders/vulkan/salvo_expand.comp.slang)
// reproduces missile_model_core.h's loops and drawPacket's draw order BIT-EXACT on the CPU, and the expected outputs a GPU
// readback must match within the parity bound are pinned here.
#include "doctest.h"
#include "missile_salvo_gpu.h"

#include <cstring>
#include <string>

namespace mm = mc2::missile_model;
namespace mg = mc2::missile_model::gpu;

namespace {

struct Fixture { const char* name; mm::Kind kind; int rack; int bolts; int boltIndex; float progress; float diameter; int trailOpt; int arcOpt; };
// SRM2/SRM6/Streak/LRM5/10/20/Arrow, early (part of the salvo still in the rack), mid and late flight, every trail and arc option.
constexpr Fixture kFixtures[] = {
    {"srm2",        mm::Kind::Srm,    2,  1, 0, 0.35f, 0.30f, 0, 0},
    {"srm6",        mm::Kind::Srm,    6,  1, 0, 0.70f, 0.30f, 1, 0},
    {"streak2x3",   mm::Kind::Streak, 2,  3, 1, 0.50f, 0.36f, 0, 0},
    {"lrm5_early",  mm::Kind::Lrm,    5,  1, 0, 0.04f, 0.28f, 0, 0},
    {"lrm10_arc",   mm::Kind::Lrm,    10, 1, 0, 0.55f, 0.28f, 0, 1},
    {"lrm20_slim",  mm::Kind::Lrm,    20, 1, 0, 0.90f, 0.28f, 2, 1},
    {"lrm5x4",      mm::Kind::Lrm,    5,  4, 2, 0.60f, 0.28f, 0, 0},
    {"arrow",       mm::Kind::Arrow,  1,  1, 0, 0.45f, 0.60f, 0, 0},
};

mm::SalvoInput makeInput(const Fixture& f, uint32_t seed) {
    mm::SalvoInput in;
    in.seed = seed;
    in.launch = {120.0f, -340.0f, 18.0f};
    in.aim = {120.0f + 410.0f, -340.0f + 260.0f, 9.0f};
    in.target = in.aim + glm::vec3(3.0f, -2.0f, 1.5f);
    in.current = in.launch + (in.aim - in.launch) * f.progress;
    const mm::TrailLook& look = mm::trailLook(f.trailOpt);
    const mm::FlightStyle fs = mm::flightFor(static_cast<int>(f.kind), f.arcOpt);
    in.apex = std::clamp(fs.apexFrac * glm::length(in.aim - in.launch), fs.apexMin, fs.apexMax);
    in.boost = fs.boost;
    in.fan = fs.fan * look.fan;
    in.count = std::min(std::min(f.bolts, mm::kMaxRockets) * f.rack, mm::kMaxRockets);
    in.firstRocket = std::min(f.boltIndex * f.rack, in.count - 1);
    in.flight = glm::length(in.aim - in.launch) / 500.0f;
    return in;
}

mg::SalvoGpuStyle makeStyle(const Fixture& f, uint32_t perRocket) {
    const mm::TrailLook& look = mm::trailLook(f.trailOpt);
    const mm::Style& style = mm::styleFor(f.kind);
    mg::SalvoGpuStyle st{};
    st.diameter = f.diameter;
    st.trailD = f.diameter * style.trailWidth;
    st.smoke = style.smokeSeconds * mg::kSmokeLifeScale * look.smokeScale;
    st.growth = look.growth;
    st.landed = 0.0f;
    st.perRocket = perRocket;
    return st;
}

bool same(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }
bool same(const glm::vec3& a, const float* b) { return same(a.x, b[0]) && same(a.y, b[1]) && same(a.z, b[2]); }
bool same(const glm::vec3& a, const glm::vec3& b) { return same(a.x, b.x) && same(a.y, b.y) && same(a.z, b.z); }
bool same(const mm::Puff& a, const mm::Puff& b) {
    return same(a.pos, b.pos) && same(a.drift, b.drift) && same(a.radius, b.radius) && same(a.alpha, b.alpha) && same(a.warm, b.warm) && a.id == b.id;
}

// drawPacket's puff list for one rocket (weaponbolt_render.cpp:547-557), in draw order, with each puff's widen.
std::vector<std::pair<mm::Puff, float>> cpuPuffs(const mm::SalvoInput& in, const mm::Rocket& r, const mg::SalvoGpuStyle& st) {
    mm::Puff puffs[3 + mm::kMaxPuffs];
    const int m = st.landed != 0.0f ? 0 : mm::muzzlePuffs(in, r, r.age, st.trailD, puffs, 3);
    const float age = r.age + st.landed;
    int t = mm::trailPuffs(in, r, age, st.trailD, 1, nullptr, mm::kMaxPuffs, st.smoke, st.growth);
    const int per = static_cast<int>(st.perRocket);
    const int stride = std::max((t + per - 1) / per, 1);
    t = mm::trailPuffs(in, r, age, st.trailD, stride, puffs + m, mm::kMaxPuffs, st.smoke, st.growth);
    const float widen = 1.0f + 0.5f * static_cast<float>(stride - 1);
    std::vector<std::pair<mm::Puff, float>> out;
    for (int k = m + t - 1; k >= m; --k) out.push_back({puffs[k], widen});
    for (int k = 0; k < m; ++k) out.push_back({puffs[k], 1.0f});
    return out;
}

}  // namespace

TEST_CASE("salvo gpu: hash32/hash01 match the integer reference (the shader port must equal these bit for bit)") {
    // lowbias32 constants 0x7feb352d / 0x846ca68b; the values are from the core and pin it against an accidental edit.
    CHECK(mm::hash32(0u) == 0u);
    // Goldens from an independent 32-bit integer evaluation of the same five steps (Python, 12-17).
    CHECK(mm::hash32(1u) == 0x688990c0u);
    CHECK(mm::hash32(0xdeadbeefu) == 0xe628c683u);
    // hash01 is exact: a 24-bit integer over 2^24.
    for (uint32_t x : {0u, 1u, 7919u, 104729u, 1299709u, 0xffffffffu})
        CHECK(mm::hash01(x) == static_cast<float>(mm::hash32(x) & 0xFFFFFFu) / 16777216.0f);
}

TEST_CASE("salvo gpu: SalvoGpuInput packs SalvoInput into 64 bytes without losing a rocket") {
    for (const Fixture& f : kFixtures) {
        const std::string name = f.name;
        CAPTURE(name);
        const mm::SalvoInput in = makeInput(f, 4242u);
        const mg::SalvoGpuInput g = mg::pack(in);
        CHECK(same(g.progress, mm::salvoProgress(in)));
        const mm::SalvoInput back = mg::unpack(g);
        CHECK(back.count == std::clamp(in.count, 1, mm::kMaxRockets));
        CHECK(back.firstRocket == in.firstRocket);
        CHECK(same(back.launch, in.launch)); CHECK(same(back.aim, in.aim)); CHECK(same(back.target, in.target));
    }
}

TEST_CASE("salvo gpu: one thread per rocket equals salvoRockets bit for bit, launched rockets are a prefix") {
    for (const Fixture& f : kFixtures)
        for (uint32_t seed : {1u, 977u, 65537u, 0x9e3779b9u}) {
            const std::string name = f.name;
        CAPTURE(name);
            CAPTURE(seed);
            const mm::SalvoInput in = makeInput(f, seed);
            const mg::SalvoGpuInput g = mg::pack(in);
            const mg::SalvoGpuStyle st = makeStyle(f, 250u);
            mm::Rocket rockets[mm::kMaxRockets];
            const int n = mm::salvoRockets(in, rockets, mm::kMaxRockets);
            CHECK(n == mg::launchedRockets(g));
            for (int k = 0; k < mm::kMaxRockets; ++k) {
                const mg::RocketSlot r = mg::rocketSlot(g, st, k);
                REQUIRE((r.valid != 0u) == (k < n));
                if (!r.valid) continue;
                CHECK(same(rockets[k].pos, r.pos));
                CHECK(same(rockets[k].dir, r.dir));
                CHECK(same(rockets[k].launched, r.launched));
                CHECK(same(rockets[k].flight, r.flight));
                CHECK(same(rockets[k].age, r.age));
                CHECK(rockets[k].index == r.index);
            }
        }
}

TEST_CASE("salvo gpu: one thread per puff slot reproduces drawPacket's puffs, order and widening bit for bit") {
    for (const Fixture& f : kFixtures)
        for (uint32_t perRocket : {6u, 40u, 250u, 6000u}) {   // 6 and 40 force stride > 1 (the budget path)
            const std::string name = f.name;
        CAPTURE(name);
            CAPTURE(perRocket);
            const mm::SalvoInput in = makeInput(f, 31337u);
            const mg::SalvoGpuInput g = mg::pack(in);
            const mg::SalvoGpuStyle st = makeStyle(f, perRocket);
            mm::Rocket rockets[mm::kMaxRockets];
            const int n = mm::salvoRockets(in, rockets, mm::kMaxRockets);
            for (int k = 0; k < n; ++k) {
                const auto want = cpuPuffs(in, rockets[k], st);
                const mg::RocketSlot r = mg::rocketSlot(g, st, k);
                std::vector<std::pair<mm::Puff, float>> got;
                for (int s = 0; s < mg::kSlotsPerRocket; ++s) {
                    mm::Puff p;
                    if (mg::puffSlot(g, st, r, s, p)) {
                        REQUIRE(static_cast<int>(got.size()) == s);   // live slots are a prefix: degenerate tail only
                        got.push_back({p, mg::puffWiden(r, s)});
                    }
                }
                REQUIRE(got.size() == want.size());
                for (size_t i = 0; i < got.size(); ++i) {
                    CAPTURE(i);
                    CHECK(same(got[i].first, want[i].first));
                    CHECK(same(got[i].second, want[i].second));
                }
            }
        }
}

TEST_CASE("salvo gpu: puff disc keeps the CPU rules (rim alpha 0, ground float, faint puffs dropped)") {
    mm::Puff p;
    p.pos = {0.0f, 0.0f, 1.0f}; p.drift = {0.3f, -0.2f, 0.4f}; p.radius = 2.0f; p.alpha = 0.8f; p.warm = 0.5f; p.id = 123457u;
    mg::DiscVertex v[mg::kDiscVerts];
    const glm::vec3 cam(40.0f, -60.0f, 35.0f), key = glm::normalize(glm::vec3(0.3f, 0.4f, 0.8f));
    REQUIRE(mg::puffDisc(p, 1.0f, 0.0f, cam, key, v));
    CHECK(v[0].pos.z >= 0.55f * 2.0f);                       // floats above the ground
    for (int s = 1; s < mg::kDiscVerts; ++s) CHECK(v[s].col.a == 0.0f);
    CHECK(v[0].col.a > 0.0f);
    CHECK(v[0].uv.x == 4.0f * static_cast<float>(p.id & 63u));
    p.alpha = 0.01f;   // 0.38 * 0.01 < 0.004: the CPU draws nothing, the shader writes a degenerate disc
    CHECK_FALSE(mg::puffDisc(p, 1.0f, 0.0f, cam, key, v));
    p.alpha = 0.8f;    // centre a full radius under the terrain: faded out
    CHECK_FALSE(mg::puffDisc(p, 1.0f, 50.0f, cam, key, v));
}

TEST_CASE("salvo gpu: expected outputs for the GPU readback parity harness") {
    // The implementing lane reads back salvo_expand's RocketSlot/puff buffers for these fixtures (ground = 0, i.e. land == nullptr)
    // and compares them with rocketSlot()/puffSlot() at run time; the counts below are exact, positions match within 1e-3 world units.
    struct Expect { int rockets; int puffs; };
    constexpr Expect kExpect[] = {{2, 105}, {6, 474}, {4, 234}, {2, 19}, {10, 608}, {20, 1528}, {10, 499}, {1, 64}};   // seed 31337, perRocket 250
    static_assert(std::size(kExpect) == std::size(kFixtures));
    for (size_t i = 0; i < std::size(kFixtures); ++i) {
        const Fixture& f = kFixtures[i];
        const std::string name = f.name;
        CAPTURE(name);
        const mg::SalvoGpuInput g = mg::pack(makeInput(f, 31337u));
        const mg::SalvoGpuStyle st = makeStyle(f, 250u);
        int rockets = 0, puffs = 0;
        for (int k = 0; k < mm::kMaxRockets; ++k) {
            const mg::RocketSlot r = mg::rocketSlot(g, st, k);
            if (!r.valid) continue;
            ++rockets;
            puffs += r.trail + r.muzzle;
        }
        MESSAGE(f.name << " rockets=" << rockets << " puffs=" << puffs);
        CHECK(rockets == kExpect[i].rockets);
        CHECK(puffs == kExpect[i].puffs);
    }
}

TEST_CASE("salvo gpu: newestPuff (bounded, closed form past the table) equals the CPU's unbounded loop") {
    for (int step = 0; step <= 4000; ++step) {   // 0 .. 8 s: well past the 2.1 s table into the linear tail
        const float flown = 0.002f * static_cast<float>(step);
        int j = 0;
        while (mm::puffAgeAt(j + 1) <= flown) ++j;
        CAPTURE(flown);
        CHECK(mg::newestPuff(flown) == j);
    }
}
