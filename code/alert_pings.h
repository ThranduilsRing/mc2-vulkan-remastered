#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "dradio.h"

// ACCESS-06 slice 1: a ping on the tactical map where one of the player's units calls for help, so the warning does not
// rest on the radio voice alone (options.cfg AlertPings, default FALSE: nothing is queued or drawn). Radio::playMessage
// (main thread) requests a ping for an alert call; the tactical map resolves the pilot to its unit through the published
// HUD snapshot, keeps the ping alive kLifeSeconds on the wall clock and draws an expanding ring. Pure state, no drawing.
namespace mc2::alerts {

inline constexpr double kLifeSeconds = 3.0;     // a ping lasts this long
inline constexpr double kPulseSeconds = 1.0;    // one ring grows from kMinRadius to kMaxRadius in this time
inline constexpr float kMinRadius = 3.f;        // tactical-map HUD px
inline constexpr float kMaxRadius = 12.f;
inline constexpr std::size_t kMaxPings = 8;     // the oldest ping gives way past this

// The radio calls that mean "a unit of yours is in trouble".
constexpr bool isAlertCall(long radioMessageType) {
    return radioMessageType == RADIO_UNDER_ATTACK || radioMessageType == RADIO_UNDER_AIRSTRIKE ||
           radioMessageType == RADIO_HITTING_MINES || radioMessageType == RADIO_CRIPPLED;
}

struct Ping {
    const void* key = nullptr;   // the pilot: a new call from the same pilot restarts its ping
    float x = 0.f, y = 0.f, z = 0.f;   // world position of the unit when the ping was resolved
    double born = 0.0;           // wall-clock seconds
};

// Ring radius and opacity at an age (seconds since the ping was born).
inline float radiusAt(double age) {
    const double pulse = std::fmod(std::max(age, 0.0), kPulseSeconds) / kPulseSeconds;
    return kMinRadius + (kMaxRadius - kMinRadius) * static_cast<float>(pulse);
}
inline float alphaAt(double age) {
    return static_cast<float>(std::clamp(1.0 - age / kLifeSeconds, 0.0, 1.0));
}

class PingList {
public:
    void push(const void* key, float x, float y, float z, double now) {
        const auto existing = std::find_if(pings_.begin(), pings_.end(), [key](const Ping& p) { return p.key == key; });
        if (existing != pings_.end()) pings_.erase(existing);
        if (pings_.size() >= kMaxPings) pings_.erase(pings_.begin());
        pings_.push_back(Ping{key, x, y, z, now});
    }
    void expire(double now) {
        std::erase_if(pings_, [now](const Ping& p) { return now - p.born >= kLifeSeconds; });
    }
    const std::vector<Ping>& pings() const { return pings_; }
    void clear() { pings_.clear(); }

private:
    std::vector<Ping> pings_;
};

// Main-thread hand-off: pilots whose alert call was made since the tactical map last looked, and the live pings.
// A request keeps where the unit stood and when the call was made, so a map opened later neither rings the unit's new
// position nor shows an alert that has already run out.
struct Request {
    const void* pilot = nullptr;
    float x = 0.f, y = 0.f, z = 0.f;
    double when = 0.0;   // wall-clock seconds
};
inline std::vector<Request>& pendingPilots() {
    static std::vector<Request> pending;
    return pending;
}
inline void request(const void* pilot, float x, float y, float z, double when) {
    auto& pending = pendingPilots();
    if (!pilot) return;
    // Requests pile up while the map is closed: drop the ones already run out, and the oldest when still full, so a fresh call is never refused.
    std::erase_if(pending, [when](const Request& r) { return when - r.when >= kLifeSeconds; });
    if (pending.size() >= 64) pending.erase(pending.begin());
    pending.push_back(Request{pilot, x, y, z, when});
}
inline PingList& hudPings() {
    static PingList list;
    return list;
}

}  // namespace mc2::alerts
