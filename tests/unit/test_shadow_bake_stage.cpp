// PERF-03.4: the local-light shadow bake keeps its staging containers across baking frames. The production helper
// (shadow_bake_stage.h, which owns the clears) must produce exactly what the old per-call-local algorithm did, whatever the
// retained containers held before: populated/empty/many/few bakes, contact-cache hit and invalidation, sparse tile ids.
#include "doctest.h"
#include "../../GameOS/gameos/shadow_bake_stage.h"
#include "../../RenderCore/gpu_abi/GpuStaticPropInstance.h"
#include <cstring>
#include <span>
#include <vector>

using namespace mc2localshadow;

namespace {

struct Run { uint32_t typeID, firstInstance, count; };

struct Contact {
    bool picked = false;
    float pickPos[3] = {};
    uint32_t pickPacked = 0;
    float pickReach = 0.0f;
    std::vector<uint32_t> casters;
};

struct Staging {   // what one baking frame hands the upload and the draws
    std::vector<GpuStaticPropInstance> staged;
    std::vector<Run> runs[kTiles];
    std::vector<uint32_t> scratch;
};

// The old algorithm, verbatim, over fresh per-call locals. `mutate` swaps the bake ordinal -> tile association.
void referenceStage(const std::vector<GpuStaticPropInstance>& leaves, const Tile* tiles, const uint32_t* bake, uint32_t bakeCount,
                    Contact* contact, Staging& out, bool mutate = false) {
    const auto dist2 = [](const float a[3], const float b[3]) {
        const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        return dx * dx + dy * dy + dz * dz;
    };
    std::vector<GpuStaticPropInstance> staged;
    std::vector<Run> runs[kTiles];
    std::vector<uint32_t> scratch;
    for (uint32_t bi = 0; bi < bakeCount; ++bi) {
        const uint32_t tileId = mutate ? bake[bakeCount - 1 - bi] : bake[bi];
        const Tile& T = tiles[tileId];
        const std::vector<uint32_t>* picked = &scratch;
        if ((T.packedType & kContactBit) != 0) {
            auto& c = contact[tileId];
            if (!c.picked || c.pickPacked != T.packedType || std::fabs(c.pickReach - T.farDistance) > 0.5f ||
                dist2(c.pickPos, T.pos) > kCasterCacheMove * kCasterCacheMove) {
                pickTileCasters(leaves, T, c.casters, kCasterCacheMove);
                c.picked = true;
                std::copy(T.pos, T.pos + 3, c.pickPos);
                c.pickPacked = T.packedType;
                c.pickReach = T.farDistance;
            }
            picked = &c.casters;
        } else {
            pickTileCasters(leaves, T, scratch);
        }
        const std::vector<uint32_t>& pick = *picked;
        for (size_t i = 0; i < pick.size();) {
            const uint32_t tid = leaves[pick[i]].typeID;
            size_t j = i;
            while (j < pick.size() && leaves[pick[j]].typeID == tid) ++j;
            runs[bi].push_back({tid, static_cast<uint32_t>(staged.size()), static_cast<uint32_t>(j - i)});
            for (size_t k = i; k < j; ++k) staged.push_back(leaves[pick[k]]);
            i = j;
        }
    }
    out.staged = std::move(staged);
    for (uint32_t i = 0; i < kTiles; ++i) out.runs[i] = std::move(runs[i]);
}

uint32_t g_rng = 12345u;
uint32_t rnd() { g_rng = g_rng * 1664525u + 1013904223u; return g_rng >> 8; }
float rndf(float lo, float hi) { return lo + (hi - lo) * static_cast<float>(rnd() & 0xFFFF) / 65535.0f; }

std::vector<GpuStaticPropInstance> makeLeaves(uint32_t n) {
    std::vector<GpuStaticPropInstance> v(n);
    for (auto& l : v) {
        std::memset(&l, 0, sizeof(l));
        l.modelMatrix[3] = rndf(-200.0f, 200.0f);
        l.modelMatrix[7] = rndf(-200.0f, 200.0f);
        l.modelMatrix[11] = rndf(-200.0f, 200.0f);
        l.typeID = rnd() % 6;
        l.actorTint = rnd();
        l.lightDataIndex = rnd();
    }
    return v;
}

Tile makeTile(bool contact, float x, float y, float z) {
    Tile t;
    t.used = 1;
    t.pos[0] = x; t.pos[1] = y; t.pos[2] = z;
    t.packedType = 0x80808000u | (contact ? kContactBit : 0u);
    t.farDistance = 120.0f;
    t.key = 1000u + static_cast<uint64_t>(x);
    return t;
}

struct Harness {
    std::vector<GpuStaticPropInstance> leaves;
    Tile tiles[kTiles];
    Contact refContact[kTiles], prodContact[kTiles];
    // The retained containers, reused by every call.
    Staging prod;

    // One baking frame; returns false on any difference from the reference.
    bool frame(const uint32_t* bake, uint32_t bakeCount, bool mutateRef = false) {
        Staging ref;
        referenceStage(leaves, tiles, bake, bakeCount, refContact, ref, mutateRef);
        stageBakeBatch(leaves, tiles, std::span<const uint32_t>(bake, bakeCount), prodContact, prod.staged, prod.runs, prod.scratch);
        return equal(ref, prod);
    }
    static bool equal(const Staging& a, const Staging& b) {
        if (a.staged.size() != b.staged.size()) return false;
        if (a.staged.size() * sizeof(GpuStaticPropInstance) != b.staged.size() * sizeof(GpuStaticPropInstance)) return false;
        if (!a.staged.empty() && std::memcmp(a.staged.data(), b.staged.data(), a.staged.size() * sizeof(GpuStaticPropInstance)) != 0) return false;
        for (uint32_t i = 0; i < kTiles; ++i) {
            if (a.runs[i].size() != b.runs[i].size()) return false;
            for (size_t r = 0; r < a.runs[i].size(); ++r) {
                if (a.runs[i][r].typeID != b.runs[i][r].typeID || a.runs[i][r].firstInstance != b.runs[i][r].firstInstance ||
                    a.runs[i][r].count != b.runs[i][r].count)
                    return false;
            }
        }
        return true;
    }
    // Run ordinal bi must hold the casters of tile bake[bi] (static tiles: a fresh pick of that tile).
    bool association(const uint32_t* bake, uint32_t bakeCount) const {
        for (uint32_t bi = 0; bi < bakeCount; ++bi) {
            if ((tiles[bake[bi]].packedType & kContactBit) != 0) continue;
            std::vector<uint32_t> fresh;
            pickTileCasters(leaves, tiles[bake[bi]], fresh);
            size_t n = 0;
            for (const auto& r : prod.runs[bi]) n += r.count;
            if (n != fresh.size()) return false;
        }
        for (uint32_t i = bakeCount; i < kTiles; ++i)
            if (!prod.runs[i].empty()) return false;
        return true;
    }
    uint32_t pickedCount(uint32_t bi) const { size_t n = 0; for (const auto& r : prod.runs[bi]) n += r.count; return static_cast<uint32_t>(n); }
};

Harness makeHarness() {
    Harness h;
    h.leaves = makeLeaves(120);
    for (uint32_t t = 0; t < kTiles; ++t) h.tiles[t] = makeTile((t % 3) == 1, rndf(-60.0f, 60.0f), rndf(-20.0f, 20.0f), rndf(-60.0f, 60.0f));
    return h;
}

} // namespace

TEST_CASE("bake staging with retained containers equals the per-call-local algorithm across populated, empty, many and few bakes") {
    Harness h = makeHarness();
    const uint32_t many[kTiles] = {0, 1, 2, 3, 4, 5, 6, 7};
    const uint32_t sparse[3] = {6, 1, 4};     // ordinal != tile id
    const uint32_t few[1] = {5};
    const uint32_t mixed[4] = {7, 2, 1, 4};   // static (7,2,4) and contact (1,4 -> tile%3==1)
    CHECK(h.frame(many, 8));
    CHECK(h.association(many, 8));
    CHECK(h.frame(few, 1));                   // many -> few: stale runs 1..7 must be gone
    CHECK(h.association(few, 1));
    CHECK(h.frame(nullptr, 0));               // populated -> empty
    CHECK(h.prod.staged.empty());
    CHECK(h.association(nullptr, 0));
    CHECK(h.frame(sparse, 3));                // empty -> populated, sparse ids
    CHECK(h.association(sparse, 3));
    CHECK(h.frame(mixed, 4));
    CHECK(h.association(mixed, 4));
    CHECK(h.frame(many, 8));                  // few -> many
    CHECK(h.frame(nullptr, 0));
    CHECK(h.frame(many, 8));
    CHECK(h.pickedCount(0) > 0);              // the fixture does stage casters (not a vacuous pass)
}

TEST_CASE("bake staging contact cache: a hit reuses the caster list, a move or shape change re-picks, both equal the reference") {
    Harness h = makeHarness();
    const uint32_t contactTile[1] = {1};
    CHECK(h.frame(contactTile, 1));                       // first pick
    CHECK(h.frame(contactTile, 1));                       // cache hit, same bytes
    h.tiles[1].pos[0] += kCasterCacheMove * 0.5f;         // moved less than the cache move: still a hit
    CHECK(h.frame(contactTile, 1));
    h.tiles[1].pos[0] += kCasterCacheMove * 2.0f;         // past it: re-pick
    CHECK(h.frame(contactTile, 1));
    h.tiles[1].packedType ^= 0x00FF0000u;                 // packed aim change: re-pick
    CHECK(h.frame(contactTile, 1));
    h.tiles[1].farDistance += 5.0f;                       // reach change: re-pick
    CHECK(h.frame(contactTile, 1));
    CHECK(h.pickedCount(0) > 0);
    // The cache is independent of the scratch list: a static tile in the same batch must not disturb it.
    const uint32_t mixed[3] = {0, 1, 2};
    CHECK(h.frame(mixed, 3));
    CHECK(h.frame(mixed, 3));
}

TEST_CASE("bake staging replays the upload wrapper: map failure retries with the same bytes, alloc failure disables") {
    Harness h = makeHarness();
    const uint32_t bake[3] = {0, 3, 5};
    // Mirrors the live S: bytes = max(staged,1) * sizeof; alloc failure -> disabled, never stages again; map failure -> returns,
    // the next frame re-enters the bake block with the same inputs.
    bool disabled = false;
    const auto bakeBlock = [&](bool allocOk, bool mapOk, std::vector<uint8_t>& uploaded, size_t& bytes) {
        if (disabled) return false;
        Staging ref;
        referenceStage(h.leaves, h.tiles, bake, 3, h.refContact, ref);
        stageBakeBatch(h.leaves, h.tiles, std::span<const uint32_t>(bake, 3), h.prodContact, h.prod.staged, h.prod.runs, h.prod.scratch);
        CHECK(Harness::equal(ref, h.prod));
        bytes = std::max<size_t>(h.prod.staged.size(), 1) * sizeof(GpuStaticPropInstance);
        CHECK(bytes == std::max<size_t>(ref.staged.size(), 1) * sizeof(GpuStaticPropInstance));
        if (!allocOk) { disabled = true; return false; }
        if (!h.prod.staged.empty()) {
            if (!mapOk) return false;
            uploaded.assign(reinterpret_cast<const uint8_t*>(h.prod.staged.data()),
                            reinterpret_cast<const uint8_t*>(h.prod.staged.data()) + h.prod.staged.size() * sizeof(GpuStaticPropInstance));
        }
        return true;
    };
    std::vector<uint8_t> first, retry;
    size_t b1 = 0, b2 = 0;
    CHECK_FALSE(bakeBlock(true, false, first, b1));       // map failure
    CHECK(bakeBlock(true, true, retry, b2));              // retry succeeds
    CHECK(b1 == b2);
    CHECK(retry.size() == b2);
    CHECK(h.prod.staged.size() > 0);
    CHECK_FALSE(bakeBlock(false, true, first, b1));       // alloc failure -> disabled
    const size_t before = h.prod.staged.size();
    CHECK_FALSE(bakeBlock(true, true, first, b1));        // disabled: no further staging
    CHECK(h.prod.staged.size() == before);
}

TEST_CASE("bake staging compare detects a mutated reference") {
    Harness h = makeHarness();
    const uint32_t bake[3] = {0, 3, 5};
    CHECK_FALSE(h.frame(bake, 3, /*mutateRef=*/true));
}

TEST_CASE("bake staging retained capacity report") {
    Harness h = makeHarness();
    const uint32_t many[kTiles] = {0, 1, 2, 3, 4, 5, 6, 7};
    h.frame(many, 8);
    h.frame(nullptr, 0);   // clear keeps capacity
    size_t bytes = h.prod.staged.capacity() * sizeof(GpuStaticPropInstance) + h.prod.scratch.capacity() * sizeof(uint32_t);
    for (const auto& r : h.prod.runs) bytes += r.capacity() * sizeof(Run);
    MESSAGE("peak retained bake staging bytes: " << bytes);
    CHECK(h.prod.staged.empty());
    CHECK(h.prod.staged.capacity() > 0);
}
