// Small save-side helpers kept header-only so the unit tier can exercise the real code.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "mc2fmt.h"
#include "save_archive.h"

namespace mc2::save {
// Nine significant digits round-trip a float exactly; atof reads them back as before (legacy "{:f}" saves load unchanged).
inline void exactFloatLine(char (&line)[255], std::string_view name, float value) {
    mc2::fmt::to_buf(line, "f {} = {:.9g}\r\n", name, value);
}

// The campaign script variables (16 ints) as an optional block; F is a FitIniFile. An absent block reads as sixteen zeros.
template<class F> void writeCampaignVars(F& file, const int (&vars)[16]) {
    file.writeBlock("CampaignGlobalVars");
    for (int i = 0; i < 16; ++i)
        file.writeIdLong(std::format("Var{}", i), vars[i]);
}
template<class F> void readCampaignVars(F& file, int (&vars)[16]) {
    for (int& v : vars) v = 0;
    if (file.seekBlock("CampaignGlobalVars") != 0) return;
    for (int i = 0; i < 16; ++i) {
        long v = 0;
        if (file.readIdLong(std::format("Var{}", i), v) == 0) vars[i] = static_cast<int>(v);
    }
}

// The mission settings a resumed mission continues from: the general alarm, the native mission values and the scenario timers
// (State has startTime, currentTime, expired, updateWhilePaused). A save without ScriptStateSaved leaves the live values alone.
template<class F, class State> void writeScriptState(F& file, bool alarm, std::span<const float> values, std::span<const State> timers) {
    file.writeIdBoolean("ScriptStateSaved", true);
    file.writeIdBoolean("GeneralAlarm", alarm);
    auto exact = [&](const std::string& name, float v) {
        char line[255];
        exactFloatLine(line, name, v);
        file.write(reinterpret_cast<std::uint8_t*>(line), std::strlen(line));
    };
    for (size_t i = 0; i < values.size(); ++i)
        exact(std::format("MissionValue{}", i), values[i]);
    for (size_t t = 0; t < timers.size(); ++t) {
        exact(std::format("Timer{}Start", t + 1), timers[t].startTime);
        exact(std::format("Timer{}Current", t + 1), timers[t].currentTime);
        file.writeIdBoolean(std::format("Timer{}Expired", t + 1), timers[t].expired);
        file.writeIdBoolean(std::format("Timer{}UpdateWhilePaused", t + 1), timers[t].updateWhilePaused);
    }
}
template<class F, class State> bool readScriptState(F& file, bool& alarm, std::span<float> values, std::span<State> timers) {
    bool saved = false;
    if (file.readIdBoolean("ScriptStateSaved", saved) != 0 || !saved) return false;
    bool a = false;
    file.readIdBoolean("GeneralAlarm", a);
    alarm = a;
    for (size_t i = 0; i < values.size(); ++i) {
        float v = 0.0f;
        file.readIdFloat(std::format("MissionValue{}", i), v);
        values[i] = v;
    }
    for (size_t t = 0; t < timers.size(); ++t) {
        State s;
        file.readIdFloat(std::format("Timer{}Start", t + 1), s.startTime);
        file.readIdFloat(std::format("Timer{}Current", t + 1), s.currentTime);
        file.readIdBoolean(std::format("Timer{}Expired", t + 1), s.expired);
        file.readIdBoolean(std::format("Timer{}UpdateWhilePaused", t + 1), s.updateWhilePaused);
        timers[t] = s;
    }
    return true;
}

// Reorders a typed pool to the saved order when the saved handles name exactly the objects it holds; otherwise leaves it alone.
template<class Pool, class Obj>
void applyPoolOrder(std::span<Pool> pool, const std::vector<int32_t>& handles, Obj** objList, long maxObjects) {
    if (!pool.data() || pool.empty() || handles.size() != pool.size()) return;
    std::vector<Pool> next(pool.size());
    for (size_t i = 0; i < pool.size(); ++i) {
        const int32_t h = handles[i];
        if (h < 1 || h > maxObjects || !objList[h]) return;
        next[i] = static_cast<Pool>(objList[h]);
    }
    std::vector<Pool> sortedNext = next, current(pool.begin(), pool.end());
    std::sort(sortedNext.begin(), sortedNext.end());
    std::sort(current.begin(), current.end());
    if (sortedNext != current) return;
    std::copy(next.begin(), next.end(), pool.begin());
}

// Tail of the animation section, after the per-object records: six pool orders, then the sensor scan cursor and LOS flag. Older saves end before
// either; an absent part keeps its default. A part that is present but truncated or has a bad cursor rejects the archive.
struct AnimationTail {
    std::vector<int32_t> order[6];
    int32_t scanCursor = 0;
    bool enemyInLOS = false, hasScan = false;
};
// Current writers always include both parts; hasScan is reader-derived metadata.
inline void writeAnimationTail(Archive& archive, AnimationTail& tail) {
    for (auto& handles : tail.order) archive(handles);
    archive(tail.scanCursor, tail.enemyInLOS);
}
inline void readAnimationTail(Archive& archive, AnimationTail& tail, int numTeams, bool haveSensor) {
    if (archive.remaining() > 0)
        for (auto& handles : tail.order) archive(handles);
    if (archive.remaining() > 0) {
        archive(tail.scanCursor, tail.enemyInLOS);
        tail.hasScan = true;
        if (archive.good() && (!haveSensor || tail.scanCursor < 0 || tail.scanCursor >= numTeams)) archive.reject("sensor_scan_cursor");
    }
}
}
