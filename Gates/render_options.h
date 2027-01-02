// Gates/render_options.h -- the player-facing render options that live in options.cfg.
//
// WHAT: one struct of values, one table that names each options.cfg key with its type, default and bounds, and the validation shared by the
// two ways a value arrives (the options.cfg loader in CPrefs, and the MC2_OPTIONS_OVERRIDE test channel).
// WHY: these were environment gates that a launcher checkbox set for a player. A player setting belongs in the file the game already owns,
// read once at startup, with a bad value rejected loudly instead of silently becoming something else. Header-only so the engine, the
// mclib readers, the editor and the unit tests see the same table with no link dependency; it never logs (the caller owns the log line).
#pragma once

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <source_location>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace mc2::options {

enum class ShorelineLook { Current, FoamFirst, RealWaves };

// Defaults here ARE the shipped defaults: a missing key, a missing file, and a tool that never loads options.cfg all behave alike.
struct RenderOptions {
    int frameRateLimit = 0; // 0 Off, 1..5: 60/120/144/165/240, 6 Match display, 7..9: 30/40/45
    int vsync = 2; // 0 Off (uncapped, tears), 1 On (FIFO), 2 Fast (the default: newest frame at each refresh, no tearing where the driver can)
    int backgroundMode = 0; // a window that is not visible (minimized/hidden/cloaked) skips presents; 0 keep running, 1 also pause the mission when unfocused
    int cameraView = 2; // 0 Stock, 1 Closer, 2 Wide
    float cameraFov = 0.0f; // horizontal field of view in degrees (30..90); 0 = the Camera view preset's own lens
    int uiScale = 1; // in-mission HUD and pause menu scale: 0 75%, 1 100% (the shipped look), 2 125%, 3 150%
    int moveMarkers = 3; // marks of move orders: 0 Off, 1 only the arrow at the click, 2 also the unit numbers for 5 seconds, 3 until the units arrive
    bool pilotHealthBar = true; // six health pips in a row above the pilot portrait on the roster card
    int cursorSize = 0; // mouse cursor scale: 0 1x, 1 1.5x, 2 2x, 3 3x
    int textScale = 0; // ACCESS-03: menu, options and ImGui panel text size: 0 100% (the shipped look), 1 125%, 2 150%, 3 175%, 4 200%
    int iffPalette = 0; // ACCESS-02: tactical-map friend/foe colours: 0 stock, 1 Deuteranopia, 2 Protanopia, 3 Tritanopia (code/iff_palette.h)
    bool iffShapes = false; // ACCESS-02: tactical-map shape cues: enemy blips get a diamond, neutral a bar (default OFF = stock map)
    bool remasteredBuildings = false; // bundled building art (default OFF = Classic, owner 2026-11-13); Classic leaves campaign/mod assets intact
    bool updatedTrees = false;
    bool restoredLeaves = false;
    int menuStyle = 0; // main-menu frame and buttons: 0 Classic (default until the owner picks), 1 Remastered clean, 2 Remastered worn; applies at the next launch
    int pilotAimAssist = 0; // piloted fire: 0 Off (pure manual aim, default), 1 Lock assist (a shot whose ray strikes nothing goes at the locked target); 2 reserved (widen this range and the panel row to add it)
    int pilotCamera = 1; // piloted view on taking a mech: 0 Centered chase, 1 Over the shoulder (default), 2 Cockpit
    int missionDisplay = 0; // mission screen of a campaign that brings its own (data/ui/hud/hud.fit, MechCommander 1): 0 Automatic (the campaign's when its mod has one), 1 Standard (ours), 2 MechCommander 1; applies at the next mission
    int pilotDisplay = 0; // pilot-mode screen: 0 Automatic (MechWarrior 4 display in a mod whose campaign_group is "MechWarrior 4", else ours), 1 Standard, 2 MechWarrior 4
    int pilotRumble = 2;   // controller rumble in pilot mode: 0 Off, 1 Light, 2 Full (own shots and hits taken)
    int pilotSteering = 0; // piloted leg steering: 0 Mouse (default: the legs turn toward the reticle under throttle), 1 Keys (A/D turn the legs)
    float pilotMouseSens = 1.0f; // pilot-mode mouse sensitivity multiplier (0.25..4); 1 = the shipped gains (Gates/pilot_mouse.h)
    bool cockpitFrame = true; // optional per-chassis interior, first person only
    bool pilotInvertY = false; // pilot-mode aim pitch: false = mouse up looks up (shipped), true = inverted
    float rotateSpeedMult = 1.0f; // camera rotate speed multiplier (0.5..4); 1 = shipped; read at mission load
    float cameraSmoothMs = 100.0f; // gameplay-camera smoothing time constant in ms (0 = legacy snap); 100 = the shipped default; MC2_CAMERA_SMOOTH overrides
    bool rememberGameSpeed = false; // new missions start at the speed the player last chose (default off: every mission starts at 1x)
    float lastGameSpeed = 1.0f; // the remembered speed (0.25..4); written when the player changes the speed, not a row
    int healthBars = 1; // unit health bars: 0 Off (no target bars), 1 Targets (shipped), 2 Damaged (plus every unit below full health), 3 Always
    bool grass = true; // terrain grass look (the turf albedo and detail normals, terrainLadder bit 2); off drops them on the normal path; read at mission load
    int perfReadout = 0; // FPS / frame-time text in the screen corner: 0 Off (default), 1 FPS, 2 FPS + CPU ms + GPU ms (GameOS/gameos/perf_readout.h)
    int maxZoomOut = 0; // how far the camera may pull back: 0 Stock (default), 1 Far (Gates/zoom_out.h); read at mission load
    int autosave = 0; // rotating Autosave1..3 slots: 0 Off (default), 1 Mission start, 2 Every 5 min, 3 Every 10 min (code/autosave.h)
    int upscaler = 0; // below-native scene resolve: 0 Spatial (default: the render scale is resolved by the spatial path), 1 FSR Quality (scale 0.67), 2 FSR Balanced (scale 0.59); temporal for the world, never for mechs
    bool edgeScroll = true; // moving the mouse to the screen edge pans the camera (shipped behaviour)
    bool wasdLayout = true; // tactical WASD layout: W/A/S/D pan the camera; short-range attack, energy weapons, default attack and conserve ammo move to Z, X, R, K (code/wasd_layout.h)
    bool pilotMode = true; // MW-style pilot mode (F8 possesses a lance mech, F7 cycles chase/cockpit/tactical); ON by default (ENGINE-ARCH-02.6, owner pick); env MC2_PILOT_MODE=1 still forces it on
    bool stockOverlayConcrete = false; // concrete look: false = new detail layers + terrain-matched overlay cement (default), true = stock overlay splotches
    // Post-process look.
    bool  postCas          = false;   // contrast-adaptive sharpening on the final image
    float postCasSharpness = 0.5f;
    int   tonemapMode      = 0;       // 0 off, 1 AgX, 2 Hable, 3 Reinhard
    int   hdrOutput        = 0;       // 0 Auto (surface HDR10/scRGB), 1 Off
    float hdrPaperWhiteNits = 200.0f;
    float hdrPeakNits       = 0.0f;   // 0 queries the window's display, with a 1000 nit fallback
    float screenBrightness  = 0.0f;   // scene brightness in EV (-2..+2); 0 = the shipped look
    float screenGamma       = 1.0f;   // scene display gamma (0.6..1.6); >1 lifts midtones and shadows; 1 = the shipped look
    // Keep legacy SpatialAA=1 as SMAA: old files never recorded an explicit FSR choice.
    int   spatialAA        = 1;       // 0 off, 1 SMAA 1x (default), 2 FXAA, 3 CMAA2, 4 FSR 3.1 native AA (opt-in)
    bool temporalAA() const { return spatialAA == 4; }

    // Shadows and terrain lighting.
    int shadowQuality = 2; // 0 Potato, 1 Medium, 2 High
    bool rtSunShadows = true; // near-field opaque prop sun contacts; raster fallback
    bool rtTreeShadows = true;
    bool rtLampShadows = true; // night lamps without a shadow-map tile cast ray-traced shadows (needs rtSunShadows)
    bool shadowSoften = false;  // OFF by default (owner 2026-12-09: "the shadows look terrible now... roll it back"). Sun and moon shadows: one hard ray, then a screen-space pass that softens ground shadow edges with distance (spatial, no history)
    int baseQuality = 2;  // 0 Potato, 1 Low, 2 Medium/High; bandwidth/ALU budget
    bool shorelineLegacySuppress = true;    // suppress the legacy shoreline post pass
    int waterReflections = 2; // 0 Off, 1 Sky only, 2 Half-res; spatial, no history
    int reflectionQuality = 3; // 0 sky only, 1 Low and 2 Medium baked reflection, 3 High live full-res planar
    int waterDetail = 1; // 0 cheap fallback, 1 current material
    int shorelineLook = 1; // ShorelineLook::FoamFirst; numeric default also read by capture tools
    bool cpuPhongRetire          = true;    // gameplay elevation follows the drawn terrain surface

    // Static prop lighting.
    bool  staticPropAmbient           = true;    // hemisphere ambient fill
    bool  staticPropIblSh             = true;    // SH-L2 image-based ambient
    bool  staticPropIblSunRotate      = false;   // aim the IBL probe at the sun
    float staticPropIblSunRotateFloor = 0.45f;   // probe floor, 0 = bare
    bool  staticPropPbr               = false;   // Schlick-Fresnel specular (OFF: most props carry no PBR data, the fallback sheen reads as a glint)

    // Sun direction.
    bool sunAxisFix      = false;   // mech/vehicle diffuse axis
    bool sunElevationFix = false;   // whole-world authored elevation

    // Particles.
    bool vfxSoftParticles = false;  // depth-fade at scene intersections
    bool vfxLitParticles  = false;  // scene-lit smoke and dust

    // Weapon impact decals (docs/impact-damage-design.md): 0 off (the base-game look), 1 low (96 decals, no unit scars),
    // 2 full (256 decals).
    int impactDecals = 2;

    // Missile salvos fly as one real missile model per rocket (stock mech-lab component mesh) with exhaust glow and smoke; false = the classic single bolt.
    bool missileModels = true;
    // Salvo look options (2026-12-08): smoke trail 0 stock, 1 slim, 2 slimmer; arc 0 stock low, 1 lofted. The owner accepted the slimmer trail + lofted arc as the default (2026-12-09).
    int missileTrail = 2;
    int missileArc = 1;

    // Texture quality tier (docs/texture-tiers-overlay-pbr-design.md): -1 Auto (by device VRAM, resolved by textureTier()), 0 Low (stock
    // resolution), 1 Medium, 2 High, 3 Ultra.
    int textureQuality = -1;
    // Mech bay / lab view: true = the experimental LOCATIONS layout (per-limb slots), false = CLASSIC grid (the default, owner 12-01).
    bool mechLabLocations = false;
    // OmniMech rules in the experimental hardpoint lab (fixed armor, free weapon places); off: an OmniMech follows the rules of every other 'Mech there.
    bool omniMechRules = true;
    // Mech bay view, apart from the lab's (owner 12-03: the bay defaults to CLASSIC whatever the lab shows): true = EXPERIMENTAL LAYOUT.
    bool mechBayExperimental = false;
    // Draw distance (fog profile): 0 Stock (9000->18000 wu haze), 1 Balanced, 2 Performance, 3 RT-headroom, 4 Off (no range haze).
    int drawDistance = 4;   // ships 4 = Off: no range haze (owner 12-11 14:03 "haze is fine, just needs to default to off")
    // Analytic atmosphere (distance extinction + height fog, HG sun in-scatter): 0 Off, 1 Low (extinction only), 2 High.
    int atmosphereQuality = 2;
    // Valley fog banks on the missions that have them (visual_tuning valleyFogThickness): 0 Off, 1 Low (thinner banks, 4 samples), 2 High. A player setting; defaults High.
    int valleyFog = 2;
    // Ground ambient occlusion: terrain-shape AO (baked once per mission from the heightfield) and the ground material cavity; ambient only. A player setting; ships ON.
    bool groundAo = true;
    // Scattered ground pebbles (small stones on open ground; the grass look is untouched). A player setting; ships OFF (owner 2026-12-11).
    bool groundPebbles = false;
    bool groundGrass = false;   // real grass blades on grassy ground; starts on where the new trees do (prefs_io)
    // Sky + weather engine module (GameAdapters/SkyWeatherModule.h): the atmosphere (aerial perspective), volumetric cloud shadows and authored mission weather. Off = the classic frame (HDRI sky, legacy cloud shadows and rain). Ships OFF (owner 12-11: mc2_01 read too dark).
    bool skyWeather = false;
    // Bright-day sky: the overcast-mapped daylight missions (sky 4, mc2_01) use the clear-day HDRI instead of the grey-purple one (owner 12-20, "too dark for 2 PM on an island"). Night and dusk missions unchanged. Ships OFF until the owner accepts the look.
    bool brightDaySky = false;
    // Daylight boost (owner 12-20, "2 PM on an island, it should be pretty bright"): daylight missions get a shadow-weighted gain in the final composite (dark canopies and shaded ground rise most; sky, sand highlights and paint barely move); scaled by the mission daylight level, so night and dusk missions are unchanged. Ships OFF until the owner accepts the look.
    bool daylightBoost = false;
    // Colour grade (owner 12-21, "our color grading is off"): 0 Current, 1 Painted (ground tint x0.25 + day sky sRGB encoded), 2 Warm afternoon, 3 Fully painted (no ground tint). Read once at mission load; scaled by the mission daylight level so night is unchanged. Ships 1 (owner 12-22 "Yeah 1 is fine"); an options.cfg value is kept.
    int colourGrade = 1;
    // Fog-of-war darkening (LIGHTING-08): terrain outside the visual range of your units is mildly darkened (the tuned strength, 15%). Render only; ships OFF (owner 12-11).
    bool fogOfWarDarkening = false;
    // Advanced texture filtering, per texture class: anisotropy level 0 trilinear, 1..4 = 2x/4x/8x/16x (clamped to the device). Ships at 16x.
    int texAnisoTerrain = 4;
    int texAnisoProps = 4;
    int texAnisoMechs = 4;
    // Player mip LOD bias added to every world-material sampler (negative = sharper, may shimmer). 0 = engine bias only.
    float texMipBias = 0.0f;
    // Prop specular anti-aliasing: widen the authored-prop highlight by the screen-space normal variance (no sparkle on bevels).
    bool propSpecularAA = true;
    // Scene resolution relative to the output (0.5..1), upscaled spatially with a native-resolution HUD. 1 = native; the Low preset renders below
    // native so an integrated GPU keeps its frame rate. Applies after a restart.
    float renderScale = 1.0f;   // macOS default scale stays 1.0 until the owner decides
    bool beamLighting = true;    // laser beams and impacts light the ground and nearby mechs, continuous along the beam by day and night (night: brighter, longer reach); off = the earlier sparse faint beam light
    bool animatedMenuPlanet = true; // main menu: the planet limb is one static high-resolution NASA Earth still (owner 12-18; no animation); off = the stock limb, the still never loaded
    bool proceduralBeams = true; // laser beams drawn as resolution-independent profiles in the VFX pass; off = the classic sprite ribbon
    // Terrain cost ladder (engine tuning, not a player row): which per-pixel detail the terrain fragment shader pays for. Bit 1 macro-slope
    // relief lighting, 2 detail normals + turf albedo, 4 cliff parallax, 8 concrete + cliff-rock detail, 16 full light-grid walk, 32 ground AO.
    // 0 is the Low-preset cost; the Low/Potato presets (lowCost) always run at 0.
    int terrainLadder = 63;
    // Which terrain detail the lean presets (lowCost) keep anyway: bits 1..32 as terrainLadder (bit 16 is unused: no terrain shader reads the pool light cap),
    // 64 = the detail / baked / turf / concrete images stay resident, 128 = the full-width scene colour/normal formats (not R11G11B10 / RGBA8),
    // 256 = the object/terrain shadow maps. 0 = the Low-preset look (nothing kept). Engine tuning, not a player row.
    int terrainLowKeep = 0;
    // Bare-rock ground look (owner 12-09, mc2_10 night): bit 1 night exposure (bright prelit ground rolled off and cooled by night), 2 aerial_grass_rock
    // material, 4 ground parallax from its height, 8 flatter tone, 16 flatter relief, 32 a gentler night exposure (same roll-off, higher knee and softer curve; wins over bit 1's curve). 0 = the earlier look. The owner picks the shipped mix.
    // Earth slopes: 512 darker flanks, 1024 stony earth (data/terrain_layers/baked_earth/), 2048 side light.
    // In options.cfg it is GroundSlopeLook. The older name GroundRockLook (0.2.0/0.2.1 wrote 0 there on a first save) counts only when not 0.
    int groundRockLook = 16621056;   // on by default (owner 12-30): slopes 512 to 4096, forest floor 32768, its soft light 65536, snow on paving and roads 262144, real-size ground 524288, 2097152, 4194304, 8388608, worn asphalt on roads 1048576 (owner 12-31, for 0.2.4); GroundSlopeLook=0 gives the plain ground
    // Accessibility (the options screen's ACCESSIBILITY page, GraphicsPanelModel Section::AccessVisual / AccessControls). Every default is the
    // shipped game; each item appends its options here, one block.
    bool reduceFlashes = false; // ACCESS-07: explosion lights and additive particle flashes (explosions, muzzle fire, impacts) at 35% brightness (code/access_flash.h)
    bool cursorOutline = false;  // ACCESS-08: white + black outline around the mouse cursor (RenderCore/CursorImage.h outlineCursor)
    bool thickSelection = false; // ACCESS-08: selection brackets drawn three pixels wide with longer arms (mclib/access_hud.h)
    int  healthBarSize = 0;      // ACCESS-08: unit health bars 0 100%, 1 150%, 2 200%
    bool  monoAudio = false;     // ACCESS-09: final mix folded to mono (post-mix callback, installed only while on; mclib/access_audio.h)
    float uiSoundVolume = 1.0f;  // ACCESS-09: interface sounds (clicks, window, logistics) relative to the effects volume, 0..1; 1 = stock
    bool  keyboardMenus = false; // ACCESS-10: Tab/Shift+Tab/arrows move a visible focus over menu buttons, Enter/Space presses (gui/menu_focus.h)
    bool  screenReader = false;  // ACCESS-11 prototype: announce the keyboard-focused menu item (gui/screen_reader.h; log backend only, no speech yet)
    bool groundRockExplicit = false;
    bool operator==(const RenderOptions&) const = default;
};

enum class Kind { Bool, Long, Float };

struct Option {
    const char* key;                       // options.cfg key without its type prefix (the file writes "b <key> = ...")
    Kind        kind;
    double      lo, hi;                    // accepted range for Long and Float
    bool  RenderOptions::*b;
    int   RenderOptions::*l;
    float RenderOptions::*f;
};

namespace detail {
constexpr Option boolOpt(const char* k, bool RenderOptions::*m) { return {k, Kind::Bool, 0, 1, m, nullptr, nullptr}; }
constexpr Option longOpt(const char* k, int RenderOptions::*m, long lo, long hi) { return {k, Kind::Long, double(lo), double(hi), nullptr, m, nullptr}; }
constexpr Option floatOpt(const char* k, float RenderOptions::*m, double lo, double hi) { return {k, Kind::Float, lo, hi, nullptr, nullptr, m}; }
}  // namespace detail

inline constexpr Option kOptions[] = {
    detail::longOpt ("FrameRateLimit", &RenderOptions::frameRateLimit, 0, 9),
    detail::longOpt ("VSync", &RenderOptions::vsync, 0, 2),
    detail::longOpt ("BackgroundMode", &RenderOptions::backgroundMode, 0, 1),
    detail::boolOpt ("RemasteredBuildings",           &RenderOptions::remasteredBuildings),
    detail::boolOpt ("PostCAS",                       &RenderOptions::postCas),
    detail::floatOpt("PostCASSharpness",              &RenderOptions::postCasSharpness, 0.0, 1.0),
    detail::longOpt ("TonemapMode",                   &RenderOptions::tonemapMode, 0, 3),
    detail::longOpt ("HdrOutput",                     &RenderOptions::hdrOutput, 0, 1),
    detail::floatOpt("HdrPaperWhiteNits",             &RenderOptions::hdrPaperWhiteNits, 80.0, 500.0),
    detail::floatOpt("HdrPeakNits",                   &RenderOptions::hdrPeakNits, 0.0, 10000.0),
    detail::longOpt ("SpatialAA",                     &RenderOptions::spatialAA, 0, 4),
    detail::longOpt ("ShadowQuality", &RenderOptions::shadowQuality, 0, 2),
    detail::boolOpt ("RtSunShadows", &RenderOptions::rtSunShadows),
    detail::boolOpt ("RtTreeShadows", &RenderOptions::rtTreeShadows),
    detail::boolOpt ("RtLampShadows", &RenderOptions::rtLampShadows),
    detail::boolOpt ("ShadowSoften", &RenderOptions::shadowSoften),
    detail::longOpt ("BaseQuality", &RenderOptions::baseQuality, 0, 2),
    detail::longOpt ("WaterReflections", &RenderOptions::waterReflections, 0, 2),
    detail::longOpt ("ReflectionQuality", &RenderOptions::reflectionQuality, 0, 3),
    detail::longOpt ("WaterDetail", &RenderOptions::waterDetail, 0, 1),
    detail::longOpt ("ShorelineLook", &RenderOptions::shorelineLook, 0, 2),
    detail::boolOpt ("ShorelineLegacySuppress",       &RenderOptions::shorelineLegacySuppress),
    detail::boolOpt ("CpuPhongRetire",                &RenderOptions::cpuPhongRetire),
    detail::boolOpt ("StaticPropAmbient",             &RenderOptions::staticPropAmbient),
    detail::boolOpt ("StaticPropIblSh",               &RenderOptions::staticPropIblSh),
    detail::boolOpt ("StaticPropIblSunRotate",        &RenderOptions::staticPropIblSunRotate),
    detail::floatOpt("StaticPropIblSunRotateFloor",   &RenderOptions::staticPropIblSunRotateFloor, 0.0, 2.0),
    detail::boolOpt ("StaticPropPbr",                 &RenderOptions::staticPropPbr),
    detail::boolOpt ("SunAxisFix",                    &RenderOptions::sunAxisFix),
    detail::boolOpt ("SunElevationFix",               &RenderOptions::sunElevationFix),
    detail::boolOpt ("VfxSoftParticles",              &RenderOptions::vfxSoftParticles),
    detail::boolOpt ("VfxLitParticles",               &RenderOptions::vfxLitParticles),
    detail::longOpt ("ImpactDecals",                  &RenderOptions::impactDecals, 0, 2),
    detail::boolOpt ("WasdLayout",                    &RenderOptions::wasdLayout),
    detail::boolOpt ("PilotMode",                     &RenderOptions::pilotMode),
    detail::longOpt ("PilotAimAssist",                &RenderOptions::pilotAimAssist, 0, 1),
    detail::longOpt ("PilotCamera",                   &RenderOptions::pilotCamera, 0, 2),
    detail::boolOpt ("MissileModels",                 &RenderOptions::missileModels),
    detail::longOpt ("MissileTrail",                  &RenderOptions::missileTrail, 0, 2),
    detail::longOpt ("MissileArc",                    &RenderOptions::missileArc, 0, 1),
    detail::longOpt ("MissionDisplay",                &RenderOptions::missionDisplay, 0, 2),
    detail::longOpt ("PilotDisplay",                  &RenderOptions::pilotDisplay, 0, 2),
    detail::boolOpt ("CockpitFrame",                  &RenderOptions::cockpitFrame),
    detail::longOpt ("PilotSteering",                 &RenderOptions::pilotSteering, 0, 1),
    detail::longOpt ("PilotRumble",                   &RenderOptions::pilotRumble, 0, 2),
    detail::floatOpt("PilotMouseSens",                &RenderOptions::pilotMouseSens, 0.25, 4.0),
    detail::boolOpt ("PilotInvertY",                  &RenderOptions::pilotInvertY),
    detail::longOpt ("Autosave",                      &RenderOptions::autosave, 0, 3),
    detail::longOpt ("Upscaler",                      &RenderOptions::upscaler, 0, 2),
    detail::boolOpt ("EdgeScroll",                    &RenderOptions::edgeScroll),
    detail::longOpt ("MaxZoomOut",                    &RenderOptions::maxZoomOut, 0, 1),
    detail::longOpt ("PerfReadout",                   &RenderOptions::perfReadout, 0, 2),
    detail::boolOpt ("Grass",                         &RenderOptions::grass),
    detail::longOpt ("HealthBars",                    &RenderOptions::healthBars, 0, 3),
    detail::boolOpt ("RememberGameSpeed",             &RenderOptions::rememberGameSpeed),
    detail::floatOpt("LastGameSpeed",                 &RenderOptions::lastGameSpeed, 0.25, 4.0),
    detail::floatOpt("RotateSpeedMult",               &RenderOptions::rotateSpeedMult, 0.5, 4.0),
    detail::floatOpt("CameraSmoothMs",                &RenderOptions::cameraSmoothMs, 0.0, 500.0),
    detail::boolOpt ("StockOverlayConcrete",          &RenderOptions::stockOverlayConcrete),
    detail::longOpt ("TextureQuality",                &RenderOptions::textureQuality, -1, 3),
    detail::boolOpt ("MechLabLocations",              &RenderOptions::mechLabLocations),
    detail::boolOpt ("OmniMechRules",                 &RenderOptions::omniMechRules),
    detail::boolOpt ("MechBayExperimental",           &RenderOptions::mechBayExperimental),
    detail::longOpt ("DrawDistance",                  &RenderOptions::drawDistance, 0, 4),
    detail::longOpt ("AtmosphereQuality",             &RenderOptions::atmosphereQuality, 0, 2),
    detail::longOpt ("ValleyFog",                     &RenderOptions::valleyFog, 0, 2),
    detail::longOpt ("CameraView",                    &RenderOptions::cameraView, 0, 2),
    detail::floatOpt("CameraFov",                     &RenderOptions::cameraFov, 0.0, 90.0),
    detail::longOpt ("MoveMarkers",                   &RenderOptions::moveMarkers, 0, 3),
    detail::boolOpt ("PilotHealthBar",                &RenderOptions::pilotHealthBar),
    detail::longOpt ("GroundSlopeLook",               &RenderOptions::groundRockLook, 0, 16777215),
    detail::boolOpt ("GroundAo",                      &RenderOptions::groundAo),
    detail::boolOpt ("GroundPebbles",                 &RenderOptions::groundPebbles),
    detail::boolOpt ("GroundGrass",                   &RenderOptions::groundGrass),
    detail::boolOpt ("SkyWeather",                    &RenderOptions::skyWeather),
    detail::boolOpt ("BrightDaySky",                  &RenderOptions::brightDaySky),
    detail::boolOpt ("DaylightBoost",                 &RenderOptions::daylightBoost),
    detail::longOpt ("ColourGrade",                   &RenderOptions::colourGrade, 0, 3),
    detail::boolOpt ("FogOfWarDarkening",             &RenderOptions::fogOfWarDarkening),
    detail::longOpt ("UiScale",                       &RenderOptions::uiScale, 0, 3),
    detail::longOpt ("CursorSize",                    &RenderOptions::cursorSize, 0, 3),
    detail::longOpt ("TextScale",                     &RenderOptions::textScale, 0, 4),
    detail::longOpt ("IffPalette",                    &RenderOptions::iffPalette, 0, 3),
    detail::boolOpt ("IffShapes",                     &RenderOptions::iffShapes),
    detail::longOpt ("TexAnisoTerrain",               &RenderOptions::texAnisoTerrain, 0, 4),
    detail::longOpt ("TexAnisoProps",                 &RenderOptions::texAnisoProps, 0, 4),
    detail::longOpt ("TexAnisoMechs",                 &RenderOptions::texAnisoMechs, 0, 4),
    detail::floatOpt("TexMipBias",                    &RenderOptions::texMipBias, -1.0, 1.0),
    detail::boolOpt ("PropSpecularAA",                &RenderOptions::propSpecularAA),
    detail::floatOpt("RenderScale",                   &RenderOptions::renderScale, 0.5, 1.0),
    detail::boolOpt ("RestoredLeaves",                &RenderOptions::restoredLeaves),
    detail::boolOpt ("UpdatedTrees",                &RenderOptions::updatedTrees),
    detail::boolOpt ("BeamLighting",                  &RenderOptions::beamLighting),
    detail::boolOpt ("AnimatedMenuPlanet",            &RenderOptions::animatedMenuPlanet),
    detail::longOpt ("MenuStyle",                     &RenderOptions::menuStyle, 0, 2),
    detail::boolOpt ("ProceduralBeams",               &RenderOptions::proceduralBeams),
    detail::longOpt ("TerrainLadder",                 &RenderOptions::terrainLadder, 0, 63),
    detail::longOpt ("TerrainLowKeep",                &RenderOptions::terrainLowKeep, 0, 511),
    detail::floatOpt("ScreenBrightness",              &RenderOptions::screenBrightness, -2.0, 2.0),
    detail::floatOpt("ScreenGamma",                   &RenderOptions::screenGamma, 0.6, 1.6000000238418579),   // hi = double(1.6f) so the panel slider end (1.6f) is accepted
    // Accessibility block (ACCESS-07..11): keep these together, in RenderOptions order.
    detail::boolOpt ("ReduceFlashes",                 &RenderOptions::reduceFlashes),
    detail::boolOpt ("CursorOutline",                 &RenderOptions::cursorOutline),
    detail::boolOpt ("ThickSelection",                &RenderOptions::thickSelection),
    detail::longOpt ("HealthBarSize",                 &RenderOptions::healthBarSize, 0, 2),
    detail::boolOpt ("MonoAudio",                     &RenderOptions::monoAudio),
    detail::floatOpt("UiSoundVolume",                 &RenderOptions::uiSoundVolume, 0.0, 1.0),
    detail::boolOpt ("KeyboardMenus",                 &RenderOptions::keyboardMenus),
    detail::boolOpt ("ScreenReader",                  &RenderOptions::screenReader),
};

inline constexpr std::size_t kOptionCount = sizeof(kOptions) / sizeof(kOptions[0]);

enum class Verdict { Ok, Garbage, OutOfRange, UnknownKey };

// The ways a typed value reaches the struct; a rejected value leaves the field untouched (the default or the earlier value stays).
inline Verdict setLong(RenderOptions& o, const Option& opt, long v) {
    if (opt.kind != Kind::Long) return Verdict::Garbage;
    if (double(v) < opt.lo || double(v) > opt.hi) return Verdict::OutOfRange;
    if (opt.l == &RenderOptions::groundRockLook) o.groundRockExplicit = true;
    o.*(opt.l) = static_cast<int>(v);
    return Verdict::Ok;
}

inline Verdict setFloat(RenderOptions& o, const Option& opt, float v) {
    if (opt.kind != Kind::Float || !std::isfinite(v)) return Verdict::Garbage;
    if (double(v) < opt.lo || double(v) > opt.hi) return Verdict::OutOfRange;
    o.*(opt.f) = v;
    return Verdict::Ok;
}

namespace detail {
constexpr char lower(char c) { return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; }
inline bool equalsNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}
inline std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}
}  // namespace detail

// Keys are case-insensitive, like the options.cfg reader and the launcher editor.
inline const Option* find(std::string_view key) {
    if (detail::equalsNoCase(key, "GroundRockLook")) key = "GroundSlopeLook";   // the older name, for overrides and scripts
    for (const Option& opt : kOptions)
        if (detail::equalsNoCase(key, opt.key)) return &opt;
    return nullptr;
}

// The one place that branches on an option's kind: calls `f` with the field of `o` that the option names (a bool, int or float, const when `o`
// is), so each caller handles the three kinds with `if constexpr` on the field type instead of keeping its own switch.
template <class Options, class F>
decltype(auto) withValue(Options& o, const Option& opt, F&& f) {
    switch (opt.kind) {
    case Kind::Bool: return f(o.*(opt.b));
    case Kind::Long: return f(o.*(opt.l));
    default:         return f(o.*(opt.f));
    }
}

// Text form of a value (the override channel and options.cfg): booleans are TRUE/FALSE/1/0 in any case, numbers must parse in full.
inline Verdict setFromText(RenderOptions& o, const Option& opt, std::string_view text) {
    text = detail::trim(text);
    if (std::string_view(opt.key) == "HdrOutput") {
        if (detail::equalsNoCase(text, "Auto")) return setLong(o, opt, 0);
        if (detail::equalsNoCase(text, "Off")) return setLong(o, opt, 1);
    }
    return withValue(o, opt, [&](auto& field) {
        using T = std::remove_cvref_t<decltype(field)>;
        if constexpr (std::is_same_v<T, bool>) {
            if (detail::equalsNoCase(text, "true") || text == "1")  { field = true;  return Verdict::Ok; }
            if (detail::equalsNoCase(text, "false") || text == "0") { field = false; return Verdict::Ok; }
            return Verdict::Garbage;
        } else {
            T v{};
            const auto r = std::from_chars(text.data(), text.data() + text.size(), v);
            if (text.empty() || r.ec != std::errc{} || r.ptr != text.data() + text.size()) return Verdict::Garbage;
            if constexpr (std::is_same_v<T, float>) return setFloat(o, opt, v);
            else return setLong(o, opt, v);
        }
    });
}

// The values as one JSON object keyed by the options.cfg key names ({"PostCAS": false, "PostCASSharpness": 0.5, ...}), floats in their shortest
// round-trip form. The state dump and the capture sidecar carry this so a proof records which options it ran with.
inline std::string toJson(const RenderOptions& o) {
    std::string s = "{";
    for (const Option& opt : kOptions) {
        if (s.size() > 1) s += ", ";
        s += '"';
        s += opt.key;
        s += "\": ";
        withValue(o, opt, [&](const auto& v) {
            using T = std::remove_cvref_t<decltype(v)>;
            if constexpr (std::is_same_v<T, bool>) {
                s += v ? "true" : "false";
            } else if constexpr (std::is_same_v<T, int>) {
                s += std::to_string(v);
            } else {
                char buf[32];
                const auto r = std::to_chars(buf, buf + sizeof(buf), v);
                s.append(buf, r.ptr);
            }
        });
    }
    s += "}";
    return s;
}

struct Reject {
    std::string key;
    std::string text;
    Verdict     why;
};

// MC2_OPTIONS_OVERRIDE grammar: "Key=Value,Key=Value" with the options.cfg key names (any case). Used by the smoke matrices and capture drivers to run
// one setting differently without editing the install's options.cfg. Returns the number of accepted entries; each rejected entry (unknown
// key, garbage, out of range) is appended to `rejects` and changes nothing.
// AutoQuality=1 is not a setting: it asks a harness run (which normally keeps its explicit options) to also run the automatic graphics pick.
inline bool g_autoQualityForced = false;
inline int applyOverrides(RenderOptions& o, std::string_view spec, std::vector<Reject>& rejects,
                          long* gameRulesAI = nullptr) {
    int accepted = 0;
    while (!spec.empty()) {
        const std::size_t comma = spec.find(',');
        const std::string_view item = detail::trim(spec.substr(0, comma));
        spec = (comma == std::string_view::npos) ? std::string_view{} : spec.substr(comma + 1);
        if (item.empty()) continue;
        const std::size_t eq = item.find('=');
        const std::string_view key = detail::trim(item.substr(0, eq));
        const std::string_view val = (eq == std::string_view::npos) ? std::string_view{} : item.substr(eq + 1);
        if (detail::equalsNoCase(key, "AutoQuality")) {
            g_autoQualityForced = detail::trim(val) == "1";
            ++accepted;
            continue;
        }
        if (detail::equalsNoCase(key, "GameRulesAI")) {
            const auto value = detail::trim(val);
            long ai = 0;
            if (value.empty()) {
                rejects.push_back({"GameRulesAI", "", Verdict::Garbage});
                continue;
            }
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, ai);
            if (parsed.ec != std::errc{} || parsed.ptr != end)
                rejects.push_back({"GameRulesAI", std::string(value), Verdict::Garbage});
            else if (ai < 0 || ai > 5)
                rejects.push_back({"GameRulesAI", std::string(value), Verdict::OutOfRange});
            else {
                if (gameRulesAI) *gameRulesAI = ai;
                ++accepted;
            }
            continue;
        }
        const Option* opt = find(key);
        if (!opt) { rejects.push_back({std::string(key), std::string(val), Verdict::UnknownKey}); continue; }
        if (eq == std::string_view::npos) { rejects.push_back({opt->key, std::string(), Verdict::Garbage}); continue; }
        const Verdict v = setFromText(o, *opt, val);
        if (v == Verdict::Ok) ++accepted;
        else rejects.push_back({opt->key, std::string(detail::trim(val)), v});
    }
    return accepted;
}

// The process-wide values the renderer and the mclib readers consult. The game publishes twice with the same inputs: once before the window
// exists (gameosmain_init.cpp, so readers that run during renderer start-up see options.cfg), and again from CPrefs::applyPrefs() once the
// game has loaded and validated the file (CPrefs owns the log lines and the save). A tool that never loads options.cfg keeps the defaults.
// earlyReads() counts reads before the first publish (a reader that cached its value too soon) and publishChangedValues() whether the second
// publish differed from the first; CPrefs logs both, so a reader ordering bug shows up in the engine log instead of as a setting that does
// nothing.
inline RenderOptions g_current{};
inline bool          g_published = false;
inline int           g_earlyReads = 0;
inline const char*   g_firstEarlyFile = "";   // where the first early read came from, for the log line
inline unsigned      g_firstEarlyLine = 0;

inline const RenderOptions& current(std::source_location where = std::source_location::current()) {
    if (!g_published) {
        if (g_earlyReads == 0) { g_firstEarlyFile = where.file_name(); g_firstEarlyLine = where.line(); }
        ++g_earlyReads;
    }
    return g_current;
}
// Device-local VRAM the renderer planned against (bytes), published once by the Vulkan device init; 0 = unknown (no device yet).
inline int effectiveFrameCap(int selection, int displayHz, bool overrideSet, int overrideCap, bool inMission) {
    if (overrideSet) return overrideCap;
    if (!inMission) return 90;
    constexpr int caps[] = {0, 60, 120, 144, 165, 240, 0, 30, 40, 45};
    if (selection == 6) return displayHz > 0 ? displayHz : 60;
    return selection >= 0 && selection < 10 ? caps[selection] : 0;
}
// The mission cap while VSync On paces the loop: a chosen limit below the refresh rate still holds. At or above it the display is the limit (a second pacer
// at the same rate would only miss refreshes), and MC2_FPS_CAP stays without effect as before.
// The Mission Editor draws the whole map: 60 a second unless the player's limit is lower; 0 means no limit, so it becomes 60.
inline int editorFrameCap(int missionCap) { return missionCap == 0 || missionCap > 60 ? 60 : missionCap; }
inline int vsyncFrameCap(int missionCap, int displayHz, bool overrideSet) {
    return overrideSet || (displayHz > 0 && missionCap >= displayHz) ? 0 : missionCap;
}

// The graphics card the renderer picked, published once by the Vulkan device init (known=false before it, and in tools with no device).
// type is the VkPhysicalDeviceType value: 0 other, 1 integrated, 2 discrete, 3 virtual, 4 CPU/software.
struct DeviceInfo {
    bool known = false;
    std::string name;
    int type = 0;
    unsigned long long vramBytes = 0;   // device-local memory
    bool unifiedMemory = false;         // integrated/software device, or one heap shared with the host
    bool rayQuery = false;              // inline ray queries usable (what every RT option needs)
    bool apple = false;                 // an Apple GPU (Metal underneath, tile-based, shared memory): the Mac tier keys on it
    unsigned vendorId = 0;              // PCI vendor id (VkPhysicalDeviceProperties::vendorID)
    unsigned deviceId = 0;              // PCI device id (VkPhysicalDeviceProperties::deviceID)
};
inline DeviceInfo g_device;
inline unsigned long long g_deviceVramBytes = 0;
// Resolved texture tier 0 Low .. 3 Ultra. Auto (-1) picks by VRAM; unknown VRAM or <= 512 MB is Low (the potato floor: stock resolution, no
// overlay normal maps). Pure function of the option and g_deviceVramBytes so the harness can test it.
inline int resolveTextureTier(int option, unsigned long long vramBytes) {
    if (option >= 0 && option <= 3) return option;
    const unsigned long long mib = vramBytes >> 20;
    if (mib <= 512) return 0;
    if (mib < 2048) return 1;
    if (mib < 6144) return 2;
    return 3;
}
inline int textureTier() { return resolveTextureTier(current().textureQuality, g_deviceVramBytes); }
// Legacy launcher Low used ShadowQuality=0. Keep that preset on the lean path too.
// The shadow quality the renderer was built with (-1: not yet, follows current()). The Options screen changes current() live, but a change to or
// from Low only applies after a restart, so the lean paths key on this applied value, not the requested one.
inline int g_appliedShadowQuality = -1;
inline int costShadowQuality() { return g_appliedShadowQuality >= 0 ? g_appliedShadowQuality : current().shadowQuality; }
// The base quality the renderer was built with (-1: not yet): latched with the shadow quality, so the Low preset or the Rendering budget row cannot flip the lean paths in a running game.
inline int g_appliedBaseQuality = -1;
inline int costBaseQuality() { return g_appliedBaseQuality >= 0 ? g_appliedBaseQuality : current().baseQuality; }
inline bool lowCost() { return costBaseQuality() < 2 || costShadowQuality() == 0; }
// The device alone, whatever the settings: such a card never gets the full ground without a hand-set switch.
// The Steam Deck (AMD 0x1002, device 0x163F LCD or 0x1435 OLED); the one place these numbers live.
inline bool isSteamDeckId(unsigned vendorId, unsigned deviceId) { return vendorId == 0x1002 && (deviceId == 0x163F || deviceId == 0x1435); }
inline bool onSteamDeck() { return isSteamDeckId(g_device.vendorId, g_device.deviceId); }
// Whether the fog post pass draws at all: the lean presets skip it, and the Deck never pays for it (7.4 of 19.1 ms a frame on mission 3).
inline bool fogDrawn() { return !lowCost() && !onSteamDeck(); }
inline bool leanDevice() {
    const auto& d = g_device;
    const bool deck = isSteamDeckId(d.vendorId, d.deviceId);
    const bool intelIntegrated = d.vendorId == 0x8086 && d.type == 1;   // shares the PC's memory, so its size says nothing: HD 630 with 16 GB, 2.5 fps on the worn airfield
    return d.known && (d.apple || deck || intelIntegrated || d.type == 4 ||
        ((d.unifiedMemory ? d.vramBytes / 4 : d.vramBytes) >> 20) < 2900);
}
inline bool leanGround() { return lowCost() || leanDevice(); }
inline int groundLook() { return !current().groundRockExplicit && leanGround() ? 0 : current().groundRockLook; }
// What a mission load reads from disk: by what the card can do, not by the Rendering budget, which can be raised inside the mission.
inline bool loadGroundLayers(int bit) { return (current().groundRockLook & bit) != 0 && (current().groundRockExplicit || !leanDevice()); }
// Terrain cost ladder bit test (see RenderOptions::terrainLadder); the lean presets pay only for what TerrainLowKeep keeps (default none).
// Apple GPUs keep the tier's ladder (61) and its images even on a Low/Potato preset (an 8 GB M1 starts on Low), so the Grass row still governs
// bit 2 (detail normals + turf albedo: the terrain grass); other Low/Potato machines stay on TerrainLowKeep.
inline bool leanTerrain() { return lowCost() && !g_device.apple; }
inline bool terrainLadder(int bit) {
    const int ladder = leanTerrain() ? current().terrainLowKeep : ((current().terrainLadder & ~2) | (current().grass ? 2 : 0));
    return (ladder & bit) != 0;
}
// Terrain detail / baked / turf / concrete images resident (the lean presets skip them unless TerrainLowKeep bit 64 keeps them).
inline bool terrainImages() { return !leanTerrain() || (current().terrainLowKeep & 64) != 0; }
// The narrower scene colour/normal formats (R11G11B10F / RGBA8) the lean presets use, unless TerrainLowKeep bit 128 keeps the full-width ones.
inline bool leanSceneFormats() { return lowCost() && (current().terrainLowKeep & 128) == 0; }
// Shadow maps off on the lean presets, unless TerrainLowKeep bit 256 keeps them.
inline bool leanShadows() { return lowCost() && (current().terrainLowKeep & 256) == 0; }
// Lowered by gosPostProcess::resize when the scene images would not fit the video memory limit.
inline std::atomic<float> g_sceneScaleCap{1.0f};
// Effective scene scale: the lowest of the MC2_RENDER_SCALE test knob (pass its value), the player's RenderScale and the memory cap.
inline double sceneScale(double gateScale) {
    return (std::min)({gateScale, static_cast<double>(current().renderScale), static_cast<double>(g_sceneScaleCap.load(std::memory_order_relaxed))});
}
inline bool          g_publishChanged = false;
inline int g_buildingArtCommandLine = -1;

inline bool buildingArtArgument(std::string_view argument) {
    if (argument == "--classic-assets") { g_buildingArtCommandLine = 0; return true; }
    if (argument == "--remastered-assets") { g_buildingArtCommandLine = 1; return true; }
    return false;
}

inline std::string g_activeOverrides;
inline long g_quickstartAI = 0;

inline bool rtSupported(const DeviceInfo& d = g_device) { return !d.known || d.rayQuery; }
// Ray-traced options need ray queries: without them they are forced off in everything the game reads, at every launch. The saved value is
// never edited by this (the options screen restores it on save), so moving the install to an RT card brings the player's choice back.
// The new trees need both tree rows and ray-traced sun shadows; without one of them the game draws the trees it drew before.
inline bool g_treesUndecided = false;   // options.cfg has no RestoredLeaves yet: CPrefs::load decides it from the card, after the device exists
inline bool newTrees(const RenderOptions& o) { return o.updatedTrees && o.restoredLeaves && o.rtSunShadows; }
inline void clampToDevice(RenderOptions& o, const DeviceInfo& d = g_device) {
    if (!rtSupported(d)) { o.rtSunShadows = false; o.rtTreeShadows = false; }
}
inline void publish(const RenderOptions& o) {
    auto effective = o;
    std::vector<Reject> rejects;
    applyOverrides(effective, g_activeOverrides, rejects);
    clampToDevice(effective);
    if (g_buildingArtCommandLine >= 0) effective.remasteredBuildings = g_buildingArtCommandLine != 0;
    if (g_published && !(g_current == effective)) g_publishChanged = true;
    g_current = effective;
    g_published = true;
}
// Called once the device is picked: records it and applies the device limits to what is already published (no stale-reader noise).
inline void setDevice(DeviceInfo d) {
    d.known = true;
    g_device = std::move(d);
    clampToDevice(g_current);
}
inline int  earlyReads() { return g_earlyReads; }
inline bool publishChangedValues() { return g_publishChanged; }
// The game owns the preference draft and atomic save; shared graphics UI cannot depend on CPrefs.
inline bool (*saveSpatialAA)(int) = nullptr;
inline const char* firstEarlyFile() { return g_firstEarlyFile; }
inline unsigned    firstEarlyLine() { return g_firstEarlyLine; }

}  // namespace mc2::options
