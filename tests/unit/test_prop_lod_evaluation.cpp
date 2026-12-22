#include "RenderCore/PropLodEvaluation.h"
#include "doctest.h"
#include <array>

// Trigger: PropLodEvaluation.h and gos_static_prop_batcher_mapload.cpp.
TEST_CASE("prop_lod_evaluation: valid and failed immutable chains evaluate once per map") {
    for (bool valid : {false, true}) {
        PropLodEvaluation memo;
        const std::array<uint32_t, 2> base{1, 2};
        int groups = 0, errors = 0;
        auto evaluate = [&] {
            if (memo.containsAll(base)) return;
            memo.remember(base, true);
            if (valid) ++groups; else ++errors;
        };
        evaluate(); evaluate();
        CHECK(groups == (valid ? 1 : 0));
        CHECK(errors == (valid ? 0 : 1));
        memo.clear(); evaluate();
        CHECK(groups == (valid ? 2 : 0));
        CHECK(errors == (valid ? 0 : 2));
    }
}
TEST_CASE("prop_lod_evaluation: unresolved base or target remains retryable") {
    PropLodEvaluation memo;
    const std::array<uint32_t, 2> pending{1, UINT32_MAX}, base{1, 2}, target{3, 4};
    memo.remember(pending, true);
    CHECK_FALSE(memo.containsAll(pending));
    memo.remember(base, PropLodEvaluation::resolved(pending));
    CHECK_FALSE(memo.containsAll(base));
    memo.remember(base, PropLodEvaluation::resolved(target));
    CHECK(memo.containsAll(base));
    CHECK_FALSE(memo.containsAll(target));
}

// The production publish function is compiled verbatim from gos_static_prop_batcher_mapload.cpp (see CMakeLists).
#include <algorithm>
#include <unordered_map>
namespace publish_lod {
inline constexpr int kMaxPropLods = 5;
struct PropLodGroup { uint32_t target[kMaxPropLods]; float dist[kMaxPropLods]; int count; bool tree; bool hidden = false; };
struct PropLodMember { uint32_t farType; uint8_t tier; uint32_t shadowType; };
std::unordered_map<uint32_t, PropLodGroup> s_lodGroups;
std::unordered_map<uint32_t, unsigned> s_lodTargetUses;
std::unordered_map<uint32_t, PropLodMember> s_lodMembers;
#include "prop_lod_publish.inc"
PropLodGroup chain(std::initializer_list<uint32_t> targets) {
    PropLodGroup g{}; g.tree = true; g.count = static_cast<int>(targets.size());
    int k = 0;
    for (uint32_t t : targets) { g.target[k] = t; g.dist[k] = static_cast<float>(k * 100); ++k; }
    return g;
}
}
TEST_CASE("prop_lod_registration_retry_extends_partial_chain") {
    using namespace publish_lod;
    s_lodGroups.clear(); s_lodTargetUses.clear(); s_lodMembers.clear();
    publishLodGroup(1, chain({1, 2}), true);
    CHECK(s_lodGroups.at(1).count == 2);
    publishLodGroup(1, chain({1, 2, 3}), true);   // LOD2 resolved on retry
    REQUIRE(s_lodGroups.at(1).count == 3);
    CHECK(s_lodGroups.at(1).target[0] == 1);
    CHECK(s_lodGroups.at(1).target[1] == 2);
    CHECK(s_lodGroups.at(1).target[2] == 3);
    for (uint32_t t : {1u, 2u, 3u}) CHECK(s_lodTargetUses.at(t) == 1);
    CHECK(s_lodMembers.at(1).farType == 3);
    CHECK(s_lodMembers.at(3).tier == 2);
    publishLodGroup(1, chain({1, 2, 3}), true);   // a third registration changes nothing
    CHECK(s_lodGroups.at(1).count == 3);
    for (uint32_t t : {1u, 2u, 3u}) CHECK(s_lodTargetUses.at(t) == 1);
    CHECK(s_lodMembers.size() == 3);
}
