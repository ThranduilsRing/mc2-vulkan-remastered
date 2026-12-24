// Trigger: code/techbrain_layer.h (TechBrain AI option: levels, targeting, command, morale, scheduler).
#include "doctest.h"

#include "techbrain_layer.h"
#include <vector>
#include <string>

TEST_CASE("campaign driver admits native eject orders") {
    enum TacticalOrderCode { TACTICAL_ORDER_STOP, TACTICAL_ORDER_HOLD_FIRE,
        TACTICAL_ORDER_POWERUP, TACTICAL_ORDER_POWERDOWN,
        TACTICAL_ORDER_WITHDRAW, TACTICAL_ORDER_EJECT };
    const auto decode = [](const std::string& line) -> int {
        if (false) {}
#include "player_eject.inc"
            return code;
        }
        return -1;
    };
    CHECK(decode("order eject") == TACTICAL_ORDER_EJECT);
    CHECK(decode("order withdraw") == TACTICAL_ORDER_WITHDRAW);
    CHECK(decode("order stop") == TACTICAL_ORDER_STOP);
    CHECK(decode("order invalid") == -1);
}

TEST_CASE("campaign driver hires native recovery pilots before staging") {
    struct Logistics {
        int balance = 0, hired = 0;
        int getCBills() const { return balance; }
        std::vector<int> pool{1, 2, 3, 4, 5};
        void addCBills(int amount) { balance += amount; }
        std::vector<int*> hirablePilots() {
            std::vector<int*> out;
            for (auto& pilot : pool) out.push_back(&pilot);
            return out;
        }
        void hirePilot(int&) {
            if (balance >= 10000) { balance -= 10000; ++hired; }
        }
    } logistics;
    auto* ld = &logistics;
#include "campaign_hiring.inc"
    CHECK(logistics.hired == 5);
    CHECK(logistics.balance == 99950000);
    logistics.pool.clear();
#include "campaign_hiring.inc"
    CHECK(logistics.hired == 5);
    CHECK(logistics.balance == 199950000);
    logistics.balance = 2000000000;
#include "campaign_hiring.inc"
    CHECK(logistics.balance == 2000000000);
}
#include "player_unit_intent.h"
#include "capture_blast.inc"

namespace capture_support {
struct Enemy {
    int team = 1;
    bool exists = true, disabled = false, destroyed = false;
    int* getTeam() { return team < 0 ? nullptr : &team; }
    bool getExists() const { return exists; }
    bool isDisabled() const { return disabled; }
    bool isDestroyed() const { return destroyed; }
    glm::vec3 getPosition() const { return {}; }
    float distanceFrom(const glm::vec3& p) const { return glm::length(p); }
};
struct Home {
    bool isFriendly(const int* team) const { return *team == 0; }
    bool teamLineOfSight(glm::vec3, float) const { return true; }
};
struct Team { inline static Home value; inline static Home* home = &value; };
}

TEST_CASE("player captures: capture capturable structures with either outcome allowed") {
    constexpr int CAPTURE_OR_DESTROY_SPECIFIC_STRUCTURE = 1;
    constexpr int OBJECT_FLAG_CAPTURABLE = 1;
    struct Condition {
        int species = CAPTURE_OR_DESTROY_SPECIFIC_STRUCTURE;
        int Species() const { return species; }
    } condition;
    struct Target {
        bool capturable = true;
        bool canBeCaptured() const { return false; }
        bool getFlag(int) const { return capturable; }
    } target;
    const auto captures = [](Condition* condition, Target* objectiveTarget, bool captureObjective = false) {
#include "capture_structure.inc"
        return captureObjective;
    };
    CHECK_FALSE(target.canBeCaptured()); // Mission objectives can override the type default.
    CHECK(captures(&condition, &target)); // Honor the runtime flag on the transport-base hangar.
    target.capturable = false;
    CHECK_FALSE(captures(&condition, &target)); // Destructible-only objectives still use attacks.
    CHECK_FALSE(captures(&condition, nullptr));
    condition.species = 2;
    target.capturable = true;
    CHECK_FALSE(captures(&condition, &target));
    CHECK(captures(&condition, &target, true)); // Required captures remain captures.
}

TEST_CASE("player support: recovered enemies no longer block safe purchases") {
    using namespace capture_support;
    struct Contact { long wid = 0; };
    struct { std::vector<Contact> enemies{{}}; } test;
    struct Manager { Enemy enemy; Enemy* getByWatchID(long) { return &enemy; } } manager;
    auto* ObjectManager = &manager;
#include "capture_support_safe.inc"
    CHECK_FALSE(safe({}, 300));
    manager.enemy.team = 0; // Same historical contact, now recovered by the player.
    CHECK(safe({}, 300));
    manager.enemy.team = -1;
    CHECK(safe({}, 300));
    manager.enemy.team = 1;
    manager.enemy.disabled = true;
    CHECK(safe({}, 300));
    manager.enemy.disabled = false;
    CHECK(safe({1000, 0, 0}, 300));
}

TEST_CASE("player captures: recover required disabled mechs without a player loss") {
    constexpr int BATTLEMECH = 1;
    struct Wreck {
        int type = BATTLEMECH;
        bool disabled = true, destroyed = false;
        int getObjectClass() const { return type; }
        bool isDisabled() const { return disabled; }
        bool isDestroyed() const { return destroyed; }
    } wreck;
    const auto needsRecovery = [&](bool captureObjective, bool lostUnit, Wreck* objectiveTarget) {
#include "capture_recovery.inc"
        return lostUnit || recoverCapture;
    };
    CHECK(needsRecovery(true, false, &wreck));
    CHECK_FALSE(needsRecovery(false, false, &wreck));
    CHECK_FALSE(needsRecovery(true, false, nullptr));
    wreck.disabled = false;
    CHECK_FALSE(needsRecovery(true, false, &wreck));
    wreck.disabled = true;
    wreck.destroyed = true;
    CHECK_FALSE(needsRecovery(true, false, &wreck));
    wreck.destroyed = false;
    wreck.type = 2;
    CHECK_FALSE(needsRecovery(true, false, &wreck));
    CHECK(needsRecovery(false, true, nullptr));
}

TEST_CASE("player captures: gather resources before unaffordable required recovery") {
    const auto needsFunds = [](bool recoverCapture, long resourcePoints, long recoveryCost) {
#include "capture_funds.inc"
        return seekRecoveryFunds;
    };
    CHECK(needsFunds(true, 6000, 10000));
    CHECK_FALSE(needsFunds(true, 10000, 10000));
    CHECK_FALSE(needsFunds(true, 12000, 10000));
    CHECK_FALSE(needsFunds(false, 6000, 10000));
    CHECK_FALSE(needsFunds(true, 6000, -1));
}

TEST_CASE("player captures: wait for explosive escorts to separate from the convoy") {
    const std::vector<glm::vec3> convoy{{0, 0, 0}, {1000, 0, 0}};
    CHECK_FALSE(captureSafeBlast({40, 0, 0}, 50, convoy));
    CHECK_FALSE(captureSafeBlast({950, 0, 0}, 50, convoy));
    CHECK_FALSE(captureSafeBlast({500, 0, 0}, 50, convoy));
    CHECK_FALSE(captureSafeBlast({500, 50, 0}, 50, convoy));
    CHECK(captureSafeBlast({500, 200, 0}, 50, convoy));
    CHECK(captureSafeBlast({40, 0, 0}, 50, {}));
}

TEST_CASE("player captures: future convoy targets are protected during side fights") {
    const std::vector<long> convoy{1, 2, 3, 4, 5, 6, 7, 8};
    // Target 1 is being captured; a different squad must not shoot target 3.
    for (long target : convoy)
        CHECK(mc2::player::protectedCaptureTarget(target, convoy));
    CHECK_FALSE(mc2::player::protectedCaptureTarget(9, convoy)); // armed escort
    CHECK_FALSE(mc2::player::protectedCaptureTarget(0, convoy));
    CHECK_FALSE(mc2::player::protectedCaptureTarget(3, {}));
}

TEST_CASE("player jumps: bounded forward and lateral approaches preserve elevation") {
    const glm::vec3 start{10, 20, 30};
    const auto distant = mc2::player::jumpApproaches(start, {1010, 20, 900}, 640);
    CHECK(distant[0].x == doctest::Approx(522));
    CHECK(distant[0].y == doctest::Approx(20));
    CHECK(distant[1].y == doctest::Approx(532));
    CHECK(distant[2].y == doctest::Approx(-492));
    for (const auto& landing : distant) {
        CHECK(glm::distance(start, landing) < 640);
        CHECK(landing.z == start.z);
    }
    const auto near = mc2::player::jumpApproaches(start, {110, 20, 0}, 640);
    CHECK(near[0].x == doctest::Approx(110));
    const auto arrived = mc2::player::jumpApproaches(start, start, 640);
    CHECK(arrived[0] == start);
}

TEST_CASE("player flag objectives: follow an available producer of the required value") {
    using namespace mc2::player;
    const std::vector<FlagProducer> producers{
        {"alpha", true, true, 5}, {"beta", true, false, 7},
        {"beta", false, true, 8}, {"beta", true, true, 9}};
    CHECK(flagProducer({{false, "alpha", true}}, producers) == 5);
    CHECK(flagProducer({{false, "beta", true}}, producers) == 9);
    CHECK(flagProducer({{false, "beta", false}}, producers) == 8);
    CHECK_FALSE(flagProducer({{false, "gamma", true}}, producers));
    CHECK_FALSE(flagProducer({{false, "alpha", false}}, producers));
    // Reach the flag producer before extraction, even when movement is listed first.
    CHECK(flagProducer({{false, {}, false}, {false, "beta", true}}, producers) == 9);
    CHECK(flagProducer({{true, {}, false}, {false, "beta", true}}, producers) == 9);
    CHECK(flagProducer({{true, "alpha", true}, {false, "beta", true}}, producers) == 9);
}

using namespace mc2::techbrain;

TEST_CASE("techbrain: only authored pursuit of a local threat can be tuned") {
    CHECK_FALSE(canTuneAttack(false, true, true));
    CHECK_FALSE(canTuneAttack(true, false, false));
    CHECK(canTuneAttack(true, true, false));
    CHECK(canTuneAttack(true, false, true));
}

TEST_CASE("techbrain: the AI rule maps to levels, Stock and Magic Enhanced are not TechBrain") {
    CHECK(levelFromAi(0) == -1);
    CHECK(levelFromAi(1) == -1);
    CHECK(levelFromAi(2) == 0);
    CHECK(levelFromAi(5) == 3);
    CHECK(levelFromAi(99) == 3);
    CHECK(std::string(params(0).name) == "Stock Enhanced");
}

TEST_CASE("techbrain: higher levels react faster, think faster and hold together longer, with no stat change") {
    for (int l = 1; l < kLevelCount; ++l) {
        CHECK(params(l).reactionSec < params(l - 1).reactionSec);
        CHECK(params(l).thinkSec < params(l - 1).thinkSec);
        CHECK(params(l).moraleScale < params(l - 1).moraleScale);
        CHECK(params(l).coordRadius >= params(l - 1).coordRadius);
    }
    // Stock Enhanced uses StopAndFire only; every level's weights are non-negative and sum to 1.
    CHECK(params(0).weights[4] == 1.0f);
    for (int l = 0; l < kLevelCount; ++l) {
        float sum = 0;
        for (float w : params(l).weights) { CHECK(w >= 0.0f); sum += w; }
        CHECK(sum == doctest::Approx(1.0f));
    }
    CHECK_FALSE(reacted(1.0f, 0.0f, 0));
    CHECK(reacted(1.6f, 0.0f, 0));
    CHECK(reacted(0.3f, 0.0f, 3));
    CHECK_FALSE(reacted(5.0f, -1.0f, 3));
}

TEST_CASE("techbrain: target choice per mode") {
    const Candidate c[] = {{1, 100, 1.0f, 0, 10}, {2, 140, 0.3f, 2, 5}, {3, 160, 0.9f, 0, 90}, {4, 900, 0.1f, 5, 99}};
    CHECK(pickTarget(c, TargetMode::Nearest) == 0);
    CHECK(pickTarget(c, TargetMode::Weakest) == 1);   // the weak one near the front
    CHECK(pickTarget(c, TargetMode::Focus) == 1);     // allies already attack it; 4 is out of reach
    CHECK(pickTarget(c, TargetMode::Threat) == 2);    // highest threat within reach
    CHECK(pickTarget({}, TargetMode::Nearest) == kNoTarget);
}

TEST_CASE("techbrain: leader election and succession") {
    Rank r[] = {{7, 50, true}, {3, 80, true}, {9, 80, true}};
    CHECK(pickLeader(r) == 3);   // tie goes to the lower wid
    r[1].alive = false;
    CHECK(pickLeader(r) == 9);   // the leader died: next best succeeds
    r[2].alive = false; r[0].alive = false;
    CHECK(pickLeader(r) == 0);
}

TEST_CASE("techbrain: morale falls through shaken, retreat and rout and rallies with hysteresis") {
    Morale m;
    MoraleInputs in;
    in.dt = 0.5f;
    in.effectiveness = 1.0f;
    updateMorale(m, in, 1.0f);
    CHECK(m.state == MoraleState::Steady);
    in.leaderLost = true; in.alliesLost = 2; in.effectiveness = 0.4f; in.enemiesNear = 3;
    updateMorale(m, in, 1.0f);
    CHECK(m.value < 0.5f);
    CHECK(m.state >= MoraleState::Shaken);
    in.leaderLost = false; in.alliesLost = 1; in.effectiveness = 0.1f;
    for (int i = 0; i < 6 && m.state != MoraleState::Routed; ++i) updateMorale(m, in, 1.0f);
    CHECK(m.state == MoraleState::Routed);
    // Pressure ends and the unit is whole again: it rallies back up through Retreating and Shaken.
    in.alliesLost = 0; in.enemiesNear = 0; in.effectiveness = 1.0f; in.dt = 1.0f;
    MoraleState last = m.state;
    for (int i = 0; i < 80; ++i) { updateMorale(m, in, 1.0f); CHECK(m.state <= last); last = m.state; }
    CHECK(m.state == MoraleState::Steady);
    // Hysteresis: a value just under the shaken threshold does not flip back on a small recovery.
    CHECK(nextState(MoraleState::Shaken, 0.60f) == MoraleState::Shaken);
    CHECK(nextState(MoraleState::Retreating, 0.45f) == MoraleState::Retreating);
}

TEST_CASE("techbrain: higher levels lose less morale from the same event") {
    Morale low, high;
    MoraleInputs in;
    in.leaderLost = true; in.alliesLost = 1;
    updateMorale(low, in, params(0).moraleScale);
    updateMorale(high, in, params(3).moraleScale);
    CHECK(high.value > low.value);
}

TEST_CASE("techbrain: an ordered retreat goes to the post, a rout flees along the escape line") {
    const Point post{-1000, 0};
    const Point rally = retreatPoint({0, 0}, {500, 0}, post, MoraleState::Retreating);
    CHECK(rally.x == -1000.0f);   // the post is away from the threat
    const Point blocked = retreatPoint({0, 0}, {-500, 0}, post, MoraleState::Retreating);
    CHECK(blocked.x > 0.0f);      // the post is toward the threat: fall back along the escape line instead
    const Point rout = retreatPoint({0, 0}, {500, 0}, post, MoraleState::Routed);
    CHECK(rout.x == doctest::Approx(-500.0f));
}

TEST_CASE("techbrain: scheduler periods and focus board") {
    CHECK(thinkPeriod(300, 0) == doctest::Approx(1.0f));
    CHECK(thinkPeriod(900, 0) == doctest::Approx(2.0f));
    CHECK(thinkPeriod(5000, 0) == doctest::Approx(5.0f));
    FocusBoard b;
    b.note(1, 77, 0.0f);
    b.note(2, 77, 0.5f);
    CHECK(b.attackers(77, 3, 1.0f) == 2);
    CHECK(b.attackers(77, 1, 1.0f) == 1);   // a unit does not count itself
    CHECK(b.attackers(77, 3, 10.0f) == 0);  // stale notes expire
    CHECK(b.targetOf([](unsigned long u) { return u == 2; }, 1.0f) == 77);
    b.note(1, 88, 1.0f);
    CHECK(b.attackers(77, 3, 1.0f) == 1);   // one note per unit
    b.clear();
    CHECK(b.attackers(88, 3, 1.0f) == 0);
}

TEST_CASE("techbrain: unit kinds reshape decisions, never stats") {
    for (int l = 0; l < kLevelCount; ++l) {
        for (int k = 0; k < kKindCount; ++k) {
            float w[kTacticCount];
            maskWeights(params(l).weights, static_cast<UnitKind>(k), w);
            float sum = 0;
            for (float x : w) { CHECK(x >= 0.0f); sum += x; }
            CHECK(sum > 0.0f);   // a kind always has a tactic to draw
        }
        float v[kTacticCount];
        maskWeights(params(l).weights, UnitKind::Vehicle, v);
        CHECK(v[6] == 0.0f);   // vehicles never Joust
        float a[kTacticCount];
        maskWeights(params(l).weights, UnitKind::Air, a);
        CHECK(a[8] == 0.0f);   // air never digs in
    }
    float s[kTacticCount];
    maskWeights(params(3).weights, UnitKind::Support, s);
    CHECK(s[4] == 1.0f);       // the fallback tactic; the glue never lets a support unit attack
    CHECK_FALSE(policy(UnitKind::Support).attacks);
    CHECK(policy(UnitKind::Mech).attacks);
}

TEST_CASE("techbrain: infantry hold their ground, support withdraws, air reacts first") {
    CHECK(constrainMorale(MoraleState::Routed, UnitKind::Infantry) == MoraleState::Shaken);
    CHECK(constrainMorale(MoraleState::Retreating, UnitKind::Infantry) == MoraleState::Shaken);
    CHECK(constrainMorale(MoraleState::Routed, UnitKind::Mech) == MoraleState::Routed);
    CHECK(constrainMorale(MoraleState::Steady, UnitKind::Infantry) == MoraleState::Steady);
    CHECK(supportWithdraws(500.0f));
    CHECK_FALSE(supportWithdraws(1500.0f));
    for (int l = 0; l < kLevelCount; ++l) {
        CHECK(reactedKind(10.0f, 9.0f - params(l).reactionSec * 0.5f, l, UnitKind::Air));
        // faster than a mech at the same level
        const float seen = 10.0f - params(l).reactionSec * 0.6f;
        CHECK(reactedKind(10.0f, seen, l, UnitKind::Air));
        CHECK_FALSE(reactedKind(10.0f, seen, l, UnitKind::Mech));
    }
    CHECK(policy(UnitKind::Infantry).coordScale < policy(UnitKind::Mech).coordScale);
    CHECK(policy(UnitKind::Air).coordScale > policy(UnitKind::Mech).coordScale);
}

#include "save_archive.h"

TEST_CASE("techbrain: unit state and focus board round-trip through the save archive") {
    UnitState u;
    CHECK_FALSE(u.touched());
    u.seenAt = 3.5f; u.nextThink = 9.25f; u.tacticAt = 4.0f; u.lastThink = 8.0f; u.target = 0x123456789ull; u.tactic = 6;
    u.morale = {0.42f, MoraleState::Retreating}; u.leader = 77; u.lastAlliesAlive = 3; u.post[0] = 10.f; u.post[1] = -20.f;
    u.postSet = true; u.ordered = MoraleState::Shaken;
    CHECK(u.touched());
    FocusBoard board;
    board.note(5, 9, 10.0f);
    board.note(6, 9, 11.0f);
    mc2::save::Archive out;
    board.serialize(out);
    serializeUnitState(out, u);
    REQUIRE(out.good());
    mc2::save::Archive in(out.bytes());
    FocusBoard board2;
    UnitState u2;
    board2.serialize(in);
    serializeUnitState(in, u2);
    CHECK(in.finish());
    CHECK(u2.target == u.target); CHECK(u2.tactic == 6); CHECK(u2.morale.state == MoraleState::Retreating);
    CHECK(u2.morale.value == u.morale.value); CHECK(u2.ordered == MoraleState::Shaken); CHECK(u2.post[1] == -20.f);
    CHECK(u2.nextThink == 9.25f); CHECK(u2.lastAlliesAlive == 3); CHECK(u2.postSet);
    CHECK(board2.attackers(9, 99, 11.5f) == 2);
    // A state byte outside the enum is rejected, not cast.
    auto bad = out.bytes();
    bad[bad.size() - 1] = 9;   // the `ordered` byte is last
    mc2::save::Archive in2(bad);
    FocusBoard board3; UnitState u3;
    board3.serialize(in2);
    serializeUnitState(in2, u3);
    CHECK_FALSE(in2.good());
}

TEST_CASE("techbrain: a powered-down unit is left to its mission script") {
    // mc2_02 UrbanMech: an attack order while shut down set its target first, so the scripted power-up never ran.
    CHECK(thinksWhile(true));
    CHECK_FALSE(thinksWhile(false));
}

TEST_CASE("mc1 route: a building leg gives the driver a target, a capture leg a capture order, and ends when it is done") {
    using namespace mc2::player;
    const auto route = parseRoute("10,20@0b;30,40@1c;50,60@2u;70,80@3k;90,100");
    REQUIRE(route.size() == 5);
    CHECK(route[0].order == LegOrder::Destroy);
    CHECK(route[0].dwell == 30.0f);
    CHECK(route[1].order == LegOrder::Capture);
    CHECK(route[1].dwell == 90.0f);
    CHECK(route[2].order == LegOrder::None); // the older tags keep their dwell and name no building
    CHECK(route[2].dwell == 30.0f);
    CHECK(route[3].order == LegOrder::None);
    CHECK(route[3].dwell == 90.0f);
    CHECK(route[4].objective == -1);
    CHECK(route[4].dwell == 0.0f);
    CHECK(parseRoute("").empty()); // a stock mission has no route

    std::vector<LegBuilding> buildings{{7, {12.0f, 21.0f}}, {8, {30.0f, 40.0f}}, {9, {200.0f, 200.0f}}};
    auto order = routeBuildingOrder(route[0], buildings);
    CHECK(order.target == 7);
    CHECK_FALSE(order.capture);
    CHECK_FALSE(order.done);
    order = routeBuildingOrder(route[1], buildings);
    CHECK(order.target == 8);
    CHECK(order.capture);
    CHECK_FALSE(order.done);
    CHECK(routeBuildingOrder(route[2], buildings).target == 0); // a unit leg never aims at a building
    CHECK(routeBuildingOrder(RouteLeg{500.0f, 500.0f, 0, 30.0f, LegOrder::Destroy}, buildings).target == 0); // nothing near: dwell only

    buildings[0].destroyed = true;
    CHECK(routeBuildingOrder(route[0], buildings).done);
    buildings[1].ours = true;
    CHECK(routeBuildingOrder(route[1], buildings).done);
    buildings[1].ours = false;
    buildings[1].destroyed = true;
    CHECK(routeBuildingOrder(route[1], buildings).done); // a capture target that died cannot be captured any more
}

TEST_CASE("mc1 route: a unit leg names its part ids, attacks the nearest living one and ends when all are dead") {
    using namespace mc2::player;
    const auto route = parseRoute("10,20@2e704+705+711;30,40@3a;50,60@4e;70,80@5b");
    REQUIRE(route.size() == 4);
    CHECK(route[0].order == LegOrder::Engage);
    REQUIRE(route[0].ids.size() == 3);
    CHECK(route[0].ids[0] == 704);
    CHECK(route[0].ids[2] == 711);
    CHECK(route[1].order == LegOrder::Area); // held until the objective resolves: no fixed dwell
    CHECK(route[1].dwell == 0.0f);
    CHECK(route[2].order == LegOrder::Engage);
    CHECK(route[2].ids.empty()); // a unit no group holds: the game picks a hostile mover near the leg point
    CHECK(route[3].ids.empty());
    const auto capture = parseRoute("1,2@0p704+705;3,4@1k");
    REQUIRE(capture.size() == 2);
    CHECK(capture[0].order == LegOrder::CaptureUnit); // the units the script wants captured get the capture order, never the attack
    CHECK(capture[0].ids == std::vector<long>{704, 705});
    CHECK(unitLeg(capture[0]));
    CHECK_FALSE(unitLeg(capture[1]));
    const auto keep = parseRoute("1,2@2n716+717;3,4@1k;5,6@0n");
    REQUIRE(keep.size() == 1); // a keep-alive leg is never walked to
    const auto alive = keepAlive("1,2@2n716+717;3,4@1k;5,6@0n");
    REQUIRE(alive.size() == 2);
    CHECK(alive[0].objective == 2);
    CHECK(alive[0].ids == std::vector<long>{716, 717});
    CHECK(alive[1].ids.empty()); // a building: found at x,y
    CHECK(routeBuildingOrder(route[0], {{7, {10.0f, 20.0f}}}).target == 0); // a unit leg never aims at a building
    CHECK(routeBuildingOrder(route[1], {{7, {30.0f, 40.0f}}}).target == 0);

    std::vector<LegUnit> units{{1, {100.0f, 0.0f}, true, false}, {2, {50.0f, 0.0f}, true, false}, {3, {10.0f, 0.0f}, false, false}};
    CHECK(routeEngageOrder(units, {0.0f, 0.0f}).target == 2); // nearest living, the dead one is passed over
    CHECK(routeEngageOrder(units, {200.0f, 0.0f}).target == 1);
    units[0].alive = units[1].alive = false;
    CHECK(routeEngageOrder(units, {0.0f, 0.0f}).done);
    units.push_back({0, {}, false, true}); // one has not arrived on the map yet: the leg is not done
    CHECK_FALSE(routeEngageOrder(units, {0.0f, 0.0f}).done);
    CHECK(routeEngageOrder({}, {0.0f, 0.0f}).done);
}

TEST_CASE("mc1 route: a leg with no progress for 60 s is dropped, closing in or doing damage is progress") {
    using namespace mc2::player;
    LegProgress progress;
    CHECK_FALSE(legStalled(progress, 0.0f, 1000.0f));
    CHECK_FALSE(legStalled(progress, 30.0f, 1000.0f));
    CHECK(legStalled(progress, 60.0f, 1000.0f));
    CHECK_FALSE(legStalled(progress, 70.0f, 900.0f)); // 100 closer: progress, the clock restarts
    CHECK_FALSE(legStalled(progress, 120.0f, 895.0f)); // 5 closer is noise
    CHECK(legStalled(progress, 131.0f, 895.0f));
}
