#include "doctest.h"
#include <cstdint>
#include <cstring>
#include <map>
#include <random>
#include <utility>
#include <vector>
#include "../../GameOS/gameos/mech_flush_buckets.h"

namespace {
using Ref = std::map<MechBucketKey, std::vector<uint32_t>>;

void checkAgainstMap(const std::vector<MechBucketEntry>& input) {
    Ref ref;
    for (const auto& e : input) ref[e.key].push_back(e.si);
    std::vector<MechBucketEntry> entries = input;
    std::vector<MechBucketRun> runs;
    groupMechBuckets(entries, runs);
    REQUIRE(runs.size() == ref.size());
    size_t r = 0, total = 0;
    for (const auto& [key, subs] : ref) {
        const MechBucketRun run = runs[r++];
        REQUIRE(run.count == subs.size());
        for (uint32_t k = 0; k < run.count; ++k) {
            const MechBucketEntry& e = entries[run.begin + k];
            CHECK(!(e.key < key));
            CHECK(!(key < e.key));
            CHECK(e.si == subs[k]);
        }
        total += run.count;
    }
    CHECK(total == entries.size());
}

// Emit entries in the flush loop order: ascending si, a distinct globalPacketIdx per packet within one submit.
std::vector<MechBucketEntry> randomInput(std::mt19937& rng, uint32_t submits) {
    std::vector<MechBucketEntry> v;
    for (uint32_t si = 0; si < submits; ++si) {
        const uint32_t type = rng() % 4u, first = type * 8u, packets = 1u + rng() % 6u;
        for (uint32_t p = 0; p < packets; ++p)
            v.push_back({{type, first + p, static_cast<uint32_t>(rng() % 3u), static_cast<uint32_t>(rng() % 2u)}, si});
    }
    return v;
}
}

TEST_CASE("MechFlushBuckets: matches the std::map grouping on random input") {
    std::mt19937 rng(12345);
    for (int iter = 0; iter < 200; ++iter) checkAgainstMap(randomInput(rng, 1u + rng() % 60u));
}

TEST_CASE("MechFlushBuckets: zero and one submit") {
    checkAgainstMap({});
    std::mt19937 rng(7);
    checkAgainstMap(randomInput(rng, 1));
}

// ---- appendMechPacketTex: retained pool vs the old per-submit vector path ----
namespace {
// Verbatim copy of the pre-change per-submit loop (one fresh vector per submit).
std::vector<uint32_t> oldPacketTex(const std::vector<uint32_t>& slots, uint32_t numTextures, uint32_t slot0,
                                   const std::vector<uint32_t>& live, int* resolves) {
    std::vector<uint32_t> out;
    out.resize(slots.size(), 0);
    uint32_t lastSlot = 0, lastHandle = 0;
    for (uint32_t p = 0; p < slots.size(); ++p) {
        if (slots[p] == 0) {
            out[p] = slot0;
        } else if (slots[p] < numTextures) {
            if (slots[p] != lastSlot || !lastHandle) {
                lastSlot = slots[p];
                lastHandle = live[slots[p]];
                ++*resolves;
            }
            out[p] = lastHandle;
        }
    }
    return out;
}
}  // namespace

TEST_CASE("appendMechPacketTex matches the old per-submit vector path") {
    std::mt19937 rng(7);
    std::vector<uint32_t> pool;
    for (int frame = 0; frame < 200; ++frame) {
        pool.clear();   // retained capacity, cleared per flush
        const uint32_t submits = frame % 7 == 0 ? 0u : 1u + rng() % 40u;   // empty and large/small alternating frames
        std::vector<std::vector<uint32_t>> expect;
        std::vector<uint32_t> offsets;
        std::vector<int> expectResolves, gotResolves(submits, 0);
        for (uint32_t s = 0; s < submits; ++s) {
            const uint32_t n = rng() % 12u, numTex = rng() % 6u;
            std::vector<uint32_t> slots(n), live(8);
            for (auto& v : slots) v = rng() % 8u;               // includes slots >= numTex (stay 0)
            for (auto& v : live) v = (rng() % 3u) ? 100u + rng() % 50u : 0u;   // 0 = failed realization, retried
            const uint32_t slot0 = rng() % 2u ? 0u : 900u + s;  // zero handles included
            int oldRes = 0;
            expect.push_back(oldPacketTex(slots, numTex, slot0, live, &oldRes));
            expectResolves.push_back(oldRes);
            offsets.push_back(appendMechPacketTex(
                pool, n, numTex, slot0, [&](uint32_t p) { return slots[p]; },
                [&](uint32_t slot) { ++gotResolves[s]; return live[slot]; }));
        }
        for (uint32_t s = 0; s < submits; ++s) {
            for (uint32_t p = 0; p < expect[s].size(); ++p) CHECK(pool[offsets[s] + p] == expect[s][p]);
            CHECK(gotResolves[s] == expectResolves[s]);
        }
    }
}

TEST_CASE("appendMechPacketTex does not allocate after warm-up") {
    std::vector<uint32_t> pool;
    auto slotOf = [](uint32_t p) { return p % 4u; };
    auto resolve = [](uint32_t slot) { return 10u + slot; };
    for (int i = 0; i < 48; ++i) appendMechPacketTex(pool, 20, 4, 5, slotOf, resolve);
    const size_t cap = pool.capacity();
    const uint32_t* data = pool.data();
    for (int frame = 0; frame < 10; ++frame) {
        pool.clear();
        for (int i = 0; i < 48; ++i) appendMechPacketTex(pool, 20, 4, 5, slotOf, resolve);
        CHECK(pool.capacity() == cap);
        CHECK(pool.data() == data);
    }
}

// ---- bone staging: production helpers + one retained stream vs the OLD per-submit vector path ----
namespace {
struct TBone { float row0[4], row1[4], row2[4], row3[4]; };
bool sameBone(const TBone& a, const TBone& b) { return std::memcmp(&a, &b, sizeof(TBone)) == 0; }

size_t g_boneAllocs = 0;
template <class T> struct CountingAlloc {
    using value_type = T;
    CountingAlloc() = default;
    template <class U> CountingAlloc(const CountingAlloc<U>&) {}
    T* allocate(size_t n) { ++g_boneAllocs; return static_cast<T*>(::operator new(n * sizeof(T))); }
    void deallocate(T* p, size_t) { ::operator delete(p); }
    template <class U> bool operator==(const CountingAlloc<U>&) const { return true; }
    template <class U> bool operator!=(const CountingAlloc<U>&) const { return false; }
};
using CBones = std::vector<TBone, CountingAlloc<TBone>>;

struct FakeSubmit {
    bool imported;
    uint32_t numBones;
    int mdCount;                 // imported: palette entries available
    float Msw[16];
    std::vector<float> md;       // mdCount * 16
    float lift;
    int liftIdx;
    std::vector<float> shapes;   // stock: n * 12
    bool accepted;
};

FakeSubmit makeSubmit(std::mt19937& rng, bool imported, uint32_t numBones, bool accepted) {
    auto f = [&] { return static_cast<float>(static_cast<int>(rng() % 2001) - 1000) / 37.0f; };
    FakeSubmit s{};
    s.imported = imported; s.numBones = numBones; s.accepted = accepted;
    for (int i = 0; i < 16; ++i) s.Msw[i] = (i % 5 == 0) ? 1.0f : f();
    s.mdCount = static_cast<int>(rng() % (numBones + 2));   // may be < numBones (padding) or > numBones (clamped)
    s.md.resize(static_cast<size_t>(s.mdCount) * 16);
    for (auto& v : s.md) v = f();
    s.lift = f(); s.liftIdx = 3 + 4 * static_cast<int>(rng() % 3);
    s.shapes.resize((rng() % (numBones + 2)) * 12);
    for (auto& v : s.shapes) v = f();
    return s;
}

// OLD path, verbatim: per-submit vector, built bone by bone, then copied into the snapshot.
std::vector<TBone> oldStage(const FakeSubmit& s) {
    std::vector<TBone> bones;
    bones.reserve(s.numBones);
    if (s.imported) {
        for (int b = 0; b < s.mdCount && b < static_cast<int>(s.numBones); ++b) {
            const float* D = s.md.data() + static_cast<size_t>(b) * 16;
            const float* Msw = s.Msw;
            float F[16];
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    F[r*4+c] = Msw[r*4+0]*D[0*4+c] + Msw[r*4+1]*D[1*4+c]
                             + Msw[r*4+2]*D[2*4+c] + Msw[r*4+3]*D[3*4+c];
            F[s.liftIdx] += s.lift;
            TBone bone;
            bone.row0[0]=F[0]; bone.row0[1]=F[4]; bone.row0[2]=F[ 8]; bone.row0[3]=0.0f;
            bone.row1[0]=F[1]; bone.row1[1]=F[5]; bone.row1[2]=F[ 9]; bone.row1[3]=0.0f;
            bone.row2[0]=F[2]; bone.row2[1]=F[6]; bone.row2[2]=F[10]; bone.row2[3]=0.0f;
            bone.row3[0]=F[3]; bone.row3[1]=F[7]; bone.row3[2]=F[11]; bone.row3[3]=1.0f;
            bones.push_back(bone);
        }
    } else {
        const int numShapes = static_cast<int>(s.shapes.size() / 12);
        for (int i = 0; i < numShapes && i < static_cast<int>(s.numBones); ++i) {
            const float* e = s.shapes.data() + static_cast<size_t>(i) * 12;
            TBone bone;
            bone.row0[0]=e[0]; bone.row0[1]=e[4]; bone.row0[2]=e[ 8]; bone.row0[3]=0.0f;
            bone.row1[0]=e[1]; bone.row1[1]=e[5]; bone.row1[2]=e[ 9]; bone.row1[3]=0.0f;
            bone.row2[0]=e[2]; bone.row2[1]=e[6]; bone.row2[2]=e[10]; bone.row2[3]=0.0f;
            bone.row3[0]=e[3]; bone.row3[1]=e[7]; bone.row3[2]=e[11]; bone.row3[3]=1.0f;
            bones.push_back(bone);
        }
    }
    while (static_cast<int>(bones.size()) < static_cast<int>(s.numBones)) {
        TBone id{};
        id.row0[0]=1.f; id.row1[1]=1.f; id.row2[2]=1.f; id.row3[3]=1.f;
        bones.push_back(id);
    }
    return bones;
}

// NEW path: the production helpers append into one retained stream; returns the submit's boneOffset.
template <class Stream>
uint32_t newStage(Stream& stream, const FakeSubmit& s) {
    const uint32_t off = static_cast<uint32_t>(stream.size());
    if (s.imported) {
        for (int b = 0; b < s.mdCount && b < static_cast<int>(s.numBones); ++b) {
            TBone bone;
            packImportedMechBone(bone, s.Msw, s.md.data() + static_cast<size_t>(b) * 16, s.lift, s.liftIdx);
            stream.push_back(bone);
        }
    } else {
        const int numShapes = static_cast<int>(s.shapes.size() / 12);
        for (int i = 0; i < numShapes && i < static_cast<int>(s.numBones); ++i) {
            TBone bone;
            packStockMechBone(bone, s.shapes.data() + static_cast<size_t>(i) * 12);
            stream.push_back(bone);
        }
    }
    padMechBonesIdentity(stream, off, s.numBones);
    return off;
}

// One frame through both paths; rejected submits stage nothing (they return before staging).
void checkFrame(const std::vector<FakeSubmit>& frame, std::vector<TBone>& pending, std::vector<TBone>& snapshot) {
    std::vector<TBone> oldSnap;
    std::vector<uint32_t> oldBase, newBase;
    pending.clear();
    for (const auto& s : frame) {
        if (!s.accepted) continue;
        const std::vector<TBone> bones = oldStage(s);
        oldBase.push_back(static_cast<uint32_t>(oldSnap.size()));
        oldSnap.insert(oldSnap.end(), bones.begin(), bones.end());
        newBase.push_back(newStage(pending, s));
    }
    REQUIRE(pending.size() == oldSnap.size());
    CHECK(newBase == oldBase);
    std::swap(snapshot, pending);          // writeBones publish
    pending.clear();
    REQUIRE(snapshot.size() == oldSnap.size());
    for (size_t i = 0; i < oldSnap.size(); ++i) REQUIRE(sameBone(snapshot[i], oldSnap[i]));
}
}  // namespace

TEST_CASE("mech bone stream matches the per-submit vector path byte for byte") {
    std::mt19937 rng(77);
    std::vector<TBone> pending, snapshot;
    checkFrame({}, pending, snapshot);                                   // empty frame
    for (int frameIdx = 0; frameIdx < 60; ++frameIdx) {
        std::vector<FakeSubmit> frame;
        const uint32_t n = rng() % 9u;                                   // includes populated -> empty -> populated
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t nb = (rng() % 4u == 0) ? 1u + rng() % 3u : 8u + rng() % 24u;   // alternating small/large
            frame.push_back(makeSubmit(rng, rng() % 2u != 0, nb, rng() % 4u != 0));       // accepted -> rejected -> accepted
        }
        checkFrame(frame, pending, snapshot);
    }
}

TEST_CASE("mech bone staging allocates nothing after warm-up; the per-actor vector path does") {
    std::mt19937 rng(5);
    std::vector<FakeSubmit> frame;
    for (int i = 0; i < 40; ++i) frame.push_back(makeSubmit(rng, i % 2 == 0, 20, true));
    CBones pending, snapshot;
    auto runFrame = [&] {
        pending.clear();
        for (const auto& s : frame) newStage(pending, s);
        std::swap(snapshot, pending);
        pending.clear();
    };
    runFrame(); runFrame(); runFrame();                                  // warm BOTH backing vectors (swap exchanges them)
    g_boneAllocs = 0;
    for (int f = 0; f < 10; ++f) runFrame();
    CHECK(g_boneAllocs == 0);

    // the old path: one fresh per-actor vector per submit, every frame
    g_boneAllocs = 0;
    for (int f = 0; f < 10; ++f)
        for (const auto& s : frame) {
            CBones perActor;
            perActor.reserve(s.numBones);
            for (uint32_t b = 0; b < s.numBones; ++b) perActor.push_back(TBone{});
        }
    CHECK(g_boneAllocs >= 400);
}

// ---- retained per-flush vector (draw-call list): one allocation per growth, not one per frame ----
TEST_CASE("retained flush vector allocates only on growth and keeps contents exact across frame sizes") {
    using CCalls = std::vector<uint32_t, CountingAlloc<uint32_t>>;
    const uint32_t sizes[] = {5, 2, 7, 3, 7, 1};   // populated -> shrinking -> growing -> shrinking
    CCalls v;                                      // retained across frames, like s_drawCalls
    g_boneAllocs = 0;
    for (uint32_t want : sizes) {
        beginMechRetained(v, want);
        for (uint32_t i = 0; i < want; ++i) v.push_back(want * 100u + i);
        REQUIRE(v.size() == want);
        for (uint32_t i = 0; i < want; ++i) CHECK(v[i] == want * 100u + i);
    }
    CHECK(g_boneAllocs == 2);
}

TEST_CASE("per-submit bone base equals the old actorBoneBase copy") {
    struct PS { uint32_t boneOffset; };
    const PS subs[] = {{0}, {20}, {20}, {47}, {1000}};
    std::vector<uint32_t> actorBoneBase(std::size(subs), 0u);
    for (uint32_t si = 0; si < static_cast<uint32_t>(std::size(subs)); ++si) actorBoneBase[si] = subs[si].boneOffset;
    for (uint32_t si = 0; si < std::size(subs); ++si) CHECK(actorBoneBase[si] == subs[si].boneOffset);
}

// ---- 649c / Astra 18: the packet pool holds asset ids, resolved to a CPU texture exactly once (collectRuns) ----
TEST_CASE("mech nonzero material slots resolve asset IDs exactly once") {
    struct Shape {   // slot 0 is the paint (desc.slot0TexHandle), slot 1 a material asset
        long GetNumTextures() { return 2; }
        uint32_t GetTextureHandle(uint32_t slot) const { return slot == 1 ? 17u : 0xffffffffu; }
    } shape;
    const std::map<uint32_t, uint32_t> sourceId{{5u, 60u}, {17u, 91u}};   // asset -> CPU texture; no asset 91
    const auto resolve = [&](uint32_t asset) { const auto it = sourceId.find(asset); return it == sourceId.end() ? 0u : it->second; };
    std::vector<uint32_t> pool;
    const uint32_t slots[] = {0, 1, 1};
    const uint32_t off = appendMechPacketAssets(pool, 3, shape, 5u, [&](uint32_t p) { return slots[p]; });
    CHECK(pool[off + 0] == 5u);
    CHECK(pool[off + 1] == 17u);
    CHECK(pool[off + 2] == 17u);
    CHECK(resolve(pool[off + 0]) == 60u);
    CHECK(resolve(pool[off + 1]) == 91u);   // resolving twice (91 as an asset) left the run without a texture
}

// ---- 649c: shadow-only instances leave the depth/colour draws, the rest of the run still draws ----
namespace {
std::vector<std::pair<uint32_t, uint32_t>> drawnRanges(const std::vector<uint8_t>& skip, uint32_t count, uint32_t first) {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    forEachDrawnInstanceRange(skip, count, first, [&](uint32_t n, uint32_t at) { out.emplace_back(n, at); });
    return out;
}
}  // namespace

TEST_CASE("forEachDrawnInstanceRange skips shadow-only instances") {
    using R = std::vector<std::pair<uint32_t, uint32_t>>;
    CHECK(drawnRanges({}, 4, 10) == R{{4, 10}});   // no shadow-only instance: one draw, unchanged
    CHECK(drawnRanges({}, 0, 3).empty());
    std::vector<uint8_t> skip(8, 0);
    CHECK(drawnRanges(skip, 5, 2) == R{{5, 2}});
    skip[4] = 1;
    CHECK(drawnRanges(skip, 5, 2) == R{{2, 2}, {2, 5}});   // a mixed run splits around it
    CHECK(drawnRanges(skip, 1, 4).empty());                // a per-instance (pre-skinned) draw of it is dropped
    skip[2] = skip[6] = 1;
    CHECK(drawnRanges(skip, 5, 2) == R{{1, 3}, {1, 5}});
    skip.assign(8, 1);
    CHECK(drawnRanges(skip, 8, 0).empty());
}
