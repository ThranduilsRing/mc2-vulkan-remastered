// Automatic graphics preset: which Low / Medium / High / Ultra preset a graphics card starts on when the player has not chosen one.
//
// WHAT: a pure function from the picked graphics card (mc2::options::DeviceInfo) to a preset, the "has the player saved graphics settings" test
// on an options.cfg text, and the record of an automatic choice the options screen shows. WHY: most players never open the options menu, and
// every card used to start on High. Owner 2026-12-05: Ultra for everything except the worst cards. A saved choice always wins.
#pragma once
#include "GraphicsPanelModel.h"
#include "../Gates/render_options_cfg.h"

namespace mc2::options::autoquality {

namespace gp = mc2::options::gfxpanel;

enum class Tier { Unknown, Software, SmallMemory, Standard, UltraAutoTextures, Ultra, Apple, Deck, IntelHd630 };

inline constexpr unsigned long long kMiB = 1024ull * 1024ull;
// Cards report a little under their marketing size; the slack keeps a "6 GB" and a "3 GB" card in their class.
inline constexpr unsigned long long kUltraTexturesMiB = 5900, kUltraMiB = 2900;
// Under this an Apple GPU's share does not hold High (an 8 GB Mac: about 1.3 GiB).
inline constexpr unsigned long long kAppleHighMiB = 2048;

struct Pick {
    Tier tier = Tier::Unknown;
    gp::Preset preset = gp::Preset::High;
    bool textureAuto = false;   // Ultra with the texture quality left on Auto (cards under 6 GiB), so a 4 GB card is not pushed past its memory
    const char* why = "";
    // Tier-specific cost cuts on top of the preset (engine tuning, not player rows). 0 / -1 = the preset's own value.
    float renderScale = 0.f;
    int terrainLadder = -1;
    int reflectionQuality = -1;
    bool rayTraced = true;   // ray-traced sun and tree shadows as applyPick leaves them (off for the Steam Deck tier)
    int frameRateLimit = -1; // RenderOptions::frameRateLimit selection; -1 leaves the setting alone
};

// Apple GPUs (every Mac): the M1 Air held 24 fps on mc2_01 and 16 on mc2_10 at full scale, with the terrain fragment pass 75% of the GPU frame.
// Owner 2026-12-08: 60 fps beats terrain detail on the Mac and a 70% render scale is acceptable there.
// M1 measurements (mc2_10, 70% scale): the terrain pass is 24 ms with the full ladder and 7 ms without ladder bit 2 (the detail normals and turf albedo
// in the terrain fragment shader); bits 1, 4, 8, 32 cost almost nothing and anisotropy is not the cost. So the tier drops only bit 2: 63 - 2.
inline constexpr float kAppleRenderScale = 0.7f;
inline constexpr int kAppleTerrainLadder = 61;

// Steam Deck (AMD 0x1002 device 0x163F LCD or 0x1435 OLED): measured on mc2_24 at 1280x800, graphics ms per frame: Low 14.5; Medium 27.9 and 28.6;
// Medium at 75% render scale 18.5 and 20.9, and the picture at 75% is hard to tell from full resolution. So the Deck gets Medium's rows at 75%
// scale with ray-traced shadows off, instead of Low (no shadows and a blurred ground). Other shared-memory cards keep dividing memory by four.
inline constexpr float kDeckRenderScale = 0.75f;
inline bool isSteamDeck(const DeviceInfo& d) {
    return isSteamDeckId(d.vendorId, d.deviceId);
}

// Intel HD 630 (vendor 0x8086, device 0x591B, the laptop's 16 GiB shared chip), mc2_01 at 1280x720: Low 120 fps (60 at 1920x1080), Medium 24,
// Medium at 75% scale 34, High 23 (worn airfield off). Medium never nears 60 on this chip, so above the SmallMemory line it gets Low too.
// Other Intel chips (Xe, Arc) are not caught by this id.
inline bool isIntelHd630(const DeviceInfo& d) { return d.vendorId == 0x8086 && d.deviceId == 0x591B; }

// Data behind the thresholds: Apple M1 at 30-43 fps on High; a GTX 1050 Ti (4 GB) ran 120-146 fps on High.
// Integrated and unified-memory GPUs with enough memory therefore stay on High (Ultra adds texture tier 3, soft + lit particles and sharpening).
// Under 2.9 GiB High does not fit (a mission takes about 2 GiB) and the game would end at mission load: those start on Low. The automatic choice
// keeps dividing shared memory by four for the other integrated cards; the renderer's residency budget now allows half of a unified heap.
inline Pick pickTier(const DeviceInfo& d) {
    if (!d.known) return {Tier::Unknown, gp::Preset::High, false, "device unknown"};
    if (d.type == 4) return {Tier::Software, gp::Preset::Low, false, "software device"};
    const unsigned long long mib = (d.unifiedMemory ? d.vramBytes / 4 : d.vramBytes) / kMiB;
    if (d.apple) return {Tier::Apple, mib < kAppleHighMiB ? gp::Preset::Low : gp::Preset::High, false, "Apple GPU: 70% render scale, lean terrain shading", kAppleRenderScale, kAppleTerrainLadder};
    if (isSteamDeck(d)) return {Tier::Deck, gp::Preset::Medium, false, "Steam Deck: Medium at 75% render scale, ray-traced shadows off", kDeckRenderScale, -1, -1, false};
    if (mib < kUltraMiB) return {Tier::SmallMemory, gp::Preset::Low, false, "under 3 GiB of video memory for the game"};
    if (isIntelHd630(d)) return {Tier::IntelHd630, gp::Preset::Low, false, "Intel HD 630: Low"};
    if (d.type != 2 && d.type != 3) return {Tier::Standard, gp::Preset::High, false, "integrated or unified memory"};
    if (mib >= kUltraTexturesMiB) return {Tier::Ultra, gp::Preset::Ultra, false, "discrete, 6 GiB or more"};
    return {Tier::UltraAutoTextures, gp::Preset::Ultra, true, "discrete, 3 to 6 GiB"};
}

// Chips that share memory and power budget with the processor draw frames the display never shows: they start on "match the display" (selection 6).
// Desktop cards, software and unknown devices keep the player's value.
inline Pick pickPreset(const DeviceInfo& d) {
    Pick p = pickTier(d);
    if (d.known && d.type != 4 && (d.apple || isSteamDeck(d) || (d.vendorId == 0x8086 && d.type == 1))) p.frameRateLimit = 6;
    return p;
}

inline void applyTierCuts(const Pick& p, RenderOptions& r) {
    if (p.renderScale > 0.f) { r.renderScale = p.renderScale; gp::reconcileUpscaler(r); }
    if (p.reflectionQuality >= 0) r.reflectionQuality = p.reflectionQuality;
    if (p.terrainLadder >= 0) {
        r.terrainLadder = p.terrainLadder;
        r.grass = (p.terrainLadder & 2) != 0;   // the automatic cut shows Grass off
    }
}

// The new trees start on for cards of about 1.5 times an RTX 2070 SUPER or more, told by name (owner 12-30); everybody else picks them in the menu.
// Measured 12-30 at 1080p Ultra: +9 to +11 ms on an RTX 2070 SUPER, +3 to +5 ms on an RX 7900 XTX. The other cards are placed by their usual ranking, not
// measured. NVIDIA from the 30 series: x80 and x90; from the 40 series also x70. AMD: 6800 XT, 6900 up, 7800 up, 9070 up. Laptop chips run a class lower.
inline constexpr unsigned long long kNewTreesMiB = 7600;   // and they have to fit
inline bool fastForNewTrees(std::string_view name) {
    const bool laptop = name.find("Laptop") != std::string_view::npos || name.find("Max-Q") != std::string_view::npos;
    const auto model = [&](std::string_view brand) {   // the four-digit number after the brand, 0 = none
        const size_t at = name.find(brand);
        int n = 0, digits = 0;
        if (at != std::string_view::npos)
            for (size_t i = at + brand.size(); i < name.size() && name[i] >= '0' && name[i] <= '9'; ++i, ++digits) n = n * 10 + (name[i] - '0');
        return digits == 4 ? n : 0;
    };
    if (const int n = model("RTX "))   // RTX A4000 and the like have no plain number
        return laptop ? n >= 4000 && n % 100 >= 80 : (n >= 3000 && n % 100 >= 80) || (n >= 4000 && n % 100 >= 70);
    if (const int n = model("RX ")) {
        const bool mobile = laptop || name.find(std::to_string(n) + "M") != std::string_view::npos || name.find(std::to_string(n) + "S") != std::string_view::npos;
        return !mobile && ((n == 6800 && name.find("6800 XT") != std::string_view::npos) || (n >= 6900 && n < 7000) || (n >= 7800 && n < 8000) || (n >= 9070 && n < 9100));
    }
    return false;
}
inline bool startsWithNewTrees(const DeviceInfo& d) {
    return d.known && d.type == 2 && d.rayQuery && !d.unifiedMemory && !d.apple && !isSteamDeck(d) && d.vramBytes / kMiB >= kNewTreesMiB && fastForNewTrees(d.name);
}

// Apply the pick to the settings. Ray tracing stays on in every tier except the Steam Deck tier (the Low and Medium presets turn it off; the owner
// wants it on wherever the card supports it, and publish() forces it off where it does not).
inline void applyPick(const Pick& p, RenderOptions& r, gp::Toggles& t) {
    gp::applyPreset(p.preset, r, t);
    applyTierCuts(p, r);
    // Not in applyTierCuts: presets never touch the frame limit, and shownPreset rebuilds the tuned preset through the cuts.
    if (p.frameRateLimit >= 0) r.frameRateLimit = p.frameRateLimit;
    if (p.textureAuto) r.textureQuality = -1;
    r.rtSunShadows = r.rtTreeShadows = p.rayTraced;
}

// True when options.cfg already holds a graphics-panel key: the player (or version 0.1) saved graphics settings, so nothing is chosen for them.
inline bool hasSavedGraphics(std::string_view cfgText) {
    for (const gp::Row& row : gp::kRows)
        if ((row.rb || row.ri || row.rf) && cfg::get(cfgText, row.key)) return true;
    return false;
}

// The preset row's state: the preset the settings match under the current device (a card without ray queries has RT forced off, which still counts
// as a match), and whether it matches only because the texture quality is Auto (Ultra on a 3 to 6 GiB card).
struct Shown { gp::Preset preset; bool textureAuto; };
inline Shown shownPreset(const RenderOptions& r, const gp::Toggles& t, const DeviceInfo& d) {
    for (int i = 0; i < 4; ++i) {
        RenderOptions r2 = r; gp::Toggles t2 = t;
        gp::applyPreset(static_cast<gp::Preset>(i), r2, t2);
        clampToDevice(r2, d);
        if (r2 == r && t2 == t) return {static_cast<gp::Preset>(i), false};
        if (static_cast<gp::Preset>(i) == pickPreset(d).preset) {   // the preset as the card's tier tunes it
            RenderOptions r3 = r2;
            const Pick pick = pickPreset(d);
            applyTierCuts(pick, r3);
            r3.rtSunShadows = r3.rtTreeShadows = pick.rayTraced;   // as applyPick leaves it (off only for the Steam Deck tier)
            clampToDevice(r3, d);
            if (r3 == r && t2 == t) return {static_cast<gp::Preset>(i), false};
        }
        if (i == 3 && r.textureQuality == -1) {
            r2.textureQuality = -1;
            if (r2 == r && t2 == t) return {gp::Preset::Ultra, true};
        }
    }
    return {gp::Preset::Custom, false};
}

// The automatic choice made this launch; cleared when the player saves from the options screen. The options screen reads it.
struct Chosen { bool active = false; Pick pick; };
inline Chosen g_chosen;

}  // namespace mc2::options::autoquality
