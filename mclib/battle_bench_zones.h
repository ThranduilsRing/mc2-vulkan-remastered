// PERF-42: per-frame named zones inside the DrawRecordNs window (main thread only). Render/platform side only: sim code must not include this.
// mc2_hitch2::Scope feeds it while a draw record is open: each close adds inclusive and exclusive (inclusive minus nested scopes) ns. Recording stops at
// the window end, so the present worker and the sim tick never touch the table. Emitted as one "zones" row per frame next to the "cpu" row.
#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace mc2::battlebench::zones {
inline constexpr int kMax = 192;
struct Row { const char* name; size_t len; int64_t inclNs, exclNs; uint32_t calls; };
inline Row rows[kMax];
inline int count = 0;
inline uint32_t closes = 0;      // every close this frame, including ones past kMax
inline uint32_t dropped = 0;     // closes that found the table full
inline thread_local bool active = false;   // set only on the main thread while a draw record window is open
inline int64_t windowNs = 0;     // last closed window, ns
inline double perScopeNs = 0.0;  // calibrated cost of one open+close pair (ns), 0 until calibrated
inline void reset() { count = 0; closes = 0; dropped = 0; }
inline void add(std::string_view nm, int64_t incl, int64_t excl) {
    const char* name = nm.data(); const size_t len = nm.size();
    ++closes;
    for (int i = 0; i < count; ++i) {
        Row& r = rows[i];
        if (r.name == name || (r.len == len && std::memcmp(r.name, name, len) == 0)) { r.inclNs += incl; r.exclNs += excl; ++r.calls; return; }
    }
    if (count < kMax) rows[count++] = {name, len, incl, excl, 1};
    else ++dropped;
}
// One JSON row, built in a buffer and written with one fwrite: the GPU row is written from another thread, so piecewise writes would interleave.
inline void emit(std::FILE* out, unsigned long long frame) {
    if (!out || !closes) return;
    static char buf[16384];
    int n = std::snprintf(buf, sizeof buf, "{\"type\":\"zones\",\"frame\":%llu,\"window_ms\":%.6f,\"closes\":%u,\"dropped\":%u,\"overhead_ms\":%.6f,\"z\":{",
                          frame, windowNs / 1.0e6, closes, dropped, closes * perScopeNs / 1.0e6);
    for (int i = 0; i < count && n > 0 && n < static_cast<int>(sizeof buf) - 160; ++i)
        n += std::snprintf(buf + n, sizeof buf - n, "%s\"%.*s\":[%.6f,%.6f,%u]", i ? "," : "", static_cast<int>(rows[i].len), rows[i].name,
                           rows[i].inclNs / 1.0e6, rows[i].exclNs / 1.0e6, rows[i].calls);
    if (n <= 0 || n >= static_cast<int>(sizeof buf) - 4) return;
    n += std::snprintf(buf + n, sizeof buf - n, "}}\n");
    std::fwrite(buf, 1, static_cast<size_t>(n), out);
}
} // namespace mc2::battlebench::zones
