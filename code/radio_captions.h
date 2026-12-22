#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

#include "caption_queue.h"
#include "dradio.h"

// ACCESS-01 slice 2: caption text for pilot radio calls. The radio voices 1-3 recorded styles per call, so a line here
// is the meaning of the call, not a word-for-word transcript (verbatim per-clip text needs the audio transcribed and
// is a later slice). Square brackets mark a sound that is not speech. An empty line is never shown (the callsign
// fragment only ever plays in front of another call).
namespace mc2::captions {

namespace detail {
inline constexpr const char* kRadioLines[] = {
    "Acknowledged.",                // RADIO_ACK
    "Going for the called shot.",   // RADIO_CALLED_SHOT
    "Can't capture that.",          // RADIO_CANNOT_CAPTURE
    "Building captured.",           // RADIO_CAPTURED_BUILDING
    "Vehicle captured.",            // RADIO_CAPTURED_VEHICLE
    "Refit not finished.",          // RADIO_REFIT_INCOMPLETE
    "Refit complete.",              // RADIO_REFIT_DONE
    "Target destroyed.",            // RADIO_OBJECT_DEAD
    "Building destroyed.",          // RADIO_BUILDING_DEAD
    "Vehicle destroyed.",           // RADIO_VEHICLE_DEAD
    "Mech destroyed.",              // RADIO_MECH_DEAD
    "Salvage here.",                // RADIO_MECH_SALVAGE
    "Contact on sensors.",          // RADIO_SENSOR_CONTACT
    "We're in a minefield!",        // RADIO_HITTING_MINES
    "Under attack!",                // RADIO_UNDER_ATTACK
    "Air strike on us!",            // RADIO_UNDER_AIRSTRIKE
    "Path is blocked.",             // RADIO_MOVE_BLOCKED
    "Can't do that.",               // RADIO_ILLEGAL_ORDER
    "Ejecting!",                    // RADIO_EJECTING
    "[pilot cries out]",            // RADIO_DEATH
    "Mech crippled!",               // RADIO_CRIPPLED
    "I'm hurt!",                    // RADIO_PILOT_HURT
    "Weapon down.",                 // RADIO_WEAPON_DOWN
    "All weapons out!",             // RADIO_WEAPONS_OUT
    "Out of ammo!",                 // RADIO_AMMO_OUT
    "[taunts the enemy]",           // RADIO_TAUNT
    "Guarding.",                    // RADIO_GUARD
    "Target confirmed.",            // RADIO_TARGET_ACK
    "",                             // RADIO_CALLSIGN: only a prefix fragment, never captioned alone
    "Air strike on the way.",       // RADIO_AIRSTRIKE
    "Armor breached!",              // RADIO_ARMORHOLE
};
static_assert(std::size(kRadioLines) == RADIO_MESSAGE_COUNT, "one caption line per RadioMessageType, in enum order");
}  // namespace detail

// The caption line for a radio call, or "" for an id outside the table (never shown).
inline const char* radioLine(long messageType) {
    if (messageType < 0 || messageType >= static_cast<long>(std::size(detail::kRadioLines))) return "";
    return detail::kRadioLines[messageType];
}

// The caption for a call as it starts playing: the pilot's name as speaker ("" when unknown).
inline Caption radioCaption(std::string_view pilotName, long messageType) {
    return Caption{std::string(pilotName), radioLine(messageType), 0.f};
}

// Where the caption box sits: centred, its bottom edge at kBottomFraction of the screen height (above the bottom HUD
// block, which starts at 0.75 at the 100% UI scale), padded by kPad px, clamped on screen.
inline constexpr float kBottomFraction = 0.70f;
inline constexpr float kPad = 6.f;
struct Box { float x0, y0, x1, y1; };
inline Box captionBox(float screenW, float screenH, float textW, float textH) {
    const float w = textW + 2.f * kPad, h = textH + 2.f * kPad;
    const float x0 = std::max(0.f, (screenW - w) * 0.5f);
    const float y1 = screenH * kBottomFraction;
    return Box{x0, y1 - h, x0 + w, y1};
}

// The one queue the HUD shows (main thread only: radio playback and the HUD both run there).
inline Queue& hudQueue() {
    static Queue queue;
    return queue;
}

// Advance the HUD queue by the wall-clock time since the last tick (speech plays in real time whatever the game speed,
// and expiry must not depend on the HUD being drawn). Captions off: the queue is emptied.
inline void tick(bool captionsOn) {
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::chrono::duration<float>(now - last).count();
    last = now;
    if (!captionsOn) { hudQueue().clear(); return; }
    hudQueue().update(dt > 1.f ? 1.f : dt);
}

}  // namespace mc2::captions
