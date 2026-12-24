// GAMEPLAY-04.1: transition counter for DisplayContactHold. Done test: "each contact changes visible state at most once
// per approach in 60 s; first visible at the sensor range". Synthetic traces at a fixed 60 Hz tick, no wall clock.
#include "doctest.h"
#include "../../mclib/contact_visibility.h"
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

// Production SensorSystem::getTeamContacts (sliced from code/contact.cpp) against stub types.
namespace ctc_test {
int warns = 0;
#define MC2_LOG_ONCE(...) (++warns)
#define Assert(c, ...) ((void)0)
struct GameObject {};
struct TeamSensorSystem {
    int calls = 0;
    long getContacts(GameObject*, int*, int, int) { ++calls; return 5; }
};
struct SensorSystem {
    TeamSensorSystem* master = nullptr;
    GameObject* owner = nullptr;
    long getTeamContacts(int* contactList, int contactCriteria, int sortType);
};
#include "sensor_team_contacts.inc"
#undef Assert
#undef MC2_LOG_ONCE
} // namespace ctc_test

namespace {
constexpr float kDt = 1.0f / 60.0f;
constexpr int kTicks = 60 * 60;

struct TraceResult {
    int changes = 0;          // shown-level changes (0 nothing, 1 icon, 2 model)
    int downgrades = 0;       // shown level went down
    int firstSensorTick = -1; // first tick the input carried a sensor blip
    int firstShownTick = -1;  // first tick the output showed anything
    int minGapTicks = 1 << 30;
    int finalLevel = 0;
};

int levelOf(const mc2::ContactVisibility& v) { return v.model ? 2 : v.blip ? 1 : 0; }

// input(tick) returns the resolved contact quality for that tick (what getContactStatus would give).
TraceResult run(const std::function<int(int)>& input)
{
    mc2::DisplayContactHold hold;
    TraceResult r;
    int level = 0, lastChangeTick = -1;
    for (int t = 0; t < kTicks; ++t) {
        const int q = input(t);
        const auto in = mc2::contactVisibility(q);
        if (r.firstSensorTick < 0 && in.blip) r.firstSensorTick = t;
        const int out = levelOf(hold.update(in, t * kDt));
        if (r.firstShownTick < 0 && out > 0) r.firstShownTick = t;
        if (out != level) {
            ++r.changes;
            if (out < level) ++r.downgrades;
            if (lastChangeTick >= 0 && t - lastChangeTick < r.minGapTicks) r.minGapTicks = t - lastChangeTick;
            lastChangeTick = t;
            level = out;
        }
    }
    r.finalLevel = level;
    return r;
}

struct Lcg {
    uint32_t s;
    float next01() { s = s * 1664525u + 1013904223u; return float(s >> 8) / float(1 << 24); }
};

void report(const char* name, const TraceResult& r)
{
    std::printf("[contact_transitions] %s changes=%d downgrades=%d firstSensor=%d firstShown=%d minGapTicks=%d final=%d\n",
        name, r.changes, r.downgrades, r.firstSensorTick, r.firstShownTick, r.minGapTicks, r.finalLevel);
}
} // namespace

TEST_CASE("contact transitions: clean approach changes once per range band")
{
    // Out of range 10 s, sensor range 10 s, visual from 20 s on.
    const auto r = run([](int t) { return t < 600 ? CONTACT_NONE : t < 1200 ? CONTACT_SENSOR_QUALITY_2 : CONTACT_VISUAL; });
    report("clean", r);
    CHECK(r.changes == 2);
    CHECK(r.downgrades == 0);
    CHECK(r.firstShownTick <= r.firstSensorTick);
    CHECK(r.finalLevel == 2);
}

TEST_CASE("contact transitions: LOS flipping every 0.06-1 s for 60 s does not pop the model")
{
    for (uint32_t seed : {1u, 7u, 12345u}) {
        Lcg rng{seed};
        // Contact sits at sensor range the whole minute; LOS toggles with a 0.06-1.0 s dwell.
        std::vector<char> los(kTicks);
        bool on = true;
        for (int t = 0; t < kTicks;) {
            const int dwell = int((0.06f + rng.next01() * 0.94f) * 60.0f + 0.5f);
            for (int i = 0; i < dwell && t < kTicks; ++i, ++t) los[t] = on;
            on = !on;
        }
        const auto r = run([&](int t) { return los[t] ? CONTACT_VISUAL : CONTACT_SENSOR_QUALITY_2; });
        char name[32];
        std::snprintf(name, sizeof name, "los_flip_seed%u", seed);
        report(name, r);
        CHECK(r.changes <= 1);
        CHECK(r.downgrades == 0);
        CHECK(r.firstShownTick <= r.firstSensorTick);
    }
}

TEST_CASE("contact transitions: ridge pattern with sub-hold LOS gaps")
{
    // 3 s visible, 1.9 s hidden behind the ridge (gap shorter than kModelHold), repeated.
    const auto r = run([](int t) { return (t % 294) < 180 ? CONTACT_VISUAL : CONTACT_SENSOR_QUALITY_2; });
    report("ridge", r);
    CHECK(r.changes == 1);
    CHECK(r.downgrades == 0);
    CHECK(r.firstShownTick <= r.firstSensorTick);
}

TEST_CASE("contact transitions: leaving and re-entering sensor range is one change per approach")
{
    // Approach 1: sensor 2 s, visual until 20 s. Leaves for 10 s. Approach 2: visual again from 30 s.
    const auto r = run([](int t) {
        if (t < 120) return int(CONTACT_SENSOR_QUALITY_2);
        if (t < 1200) return int(CONTACT_VISUAL);
        if (t < 1800) return int(CONTACT_NONE);
        return int(CONTACT_VISUAL);
    });
    report("leave_reenter", r);
    // up (icon), up (model), down (gone), up (model): two approaches, no extra pops inside either.
    CHECK(r.changes == 4);
    CHECK(r.downgrades == 1);
    CHECK(r.firstShownTick <= r.firstSensorTick);
    CHECK(r.minGapTicks >= int(mc2::DisplayContactHold::kHold * 60.0f) - 1);
}

TEST_CASE("contact transitions: a model seen then sensor-only for 20 s never drops to an icon")
{
    // mc2_01 run2: model, then 2-18 s of sensor-only detection, then model again popped model -> icon -> model.
    const auto r = run([](int t) {
        return t < 600 ? int(CONTACT_VISUAL) : t < 1800 ? int(CONTACT_SENSOR_QUALITY_2) : t < 2400 ? int(CONTACT_VISUAL) : int(CONTACT_SENSOR_QUALITY_2);
    });
    report("model_then_sensor_only", r);
    CHECK(r.changes == 1);        // nothing -> model, and it stays
    CHECK(r.downgrades == 0);
    CHECK(r.finalLevel == 2);
    // Detection lost for good: the model goes (one downgrade), and a later sensor-only return is an icon, not a model.
    const auto g = run([](int t) { return t < 600 ? int(CONTACT_VISUAL) : t < 1200 ? int(CONTACT_NONE) : int(CONTACT_SENSOR_QUALITY_2); });
    CHECK(g.finalLevel == 1);
}

TEST_CASE("contact transitions: a known enemy keeps its model through a 0.1 s sensor gap (785)")
{
    // Model, 20 s sensor-only (past the 2 s model hold), a 6-tick sensor gap, sensor-only again: no icon in between.
    const auto r = run([](int t) {
        return t < 60 ? int(CONTACT_VISUAL) : (t >= 1260 && t < 1266) ? int(CONTACT_NONE) : int(CONTACT_SENSOR_QUALITY_2);
    });
    CHECK(r.downgrades == 0);
    CHECK(r.finalLevel == 2);
    // A gap of more than 1 s ends the identification: the model goes.
    const auto g = run([](int t) { return t < 60 ? int(CONTACT_VISUAL) : t < 1260 ? int(CONTACT_SENSOR_QUALITY_2) : int(CONTACT_NONE); });
    CHECK(g.finalLevel == 0);
}

TEST_CASE("contact transitions: an identified mark restored from a save shows the model, then expires after 1 s")
{
    mc2::DisplayContactHold hold;
    const float now = 50.0f;
    hold.restoreIdentified(true, now);
    // First update after the load with no sensor at all: still the model.
    CHECK(hold.update(mc2::contactVisibility(CONTACT_NONE), now).model);
    CHECK(hold.update(mc2::contactVisibility(CONTACT_NONE), now + 0.5f).model);
    // Sensor-only contact keeps the model while detected.
    mc2::DisplayContactHold held;
    held.restoreIdentified(true, now);
    CHECK(held.update(mc2::contactVisibility(CONTACT_SENSOR_QUALITY_2), now).model);
    CHECK(held.update(mc2::contactVisibility(CONTACT_SENSOR_QUALITY_2), now + 10.0f).model);
    // Not identified: no model.
    mc2::DisplayContactHold none;
    none.restoreIdentified(false, now);
    CHECK_FALSE(none.update(mc2::contactVisibility(CONTACT_SENSOR_QUALITY_2), now).model);
    // Lost for 1 s: gone.
    CHECK_FALSE(hold.update(mc2::contactVisibility(CONTACT_NONE), now + 1.1f).model);
}

TEST_CASE("contact transitions: CONTACT_VIS trace fires once per raw or shown level change")
{
    // The [CONTACT_VIS v1] row (Mover::traceDisplayContact) prints when traceChanged is true. It must fire on the first
    // frame, on every raw-level change and on every shown-level change, and never on a frame where neither moved.
    mc2::DisplayContactHold hold;
    int rows = 0, rawChanges = 0, shownChanges = 0;
    int lastRaw = -1, lastShown = -1;
    for (int t = 0; t < kTicks; ++t) {
        // LOS flicker pattern: sensor for 2 s, then visual with a 0.25 s gap every second, then gone after 40 s.
        const int q = t < 120 ? int(CONTACT_SENSOR_QUALITY_2)
            : t < 2400 ? ((t % 60) < 15 ? int(CONTACT_SENSOR_QUALITY_2) : int(CONTACT_VISUAL)) : int(CONTACT_NONE);
        const auto raw = mc2::contactVisibility(q);
        const auto shown = hold.update(raw, t * kDt);
        const int r = levelOf(raw), s = levelOf(shown);
        CHECK(s == hold.shownLevel);   // the row prints shownLevel: it must be the level of what was drawn
        const bool fired = hold.traceChanged(raw);
        const bool moved = r != lastRaw || s != lastShown;
        CHECK(fired == moved);
        rows += fired ? 1 : 0;
        rawChanges += (lastRaw >= 0 && r != lastRaw) ? 1 : 0;
        shownChanges += (lastShown >= 0 && s != lastShown) ? 1 : 0;
        lastRaw = r;
        lastShown = s;
        CHECK_FALSE(hold.traceChanged(raw));   // a second call in the same frame never repeats the row
    }
    CHECK(rows >= 1 + rawChanges);
    CHECK(rows <= 1 + rawChanges + shownChanges);
    CHECK(shownChanges <= 3);                  // icon, model, gone: the hold keeps the flicker off screen
    CHECK(rawChanges > 60);                    // ...while raw flips on every LOS gap (the rows show both)
}

TEST_CASE("sensor without a team master (captured vehicle) returns no contacts and does not dereference it (1146)")
{
    ctc_test::SensorSystem sensor;
    int list[4] = {};
    CHECK(sensor.getTeamContacts(list, 0, 0) == 0);
    CHECK(ctc_test::warns == 1);
    ctc_test::TeamSensorSystem team;
    sensor.master = &team;
    CHECK(sensor.getTeamContacts(list, 0, 0) == 5);
    CHECK(team.calls == 1);
}
