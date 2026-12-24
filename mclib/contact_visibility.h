#pragma once
#include "../code/dcontact.h"

namespace mc2 {
// Home-team contact snapshot. Range/LOS is already resolved by getContactStatus;
// sensor quality alone never grants visual identification or a body/shadow.
struct ContactVisibility {
    int quality = CONTACT_NONE;
    bool model = false, bar = false, tag = false, blip = false, shadow = false;
    constexpr int sensorLevel() const { return model ? 0 : quality; }
};
constexpr ContactVisibility contactVisibility(int quality, bool visualOverride = false)
{
    if (visualOverride) quality = CONTACT_VISUAL;
    const bool visual = quality == CONTACT_VISUAL;
    const bool detected = quality >= CONTACT_SENSOR_QUALITY_1 && quality <= CONTACT_VISUAL;
    return {quality, visual, visual, detected && quality >= CONTACT_SENSOR_QUALITY_3,
            detected, visual};
}
// Presentation only: contact/LOS and saved mover state remain authoritative.
// Hysteresis: a contact stays shown for a hold period after it was last seen, and the shown state (model, sensor icon,
// nothing) changes at most once per hold period, so a unit whose LOS flickers at acquisition or at a ridge does not
// pop between model and icon.
struct DisplayContactHold {
    static constexpr float kHold = 1.0f;
    // A model that was in view stays in view this long after the last LOS frame (GAMEPLAY-04.1): mc2_01 contacts under canopy and at
    // ridges flip LOS every 0.06-1 s for tens of seconds, so a 1 s hold still popped the model once per second.
    static constexpr float kModelHold = 2.0f;
    float lastSeen = -100.0f;
    float lastDetected = -2.0f;
    float lastChange = -2.0f;
    bool modelSeen = false; // a model was in view during the current detection spell
    // Restore the identification memory from a save, with the time: the model stays until the sensor has lost the contact
    // for kHold (lastDetected = now, else the first update would clear the mark at once).
    void restoreIdentified(bool seen, float now) { if (seen) { modelSeen = true; lastDetected = now; } }
    int shownLevel = 0; // 0 nothing, 1 sensor icon, 2 model
    // CONTACT_VIS proof rows (GAMEPLAY-04.1): the raw and shown levels last traced; -1 = never traced.
    int tracedRaw = -1, tracedShown = -1;
    static constexpr int level(const ContactVisibility& c) { return c.model ? 2 : c.blip ? 1 : 0; }
    ContactVisibility detected, shown;
    ContactVisibility update(ContactVisibility contact, float now) {
        if (now < lastSeen) lastSeen = -100.0f;
        if (now < lastDetected) lastDetected = -2.0f;
        if (now < lastChange) { lastChange = -2.0f; shownLevel = 0; shown = {}; modelSeen = false; }
        if (contact.blip) { lastDetected = now; detected = contact; }
        if (contact.model) { lastSeen = now; modelSeen = true; }
        else if (!contact.blip && now - lastDetected >= kHold) modelSeen = false;
        // A known enemy keeps the model it was seen with until the sensor has lost it for kHold: a sensor gap of 0.1 s must not turn it into an icon for a second.
        const ContactVisibility want = (now - lastSeen < kModelHold || modelSeen) ? contactVisibility(CONTACT_VISUAL)
            : !contact.blip && now - lastDetected < kHold ? detected : contact;
        const int wantLevel = level(want);
        if (wantLevel != shownLevel) {
            if (now - lastChange < kHold) return shown;
            shownLevel = wantLevel;
            lastChange = now;
        }
        shown = want;
        return want;
    }
    // True once per change of the raw (detected) or shown level since the last call; call after update().
    bool traceChanged(const ContactVisibility& raw) {
        const int r = level(raw);
        if (r == tracedRaw && shownLevel == tracedShown) return false;
        tracedRaw = r;
        tracedShown = shownLevel;
        return true;
    }
};
} // namespace mc2
