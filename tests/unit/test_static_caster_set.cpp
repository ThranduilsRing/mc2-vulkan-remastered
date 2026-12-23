// Caster lifecycle against an owned CPU recipe feed; no renderer or graphics context.
#include "doctest.h"
#include "gameos/static_caster_set.h"
#include "gameos/shadow_mover_feed.h"
#include "gameos/shadow_mover_fit.h"

#include <map>
#include <type_traits>

namespace {
std::map<int32_t, std::vector<GpuStaticPropInstance>> recipes;

struct RecipeFeed {
    RecipeFeed() { recipes.clear(); }
    ~RecipeFeed() { recipes.clear(); }
    void add(int32_t recipe, uint32_t type) {
        GpuStaticPropInstance leaf{};
        leaf.typeID = type;
        leaf.modelMatrix[0] = leaf.modelMatrix[5] = leaf.modelMatrix[10] = leaf.modelMatrix[15] = 1.0f;
        recipes[recipe] = {leaf};
    }
};

// On origin/main exercise its actual resolve/retry/drain behavior, so the regression is
// an assertion failure, not a missing-API compile failure. The fixed branch uses the owned snapshot.
template <class Set, class = void> struct SnapshotForTest {
    uint64_t hash = 0;
    std::vector<GpuStaticPropInstance> leaves;
    void capture(Set& set, uint64_t, uint64_t bakedVersion) { hash = set.resolveForBake(bakedVersion, leaves); }
    void discardIncluded(std::vector<typename Set::CasterEvent>&) const {}
};
template <class Set> struct SnapshotForTest<Set, std::void_t<typename Set::BakeSnapshot>> : Set::BakeSnapshot {};
}

namespace GpuStaticPropRegistry {
size_t getRecipeShadowLeaves(int32_t recipe, std::vector<GpuStaticPropInstance>& out) {
    const auto it = recipes.find(recipe);
    if (it == recipes.end()) return 0;
    const auto& [key, leaves] = *it;
    out.insert(out.end(), leaves.begin(), leaves.end());
    return leaves.size();
}
}

TEST_CASE("static caster set: hidden casters keep a complete drift snapshot") {
    const auto saved = RenderCore::sceneDebugView();
    struct Restore { RenderCore::SceneDebugView value; ~Restore() { RenderCore::sceneDebugView() = value; } } restore{saved};
    auto& view = RenderCore::sceneDebugView();
    view.visible = RenderCore::kSceneAllCategories & ~(RenderCore::kSceneProps | RenderCore::kSceneTrees);
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 20);
    int tree = 0, building = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&tree, 1, 1, mc2shadow::CasterKind::TerrainObject, 0, mc2shadow::kObjectClassTree});
    set.add({&building, 2, 2, mc2shadow::CasterKind::Building});
    set.endRebuild();
    std::vector<GpuStaticPropInstance> leaves;
    set.resolveForBake(0, leaves);
    CHECK(leaves.empty());
    CHECK(set.logDriftSinceLoad(0) == 0); // formerly indexed an empty snapshot and fast-failed
    set.settleLoadSnapshot();
    CHECK(set.logDriftSinceLoad(0) == 0);
    view.visible = RenderCore::kSceneAllCategories & ~RenderCore::kSceneTrees;
    set.resolveForBake(0, leaves);
    REQUIRE(leaves.size() == 1); CHECK(leaves[0].typeID == 20);
    view.visible = RenderCore::kSceneAllCategories & ~RenderCore::kSceneProps;
    set.resolveForBake(0, leaves);
    REQUIRE(leaves.size() == 1); CHECK(leaves[0].typeID == 10);
    view.visible = RenderCore::kSceneAllCategories;
    set.resolveForBake(0, leaves);
    CHECK(leaves.size() == 2);
}

TEST_CASE("static caster set: turrets never enter the bake and live poses replace their registry fallback") {
    RecipeFeed feed;
    feed.add(1,10); feed.add(2,20); feed.add(3,30);
    int turret=0,building=0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&turret,2,1,mc2shadow::CasterKind::Turret});
    set.add({&building,1,2,mc2shadow::CasterKind::Building});
    set.endRebuild();
    REQUIRE(set.entries().size()==1);
    CHECK(set.moverOwnerCount()==1);
    CHECK(set.isMoverOwner(&turret));
    CHECK_FALSE(set.isMoverOwner(&building));
    std::vector<GpuStaticPropInstance> leaves;
    const uint64_t hash=set.loadSnapshot(leaves);
    REQUIRE(leaves.size()==1); CHECK(leaves[0].typeID==20);
    CHECK(set.recipeMask()[1]==0);
    leaves.clear(); set.appendMoverLeaves(leaves);
    REQUIRE(leaves.size()==1); CHECK(leaves[0].typeID==10);
    set.ownerInvalidated(&turret,1); set.ownerRegistered(&turret,3);
    CHECK_FALSE(set.hasEvents());
    leaves.clear(); set.appendMoverLeaves(leaves);
    REQUIRE(leaves.size()==1); CHECK(leaves[0].typeID==30);
    CHECK(set.loadSnapshot(leaves)==hash);
    GpuStaticPropInstance live{}; live.typeID=40;
    mc2shadow::moverPropFeed().record(&turret,std::span(&live,1),100);
    leaves.clear(); set.appendMoverLeaves(leaves,100);
    CHECK(leaves.empty());
    mc2shadow::moverPropFeed().append(leaves,100);
    REQUIRE(leaves.size()==1); CHECK(leaves[0].typeID==40);
    set.ownerInvalidated(&turret,3);
    CHECK_FALSE(set.hasEvents());
}

TEST_CASE("static caster set: every turret leaf stays live across neighbour damage and empty frames") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 20); feed.add(3, 30);
    recipes[1].push_back(recipes[3][0]); // body and barrel, both absent from the bake
    int turret = 0, neighbour = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&turret, 1, 1, mc2shadow::CasterKind::Turret});
    set.add({&neighbour, 2, 2, mc2shadow::CasterKind::Building});
    set.endRebuild();
    set.settleLoadSnapshot();
    for (uint64_t frame = 1; frame <= 3; ++frame) {
        if (frame == 2) set.ownerInvalidated(&neighbour, 2);
        set.takeEvents();
        std::vector<GpuStaticPropInstance> baked, live;
        set.resolve(baked);
        CHECK(baked.size() == (frame == 1 ? 1 : 0));
        set.appendMoverLeaves(live, frame);
        REQUIRE(live.size() == 2);
        CHECK(live[0].typeID == 10);
        CHECK(live[1].typeID == 30);
    }
}

TEST_CASE("static caster set: editor admission preserves the load snapshot and assigns unique handles") {
    RecipeFeed feed;
    feed.add(1, 10);
    feed.add(2, 20);
    feed.add(3, 30);
    int loaded = 0, placed = 0, second = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&loaded, 41, 1});
    set.endRebuild();
    std::vector<GpuStaticPropInstance> original;
    const uint64_t key = set.loadSnapshot(original);
    set.ownerRegistered(&placed, 2);
    CHECK(set.entries().size() == 1); // runtime unknown owners stay outside the static set
    set.setAdmitNewOwners(true);
    set.ownerRegistered(&placed, 2);
    set.ownerRegistered(&second, 3);
    REQUIRE(set.entries().size() == 3);
    CHECK(set.entries()[1].gameHandle == 42);
    CHECK(set.entries()[2].gameHandle == 43);
    REQUIRE(set.hasEvents());
    const auto events = set.takeEvents();
    REQUIRE(events.size() == 2);
    CHECK(events[0].before.empty());
    REQUIRE(events[0].after.size() == 1);
    CHECK(events[0].after[0].typeID == 20);
    std::vector<GpuStaticPropInstance> snapshot;
    CHECK(set.loadSnapshot(snapshot) == key);
    REQUIRE(snapshot.size() == original.size());
    CHECK(snapshot[0].typeID == 10);
    set.logDriftSinceLoad(0); // admitted entries have no load range
}

TEST_CASE("static caster set: a removal without replacement queues its old leaves") {
    RecipeFeed feed;
    feed.add(1, 10);
    int owner = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&owner, 1, 1});
    set.endRebuild();
    set.ownerInvalidated(&owner, 1);
    REQUIRE(set.hasEvents());
    const auto events = set.takeEvents();
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].before.size() == 1);
    CHECK(events[0].before[0].typeID == 10);
    CHECK(events[0].after.empty());
    CHECK_FALSE(set.hasEvents());
}

TEST_CASE("static caster set: explicit placements admit late recipes and exclude previews") {
    RecipeFeed feed;
    int placed = 0, preview = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.endRebuild();
    set.admitOwner(&placed);
    REQUIRE(set.entries().size() == 1);
    CHECK(set.entries()[0].recipeIndex == -1);
    feed.add(1, 20);
    set.ownerRegistered(&preview, 1);
    CHECK_FALSE(set.hasEvents());
    set.ownerRegistered(&placed, 1);
    auto events = set.takeEvents();
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].after.size() == 1);
    CHECK(events[0].after[0].typeID == 20);
    set.ownerInvalidated(&placed, 1);
    events = set.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].after.empty());
    REQUIRE(events[0].before.size() == 1);
    CHECK(events[0].before[0].typeID == 20);
}

TEST_CASE("static caster set: identical registration cancels a change and map reset disables admission") {
    RecipeFeed feed;
    feed.add(1, 10);
    feed.add(2, 10);
    int owner = 0, unknown = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&owner, 1, 1});
    set.endRebuild();
    set.setAdmitNewOwners(true);
    const uint64_t delta=set.deltaVersion();
    set.ownerInvalidated(&owner, 1);
    set.ownerRegistered(&owner, 2);
    CHECK_FALSE(set.hasEvents());
    CHECK(set.deltaVersion()==delta); // cancelled registration must not rebuild the object map
    CHECK(set.recipeMask()[1] == 0);
    CHECK(set.recipeMask()[2] == 1);
    set.beginRebuild();
    set.endRebuild();
    set.ownerRegistered(&unknown, 1);
    CHECK(set.entries().empty());
    CHECK_FALSE(set.hasEvents());
}

TEST_CASE("static caster set: a settled prop re-registered with a small placement wobble stays static; a real move demotes") {
    RecipeFeed feed;
    feed.add(1, 10);
    feed.add(2, 10);
    feed.add(3, 10);
    recipes[2][0].modelMatrix[3] = 0.5f;    // wobble
    recipes[3][0].modelMatrix[3] = 40.0f;   // moved
    int owner = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&owner, 10, 1});
    set.endRebuild();
    set.settleLoadSnapshot();
    set.ownerInvalidated(&owner, 1);
    set.ownerRegistered(&owner, 2);
    CHECK_FALSE(set.hasEvents());
    CHECK(set.entries()[0].recipeIndex == 2);
    set.ownerInvalidated(&owner, 2);
    set.ownerRegistered(&owner, 3);
    REQUIRE(set.hasEvents());
    CHECK(set.takeEvents()[0].moverDemotion);
}

TEST_CASE("static caster set: pending removals follow gameplay handles") {
    RecipeFeed feed;
    feed.add(1, 30);
    feed.add(2, 10);
    int first = 0, second = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&first, 30, 1});
    set.add({&second, 10, 2});
    set.endRebuild();
    set.ownerInvalidated(&first, 1);
    set.ownerInvalidated(&second, 2);
    const auto events = set.takeEvents();
    REQUIRE(events.size() == 2);
    REQUIRE(events[0].before.size() == 1);
    REQUIRE(events[1].before.size() == 1);
    CHECK(events[0].before[0].typeID == 10);
    CHECK(events[1].before[0].typeID == 30);
}

TEST_CASE("static caster set: a second full bake uses live casters after events were drained") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 20);
    int destroyed = 0, placed = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild(); set.add({&destroyed, 1, 1}); set.endRebuild();
    std::vector<GpuStaticPropInstance> leaves;
    const auto first = set.resolveForBake(0, leaves);
    REQUIRE(leaves.size() == 1); CHECK(leaves[0].typeID == 10);
    const auto version = set.version();
    set.ownerInvalidated(&destroyed, 1);
    set.setAdmitNewOwners(true); set.ownerRegistered(&placed, 2);
    set.takeEvents();
    const auto second = set.resolveForBake(version, leaves);
    REQUIRE(leaves.size() == 1); CHECK(leaves[0].typeID == 20);
    CHECK(second != first);
    CHECK(second == set.resolve(leaves));
}

TEST_CASE("static caster set: rebake consumes only changes included at capture and freezes cache retries") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 20); feed.add(3, 30);
    int owner = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild(); set.add({&owner, 1, 1}); set.endRebuild(); set.settleLoadSnapshot();
    SnapshotForTest<mc2shadow::StaticCasterSet> bake;
    bake.capture(set, 100, 0);
    set.ownerInvalidated(&owner, 1); set.ownerRegistered(&owner, 2);
    bake.capture(set, 200, set.version());   // another sun / late-alpha key includes this queued swap
    const auto hash = bake.hash;
    REQUIRE(bake.leaves.size() == 1); CHECK(bake.leaves[0].typeID == 20);
    set.ownerInvalidated(&owner, 2); set.ownerRegistered(&owner, 3);   // arrives while the cache read is pending
    bake.capture(set, 200, set.version());
    CHECK(bake.hash == hash);
    REQUIRE(bake.leaves.size() == 1); CHECK(bake.leaves[0].typeID == 20);   // no newer props stored under the old key
    auto events = set.takeEvents();
    bake.discardIncluded(events);
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].before.size() == 1); CHECK(events[0].before[0].typeID == 20);
    REQUIRE(events[0].after.size() == 1); CHECK(events[0].after[0].typeID == 30);
}

TEST_CASE("static caster set: pending disappearance is included but a later reappearance is replayed") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 20);
    int owner = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild(); set.add({&owner, 1, 1}); set.endRebuild(); set.settleLoadSnapshot();
    set.ownerInvalidated(&owner, 1);
    SnapshotForTest<mc2shadow::StaticCasterSet> bake;
    bake.capture(set, 200, set.version());
    CHECK(bake.leaves.empty());
    set.ownerRegistered(&owner, 2);
    auto events = set.takeEvents();
    bake.discardIncluded(events);
    REQUIRE(events.size() == 1);
    CHECK(events[0].before.empty());   // removal was already represented by the empty bake
    REQUIRE(events[0].after.size() == 1); CHECK(events[0].after[0].typeID == 20);
}

TEST_CASE("static caster set: each mask filters its mirror at its own snapshot cutoff") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 20); feed.add(3, 30);
    int owner = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild(); set.add({&owner, 1, 1}); set.endRebuild(); set.settleLoadSnapshot();
    SnapshotForTest<mc2shadow::StaticCasterSet> normal, treeFree;
    normal.capture(set, 200, set.version());
    set.ownerInvalidated(&owner, 1); set.ownerRegistered(&owner, 2);
    treeFree.capture(set, 200, set.version());
    set.ownerInvalidated(&owner, 2); set.ownerRegistered(&owner, 3);
    auto events = set.takeEvents(), mirror = events;
    normal.discardIncluded(events); treeFree.discardIncluded(mirror);
    CHECK(events.size() == 2);
    REQUIRE(mirror.size() == 1); CHECK(mirror[0].after[0].typeID == 30);
    CHECK_FALSE(set.isMoverOwner(&owner));   // shape swaps and settled_ keep their existing semantics
}

TEST_CASE("static caster set: load-time damage applied before the first mask settles into the snapshot with zero drift") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 20); feed.add(3, 30);
    int tree = 0, bldg = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&tree, 1, 1});
    set.add({&bldg, 2, 2, mc2shadow::CasterKind::Building});
    set.endRebuild();
    // the presentation pass applies the destroyed status after the build: the tree swaps shape, the building loses its shadow
    set.ownerInvalidated(&tree, 1); recipes[3][0].typeID = 31; set.ownerRegistered(&tree, 3);
    set.ownerInvalidated(&bldg, 2);
    CHECK(set.hasEvents());
    CHECK(set.logDriftSinceLoad(0) == 2);
    set.settleLoadSnapshot();
    CHECK(set.logDriftSinceLoad(0) == 0);
    CHECK_FALSE(set.hasEvents());
    std::vector<GpuStaticPropInstance> leaves;
    const uint64_t hash = set.resolveForBake(0, leaves);   // the first mask keys on the settled set
    CHECK(hash == set.resolve(leaves));
    REQUIRE(leaves.size() == 1); CHECK(leaves[0].typeID == 31);
    // a real destruction after the settle is still an event
    set.ownerInvalidated(&tree, 3);
    CHECK(set.takeEvents().size() == 1);
}

TEST_CASE("static caster set: an object destroyed between a bake attempt and its retry is replayed, not dropped") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 20);
    int tree = 0, bldg = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&tree, 1, 1});
    set.add({&bldg, 2, 2, mc2shadow::CasterKind::Building});
    set.endRebuild();
    set.settleLoadSnapshot();   // first bake attempt (the cooked-mask read is pending, so it returns false)
    std::vector<GpuStaticPropInstance> leaves;
    const uint64_t key = set.resolveForBake(0, leaves);
    CHECK(leaves.size() == 2);
    set.ownerInvalidated(&bldg, 2);   // destroyed before the first mask completes
    set.settleLoadSnapshot();         // the retry settles again: must not forget the destruction
    CHECK(set.resolveForBake(0, leaves) == key);   // the mask keys and renders the snapshot the cache lookup used
    CHECK(leaves.size() == 2);
    CHECK(set.hasEvents());           // and the destruction reaches the dirty path once the mask lands
    CHECK(set.takeEvents().size() == 1);
}

TEST_CASE("static caster set: an owner that keeps moving becomes a mover and emits no more static events") {
    RecipeFeed feed;
    for (int r = 1; r <= 6; ++r) { feed.add(r, 10); recipes[r][0].modelMatrix[3] = 43.0f * static_cast<float>(r); }
    int walker = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&walker, 1, 1});
    set.endRebuild();
    int events = 0;
    for (int r = 2; r <= 6; ++r) {
        set.ownerInvalidated(&walker, r - 1);
        set.ownerRegistered(&walker, r);
        events += static_cast<int>(set.takeEvents().size());
    }
    CHECK(set.isMoverOwner(&walker));
    CHECK(events == mc2shadow::StaticCasterSet::kDemoteAfterChanges);   // the last one removes its static leaves; nothing after it is an event
    CHECK_FALSE(set.hasEvents());
    std::vector<GpuStaticPropInstance> leaves;
    set.appendMoverLeaves(leaves);
    REQUIRE(leaves.size() == 1);
}

TEST_CASE("static caster set: first settled move removes once and demotes immediately") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 10); feed.add(3, 10);
    recipes[2][0].modelMatrix[3] = 13.0f;
    recipes[2][0].modelMatrix[7] = 7.0f;
    recipes[3][0].modelMatrix[3] = 26.0f;
    int walker = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild(); set.add({&walker, 1, 1}); set.endRebuild();
    set.settleLoadSnapshot();
    set.ownerInvalidated(&walker, 1); set.ownerRegistered(&walker, 2);
    const auto events = set.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].before.size() == 1);
    CHECK(events[0].after.empty());
    CHECK(events[0].moverDemotion);
    CHECK(set.isMoverOwner(&walker));
    CHECK(set.recipeMask()[2] == 0);
    set.ownerInvalidated(&walker, 2); set.ownerRegistered(&walker, 3);
    CHECK(set.takeEvents().empty());
    std::vector<GpuStaticPropInstance> leaves;
    set.appendMoverLeaves(leaves);
    REQUIRE(leaves.size() == 1);
    CHECK(leaves[0].modelMatrix[3] == 26.0f);
}

// A building going intact -> damaged -> destroyed -> rubble makes three shape changes (= kDemoteAfterChanges). A typeID change resets the churn count,
// so only same-shape matrix moves demote an owner and the rubble keeps its static shadow.
TEST_CASE("static caster set: a building that goes intact, damaged, destroyed, rubble stays static") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 20); feed.add(3, 30); feed.add(4, 40);
    int building = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&building, 1, 1, mc2shadow::CasterKind::Building});
    set.endRebuild();
    for (int r = 2; r <= 3; ++r) {
        set.ownerInvalidated(&building, r - 1);
        set.ownerRegistered(&building, r);
        REQUIRE(set.takeEvents().size() == 1);
        CHECK_FALSE(set.isMoverOwner(&building));   // damaged, destroyed: still static
    }
    set.ownerInvalidated(&building, 3);
    set.ownerRegistered(&building, 4);   // rubble
    const auto events = set.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK_FALSE(set.isMoverOwner(&building));   // appearance swaps reset the churn count: rubble stays static
    CHECK_FALSE(events[0].after.empty());       // the rubble shadow is baked as static
    CHECK(set.recipeMask()[4] == 1);
}

TEST_CASE("static caster set: a shape swap resets the churn count but a moving owner is still demoted") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 20);
    for (int r = 3; r <= 6; ++r) { feed.add(r, 20); recipes[r][0].modelMatrix[3] = 43.0f * static_cast<float>(r); }
    int obj = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&obj, 1, 1, mc2shadow::CasterKind::Building});
    set.endRebuild();
    set.ownerInvalidated(&obj, 1);
    set.ownerRegistered(&obj, 2);   // swap: typeID 10 -> 20
    set.takeEvents();
    CHECK_FALSE(set.isMoverOwner(&obj));
    for (int r = 3; r <= 6; ++r) {   // same typeID, matrix moves each time
        set.ownerInvalidated(&obj, r - 1);
        set.ownerRegistered(&obj, r);
        set.takeEvents();
    }
    CHECK(set.isMoverOwner(&obj));
}

TEST_CASE("static caster set: resolve without the hash returns the same leaves") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 20);
    int tree = 0, bldg = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&tree, 1, 1});
    set.add({&bldg, 2, 2, mc2shadow::CasterKind::Building});
    set.endRebuild();
    std::vector<GpuStaticPropInstance> hashed, bare;
    set.resolve(hashed);
    set.resolve(bare, false);
    REQUIRE(bare.size() == hashed.size());
    for (size_t i = 0; i < bare.size(); ++i) CHECK(bare[i].typeID == hashed[i].typeID);
}

TEST_CASE("static caster set: a destroyed building's shadow change is one event in the same drain; an untouched caster emits none") {
    RecipeFeed feed;
    feed.add(1, 10);   // intact
    feed.add(2, 20);   // rubble
    feed.add(3, 30);   // a neighbour nobody touches
    int building = 0, neighbour = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&building, 1, 1});
    set.add({&neighbour, 3, 1});
    set.endRebuild();
    CHECK_FALSE(set.hasEvents());   // a settled load with no change queues no dirty sub-tile
    set.ownerInvalidated(&building, 1);
    set.ownerRegistered(&building, 2);
    const auto events = set.takeEvents();
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].before.size() == 1);
    REQUIRE(events[0].after.size() == 1);
    CHECK(events[0].before[0].typeID == 10);
    CHECK(events[0].after[0].typeID == 20);
    CHECK_FALSE(set.hasEvents());
    CHECK(set.takeEvents().empty());   // nothing further: the frame after a change is clean
}

// BldgAppearance::recalcBounds: an off-view live caster whose swept sun shadow meets the view is posed and extracted ShadowOnly. A static-eligible
// building demoted to a mover is a live caster (castsLiveShadow), so the bounds test must admit it too, or its shadow pops off when the body leaves the view.
TEST_CASE("static caster set: a demoted static-eligible building off the view keeps its swept shadow in view") {
    RecipeFeed feed;
    feed.add(1, 10); feed.add(2, 10); feed.add(3, 10);
    recipes[2][0].modelMatrix[3] = 13.0f;
    int demoted = 0, settled = 0;
    mc2shadow::StaticCasterSet set;
    set.beginRebuild();
    set.add({&demoted, 1, 1, mc2shadow::CasterKind::Building});
    set.add({&settled, 2, 3, mc2shadow::CasterKind::Building});
    set.endRebuild();
    set.settleLoadSnapshot();
    set.ownerInvalidated(&demoted, 1); set.ownerRegistered(&demoted, 2);   // a settled move demotes at once
    REQUIRE(set.isMoverOwner(&demoted));
    REQUIRE_FALSE(set.isMoverOwner(&settled));

    constexpr float camera[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const mc2shadow::Vec3 sun = mc2shadow::normalized({1,0,1});
    const mc2shadow::MoverSphere body{{2,0,1},0.05f};   // outside the view; its swept shadow reaches into it
    REQUIRE(mc2shadow::sweptShadowInView(body, sun, 0, camera));
    const auto shadowInView = [&](const void* owner, bool staticEligible) {   // recalcBounds' admission for an off-view body
        return set.liveShadowCaster(owner, staticEligible) && mc2shadow::sweptShadowInView(body, sun, 0, camera);
    };
    CHECK(shadowInView(&demoted, true));         // demoted, still static-eligible: admitted
    CHECK_FALSE(shadowInView(&settled, true));   // a static-eligible non-owner stays on the bake
    CHECK(shadowInView(&settled, false));        // the bake cannot hold it: live, as before
    int stranger = 0;
    CHECK_FALSE(shadowInView(&stranger, true));
}
