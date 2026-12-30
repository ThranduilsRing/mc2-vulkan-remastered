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

enum class Tier { Unknown, Software, SmallMemory, Standard, UltraAutoTextures, Ultra, Apple, Deck };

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
    bool rayTraced = true;   // ray-traced sun and tree shadows as applyPick leaves them (off for the Steam Deck tier)
    bool grassOff = false;   // Apple tier starts with Grass off (the measured M1 saving); other tiers leave the Grass row alone
};

// Apple GPUs (every Mac): the M1 Air held 24 fps on mc2_01 and 16 on mc2_10 at full scale, with the terrain fragment pass 75% of the GPU frame.
// Owner 2026-12-08: 60 fps beats terrain detail on the Mac and a 70% render scale is acceptable there.
// M1 measurements (mc2_10, 70% scale): the terrain pass is 24 ms with the full ladder and 7 ms without ladder bit 2 (the detail normals and turf albedo
// in the terrain fragment shader); bits 1, 4, 8, 32 cost almost nothing and anisotropy is not the cost. So the tier starts with the Grass row off
// (which clears bit 2 on the normal path) and the ladder without it: 63 - 2; the player can turn Grass back on.
inline constexpr float kAppleRenderScale = 0.7f;
inline constexpr int kAppleTerrainLadder = 61;

// Steam Deck (AMD 0x1002 device 0x163F LCD or 0x1435 OLED): measured on mc2_24 at 1280x800, graphics ms per frame: Low 14.5; Medium 27.9 and 28.6;
// Medium at 75% render scale 18.5 and 20.9, and the picture at 75% is hard to tell from full resolution. So the Deck gets Medium's rows at 75%
// scale with ray-traced shadows off, instead of Low (no shadows and a blurred ground). Other shared-memory cards keep dividing memory by four.
inline constexpr float kDeckRenderScale = 0.75f;
inline bool isSteamDeck(const DeviceInfo& d) {
    return d.vendorId == 0x1002 && (d.deviceId == 0x163F || d.deviceId == 0x1435);
}

// Data behind the thresholds: Intel HD 630 ran mc2_01 at 42 fps and Apple M1 at 30-43 fps on High; a GTX 1050 Ti (4 GB) ran 120-146 fps on High.
// Integrated and unified-memory GPUs with enough memory therefore stay on High (Ultra adds texture tier 3, soft + lit particles and sharpening).
// Under 2.9 GiB High does not fit (a mission takes about 2 GiB) and the game would end at mission load: those start on Low. The automatic choice
// keeps dividing shared memory by four for the other integrated cards; the renderer's residency budget now allows half of a unified heap.
inline Pick pickPreset(const DeviceInfo& d) {
    if (!d.known) return {Tier::Unknown, gp::Preset::High, false, "device unknown"};
    if (d.type == 4) return {Tier::Software, gp::Preset::Low, false, "software device"};
    const unsigned long long mib = (d.unifiedMemory ? d.vramBytes / 4 : d.vramBytes) / kMiB;
    if (d.apple) return {Tier::Apple, mib < kAppleHighMiB ? gp::Preset::Low : gp::Preset::High, false, "Apple GPU: 70% render scale, lean terrain shading", kAppleRenderScale, kAppleTerrainLadder, true, true};
    if (isSteamDeck(d)) return {Tier::Deck, gp::Preset::Medium, false, "Steam Deck: Medium at 75% render scale, ray-traced shadows off", kDeckRenderScale, -1, false};
    if (mib < kUltraMiB) return {Tier::SmallMemory, gp::Preset::Low, false, "under 3 GiB of video memory for the game"};
    if (d.type != 2 && d.type != 3) return {Tier::Standard, gp::Preset::High, false, "integrated or unified memory"};
    if (mib >= kUltraTexturesMiB) return {Tier::Ultra, gp::Preset::Ultra, false, "discrete, 6 GiB or more"};
    return {Tier::UltraAutoTextures, gp::Preset::Ultra, true, "discrete, 3 to 6 GiB"};
}

inline void applyTierCuts(const Pick& p, RenderOptions& r) {
    if (p.renderScale > 0.f) { r.renderScale = p.renderScale; gp::reconcileUpscaler(r); }
    if (p.terrainLadder >= 0) r.terrainLadder = p.terrainLadder;
}

// Apply the pick to the settings. Ray tracing stays on in every tier except the Steam Deck tier (the Low and Medium presets turn it off; the owner
// wants it on wherever the card supports it, and publish() forces it off where it does not).
inline void applyPick(const Pick& p, RenderOptions& r, gp::Toggles& t) {
    gp::applyPreset(p.preset, r, t);
    applyTierCuts(p, r);
    if (p.textureAuto) r.textureQuality = -1;
    if (p.grassOff) r.grass = false;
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
