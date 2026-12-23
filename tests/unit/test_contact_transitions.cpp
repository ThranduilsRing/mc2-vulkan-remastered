// GAMEPLAY-04.1: transition counter for DisplayContactHold. Done test: "each contact changes visible state at most once
// per approach in 60 s; first visible at the sensor range". Synthetic traces at a fixed 60 Hz tick, no wall clock.
#include "doctest.h"
#include "../../mclib/contact_visibility.h"
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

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

TEST_CASE("contact transitions: a short sensor gap does not turn a known enemy into an icon")
{
    mc2::DisplayContactHold h;
    const auto at = [&h](int quality, float now) { return levelOf(h.update(mc2::contactVisibility(quality), now)); };
    CHECK(at(CONTACT_VISUAL, 0.0f) == 2);
    for (int i = 1; i <= 100; ++i) CHECK(at(CONTACT_SENSOR_QUALITY_2, 0.1f * i) == 2);
    CHECK(at(CONTACT_NONE, 10.1f) == 2);               // the gap
    CHECK(at(CONTACT_SENSOR_QUALITY_2, 10.2f) == 2);
    CHECK(at(CONTACT_NONE, 11.3f) == 0);               // lost for more than kHold: gone
    CHECK(at(CONTACT_SENSOR_QUALITY_2, 13.0f) == 1);   // and back as an icon
}

TEST_CASE("contact transitions: the identified mark of a save keeps the model, and ends when it would have ended")
{
    mc2::DisplayContactHold played;
    const auto level = [](mc2::DisplayContactHold& h, int quality, float now) { return levelOf(h.update(mc2::contactVisibility(quality), now)); };
    level(played, CONTACT_VISUAL, 0.0f);
    for (int i = 1; i <= 50; ++i) level(played, CONTACT_SENSOR_QUALITY_2, 0.1f * i);
    level(played, CONTACT_NONE, 5.5f);
    REQUIRE(played.modelSeen);
    mc2::DisplayContactHold loaded;
    loaded.restoreIdentified(played.lastDetected);
    CHECK(level(loaded, CONTACT_NONE, 5.6f) == 2);     // lost 0.6 s ago: still shown
    CHECK(level(loaded, CONTACT_SENSOR_QUALITY_2, 5.7f) == 2);
    mc2::DisplayContactHold late;
    late.restoreIdentified(played.lastDetected);
    level(late, CONTACT_NONE, 6.1f);
    level(played, CONTACT_NONE, 6.1f);
    CHECK_FALSE(late.modelSeen);
    CHECK(late.modelSeen == played.modelSeen);
    mc2::DisplayContactHold fresh;                     // no mark: an icon
    CHECK(level(fresh, CONTACT_SENSOR_QUALITY_2, 5.7f) == 1);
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
