// Trigger: code/techbrain_layer.h (TechBrain AI option: levels, targeting, command, morale, scheduler).
#include "doctest.h"

#include "techbrain_layer.h"
#include <vector>
#include <string>
#include <cassert>

TEST_CASE("player captures: disable mech guards with leg shots") {
    enum { MAX_MOVERS=1, BATTLEMECH=2, ORDER_ORIGIN_PLAYER=0, TACTICAL_ORDER_ATTACK_OBJECT=3,
        ATTACK_TO_DESTROY=4, ATTACKMETHOD_RANGED=5, FIRERANGE_OPTIMAL=6,
        MECH_BODY_LOCATION_LLEG=0, MECH_BODY_LOCATION_RLEG=1, IS_DAMAGE_DESTROYED=1 };
    struct BattleMech { struct { int damageState=0; } body[2]; int kind=BATTLEMECH;
        int getObjectClass() { return kind; } int getWatchID() { return 7; } } guard;
    using GameObjectPtr=BattleMech*;
    struct Target { BattleMech* guard=nullptr;
        int getCaptureBlocker(int*, GameObjectPtr* blockers) { blockers[0]=guard; return guard!=nullptr; } } target;
    struct Manager { Target* target=nullptr; Target* getByWatchID(int) { return target; } } manager;
    auto* ObjectManager=&manager;
    struct Order { int code=0, targetWID=0; struct { int type=0, method=0, range=0, aimLocation=-1; bool pursue=false; } attackParams;
        void init(int, int next) { code=next; } } order;
    int captureTarget=1; int* mover=nullptr;
    const auto apply=[&] {
#include "capture_guard_legs.inc"
    };
    apply(); CHECK(order.code==0);
    manager.target=&target; apply(); CHECK(order.code==0);
    target.guard=&guard; guard.kind=0; apply(); CHECK(order.code==0);
    guard.kind=BATTLEMECH; apply();
    CHECK(order.code==TACTICAL_ORDER_ATTACK_OBJECT); CHECK(order.targetWID==7);
    CHECK(order.attackParams.aimLocation==MECH_BODY_LOCATION_LLEG);
    CHECK(order.attackParams.type==ATTACK_TO_DESTROY); CHECK(order.attackParams.method==ATTACKMETHOD_RANGED);
    CHECK(order.attackParams.range==FIRERANGE_OPTIMAL); CHECK(order.attackParams.pursue);
    guard.body[MECH_BODY_LOCATION_LLEG].damageState=IS_DAMAGE_DESTROYED; apply();
    CHECK(order.attackParams.aimLocation==MECH_BODY_LOCATION_RLEG);
}

namespace allied_destroy_test {
enum objective_status_type { OS_SUCCESSFUL, OS_UNDETERMINED };
static struct { bool dead = false; long team = 0; } target;
static bool MoverIsDeadOrDisabled(int) { return target.dead; }
static bool MoverIsCaptured(int, long team) { return target.team == team; }
struct CDestroySpecificEnemyUnit {
    int m_pUnitWID = 1;
    long m_initialTargetTeam = 0;
    long Alignment() const { return 0; }
    objective_status_type Status();
};
#include "allied_destroy.inc"
TEST_CASE("destroy unit objective does not count starting allies as captured") {
    CDestroySpecificEnemyUnit condition;
    target = {false, 0};
    CHECK(condition.Status() == OS_UNDETERMINED);
    condition.m_initialTargetTeam = 1;
    target.team = 1;
    CHECK(condition.Status() == OS_UNDETERMINED);
    target.team = 0;
    CHECK(condition.Status() == OS_SUCCESSFUL);
    condition.m_initialTargetTeam = 0;
    target.dead = true;
    CHECK(condition.Status() == OS_SUCCESSFUL);
}
}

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
    // Reaching an area can itself activate the enemies that set the later flag.
    CHECK_FALSE(flagProducer({{false, {}, false}, {false, "beta", true}}, producers));
    CHECK(flagProducer({{true, {}, false}, {false, "beta", true}}, producers) == 9);
    CHECK(flagProducer({{true, "alpha", true}, {false, "beta", true}}, producers) == 9);
}

using namespace mc2::techbrain;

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
