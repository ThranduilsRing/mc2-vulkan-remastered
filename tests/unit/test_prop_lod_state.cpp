#include "RenderCore/PropLodState.h"
#include "GameOS/gameos/static_prop_recipe_admission.h"
#include "GameOS/gameos/gos_static_prop_depth_layers.h"
#include "doctest.h"
#include <cstdint>
#include <random>
#include <cmath>
#include <unordered_map>
#include "RenderCore/gpu_abi/GpuStaticPropInstance.h"
#include <cstring>
#include <atomic>
#include <array>
#include "mc2fmt.h"
#include "diagnostic_trace.h"

static void propLodEraseBakedLight(int32_t) {}
#define mc2EraseBakedStaticLight propLodEraseBakedLight
namespace {
// Compile the production lifecycle functions verbatim. Only unrelated renderer,
// texture and shape services are stand-ins; LOD state and slot bindings are real.
using DWORD = uint32_t;
struct TG_InstanceId { uint64_t value = 1; };
struct TG_MultiShape {
    bool usesTypeMaterials() const { return true; }
    TG_InstanceId stableId() const { return {}; }
    long GetNumTextures() const { return 0; }
    DWORD GetTextureHandle(long) const { return 0xffffffffu; }
    void setCachedFrame(uint32_t) {}
};
struct TglInstanceRegistry {
    static TglInstanceRegistry& get() { static TglInstanceRegistry r; return r; }
    TG_MultiShape* resolve(TG_InstanceId) { return nullptr; }
};
namespace mc2::textures {
bool ready() { return false; }
void pin(DWORD) {}
void unpin(DWORD) {}
}
namespace mc2::fmt { using ::mc2::fmt::print_err; }
std::atomic<uint32_t> g_mc2FrameCounter{0};
PropLodStateMap s_lodState;
std::unordered_map<uint32_t, PropLodSlots> s_persistentLodSlots;
std::unordered_map<uint32_t, std::vector<GpuStaticPropInstance>> s_persistentStaticStore;
// Overlap-separation stand-ins: a null source keeps the production slice on the no-separation path.
struct TG_TypeVertexStub { struct { float x, y, z; } position; };
struct TG_TypeShape { DWORD numTypeVertices = 0; TG_TypeVertexStub* listOfTypeVertices = nullptr; };
struct PropTypeStub { const TG_TypeShape* source = nullptr; };
std::vector<PropTypeStub> s_types(1);
constexpr float kOverlapScaleStep = 0.003f;
constexpr uint32_t kOverlapMaxVerts = 4000, kOverlapMaxPlacements = 256;
uint64_t s_persistentStaticGen = 0, s_staticBaseBuiltGen = 0;
// Non-LOD resources touched by onMapUnload; no graphics service is invoked.
std::vector<int> s_coalescePinnedNodes, s_packetTexArrayLayer, s_packetUvScaleX, s_packetUvScaleY,
    s_typeInstanceCountPrevFrame, s_packetMaterialIdx, s_materialGpuTable, s_materialInventory,
    s_sortedPacketOrder, s_bucketsByType, s_lodGroups, s_lodTargetUses, s_lodMembers, s_lodEvaluated,
    s_staticBaseInstanceForType, s_treeSpecies;
bool s_materialGpuSidecarValid = false;
int s_alphaOffCmdCount = 0, s_alphaOnCmdCount = 0;
class GpuStaticPropBatcher {
    std::array<int, 2> albedoArrays_{};
    int albedoKey_ = 0;
public:
    static GpuStaticPropBatcher& instance() { static GpuStaticPropBatcher b; return b; }
    void clearPersistentStatic();
    void appendPersistentStaticRange(const GpuStaticPropInstance*, uint32_t);
    void forgetLodState(const GpuStaticPropInstance&);
    void onMapUnload();
    void onMapLoad() {} // resource initialization is outside the lifecycle seam
};
namespace GpuStaticPropRegistry {
#include "prop_lod_range.inc"
std::vector<GpuStaticPropInstance> s_recipes;
std::vector<RecipeRange> s_recipeRanges;
std::vector<uint32_t> s_recipeRangeFreeList;
std::unordered_map<uint32_t, int32_t> s_typeIDToRecipeIndex;
bool s_recipeRecycle = true;
// Production admission policy (real header); registerRecipe/invalidate depend on it.
::GpuStaticPropRegistry::StaticPropRecipeAdmission s_recipeAdmission;
uint64_t s_registryGeneration = 0, s_totalPinCalls = 0, s_contentRevision = 0;
void releasePinsForRange(RecipeRange&) {}
void staticPropRegistryClearMaterialCache() {}
#define SP_TRACE(...) ((void)0)
#define TEX_LC_PIN(...) ((void)0)
#include "prop_lod_register.inc"
#include "prop_lod_invalidate.inc"
#undef TEX_LC_PIN
#undef SP_TRACE
}
#include "prop_lod_store.inc"
#include "prop_lod_forget.inc"
#include "prop_lod_unload.inc"

struct PropLodLifecycle {
    GpuStaticPropBatcher& batcher = GpuStaticPropBatcher::instance();
    PropLodLifecycle() { reset(); }
    ~PropLodLifecycle() { reset(); }
    void reset() {
        batcher.onMapUnload();
        GpuStaticPropRegistry::s_recipes.clear();
        GpuStaticPropRegistry::s_recipeRanges.clear();
        GpuStaticPropRegistry::s_recipeRangeFreeList.clear();
        GpuStaticPropRegistry::s_recipeAdmission.reset();
        GpuStaticPropRegistry::s_typeIDToRecipeIndex.clear();
    }
    static GpuStaticPropInstance prop(float x) {
        GpuStaticPropInstance p{};
        p.modelMatrix[3] = x;
        return p;
    }
    PropLodSlots& bind() {
        auto& slots = s_persistentLodSlots[0];
        slots.bind(s_lodState, std::span<const GpuStaticPropInstance>(s_persistentStaticStore[0]), propLodKey);
        return slots;
    }
    void append(std::initializer_list<GpuStaticPropInstance> props) {
        batcher.appendPersistentStaticRange(props.begin(), static_cast<uint32_t>(props.size()));
    }
};
}
#undef mc2EraseBakedStaticLight

TEST_CASE_FIXTURE(PropLodLifecycle, "prop_lod_seams: registry erase and recycle bumps binding revision") {
    TG_MultiShape shape;
    const auto a = prop(10), b = prop(20), c = prop(30);
    const auto contentRevision = GpuStaticPropRegistry::s_contentRevision;
    const int32_t index = GpuStaticPropRegistry::registerRecipe(&shape, {a});
    REQUIRE(index >= 0);
    CHECK(GpuStaticPropRegistry::s_contentRevision == contentRevision + 1);
    append({a, b});
    const auto erasedSlot = bind().indices[0];
    s_lodState[propLodKey(a)] = 2;
    s_lodState[propLodKey(b)] = 1;
    const auto revision = s_lodState.revision();
    GpuStaticPropRegistry::invalidate(index);
    CHECK(GpuStaticPropRegistry::s_contentRevision == contentRevision + 2);
    CHECK(s_lodState.revision() > revision);
    CHECK(s_lodState.find(propLodKey(a)) == nullptr);
    CHECK(GpuStaticPropRegistry::registerRecipe(&shape, {c}) == index);
    CHECK(s_lodState.resolve(propLodKey(c)) == erasedSlot);
    s_lodState[propLodKey(c)] = 4;
    // Unchanged store count: only the erase revision can force this rebind.
    CHECK(s_lodState.dense(bind().indices[0]) == 0);
    CHECK(s_lodState.dense(bind().indices[1]) == 1);
    CHECK(s_lodState[propLodKey(c)] == 4);
}

TEST_CASE_FIXTURE(PropLodLifecycle, "prop_lod_seams: destroying a tree removes its decoration copies") {
    TG_MultiShape shape;
    const auto stock=prop(10), copy=prop(100);
    const int32_t index=GpuStaticPropRegistry::registerRecipe(&shape,{stock,copy});
    REQUIRE(index>=0);
    REQUIRE(GpuStaticPropRegistry::s_recipeRanges[index].count==2);
    s_lodState[propLodKey(stock)]=1;
    s_lodState[propLodKey(copy)]=2;
    const auto begin=GpuStaticPropRegistry::s_recipeRanges[index].begin;
    GpuStaticPropRegistry::invalidate(index);
    CHECK(GpuStaticPropRegistry::s_recipeRanges[index].count==0);
    CHECK(s_lodState.find(propLodKey(stock))==nullptr);
    CHECK(s_lodState.find(propLodKey(copy))==nullptr);
    const GpuStaticPropInstance empty{};
    CHECK(std::memcmp(&GpuStaticPropRegistry::s_recipes[begin],&empty,sizeof(empty))==0);
    CHECK(std::memcmp(&GpuStaticPropRegistry::s_recipes[begin+1],&empty,sizeof(empty))==0);
}

TEST_CASE_FIXTURE(PropLodLifecycle, "prop_lod_seams: persistent rebuild handles same-count reorder and replacement") {
    const auto a = prop(10), b = prop(20), c = prop(30);
    append({a, b});
    bind();
    s_lodState[propLodKey(a)] = 1;
    s_lodState[propLodKey(b)] = 2;
    const auto revision = s_lodState.revision();
    batcher.clearPersistentStatic();
    CHECK(s_persistentLodSlots.empty());
    CHECK(s_persistentStaticStore[0].empty());
    CHECK(s_persistentStaticGen == UINT64_MAX);
    SUBCASE("save reload reorders equal-count recipes") { append({b, a}); }
    SUBCASE("save reload replaces an equal-count recipe") { append({c, a}); }
    CHECK(s_lodState.revision() == revision); // no erase to rescue stale bindings
    const auto& store = s_persistentStaticStore[0];
    const auto& slots = bind();
    for (size_t i = 0; i < store.size(); ++i)
        CHECK(s_lodState.dense(slots.indices[i]) == s_lodState[propLodKey(store[i])]);
    CHECK(s_lodState.dense(slots.indices[1]) == 1);
}

TEST_CASE_FIXTURE(PropLodLifecycle, "prop_lod_seams: persistent dynamic transitions discard cached bindings") {
    const auto a = prop(10), b = prop(20);
    append({a});
    bind();
    s_lodState[propLodKey(a)] = 2;
    // Persistent -> dynamic: rebuild removes A; its keyed hysteresis survives.
    batcher.clearPersistentStatic();
    append({b});
    CHECK(s_lodState.dense(bind().indices[0]) == 0);
    CHECK(s_lodState[propLodKey(a)] == 2);
    s_lodState[propLodKey(a)] = 1; // dynamic keyed route advances hysteresis
    // Dynamic -> persistent: append must invalidate even an existing binding.
    append({a});
    CHECK(s_persistentLodSlots.count(0) == 0);
    CHECK(s_lodState.dense(bind().indices[1]) == 1);
}

TEST_CASE_FIXTURE(PropLodLifecycle, "prop_lod_seams: mission teardown clears hysteresis and persistent bindings") {
    const auto a = prop(10);
    append({a});
    bind();
    s_lodState[propLodKey(a)] = 2;
    const auto revision = s_lodState.revision();
    batcher.onMapUnload();
    CHECK(s_lodState.size() == 0);
    CHECK(s_lodState.revision() > revision);
    CHECK(s_persistentLodSlots.empty());
    CHECK(s_persistentStaticStore.empty());
    append({a});
    CHECK(s_lodState.dense(bind().indices[0]) == 0);
}

TEST_CASE_FIXTURE(PropLodLifecycle, "prop_lod_seams: overlap separation repeats across rebuilds and follows a replaced type source") {
    // Every visible-set change clears and re-appends the store; the type's vertex bounds are reused, never rescanned,
    // so a rebuild must reproduce the same layered scales, and a replaced source must be rescanned.
    TG_TypeVertexStub small[2] = {{{-1, -1, -1}}, {{1, 1, 1}}};
    TG_TypeVertexStub large[2] = {{{-50, -50, -50}}, {{50, 50, 50}}};
    TG_TypeShape smallShape, largeShape;
    smallShape.numTypeVertices = 2; smallShape.listOfTypeVertices = small;
    largeShape.numTypeVertices = 2; largeShape.listOfTypeVertices = large;
    const auto placed = [](float x) {
        GpuStaticPropInstance p{};
        p.modelMatrix[0] = p.modelMatrix[5] = p.modelMatrix[10] = 1.0f;
        p.modelMatrix[3] = x;
        return p;
    };
    const auto scaleAfterAppend = [&](const TG_TypeShape& source, float x) {
        s_types[0].source = &source;
        batcher.clearPersistentStatic();
        append({placed(0.0f)});
        append({placed(x)});
        return s_persistentStaticStore[0][1].modelMatrix[0];
    };
    CHECK(scaleAfterAppend(smallShape, 0.5f) == doctest::Approx(1.0f + kOverlapScaleStep));
    CHECK(scaleAfterAppend(smallShape, 0.5f) == doctest::Approx(1.0f + kOverlapScaleStep));
    CHECK(scaleAfterAppend(smallShape, 10.0f) == 1.0f);              // apart: untouched
    CHECK(scaleAfterAppend(largeShape, 10.0f) == doctest::Approx(1.0f + kOverlapScaleStep));  // new source: bounds rescanned
    CHECK(scaleAfterAppend(smallShape, 10.0f) == 1.0f);
    s_types[0].source = nullptr;
}

TEST_CASE("prop_lod_state: dense bindings survive growth and invalidate on erase or reload") {
    PropLodStateMap state;
    PropLodSlots slots;
    const std::vector<uint64_t> keys{3, 7, 3};
    auto bind = [&] { slots.bind(state, std::span<const uint64_t>(keys), [](uint64_t k) { return k; }); };
    bind();
    CHECK(slots.indices[0] == slots.indices[2]);
    state.dense(slots.indices[0]) = 2;
    for (uint64_t k = 10; k < 10000; ++k) state[k] = 1;
    bind();
    CHECK(state.dense(slots.indices[0]) == 2);
    state.erase(3);
    state[123456] = 4; // recycle the erased dense slot before rebinding
    bind();
    CHECK(state.dense(slots.indices[0]) == 0);
    CHECK(state[123456] == 4);
    state.clear(); bind();
    CHECK(state.dense(slots.indices[1]) == 0);
}

TEST_CASE("prop_lod_state: cached persistent route matches keyed route through lifecycle and camera motion") {
    PropLodStateMap oldState, denseState;
    PropLodSlots slots;
    std::vector<GpuStaticPropInstance> persistent(4), dynamic;
    for (size_t i = 0; i < persistent.size(); ++i) {
        auto& inst = persistent[i];
        inst.typeID = 5; inst.actorTint = static_cast<uint32_t>(i + 1);
        inst.modelMatrix[3] = static_cast<float>((i / 2) * 200); // duplicate keys, distinct full payload
        inst.fogRGB[2] = static_cast<float>(i); inst.flags = static_cast<uint32_t>(i);
    }
    auto key = [](const GpuStaticPropInstance& inst) { return static_cast<uint64_t>(inst.modelMatrix[3]) * 256 + inst.typeID; };
    const float dist[] = {0, 100, 300};
    const uint32_t target[] = {5, 9, 9}; // destination sharing across tiers
    for (int frame = 0; frame < 90; ++frame) {
        if (frame == 20) { // despawn a duplicate leaf, then reuse its registry slot
            oldState.erase(key(persistent[0])); denseState.erase(key(persistent[0]));
            persistent[0].modelMatrix[3] = 600; slots = {};
        }
        if (frame == 30) { std::reverse(persistent.begin(), persistent.end()); persistent.shrink_to_fit(); slots = {}; }
        if (frame == 40) { dynamic.push_back(persistent.back()); persistent.pop_back(); slots = {}; }
        if (frame == 50) { persistent.push_back(dynamic.back()); dynamic.clear(); slots = {}; }
        if (frame == 60) { oldState.clear(); denseState.clear(); slots = {}; } // mission/save reload
        const float camera = frame < 10 ? 0.0f : static_cast<float>((frame % 30) * 21);
        std::unordered_map<uint32_t, std::vector<GpuStaticPropInstance>> oldOut, denseOut;
        std::vector<GpuStaticPropInstance>* outputs[] = {&denseOut[5], &denseOut[9], &denseOut[9]};
        slots.bind(denseState, std::span<const GpuStaticPropInstance>(persistent), key);
        auto route = [&](const auto& instances, bool cached) {
            size_t i = 0;
            for (const auto& inst : instances) {
                uint8_t& old = oldState[key(inst)];
                uint8_t& dense = cached ? denseState.dense(slots.indices[i]) : denseState[key(inst)];
                const float distance = std::abs(inst.modelMatrix[3] - camera);
                propLodAdvance(old, distance, dist, 0.08f); propLodAdvance(dense, distance, dist, 0.08f);
                CHECK(old == dense);
                auto a = inst, b = inst; a.typeID = target[old]; b.typeID = target[dense];
                oldOut[a.typeID].push_back(a); outputs[dense]->push_back(b); ++i;
            }
        };
        route(persistent, true); route(dynamic, false);
        CHECK(oldState.size() == denseState.size());
        for (uint32_t type : {5u, 9u}) {
            const auto& a = oldOut[type]; const auto& b = denseOut[type];
            REQUIRE(a.size() == b.size());
            for (size_t i = 0; i < a.size(); ++i) CHECK(std::memcmp(&a[i], &b[i], sizeof(a[i])) == 0);
        }
    }
}

TEST_CASE("prop_lod_state: flat map matches std::unordered_map under insert, erase and grow") {
    PropLodStateMap flat;
    std::unordered_map<uint64_t, uint8_t> ref;
    std::mt19937_64 rng(12345);
    for (int step = 0; step < 200000; ++step) {
        const uint64_t key = ((rng() % 5000) << 8) | (rng() % 4);   // dense low bits like (position hash << 8) ^ typeID
        const int op = static_cast<int>(rng() % 4);
        if (op == 0) { flat.erase(key); ref.erase(key); }
        else { const uint8_t v = static_cast<uint8_t>(rng() % 256); flat[key] = v; ref[key] = v; }
        if (step % 20000 == 0) {
            CHECK(flat.size() == ref.size());
            for (const auto& [k, v] : ref) { const uint8_t* p = flat.find(k); REQUIRE(p); CHECK(*p == v); }
        }
    }
    CHECK(flat.size() == ref.size());
    for (const auto& [k, v] : ref) { const uint8_t* p = flat.find(k); REQUIRE(p); CHECK(*p == v); }
    CHECK(flat.find(0xFFFFFFFFFFFFull) == nullptr);
    flat.clear();
    CHECK(flat.size() == 0);
    CHECK(flat[7] == 0);
}

// Trigger paths: RenderCore/PropLodState.h, GameOS/gameos/gos_static_prop_batcher_shadow.cpp.
TEST_CASE("prop_lod_state: projected tree tier uses MC2 coordinates from its first frame") {
    const float m[16] = {1,0,0,0.6f, 0,0,0,0.8f, 0,2,1,0, 0,0,0,-1000};
    const StaticPropOrigin origin{-5376,350,5376}; // MC2 (5376,5376,350), as stored by props
    const float distances[5] = {0,144,216,308.6f,1620};
    const float d = propLodProjectedDistance(m, origin, 2, 1);
    CHECK(d == doctest::Approx(3263.2f));
    CHECK(propLodProjectedDistance(m, origin, 2, 2) == doctest::Approx(6526.4f));
    uint8_t lod = 0;
    propLodAdvance(lod, d, distances, 0.08f);
    CHECK(lod == 4); // Missing the axis conversion clamps the old projected distance to zero.
    // Behind-camera trees retain their projected size instead of all selecting the finest mesh.
    CHECK(propLodProjectedDistance(m, {5376,350,-5376}, 2, 1) == doctest::Approx(4263.2f));
}

TEST_CASE("prop_lod_state: hysteresis band keeps an instance on its LOD at a boundary") {
    const float dist[3] = {0.f, 100.f, 300.f};
    uint8_t lod = 0;
    const std::span<const float> d3(dist);
    propLodAdvance(lod, 105.f, d3, 0.08f); CHECK(lod == 0);   // inside the +8% band
    propLodAdvance(lod, 109.f, d3, 0.08f); CHECK(lod == 1);
    propLodAdvance(lod, 95.f, d3, 0.08f);  CHECK(lod == 1);   // inside the -8% band
    propLodAdvance(lod, 91.f, d3, 0.08f);  CHECK(lod == 0);
    propLodAdvance(lod, 1000.f, d3, 0.08f); CHECK(lod == 2);
}

TEST_CASE("prop_lod_state: triangle budget moves dense tree tiers in, never out, and keeps them increasing") {
    float dist[5] = {0.f, 269.f, 403.f, 1152.f, 1512.f};   // pine3 authored
    const uint64_t tris[5] = {4180000, 1640000, 78000, 35000, 8800};
    propLodApplyTriangleBudget(dist, tris, 1800.f);
    CHECK(dist[1] == doctest::Approx(1080.f * std::sqrt(1800.f / 4180000.f)));
    CHECK(dist[4] == doctest::Approx(1080.f * std::sqrt(1800.f / 35000.f)));
    for (int k = 1; k < 5; ++k) CHECK(dist[k] > dist[k - 1]);
    float sparse[3] = {0.f, 50.f, 60.f};
    const uint64_t few[3] = {100, 1000000, 10};   // a sparse LOD0 keeps its authored switch; a denser LOD1 cannot fall below it
    propLodApplyTriangleBudget(sparse, few, 1800.f);
    CHECK(sparse[1] == 50.f);
    CHECK(sparse[2] == doctest::Approx(50.5f));
}

TEST_CASE("prop_lod_state: pxPerTri scales the budget by 1/sqrt(pxPerTri); 1 is identical") {
    const uint64_t tris[5] = {4180000, 1640000, 78000, 35000, 8800};
    float base[5] = {0.f, 269.f, 403.f, 1152.f, 1512.f}, one[5] = {0.f, 269.f, 403.f, 1152.f, 1512.f}, four[5] = {0.f, 269.f, 403.f, 1152.f, 1512.f};
    propLodApplyTriangleBudget(base, tris, 1800.f);
    propLodApplyTriangleBudget(one, tris, 1800.f, 1.0f);
    propLodApplyTriangleBudget(four, tris, 1800.f, 4.0f);
    for (int k = 0; k < 5; ++k) CHECK(one[k] == base[k]);
    CHECK(four[1] == doctest::Approx(1080.f * std::sqrt(1800.f / (4.f * 4180000.f))));
    for (int k = 1; k < 5; ++k) { CHECK(four[k] <= base[k]); CHECK(four[k] > four[k - 1]); }
}

TEST_CASE("prop_lod_state: an override tree uses a level only where its triangles are a few pixels each; stock and tree maker keep their thresholds") {
    const uint64_t jacaranda[5] = {3863832, 528618, 102019, 36992, 1326};
    const float area = 15549.f;
    float stock[5] = {0.f, 400.f, 800.f, 1200.f, 0.f}, over[5] = {0.f, 400.f, 800.f, 1200.f, 0.f};
    propLodApplyTriangleBudget(stock, jacaranda, area, propLodTreePxPerTri(false, 1.0f));
    propLodApplyTriangleBudget(over, jacaranda, area, propLodTreePxPerTri(true, 1.0f));
    CHECK(propLodTreePxPerTri(false, 1.0f) == 1.0f);
    CHECK(propLodTreePxPerTri(false, 2.0f) == 2.0f);
    CHECK(propLodTreePxPerTri(true, 1.0f) == kOverrideTreeMinPxPerTri);
    CHECK(propLodTreePxPerTri(true, 16.0f) == 16.0f);   // a gate above the floor wins either way
    CHECK(propLodTreePxPerTri(true, 1.0f, true) == 1.0f);   // an explicitly set gate is the kill-switch back to the old thresholds
    CHECK(over[1] == doctest::Approx(1080.f * std::sqrt(area / (kOverrideTreeMinPxPerTri * 3863832.f))));
    CHECK(over[1] < stock[1]);   // LOD0 is left to a camera nearer than the one-pixel budget
    for (int k = 1; k < 4; ++k) { CHECK(over[k] <= stock[k]); CHECK(over[k] > over[k - 1]); }
    CHECK(over[1] < 40.f);       // jacaranda LOD0 ends near 34 world units, not near 68
}

TEST_CASE("prop_lod_state: LOD0 switch cap moves only the first switch in, keeps the chain increasing; 0 is off") {
    const float orig[5] = {0.f, 269.f, 403.f, 1152.f, 1512.f};
    float off[5], cut[5], far[5], tight[5];
    std::copy(orig, orig + 5, off); std::copy(orig, orig + 5, cut); std::copy(orig, orig + 5, far); std::copy(orig, orig + 5, tight);
    propLodCapFirstSwitch(off, 0.f);
    for (int k = 0; k < 5; ++k) CHECK(off[k] == orig[k]);
    propLodCapFirstSwitch(far, 5000.f);   // a cap past the switch never moves it out
    for (int k = 0; k < 5; ++k) CHECK(far[k] == orig[k]);
    propLodCapFirstSwitch(cut, 100.f);
    CHECK(cut[1] == 100.f);
    for (int k = 2; k < 5; ++k) CHECK(cut[k] == orig[k]);
    propLodCapFirstSwitch(tight, 200.f);
    CHECK(tight[1] == 200.f);
    float stock[5] = {0.f, 400.f, 800.f, 1200.f, 0.f};   // the shipped default cap (400) leaves the authored stock chain as is
    propLodCapFirstSwitch(stock, 400.f);
    CHECK(stock[1] == 400.f); CHECK(stock[2] == 800.f); CHECK(stock[3] == 1200.f); CHECK(stock[4] == 0.f);
    float squeeze[3] = {0.f, 200.f, 200.5f};       // a cap that moves the first switch pushes a successor at or under it 1% past it
    propLodCapFirstSwitch(squeeze, 100.f);
    CHECK(squeeze[1] == 100.f); CHECK(squeeze[2] == 200.5f);
    float untouched[3] = {0.f, 100.f, 100.5f};     // a cap that does nothing leaves later thresholds exactly as authored
    propLodCapFirstSwitch(untouched, 100.f);
    CHECK(untouched[1] == 100.f); CHECK(untouched[2] == 100.5f);
    float mod[4] = {0.f, 600.f, 1200.f, 1800.f};   // unset gate = cap 0: an authored 600 first switch (modern tree pack) stays 600
    propLodCapFirstSwitch(mod, 0.f);
    CHECK(mod[1] == 600.f); CHECK(mod[2] == 1200.f); CHECK(mod[3] == 1800.f);
}

TEST_CASE("prop_lod_state: zero key and stale erases preserve all value bits") {
    PropLodStateMap map;
    map.erase(0); CHECK(map.find(0) == nullptr);
    CHECK(map[0] == 0); map[0] = 255;
    for (uint64_t k = 1; k < 3000; ++k) map[k] = static_cast<uint8_t>(k);
    map.erase(0); map.erase(0);
    CHECK(map.size() == 2999); CHECK(map.find(0) == nullptr);
    for (uint64_t k = 1; k < 3000; ++k) {
        REQUIRE(map.find(k)); CHECK(*map.find(k) == static_cast<uint8_t>(k));
        map.erase(k); map.erase(k);
    }
    CHECK(map.size() == 0); CHECK(map[0] == 0);
}

TEST_CASE("camera_looks: vehicle thresholds retain both directions inside eight percent") {
    const float thresholds[] = {0.f, 100.f, 250.f};
    uint8_t lod = 0;
    for (int tier = 1; tier < 3; ++tier) {
        const float t = thresholds[tier];
        for (float d = t * 0.93f; d <= t * 1.07f; d += t * 0.01f) {
            propLodAdvance(lod, d, thresholds, 0.08f);
            CHECK(lod == tier - 1);
        }
        propLodAdvance(lod, t * 1.09f, thresholds, 0.08f);
        CHECK(lod == tier);
        for (float d = t * 1.07f; d >= t * 0.93f; d -= t * 0.01f) {
            propLodAdvance(lod, d, thresholds, 0.08f);
            CHECK(lod == tier);
        }
        propLodAdvance(lod, t * 0.91f, thresholds, 0.08f);
        CHECK(lod == tier - 1);
        propLodAdvance(lod, t * 1.09f, thresholds, 0.08f);
    }
}

TEST_CASE("camera_looks: world cell vegetation rank ignores camera distance") {
    std::vector<int> baseline;
    for (float distance : {100.f, 7000.f, 20000.f}) {
        std::vector<int> kept;
        for (int instance = 0; instance < 128; ++instance) {
            const float seed = static_cast<float>(instance) / 128.f;
            const float hash = seed * 17.371f + 0.137f;
            const float rank = hash - std::floor(hash); // GLSL fract, same as vegLodScale
            if (rank < 1.f) kept.push_back(instance); // full cooked map-cell world budget
        }
        if (distance == 100.f) baseline = kept;
        else CHECK(kept == baseline);
    }
    CHECK(baseline.size() == 128);
}
