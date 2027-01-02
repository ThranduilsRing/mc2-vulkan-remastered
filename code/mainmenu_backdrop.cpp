// MainMenu: the menu's space backdrop, the planet limb still and MainMenu::renderPlanetBackground.
// Declared in mainmenu.h; shared names in mainmenu_internal.h.
/*************************************************************************************************\
MainMenu.cpp			: Implementation of the MainMenu component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include "mainmenu_internal.h"

namespace {
// MENU-BACKDROP-1: the menu's space backdrop. 0 = the original starfield tiles + moon/planet (mcl_sp.fit AnimObjects 0-20);
// 1..4 = the NASA Roman "Carina Nebula Complex" crops A..D (data/art/mcl_menu_backdrop_<a-d>.ktx2, one square 4096 BC7 mip chain
// each). Change this constant to compare; MC2_MENU_BACKDROP=<0-4> overrides it for a run (dev), MC2_MENU_BACKDROP_DRIFT=1 adds a
// very slow pan (default off).
constexpr int kMenuBackdrop = 4;   // owner pick 2026-12-07: crop D (only D ships; 1-3 fall back to 0)
constexpr long kBackdropAnimObjects = 21;   // mcl_sp.fit AnimObjects 0..20: stars (0-11), moon (12), planet tiles (13-20); 21+ is the frame
// Owner 12-20 15:12: the hi-res planet still looks wrong; the stock planet limb tiles (13-20) are back. The still code stays for a later pick.
constexpr bool kPlanetStillEnabled = false;
constexpr long kBackdropFirstBody = 12;     // first AnimObject kept over the new backdrop (the moon); 0-11 are the star tiles it replaces

int menuBackdropChoice()
{
	static const int choice = [] {
		int v = kMenuBackdrop;
		if (const char* e = std::getenv("MC2_MENU_BACKDROP")) v = std::atoi(e);
		return std::clamp(v, 0, 4);
	}();
	return choice;
}

bool menuBackdropDrift()
{
	static const bool on = [] { const char* e = std::getenv("MC2_MENU_BACKDROP_DRIFT"); return e && e[0] == '1'; }();
	return on;
}

// Draws the chosen backdrop cover-fit over the whole drawable: a square texture shows its full width (landscape) or full height
// (portrait) and crops the other axis around its centre, so nothing stretches at any aspect. False when it could not draw.
bool drawMenuBackdrop(int choice)
{
	static DWORD assets[5] = {};
	static bool tried[5] = {};
	if (choice < 1 || choice > 4) return false;
	if (!tried[choice]) {
		tried[choice] = true;
		const char name[] = {'d','a','t','a','/','a','r','t','/','m','c','l','_','m','e','n','u','_','b','a','c','k','d','r','o','p','_',
			static_cast<char>('a' + choice - 1),'.','k','t','x','2',0};
		const DWORD asset = mc2::textures::load(name, gos_Texture_Solid, gosHint_DontShrink | gosHint_MipmapFilter0);
		if (asset != 0 && asset != 0xffffffffu) {
			mc2::textures::pin(asset);
			assets[choice] = asset;
		}
		mc2::fmt::print_out("[MENU_BACKDROP] choice={} loaded={} drift={}\n", choice, assets[choice] != 0, menuBackdropDrift());
	}
	if (!assets[choice]) return false;
	// The menu is an ImGui-layer page (a full-canvas black rect is drawn there first), so the backdrop must go to the same layer in
	// display pixels; Environment.screen* is the 800x600 legacy space and would cover-fit to 4:3.
	float dw = 0.f, dh = 0.f;
	const bool ui = GuiRuntime::GetDisplaySize(dw, dh) && dw > 0.f && dh > 0.f;
	const float sw = ui ? dw : static_cast<float>(Environment.screenWidth);
	const float sh = ui ? dh : static_cast<float>(Environment.screenHeight);
	if (sw < 1.0f || sh < 1.0f) return false;
	const float aspect = sw / sh;
	float halfU = aspect >= 1.0f ? 0.5f : 0.5f * aspect;
	float halfV = aspect >= 1.0f ? 0.5f / aspect : 0.5f;
	float cu = 0.5f, cv = 0.5f;
	if (menuBackdropDrift()) {
		// 3% zoom-in leaves room for a +-1.2% pan on a ~3 minute loop.
		const double t = gos_GetElapsedTime();
		halfU *= 0.97f; halfV *= 0.97f;
		cu += static_cast<float>(0.012 * std::sin(t / 29.0));
		cv += static_cast<float>(0.008 * std::sin(t / 41.0));
	}
	if (ui) {
		const uint64_t tex = mc2::textures::uiId(assets[choice]);
		if (!tex) return false;
		GuiRuntime::DrawUiImage(tex, 0.f, 0.f, sw, sh, cu - halfU, cv - halfV, cu + halfU, cv + halfV, 0xffffffffu);
		return true;
	}
	gos_VERTEX v[4];
	std::memset(v, 0, sizeof(v));
	const float xs[4] = {0.0f, 0.0f, sw, sw};
	const float ys[4] = {0.0f, sh, sh, 0.0f};
	const float us[4] = {cu - halfU, cu - halfU, cu + halfU, cu + halfU};
	const float vs[4] = {cv - halfV, cv + halfV, cv + halfV, cv - halfV};
	for (int i = 0; i < 4; ++i) {
		v[i].x = xs[i]; v[i].y = ys[i]; v[i].z = 0.0f; v[i].rhw = 1.0f;
		v[i].u = us[i]; v[i].v = vs[i];
		v[i].argb = 0xffffffff;
	}
	gos_SetRenderState(gos_State_Texture, mc2::textures::sourceId(assets[choice]));
	gos_SetRenderState(gos_State_Filter, gos_FilterBiLinear);
	gos_SetRenderState(gos_State_AlphaMode, gos_Alpha_OneZero);
	gos_SetRenderState(gos_State_ZCompare, 0);
	gos_SetRenderState(gos_State_ZWrite, 0);
	gos_DrawQuads(v, 4);
	return true;
}

// MENU-BACKDROP-4: layout A. The stock planet limb (mcl_sp.fit AnimObjects 13..20, 800x324 legacy units at y=276) is replaced by one static
// high-resolution still: a frame of the NASA Earth set (data/art/mcl_menu_planet_anim_NN.ktx2, BC7 with alpha (sky transparent, soft atmosphere
// rim), 1920x780). Owner 12-18: the flipbook flashed; a still, no drift, no frame loop. Only the one still is loaded; until it is in (or when the
// file is missing, e.g. a mod install without it) the stock limb shows.
constexpr int kPlanetStillFrame = 0;
constexpr long kPlanetLimbX = 0, kPlanetLimbY = 276, kPlanetLimbW = 800, kPlanetLimbH = 324;   // legacy 800x600 units

struct PlanetStill {
	DWORD asset = 0;
	uint64_t ui = 0;
	bool tried = false;
	bool ready() const { return ui != 0; }
};

PlanetStill& planetStill()
{
	static PlanetStill still;
	return still;
}

void planetStillPump()
{
	PlanetStill& ps = planetStill();
	if (!mc2::options::current().animatedMenuPlanet || ps.tried) return;
	ps.tried = true;
	char name[64];
	std::snprintf(name, sizeof(name), "data/art/mcl_menu_planet_anim_%02d.ktx2", kPlanetStillFrame);
	const DWORD asset = mc2::textures::load(name, gos_Texture_Alpha, gosHint_DontShrink | gosHint_MipmapFilter0);
	if (asset == 0 || asset == 0xffffffffu) {
		mc2::fmt::print_out("[MENU_PLANET] still {} missing: stock limb\n", name);
		return;
	}
	mc2::textures::pin(asset);
	ps.asset = asset;
	ps.ui = mc2::textures::uiId(asset);
	mc2::fmt::print_out("[MENU_PLANET] still {} loaded\n", name);
}

// Draws the still at the stock tile rectangle (canvas transform). False when it could not draw.
bool drawPlanetStill()
{
	PlanetStill& ps = planetStill();
	if (!mc2::options::current().animatedMenuPlanet || !ps.ready()) return false;
	float sx = 1.f, sy = 1.f, ox = 0.f, oy = 0.f;
	aObject::getCanvasTransform(sx, sy, ox, oy);
	GuiRuntime::DrawUiImage(ps.ui, ox + static_cast<float>(kPlanetLimbX) * sx, oy + static_cast<float>(kPlanetLimbY) * sy,
		static_cast<float>(kPlanetLimbW) * sx, static_cast<float>(kPlanetLimbH) * sy, 0.f, 0.f, 1.f, 1.f, 0xffffffffu);
	return true;
}

// MENU-FRAME-1 (owner 2026-12-08): the top row of frame tiles (mcl_sp.fit AnimObjects 21..24, y 0..37) overlaps the "MechCommander 2" title.
// Hidden for every menu style; the title stays and nothing else moves.
void hideTopFramePieces(LogisticsScreen& scene)
{
	constexpr long kFirst = 21, kLast = 24;
	for (long i = kFirst; i <= kLast && i < scene.animObjectsCount; ++i)
		scene.animObjects[i].showGUIWindow(false);
}
} // namespace

void MainMenu::renderPlanetBackground(LogisticsScreen& scene)
{
	hideTopFramePieces(scene);
	// New backdrop: drawn first, full screen, in the UI layer; it replaces only the starfield tiles (AnimObjects 0-11). The moon (12) and
	// the planet limb draw over it (layout A): the hi-res still once loaded, the eight stock tiles (13-20) until then.
	const bool newBackdrop = drawMenuBackdrop(menuBackdropChoice());
	const long animCount = scene.animObjectsCount;
	const long stars = std::min(kBackdropFirstBody, animCount);
	if (newBackdrop)
		for (long i = 0; i < stars; ++i)
			scene.animObjects[i].showGUIWindow(false);
	// The eight stock Planet tiles move together; the moon, stars and menu frame stay fixed. The still does not drift (owner 12-18).
	const double driftTime = gos_GetElapsedTime();
	const int driftX = static_cast<int>(std::lround(6.0 * std::sin(driftTime / 90.0)));
	const int driftY = static_cast<int>(std::lround(3.0 * std::sin(driftTime / 120.0)));
	bool loopDrawn = false;
	if (kPlanetStillEnabled && newBackdrop && scene.animObjectsCount > 20) {
		planetStillPump();
		if (planetStill().ready()) {
			// Draw order moon, limb, then the frame (AnimObjects 21+) from scene.render(); the moon and tiles are hidden there.
			aObject::beginGuiBridgeCanvas();
			scene.animObjects[kBackdropFirstBody].render();
			aObject::endGuiBridge();
			loopDrawn = drawPlanetStill();
			if (loopDrawn)
				for (long i = kBackdropFirstBody; i < kBackdropAnimObjects; ++i)
					scene.animObjects[i].showGUIWindow(false);
		}
	}
	if (!loopDrawn)
		for (long i = 13; i < std::min(kBackdropAnimObjects, animCount); ++i)
			scene.animObjects[i].move(driftX, driftY);
	scene.render();
	if (!loopDrawn)
		for (long i = 13; i < std::min(kBackdropAnimObjects, animCount); ++i)
			scene.animObjects[i].move(-driftX, -driftY);
	if (loopDrawn)
		for (long i = kBackdropFirstBody; i < kBackdropAnimObjects; ++i)
			scene.animObjects[i].showGUIWindow(true);
	if (newBackdrop)
		for (long i = 0; i < stars; ++i)
			scene.animObjects[i].showGUIWindow(true);
}
