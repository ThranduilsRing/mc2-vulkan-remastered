// Options > GRAPHICS tab: the row table and the Low / Medium / High / Ultra presets.
//
// WHAT: every player-facing graphics option in one table (label, hover help, control, options.cfg key and the member it edits), plus the
// preset values over those members. WHY: the tab is drawn from this table, and the unit test walks the same table to prove each preset
// maps to values, each row has a real config key, and no player option is left without a row. Header-only like render_options.h.
#pragma once
#include "../Gates/render_options.h"
#include <cmath>
#include <string_view>

namespace mc2::options::gfxpanel {

// The stock toggles that live in the engine's Preferences (applied on ACCEPT), not in RenderOptions.
struct Toggles {
    bool pilotVideos = true;      // options.cfg PilotVideos
    bool objectShadows = true;    // Shadows
    bool nonWeaponFx = true;      // UseNonWeaponEffects
    bool highObjectDetail = true; // HighObjectDetail
    bool hardwareMouse = true;    // AsyncMouse
    float scrollSpeed = 2.0f;     // ScrollSpeedMult (read once at mission load)
    float zoomSpeed = 2.0f;       // ZoomSpeedMult (read once at mission load)
    bool captions = false;        // Captions (ACCESSIBILITY page)
    bool alertPings = false;      // AlertPings
    bool slowSpeeds = false;      // SlowSpeeds
    bool autoPauseUnderAttack = false; // AutoPauseUnderAttack
    bool autoPauseObjective = false;   // AutoPauseObjective
    bool waypointToggle = false;  // WaypointToggle
    bool operator==(const Toggles&) const = default;
};

// Filtering and Shading are the ADVANCED page (its own two columns); Pilot, Camera and Game are the CONTROLS page; AccessVisual and AccessControls are the ACCESSIBILITY page (ACCESS-07..11: every row there defaults to the shipped game); the first four are the main page.
// Pilot sits at 6 so it shares its value with layout::Group::Pilot (rowGroup casts Section to Group).
enum class Section { Display, Quality, Effects, Performance, Filtering, Shading, Pilot, Camera, Game, Gamepad, AccessVisual, AccessControls };   // Gamepad has no kRows: its rows come from Gates/gamepad_bindings.h
inline constexpr bool isAccessibilitySection(Section s) { return s == Section::AccessVisual || s == Section::AccessControls; }
enum class Ctl { Choice, Check, Slider };

struct Row {
    Section section;
    const char* label;
    const char* help;       // shown in the help box while the row is hovered
    Ctl ctl;
    const char* key;        // options.cfg key (RenderOptions rows: a mc2::options::kOptions key; Toggles rows: a Preferences key)
    bool  RenderOptions::*rb = nullptr;
    int   RenderOptions::*ri = nullptr;
    float RenderOptions::*rf = nullptr;
    bool  Toggles::*tb = nullptr;
    int first = 0;          // Choice: the option value of choices[0] (choice i is value first + i)
    int count = 0;          // Choice: number of entries
    const char* choices[10] = {};
    float lo = 0, hi = 1;   // Slider
    float Toggles::*tf = nullptr;   // Slider on a Preferences float (applied on ACCEPT like the Toggles)
};

inline constexpr Row kRows[] = {
    // Display (Resolution, Video card and Display mode are drawn by the screen itself: they need the display mode list.)
    {Section::Camera, "WASD camera keys", "W/A/S/D pan the camera like the arrow keys (arrows still work). Short-range attack moves from S to Z, energy weapons from A to X, default attack from D to R, conserve ammo from W to K; the F1 key list shows them. Keys you rebound yourself stay as you set them. While you pilot a mech W/A/S/D drive it instead. Applies at once.", Ctl::Check, "WasdLayout", &RenderOptions::wasdLayout},
    {Section::Display, "Camera view", "Starting camera distance for the next mission.", Ctl::Choice, "CameraView", nullptr, &RenderOptions::cameraView, nullptr, nullptr, 0, 3, {"Stock", "Closer", "Wide"}},
    {Section::Display, "Field of view", "Camera lens width in degrees. Wider shows more of the battlefield and bends the edges more. Auto follows Camera view. Applies at once.", Ctl::Slider, "CameraFov", nullptr, nullptr, &RenderOptions::cameraFov, nullptr, 0, 0, {}, 0.f, 90.f},
    {Section::Display, "High-resolution menu planet", "The main menu planet is a sharp, still NASA Earth image. Off shows the original planet.", Ctl::Check, "AnimatedMenuPlanet", &RenderOptions::animatedMenuPlanet},
    {Section::Display, "HDR output", "Auto uses the display's HDR when it has it. Off forces standard output.", Ctl::Choice, "HdrOutput", nullptr, &RenderOptions::hdrOutput, nullptr, nullptr, 0, 2, {"Auto", "Off"}},
    {Section::Display, "HDR paper white", "Brightness of white UI and text on an HDR display, in nits.", Ctl::Slider, "HdrPaperWhiteNits", nullptr, nullptr, &RenderOptions::hdrPaperWhiteNits, nullptr, 0, 0, {}, 80.f, 500.f},
    {Section::Display, "HDR peak", "Peak brightness of your HDR display in nits, for tone mapping the bright end. Auto asks the display (1000 nits when it does not say). Applies at once.", Ctl::Slider, "HdrPeakNits", nullptr, nullptr, &RenderOptions::hdrPeakNits, nullptr, 0, 0, {}, 0.f, 10000.f},
    {Section::Display, "Brightness", "Overall scene brightness. 0 is the original look. HUD and text are not changed. Applies at once.", Ctl::Slider, "ScreenBrightness", nullptr, nullptr, &RenderOptions::screenBrightness, nullptr, 0, 0, {}, -2.f, 2.f},
    {Section::Display, "Gamma", "Lifts or deepens midtones and shadows without clipping highlights. 1.00 is the original look; raise it if trees and shadows read too dark. Applies at once.", Ctl::Slider, "ScreenGamma", nullptr, nullptr, &RenderOptions::screenGamma, nullptr, 0, 0, {}, 0.6f, 1.6f},
    {Section::Display, "UI scale", "Size of the bottom HUD, objectives and info window in a mission. Applies at once. Large and Largest are as big as fits the screen (up to 125% and 150%); the percent each gives on this screen is shown beside it.", Ctl::Choice, "UiScale", nullptr, &RenderOptions::uiScale, nullptr, nullptr, 0, 4, {"75%", "100%", "Large", "Largest"}},
    {Section::Display, "Mission display (next)", "The mission screen. Automatic: the MechCommander 1 display in a campaign that brings one (the converted MechCommander 1 campaign), ours elsewhere. Standard: our display. MechCommander 1: the campaign's display where it has one. Applies at the next mission.", Ctl::Choice, "MissionDisplay", nullptr, &RenderOptions::missionDisplay, nullptr, nullptr, 0, 3, {"Automatic", "Standard", "MechCommander 1"}},
    {Section::Display, "Cursor size", "Size of the mouse cursor. Applies at once.", Ctl::Choice, "CursorSize", nullptr, &RenderOptions::cursorSize, nullptr, nullptr, 0, 4, {"1x", "1.5x", "2x", "3x"}},
    {Section::Display, "Text size", "Size of the text in menus, this options screen and the newer in-mission panels. 100% is the original size; spacing stays as it is, so long labels may wrap. The bottom HUD has its own UI scale. Applies at once.", Ctl::Choice, "TextScale", nullptr, &RenderOptions::textScale, nullptr, nullptr, 0, 5, {"100%", "125%", "150%", "175%", "200%"}},
    {Section::AccessVisual, "Map colours", "Friend and foe colours on the tactical map for colour-blind players. Stock is the original red / green / blue. Applies at once.", Ctl::Choice, "IffPalette", nullptr, &RenderOptions::iffPalette, nullptr, nullptr, 0, 4, {"Stock", "Deuteranopia", "Protanopia", "Tritanopia"}},
    {Section::AccessVisual, "Map shapes", "Marks enemy blips on the tactical map with a diamond and neutral ones with a bar, so they read without colour. Applies at once.", Ctl::Check, "IffShapes", &RenderOptions::iffShapes},
    {Section::Display, "Remastered buildings (experimental)", "Experimental add-on, off by default. Loads the Remastered Buildings add-on when it is installed in mods/; restart the game after changing it.", Ctl::Check, "RemasteredBuildings", &RenderOptions::remasteredBuildings},
    {Section::Quality, "Trees", "Remastered: real leaves, needs ray tracing and a fast card (about RTX 3080, RTX 4070, RX 7800 XT). Applies on mission load.", Ctl::Choice, "UpdatedTrees", &RenderOptions::updatedTrees, nullptr, nullptr, nullptr, 0, 2, {"Classic", "Remastered"}},
    {Section::Display, "High-detail trees", "Full leaves and needles on trees. Needs Trees: Remastered and Ray-traced sun shadows and a card with plenty of video memory. Applies after a restart.", Ctl::Check, "RestoredLeaves", &RenderOptions::restoredLeaves},
    {Section::Display, "Menu style", "Main-menu frame and buttons: Classic art, or rebuilt with a painted-metal material (clean or worn). Applies after a restart.", Ctl::Choice, "MenuStyle", nullptr, &RenderOptions::menuStyle, nullptr, nullptr, 0, 3, {"Classic", "Remastered: clean", "Remastered: worn"}},
    {Section::Display, "Pilot videos", "Show the pilot video clips in the force group bar. Applied when you press ACCEPT.", Ctl::Check, "PilotVideos", nullptr, nullptr, nullptr, &Toggles::pilotVideos},
    {Section::Display, "Pilot health bar", "Six pips above the pilot's portrait on the unit card, one per pilot health point: green, yellow at 4, red at 2.", Ctl::Check, "PilotHealthBar", &RenderOptions::pilotHealthBar},
    // Quality
    {Section::Quality, "Texture quality", "Road, runway and cement tile resolution and overlay detail. Applies to the next mission loaded. Auto picks by video memory.", Ctl::Choice, "TextureQuality", nullptr, &RenderOptions::textureQuality, nullptr, nullptr, -1, 5, {"Auto", "Low", "Medium", "High", "Ultra"}},
    {Section::Quality, "Shadow quality", "Resolution and range of sun shadows. Medium and High switch at once; a change to or from Low applies after a restart.", Ctl::Choice, "ShadowQuality", nullptr, &RenderOptions::shadowQuality, nullptr, nullptr, 0, 3, {"Low", "Medium", "High"}},
    {Section::Quality, "Ray-traced sun shadows", "Sharp contact shadows under nearby props. Falls back to raster shadows on hardware without ray tracing.", Ctl::Check, "RtSunShadows", &RenderOptions::rtSunShadows},
    {Section::Quality, "Ray-traced tree shadows", "Nearby tree shadows follow moving leaves. Uses ray-traced sun shadows when supported.", Ctl::Check, "RtTreeShadows", &RenderOptions::rtTreeShadows},
    {Section::Quality, "Ray-traced lamp shadows", "At night, buildings, props and mechs block street, pole and building lamps. Uses ray-traced sun shadows when supported.", Ctl::Check, "RtLampShadows", &RenderOptions::rtLampShadows},
    {Section::Quality, "Soft shadow edges", "Sun and moon shadow edges on the ground soften with distance from what casts them. Off keeps them sharp.", Ctl::Check, "ShadowSoften", &RenderOptions::shadowSoften},
    {Section::Quality, "Rendering budget", "How much memory bandwidth and shader work the scene may use.", Ctl::Choice, "BaseQuality", nullptr, &RenderOptions::baseQuality, nullptr, nullptr, 0, 3, {"Potato", "Low", "Normal"}},
    {Section::Quality, "Anti-aliasing", "SMAA is the default and has no motion smear. FSR native AA is temporal and may trail on fast movers.", Ctl::Choice, "SpatialAA", nullptr, &RenderOptions::spatialAA, nullptr, nullptr, 0, 5, {"Off", "SMAA", "FXAA", "CMAA2", "FSR native AA"}},
    {Section::Quality, "Sharpening", "Contrast-adaptive sharpening of the final image.", Ctl::Check, "PostCAS", &RenderOptions::postCas},
    {Section::Quality, "Sharpening amount", "Strength of the sharpening.", Ctl::Slider, "PostCASSharpness", nullptr, nullptr, &RenderOptions::postCasSharpness, nullptr, 0, 0, {}, 0.f, 1.f},
    {Section::Quality, "Render resolution", "Scene resolution relative to the screen; the HUD stays sharp. Below 1 is faster and softer. Applies at once.", Ctl::Slider, "RenderScale", nullptr, nullptr, &RenderOptions::renderScale, nullptr, 0, 0, {}, 0.5f, 1.f},
    {Section::Quality, "Upscaling", "Spatial resolves a lowered render resolution the plain way and leaves Render resolution as you set it. FSR Quality and FSR Balanced pick the render resolution they need (0.67 and 0.59) and rebuild the picture from several frames: temporal for the world and never for mechs, which are drawn sharp on top. Applies at once.", Ctl::Choice, "Upscaler", nullptr, &RenderOptions::upscaler, nullptr, nullptr, 0, 3, {"Spatial", "FSR Quality", "FSR Balanced"}},
    {Section::Quality, "Draw distance", "How far terrain and objects are drawn before the haze takes them.", Ctl::Choice, "DrawDistance", nullptr, &RenderOptions::drawDistance, nullptr, nullptr, 0, 5, {"Stock", "Balanced", "Performance", "Extended", "Off"}},
    // Effects
    {Section::Effects, "Water reflections", "Quality of reflections on water. Off shows the sky only.", Ctl::Choice, "ReflectionQuality", nullptr, &RenderOptions::reflectionQuality, nullptr, nullptr, 0, 4, {"Off", "Low", "Medium", "High"}},
    {Section::Effects, "Water detail", "Low uses a cheaper water surface.", Ctl::Choice, "WaterDetail", nullptr, &RenderOptions::waterDetail, nullptr, nullptr, 0, 2, {"Low", "High"}},
    {Section::Effects, "Shoreline", "How water meets the shore.", Ctl::Choice, "ShorelineLook", nullptr, &RenderOptions::shorelineLook, nullptr, nullptr, 0, 3, {"Current", "Foam first", "Real waves"}},
    {Section::Effects, "Atmosphere", "Daylight sky, distance haze and volumetric clouds. Low uses fewer samples.", Ctl::Choice, "AtmosphereQuality", nullptr, &RenderOptions::atmosphereQuality, nullptr, nullptr, 0, 3, {"Off", "Low", "High"}},
    {Section::Effects, "Valley fog banks", "Low-lying fog on missions that have it.", Ctl::Choice, "ValleyFog", nullptr, &RenderOptions::valleyFog, nullptr, nullptr, 0, 3, {"Off", "Low", "High"}},
    {Section::Effects, "Ground ambient occlusion", "Darkens ambient light in hollows and ground crevices. Never affects direct sun.", Ctl::Check, "GroundAo", &RenderOptions::groundAo},
    {Section::Effects, "Grass", "The grass look on open ground: the turf colour and fine ground relief. Off is cheaper and plainer. Applies from the next mission.", Ctl::Check, "Grass", &RenderOptions::grass},
    {Section::Effects, "Ground pebbles", "Small scattered stones on open ground. Off removes them; the grass and terrain look are unchanged.", Ctl::Check, "GroundPebbles", &RenderOptions::groundPebbles},
    {Section::Effects, "Grass blades", "Grass blades in clumps on grassy ground. Off draws the ground as before. Applies on mission load.", Ctl::Check, "GroundGrass", &RenderOptions::groundGrass},
    {Section::Effects, "Sky and weather", "Atmospheric haze, volumetric cloud shadows and authored mission weather. Off gives the classic sky, cloud shadows and rain; the mission lighting stays as it is.", Ctl::Check, "SkyWeather", &RenderOptions::skyWeather},
    {Section::Effects, "Fog of war darkening", "Terrain outside the visual range of your units is slightly darker. Off shows the whole map evenly lit.", Ctl::Check, "FogOfWarDarkening", &RenderOptions::fogOfWarDarkening},
    {Section::Effects, "Impact decals", "Scorch marks from weapon impacts. Low keeps fewer and no unit scars.", Ctl::Choice, "ImpactDecals", nullptr, &RenderOptions::impactDecals, nullptr, nullptr, 0, 3, {"Off", "Low", "Full"}},
    {Section::Effects, "Beam lighting", "Laser beams and their impacts light the ground and nearby mechs, continuously along the beam. Off keeps the earlier, sparser beam light.", Ctl::Check, "BeamLighting", &RenderOptions::beamLighting},
    {Section::Effects, "Procedural laser beams", "Laser beams drawn sharp at your display resolution, hidden behind terrain and buildings. Off uses the original sprite beams.", Ctl::Check, "ProceduralBeams", &RenderOptions::proceduralBeams},
    {Section::Effects, "Missile models", "Missile salvos fly as real missile models with exhaust glow. Off flies the original single bolt.", Ctl::Check, "MissileModels", &RenderOptions::missileModels},
    {Section::Effects, "Missile trail", "Thickness of the smoke trail behind missiles. Stock is the thickest.", Ctl::Choice, "MissileTrail", nullptr, &RenderOptions::missileTrail, nullptr, nullptr, 0, 3, {"Stock", "Slim", "Slimmer"}},
    {Section::Effects, "Missile arc", "Flight path of missile salvos. Stock flies low and flat; Lofted arcs up and over.", Ctl::Choice, "MissileArc", nullptr, &RenderOptions::missileArc, nullptr, nullptr, 0, 2, {"Stock low", "Lofted"}},
    {Section::Pilot, "Pilot mode", "Drive and aim one of your mechs yourself. F8 takes the selected eligible mech or the first eligible mech if none is selected. Press F8 again to release it. Shift+F8 shows the weapon range rings. F7 changes the view. W/S throttle, A/D turn, Q/E twist the torso, mouse aims, left/right/middle button fire weapon groups. Applies at once.", Ctl::Check, "PilotMode", &RenderOptions::pilotMode},
    {Section::Pilot, "Pilot aim assist", "Piloted fire. Off: a shot only connects if your aim ray strikes a unit. Lock assist: a shot whose ray strikes nothing goes at the locked target with the normal to-hit roll. Applies at once.", Ctl::Choice, "PilotAimAssist", nullptr, &RenderOptions::pilotAimAssist, nullptr, nullptr, 0, 2, {"Off", "Lock assist"}},
    {Section::Pilot, "Pilot camera", "View on taking a mech in pilot mode. F7 cycles the views afterwards, Z swaps the shoulder.", Ctl::Choice, "PilotCamera", nullptr, &RenderOptions::pilotCamera, nullptr, nullptr, 0, 3, {"Centered", "Over shoulder", "Cockpit"}},
    {Section::Pilot, "Pilot display", "The pilot-mode screen. Automatic: the MechWarrior 4 display in the missions of a MechWarrior 4 mod, ours elsewhere. Standard: our display. MechWarrior 4: green heading strip, round radar, weapon group table, target and own-mech panels. Applies at once.", Ctl::Choice, "PilotDisplay", nullptr, &RenderOptions::pilotDisplay, nullptr, nullptr, 0, 3, {"Automatic", "Standard", "MechWarrior 4"}},
    {Section::Pilot, "Cockpit frame", "Show the piloted mech's interior in cockpit view when an active mod supplies one. The pilot display stays in front.", Ctl::Check, "CockpitFrame", &RenderOptions::cockpitFrame},
    {Section::Pilot, "Pilot steering", "How the legs turn in pilot mode. Mouse: under throttle the legs turn toward where the mouse aims (A/D lean the heading 45 degrees off the aim while held). Keys: A/D turn the legs and the mouse only twists the torso. Applies at once.", Ctl::Choice, "PilotSteering", nullptr, &RenderOptions::pilotSteering, nullptr, nullptr, 0, 2, {"Mouse", "Keys"}},
    {Section::Pilot, "Controller rumble", "Pilot mode: the pad rumbles when your mech fires and when it takes a hit. Light is half strength. Applies at once.", Ctl::Choice, "PilotRumble", nullptr, &RenderOptions::pilotRumble, nullptr, nullptr, 0, 3, {"Off", "Light", "Full"}},
    {Section::Camera, "Scroll speed", "How fast the camera pans with the edge of the screen and the pan keys. 2.00 is the original speed. Applies from the next mission.", Ctl::Slider, "ScrollSpeedMult", nullptr, nullptr, nullptr, nullptr, 0, 0, {}, 0.5f, 4.f, &Toggles::scrollSpeed},
    {Section::Camera, "Zoom speed", "How fast the camera zooms in and out. 2.00 is the original speed. Applies from the next mission.", Ctl::Slider, "ZoomSpeedMult", nullptr, nullptr, nullptr, nullptr, 0, 0, {}, 0.5f, 4.f, &Toggles::zoomSpeed},
    {Section::Camera, "Edge scroll", "Moving the mouse to the screen edge pans the camera. Off keeps the camera still; the keys still pan. Applies at once.", Ctl::Check, "EdgeScroll", &RenderOptions::edgeScroll},
    {Section::Camera, "Rotate speed", "How fast the camera turns with the rotate keys and mouse. 1.00 is the original speed. Applies from the next mission.", Ctl::Slider, "RotateSpeedMult", nullptr, nullptr, &RenderOptions::rotateSpeedMult, nullptr, 0, 0, {}, 0.5f, 4.f},
    {Section::Camera, "Smoothing", "How softly the camera eases to a stop, in milliseconds. 100 is the default; 0 is the original hard steps. Applies at once.", Ctl::Slider, "CameraSmoothMs", nullptr, nullptr, &RenderOptions::cameraSmoothMs, nullptr, 0, 0, {}, 0.f, 500.f},
    {Section::Game, "Remember game speed", "New missions start at the game speed you last chose, instead of normal speed. Not used in multiplayer.", Ctl::Check, "RememberGameSpeed", &RenderOptions::rememberGameSpeed},
    {Section::Game, "Health bars", "Which units show a health bar. Off: only the selected unit's bar. Targets: the units your pilots are shooting at. Damaged: also every unit below full health. Always: every unit you can see. Applies at once.", Ctl::Choice, "HealthBars", nullptr, &RenderOptions::healthBars, nullptr, nullptr, 0, 4, {"Off", "Targets", "Damaged", "Always"}},
    {Section::Game, "Move markers", "Orange marks where you send your units. Off: none. Click only: a short arrow where you clicked. 5 seconds: also the unit numbers, for five seconds. Until arrival: the numbers stay until the units are there. Applies at once.", Ctl::Choice, "MoveMarkers", nullptr, &RenderOptions::moveMarkers, nullptr, nullptr, 0, 4, {"Off", "Click only", "5 seconds", "Until arrival"}},
    {Section::Game, "Autosave", "Keeps the last three automatic saves as Autosave1 to Autosave3 in the save folder. Mission start saves when a mission begins; the timed choices also save every 5 or 10 minutes of mission time. Applies at once.", Ctl::Choice, "Autosave", nullptr, &RenderOptions::autosave, nullptr, nullptr, 0, 4, {"Off", "Mission start", "Every 5 min", "Every 10 min"}},
    {Section::Camera, "Max zoom-out", "How far the camera can pull back. Far lets you see more of the map. Applies from the next mission.", Ctl::Choice, "MaxZoomOut", nullptr, &RenderOptions::maxZoomOut, nullptr, nullptr, 0, 2, {"Stock", "Far"}},
    {Section::Pilot, "Mouse sensitivity", "Pilot mode: how far the mouse turns the torso and tilts the aim. 1.00 is the original feel. Applies at once.", Ctl::Slider, "PilotMouseSens", nullptr, nullptr, &RenderOptions::pilotMouseSens, nullptr, 0, 0, {}, 0.25f, 4.f},
    {Section::Pilot, "Invert Y", "Pilot mode: moving the mouse up aims down. Applies at once.", Ctl::Check, "PilotInvertY", &RenderOptions::pilotInvertY},
    {Section::Display, "Concrete: stock look", "On uses the original overlay splotches. Off uses the new detailed concrete.", Ctl::Check, "StockOverlayConcrete", &RenderOptions::stockOverlayConcrete},
    {Section::Effects, "Object shadows", "Mechs, vehicles and buildings cast shadows. Applied when you press ACCEPT.", Ctl::Check, "Shadows", nullptr, nullptr, nullptr, &Toggles::objectShadows},
    {Section::Effects, "Non-weapon effects", "Dust, wakes and footprints. Applied when you press ACCEPT.", Ctl::Check, "UseNonWeaponEffects", nullptr, nullptr, nullptr, &Toggles::nonWeaponFx},
    // Performance
    {Section::Performance, "Performance readout", "Shows the frame rate in the top right corner. FPS + ms adds the CPU and GPU time per frame (GPU time needs GPU timestamps on). Applies at once.", Ctl::Choice, "PerfReadout", nullptr, &RenderOptions::perfReadout, nullptr, nullptr, 0, 3, {"Off", "FPS", "FPS + ms"}},
    {Section::Performance, "Frame rate limit", "Caps the frame rate. Match display follows the monitor refresh rate.", Ctl::Choice, "FrameRateLimit", nullptr, &RenderOptions::frameRateLimit, nullptr, nullptr, 0, 10, {"Off", "60", "120", "144", "165", "240", "Match display", "30", "40", "45"}},
    {Section::Performance, "VSync", "Off is uncapped and may tear. On waits for the display. Fast shows the newest frame without tearing where the driver supports it.", Ctl::Choice, "VSync", nullptr, &RenderOptions::vsync, nullptr, nullptr, 0, 3, {"Off", "On", "Fast"}},
    {Section::Performance, "In background", "Keep running continues the mission when the window loses focus. Pause stops it.", Ctl::Choice, "BackgroundMode", nullptr, &RenderOptions::backgroundMode, nullptr, nullptr, 0, 2, {"Keep running", "Pause"}},
    {Section::Performance, "High object detail", "Uses the detailed models for vehicles up close. Applied when you press ACCEPT.", Ctl::Check, "HighObjectDetail", nullptr, nullptr, nullptr, &Toggles::highObjectDetail},
    {Section::Performance, "Hardware mouse update", "Reads the mouse on its own thread for a smoother cursor. Applied when you press ACCEPT.", Ctl::Check, "AsyncMouse", nullptr, nullptr, nullptr, &Toggles::hardwareMouse},
    // ADVANCED: texture filtering per class (anisotropic, live), and shading.
    {Section::Filtering, "Terrain", "Anisotropic filtering of ground detail, roads and cement. Keeps the ground sharp at low camera angles.", Ctl::Choice, "TexAnisoTerrain", nullptr, &RenderOptions::texAnisoTerrain, nullptr, nullptr, 0, 5, {"Trilinear", "2x", "4x", "8x", "16x"}},
    {Section::Filtering, "Props and buildings", "Anisotropic filtering of buildings, fences, trees and other props.", Ctl::Choice, "TexAnisoProps", nullptr, &RenderOptions::texAnisoProps, nullptr, nullptr, 0, 5, {"Trilinear", "2x", "4x", "8x", "16x"}},
    {Section::Filtering, "Mechs and vehicles", "Anisotropic filtering of mech and vehicle textures.", Ctl::Choice, "TexAnisoMechs", nullptr, &RenderOptions::texAnisoMechs, nullptr, nullptr, 0, 5, {"Trilinear", "2x", "4x", "8x", "16x"}},
    {Section::Filtering, "Texture LOD bias", "Below 0 picks sharper texture levels (may shimmer); above 0 softer. 0 is the default.", Ctl::Slider, "TexMipBias", nullptr, nullptr, &RenderOptions::texMipBias, nullptr, 0, 0, {}, -1.f, 1.f},
    {Section::Shading, "Prop specular AA", "Smooths sparkle in prop highlights on bevels and thin edges.", Ctl::Check, "PropSpecularAA", &RenderOptions::propSpecularAA},
    {Section::Shading, "Tone mapping", "How bright highlights roll off. Off keeps the original look.", Ctl::Choice, "TonemapMode", nullptr, &RenderOptions::tonemapMode, nullptr, nullptr, 0, 4, {"Off", "AgX", "Hable", "Reinhard"}},
    {Section::Shading, "Day colours", "Ground and sky colours on daytime missions. Painted ground is closest to the original game; Original tint is the earlier remaster look. Night missions are unchanged. Applies from the next mission.", Ctl::Choice, "ColourGrade", nullptr, &RenderOptions::colourGrade, nullptr, nullptr, 0, 4, {"Original tint", "Painted ground", "Warm afternoon", "Fully painted"}},
    {Section::Shading, "Brighter daylight", "Daytime missions read brighter: shaded ground and dark tree canopies rise most, sky and bright sand barely change. Daytime missions only; night and dusk unchanged. Applies at once.", Ctl::Check, "DaylightBoost", &RenderOptions::daylightBoost},
    // ACCESSIBILITY page: one block; each accessibility item appends its rows here (VISUAL column, then AUDIO AND CONTROLS column).
    {Section::AccessVisual, "Radio subtitles", "Shows a short English text for each radio call of your pilots above the bottom HUD during a mission. Films and the computer voice have no subtitles. Applied when you press ACCEPT.", Ctl::Check, "Captions", nullptr, nullptr, nullptr, &Toggles::captions},
    {Section::AccessVisual, "Reduce flashes", "Dims explosion light and the bright flashes of explosions, weapon fire and impacts to about a third, for players sensitive to flashing light. The effects still show. This game has no camera shake. Applies at once.", Ctl::Check, "ReduceFlashes", &RenderOptions::reduceFlashes},
    {Section::AccessVisual, "High-contrast cursor", "Draws a white and black outline around the mouse pointer so it stands out on bright and dark ground. Applies at once.", Ctl::Check, "CursorOutline", &RenderOptions::cursorOutline},
    {Section::AccessVisual, "Thick selection", "Draws the brackets around selected units three pixels wide with longer corners. Applies at once.", Ctl::Check, "ThickSelection", &RenderOptions::thickSelection},
    {Section::AccessVisual, "Health bar size", "Size of the health bars over units. Applies at once.", Ctl::Choice, "HealthBarSize", nullptr, &RenderOptions::healthBarSize, nullptr, nullptr, 0, 3, {"100%", "150%", "200%"}},
    {Section::AccessControls, "Map alert pings", "A unit under attack pings the tactical map. Applied when you press ACCEPT.", Ctl::Check, "AlertPings", nullptr, nullptr, nullptr, &Toggles::alertPings},
    {Section::AccessControls, "Pause under attack", "Pauses the mission when a pilot reports under attack, so you can give orders; single-player only. Applied when you press ACCEPT.", Ctl::Check, "AutoPauseUnderAttack", nullptr, nullptr, nullptr, &Toggles::autoPauseUnderAttack},
    {Section::AccessControls, "Pause on objective", "Pauses the mission when an objective is completed or failed, so you can give orders; single-player only. Applied when you press ACCEPT.", Ctl::Check, "AutoPauseObjective", nullptr, nullptr, nullptr, &Toggles::autoPauseObjective},
    {Section::AccessControls, "Quarter speed", "The game speed controls also step down to 0.25x. Applied when you press ACCEPT.", Ctl::Check, "SlowSpeeds", nullptr, nullptr, nullptr, &Toggles::slowSpeeds},
    {Section::AccessControls, "Tap for waypoints", "Tap the waypoint key to latch waypoint mode until the next tap instead of holding the key. Applied when you press ACCEPT.", Ctl::Check, "WaypointToggle", nullptr, nullptr, nullptr, &Toggles::waypointToggle},
    {Section::AccessControls, "Mono audio", "Plays every sound in both ears, for players who hear with one ear or use a single speaker. Applies at once.", Ctl::Check, "MonoAudio", &RenderOptions::monoAudio},
    {Section::AccessControls, "UI sounds volume", "Volume of interface clicks, window and menu sounds, relative to the effects volume. Battle sounds are not changed. 1 is the original mix.", Ctl::Slider, "UiSoundVolume", nullptr, nullptr, &RenderOptions::uiSoundVolume, nullptr, 0, 0, {}, 0.f, 1.f},
    {Section::AccessControls, "Keyboard menus", "Use the menus without a mouse: Tab and Shift+Tab or the arrow keys move a highlighted frame between buttons, Enter or Space presses the framed button. A mouse click hides the frame. Applies at once.", Ctl::Check, "KeyboardMenus", &RenderOptions::keyboardMenus},
    {Section::AccessControls, "Speak focused item (prototype)", "With Keyboard menus on, names the framed button each time the frame moves. Prototype: the name is written to the log; spoken output comes later. Applies at once.", Ctl::Check, "ScreenReader", &RenderOptions::screenReader},
};
// Rows the screen does not draw because they cannot work in this build. Their saved values stay in options.cfg untouched.
// The menu planet is switched off in the menu code; a running mission writes no Autosave files while no menu loads them (autosave::kMissionWritesSlots; the saved value stays); the menu styles need
// art under data/art/ui/menu_remastered/ that a release may not carry.
inline constexpr bool rowUnavailable(std::string_view key, bool menuStyleArtPresent) {
    return key == "AnimatedMenuPlanet" || key == "Autosave" || (key == "MenuStyle" && !menuStyleArtPresent);
}

inline constexpr int kRowCount = static_cast<int>(sizeof(kRows) / sizeof(kRows[0]));

enum class Preset { Low, Medium, High, Ultra, Custom };
inline constexpr const char* kPresetNames[] = {"Low", "Medium", "High", "Ultra", "Custom"};

// The values a preset sets. Everything else (resolution, frame limit, VSync, HDR, camera, buildings, concrete, shoreline, pilot videos, mouse)
// is the player's own choice and no preset touches it. High is the shipped default.
struct PresetValues {
    int shadowQuality, baseQuality, spatialAA, textureQuality, reflectionQuality, waterDetail, atmosphereQuality, valleyFog, impactDecals;
    bool rtSunShadows, groundAo, vfxSoft, vfxLit, postCas, objectShadows, nonWeaponFx, highObjectDetail;
    float renderScale;
};
inline constexpr PresetValues kPresets[4] = {
    // shadow base aa tex refl wat atmo valley decals | rt ao soft lit cas objShadow fx highObj
    // ... | renderScale
    {0, 1, 1, 0, 1, 0, 1, 0, 1, false, false, false, false, false, true, false, false, 0.75f},  // Low
    {1, 2, 1, 1, 2, 1, 2, 1, 1, false, true, false, false, false, true, true, true, 1.f},       // Medium
    {2, 2, 1, -1, 3, 1, 2, 2, 2, true, true, false, false, false, true, true, true, 1.f},       // High (the shipped defaults)
    {2, 2, 1, 3, 3, 1, 2, 2, 2, true, true, true, true, true, true, true, true, 1.f},           // Ultra
};

// The render scale each Upscaler mode needs (FSR Quality 0.67, FSR Balanced 0.59); Spatial (0) has none and leaves Render resolution alone.
inline constexpr float upscalerScale(int mode) { return mode == 1 ? 0.67f : mode == 2 ? 0.59f : 0.f; }
// An FSR mode owns its render scale: when a preset or a manual edit replaces that scale, the mode goes back to Spatial (the renderer would run
// native SMAA at the new scale while the row still read FSR). A scale that still equals the mode's ratio keeps the selection.
inline void reconcileUpscaler(RenderOptions& r) {
    const float need = upscalerScale(r.upscaler);
    if (need > 0.f && !(std::fabs(r.renderScale - need) < 1e-4f)) r.upscaler = 0;
}

inline void applyPreset(Preset p, RenderOptions& r, Toggles& t) {
    if (p == Preset::Custom) return;
    const PresetValues& v = kPresets[static_cast<int>(p)];
    r.shadowQuality = v.shadowQuality; r.baseQuality = v.baseQuality; r.spatialAA = v.spatialAA; r.textureQuality = v.textureQuality;
    r.reflectionQuality = v.reflectionQuality; r.waterDetail = v.waterDetail; r.atmosphereQuality = v.atmosphereQuality;
    r.valleyFog = v.valleyFog; r.impactDecals = v.impactDecals; r.rtSunShadows = v.rtSunShadows; r.groundAo = v.groundAo;
    r.postCas = v.postCas; r.renderScale = v.renderScale;   // Soft and Lit particles are not applied by the Vulkan renderer: no preset touches them (the cfg keys still load)
    t.objectShadows = v.objectShadows; t.nonWeaponFx = v.nonWeaponFx; t.highObjectDetail = v.highObjectDetail;
    if (p == Preset::Low) r.groundGrass = false;   // no preset turns it on: the card decides at start (prefs_io)
    reconcileUpscaler(r);
}

// CLASSIC LOOK: every LOOK row back to the original game's value, in one table so the owner can edit the list. Performance rows are not in it.
// One-shot setter (not a mode): the default look is unchanged. OWNER APPROVES THE LIST.
struct ClassicEntry {
    bool  RenderOptions::*b = nullptr;
    int   RenderOptions::*i = nullptr;
    float RenderOptions::*f = nullptr;
    int   iv = 0;
    float fv = 0.f;
    bool  bv = false;
};
inline constexpr ClassicEntry kClassicLook[] = {
    {nullptr, &RenderOptions::drawDistance, nullptr, 0},                   // Draw distance: Stock
    {&RenderOptions::updatedTrees, nullptr, nullptr, 0, 0.f, false},       // Trees: Classic
    {&RenderOptions::restoredLeaves, nullptr, nullptr, 0, 0.f, false},     // High-detail trees: off
    {&RenderOptions::groundGrass, nullptr, nullptr, 0, 0.f, false},        // Ground grass: off
    {&RenderOptions::remasteredBuildings, nullptr, nullptr, 0, 0.f, false}, // Remastered buildings: off
    {&RenderOptions::stockOverlayConcrete, nullptr, nullptr, 0, 0.f, true}, // Concrete: stock look on
    {nullptr, &RenderOptions::shorelineLook, nullptr, 0},                  // Shoreline: Current
    {nullptr, &RenderOptions::tonemapMode, nullptr, 0},                    // Tone mapping: Off
    {nullptr, nullptr, &RenderOptions::screenBrightness, 0, 0.f},          // Brightness: 0
    {nullptr, nullptr, &RenderOptions::screenGamma, 0, 1.f},               // Gamma: 1
    {&RenderOptions::skyWeather, nullptr, nullptr, 0, 0.f, false},         // Sky and weather: off
    {&RenderOptions::fogOfWarDarkening, nullptr, nullptr, 0, 0.f, false},  // Fog of war darkening: off
    {nullptr, &RenderOptions::impactDecals, nullptr, 0},                   // Impact decals: Off
    {&RenderOptions::proceduralBeams, nullptr, nullptr, 0, 0.f, false},    // Procedural laser beams: off
    {&RenderOptions::beamLighting, nullptr, nullptr, 0, 0.f, false},       // Beam lighting: off
    {&RenderOptions::missileModels, nullptr, nullptr, 0, 0.f, false},      // Missile models: off (the single bolt)
    {nullptr, &RenderOptions::missileTrail, nullptr, 0},                   // Missile trail: Stock
    {nullptr, &RenderOptions::missileArc, nullptr, 0},                     // Missile arc: Stock low
};
inline void applyClassicLook(RenderOptions& r) {
    for (const ClassicEntry& e : kClassicLook) {
        if (e.b) r.*e.b = e.bv;
        else if (e.i) r.*e.i = e.iv;
        else if (e.f) r.*e.f = e.fv;
    }
}

// DEFAULT on the ADVANCED page: every advanced row back to the shipped default (presets never touch these rows).
inline void resetAdvanced(RenderOptions& r) {
    const RenderOptions d;
    for (const Row& row : kRows) {
        if (row.section != Section::Filtering && row.section != Section::Shading) continue;
        if (row.rb) r.*row.rb = d.*row.rb;
        if (row.ri) r.*row.ri = d.*row.ri;
        if (row.rf) r.*row.rf = d.*row.rf;
    }
}

// DEFAULT on the main page, before the card's preset: every Quality and Effects row and every Classic look member back to the shipped
// default, so the preset lands on a clean slate (the presets themselves set only part of them). Rows the screen hides stay as saved.
inline void resetQualityEffects(RenderOptions& r) {
    const RenderOptions d;
    for (const Row& row : kRows) {
        if (row.section != Section::Quality && row.section != Section::Effects) continue;
        if (rowUnavailable(row.key, true)) continue;
        if (row.rb) r.*row.rb = d.*row.rb;
        if (row.ri) r.*row.ri = d.*row.ri;
        if (row.rf) r.*row.rf = d.*row.rf;
    }
    for (const ClassicEntry& e : kClassicLook) {
        if (e.b) r.*e.b = d.*e.b;
        else if (e.i) r.*e.i = d.*e.i;
        else if (e.f) r.*e.f = d.*e.f;
    }
}

// DEFAULT on the CONTROLS page: the Pilot, Camera and Game rows back to the shipped defaults.
inline void resetControls(RenderOptions& r) {
    const RenderOptions d;
    for (const Row& row : kRows) {
        if (row.section != Section::Pilot && row.section != Section::Camera && row.section != Section::Game) continue;
        if (row.rb) r.*row.rb = d.*row.rb;
        if (row.ri) r.*row.ri = d.*row.ri;
        if (row.rf) r.*row.rf = d.*row.rf;
    }
}

// DEFAULT on the ACCESSIBILITY page: every accessibility row back to the shipped default (presets never touch these rows).
inline void resetAccessibility(RenderOptions& r, Toggles& t) {
    const RenderOptions d;
    const Toggles dt;
    for (const Row& row : kRows) {
        if (!isAccessibilitySection(row.section)) continue;
        if (row.rb) r.*row.rb = d.*row.rb;
        if (row.ri) r.*row.ri = d.*row.ri;
        if (row.rf) r.*row.rf = d.*row.rf;
        if (row.tb) t.*row.tb = dt.*row.tb;
    }
}

// The preset whose values the current settings match exactly, or Custom.
inline Preset detectPreset(const RenderOptions& r, const Toggles& t) {
    for (int i = 0; i < 4; ++i) {
        RenderOptions r2 = r; Toggles t2 = t;
        applyPreset(static_cast<Preset>(i), r2, t2);
        if (r2 == r && t2 == t) return static_cast<Preset>(i);
    }
    return Preset::Custom;
}

// Value access for one row, as an int (bool rows 0/1). Sliders use the float member directly.
inline int rowValue(const Row& row, const RenderOptions& r, const Toggles& t) {
    if (row.rb) return r.*row.rb ? 1 : 0;
    if (row.ri) return r.*row.ri;
    if (row.tb) return t.*row.tb ? 1 : 0;
    return 0;
}
// The FSR temporal provider exists only in the Windows build (Platform/win32/FsrProvider.cpp; the POSIX stub returns none), so only there are the
// FSR upscaling modes and FSR native AA offered. Elsewhere the renderer runs Spatial and SMAA.
#if defined(_WIN32)
inline constexpr bool kTemporalProvider = true;
#else
inline constexpr bool kTemporalProvider = false;
#endif
inline constexpr bool choiceAvailable(const Row& row, int v, bool provider = kTemporalProvider) {
    if (provider) return true;
    if (row.ri == &RenderOptions::upscaler) return v == 0;
    if (row.ri == &RenderOptions::spatialAA) return v != 4;
    return true;
}
// Imported or saved settings that name an unavailable temporal mode show what the renderer runs: Spatial and SMAA. The render scale is kept as saved.
inline void resolveUnavailable(RenderOptions& r, bool provider = kTemporalProvider) {
    if (provider) return;
    if (r.upscaler != 0) r.upscaler = 0;
    if (r.spatialAA == 4) r.spatialAA = 1;
}
inline void setRowValue(const Row& row, RenderOptions& r, Toggles& t, int v) {
    if (row.rb) r.*row.rb = v != 0;
    else if (row.ri) {
        if (!choiceAvailable(row, v)) return;
        r.*row.ri = v;
        if (row.ri == &RenderOptions::upscaler && upscalerScale(v) > 0.f) r.renderScale = upscalerScale(v);   // picking FSR sets the scale it needs
    }
    else if (row.tb) t.*row.tb = v != 0;
}

// When a changed row takes effect: Now (live), Accept (written on ACCEPT), NextMission (read at mission load), Restart. Derived from the row,
// matching its help text; the panel shows the tag only while the value differs from the one the screen opened with.
enum class Applies { Now, Accept, NextMission, Restart };
inline constexpr Applies rowApplies(const Row& row, int from, int to) {
    const std::string_view k = row.key;
    if (k == "ShadowQuality") return (from == 0 || to == 0) ? Applies::Restart : Applies::Now;
    if (k == "BaseQuality") return ((from < 2) != (to < 2)) ? Applies::Restart : Applies::Now;   // the lean paths read the applied value, latched at start
    if (k == "StockOverlayConcrete" || k == "RemasteredBuildings" || k == "MenuStyle" || k == "RestoredLeaves") return Applies::Restart;   // (the Video card and Monitor pickers are drawn by the screen and tag themselves Restart)
    if (k == "TextureQuality" || k == "UpdatedTrees" || k == "CameraView") return Applies::NextMission;
    if (k == "ScrollSpeedMult" || k == "ZoomSpeedMult" || k == "RotateSpeedMult" || k == "Grass" || k == "GroundPebbles" || k == "GroundGrass" || k == "MaxZoomOut" || k == "ColourGrade") return Applies::NextMission;
    if (row.tb) return Applies::Accept;
    return Applies::Now;
}
inline constexpr const char* appliesTag(Applies a) {
    switch (a) {
    case Applies::Accept: return "on accept";
    case Applies::NextMission: return "next mission";
    case Applies::Restart: return "restart";
    default: return nullptr;
    }
}

// True when the row's value in (r, t) differs from the one in (r0, t0).
inline bool rowDiffers(const Row& row, const RenderOptions& r, const Toggles& t, const RenderOptions& r0, const Toggles& t0) {
    if (row.rf) return r.*row.rf != r0.*row.rf;
    if (row.tf) return t.*row.tf != t0.*row.tf;
    return rowValue(row, r, t) != rowValue(row, r0, t0);
}

// The rows that need ray queries: shown disabled on a card without them (the ray-traced ones are also forced off; full leaves need their shadows).
inline bool rowNeedsRayTracing(const Row& row) { return row.rb == &RenderOptions::rtSunShadows || row.rb == &RenderOptions::rtTreeShadows || row.rb == &RenderOptions::restoredLeaves; }

// The valley fog row on a device whose fog pass never draws: shown as Off and not selectable; the saved value stays in options.cfg.
inline bool rowFogUndrawn(const Row& row) { return row.ri == &RenderOptions::valleyFog && onSteamDeck(); }

}  // namespace mc2::options::gfxpanel
