// Trigger: code/techbrain_layer.h (TechBrain AI option: levels, targeting, command, morale, scheduler).
#include "doctest.h"

#include "techbrain_layer.h"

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
