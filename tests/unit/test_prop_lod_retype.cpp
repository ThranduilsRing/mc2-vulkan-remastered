#include "RenderCore/PropListRoute.h"
#include "RenderCore/gpu_abi/GpuStaticPropInstance.h"
#include "doctest.h"
#include <algorithm>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

// The production retype bodies are compiled verbatim from gos_static_prop_batcher_shadow.cpp (see CMakeLists).
struct PropLodMember { uint32_t farType; uint8_t tier; uint32_t shadowType; };
static std::unordered_map<uint32_t, PropLodMember> s_lodMembers;
struct PropLodGroup { bool hidden = false; };
static std::unordered_map<uint32_t, PropLodGroup> s_lodGroups;

#include "prop_lod_retype.inc"

namespace {
// Verbatim copy of the contains()+at() implementation the slice replaced; the reference.
void refFar(std::span<GpuStaticPropInstance> instances, bool resort) {
    if (s_lodMembers.empty()) return;
    bool any = false;
    for (GpuStaticPropInstance& inst : instances) {
        if (!s_lodMembers.contains(inst.typeID)) continue;
        const PropLodMember& m = s_lodMembers.at(inst.typeID);
        if (m.farType != inst.typeID) { inst.typeID = m.farType; any = true; }
    }
    if (any && resort) std::sort(instances.begin(), instances.end(), [](const GpuStaticPropInstance& a, const GpuStaticPropInstance& b) { return a.typeID < b.typeID; });
}
void refShadow(std::span<GpuStaticPropInstance> instances) {
    if (s_lodMembers.empty()) return;
    for (GpuStaticPropInstance& inst : instances)
        if (s_lodMembers.contains(inst.typeID)) inst.typeID = s_lodMembers.at(inst.typeID).shadowType;
}
int refSkips(uint32_t typeID) {
    if (!s_lodMembers.contains(typeID)) return 0;
    const PropLodMember& m = s_lodMembers.at(typeID);
    return PropList::tierSkipsFringe(m.tier) ? 1 : 0;
}

std::vector<GpuStaticPropInstance> mixed() {
    // 5 and 9 map far; 7 is its own far type (no change); 1,2,3,100 are not LOD members.
    const uint32_t ids[] = {9, 1, 5, 7, 100, 5, 2, 9, 3, 7, 5};
    std::vector<GpuStaticPropInstance> v;
    float tag = 0.f;
    for (uint32_t id : ids) { GpuStaticPropInstance i{}; i.typeID = id; i.modelMatrix[0] = tag++; v.push_back(i); }
    return v;
}
void table() {
    s_lodMembers.clear();
    s_lodMembers[5] = {50, 0, 55};
    s_lodMembers[9] = {4, 2, 44};
    s_lodMembers[7] = {7, 1, 77};
}
bool same(const std::vector<GpuStaticPropInstance>& a, const std::vector<GpuStaticPropInstance>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].typeID != b[i].typeID || a[i].modelMatrix[0] != b[i].modelMatrix[0]) return false;
    return true;
}
}

TEST_CASE("prop_lod_retype: far tier equals the contains+at reference, resort true and false") {
    table();
    for (bool resort : {false, true}) {
        auto a = mixed(), b = mixed();
        mc2_static_prop_retype_far_tier(a, resort);
        refFar(b, resort);
        CHECK(same(a, b));
    }
    auto c = mixed();
    mc2_static_prop_retype_far_tier(c, false);
    CHECK(c[0].typeID == 4);
    CHECK(c[1].typeID == 1);
    CHECK(c[2].typeID == 50);
}

TEST_CASE("prop_lod_retype: far tier without a change never resorts") {
    table();
    s_lodMembers.erase(5);
    s_lodMembers.erase(9);
    std::vector<GpuStaticPropInstance> a = mixed(), b = mixed();
    mc2_static_prop_retype_far_tier(a, true);
    refFar(b, true);
    CHECK(same(a, b));
    CHECK(a[0].typeID == 9);
}

TEST_CASE("prop_lod_retype: shadow tier equals the reference") {
    table();
    auto a = mixed(), b = mixed();
    mc2_static_prop_retype_shadow_tier(a);
    refShadow(b);
    CHECK(same(a, b));
    CHECK(a[2].typeID == 55);
}

TEST_CASE("prop_lod_retype: lod_skips_late equals the reference, missing types give 0") {
    table();
    for (uint32_t t : {0u, 1u, 5u, 7u, 9u, 100u})
        CHECK(mc2_static_prop_lod_skips_late(t) == refSkips(t));
    CHECK(mc2_static_prop_lod_skips_late(9) == 1);
    CHECK(mc2_static_prop_lod_skips_late(5) == 0);
}

TEST_CASE("prop_lod_retype: empty table is a no-op") {
    s_lodMembers.clear();
    auto a = mixed(), b = mixed();
    mc2_static_prop_retype_far_tier(a, true);
    mc2_static_prop_retype_shadow_tier(a);
    CHECK(same(a, b));
    CHECK(mc2_static_prop_lod_skips_late(5) == 0);
}

TEST_CASE("prop_lod_retype: MC2_TREE_HIDE species leave the shadow and RT feeds, gate off keeps them") {
    table();
    s_lodGroups.clear();
    auto feed = [] { auto v = mixed(); return v; };
    auto count = [](const std::vector<GpuStaticPropInstance>& v, uint32_t t) {
        return std::count_if(v.begin(), v.end(), [t](const GpuStaticPropInstance& i) { return i.typeID == t; });
    };

    auto off = feed();
    CHECK(mc2_static_prop_drop_hidden(off, 0) == off.size());   // diagnostic gate off: nothing hidden, unchanged
    CHECK(same(off, mixed()));

    s_lodGroups[5].hidden = true;
    s_lodGroups[9] = {};   // known but visible
    auto shadow = feed();
    const size_t left = mc2_static_prop_drop_hidden(shadow, 0);
    CHECK(count(shadow, 5) == 0);
    CHECK(left == shadow.size());
    CHECK(shadow.size() == mixed().size() - 3);
    CHECK(count(shadow, 9) == 2);

    // Only the tail from `from` is filtered: instances already in the feed stay.
    auto rt = feed();
    const size_t before = rt.size();
    auto tail = feed();
    rt.insert(rt.end(), tail.begin(), tail.end());
    CHECK(mc2_static_prop_drop_hidden(rt, before) == before - 3);
    CHECK(count(rt, 5) == 3);   // the head copy kept its three
    s_lodGroups.clear();
}
