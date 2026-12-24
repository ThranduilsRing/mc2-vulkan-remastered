// The MechWarrior 4 pilot display (option "Pilot display" = MechWarrior 4, or Automatic in a "MechWarrior 4" campaign_group mod).
// WHAT: the eleven parts of the original's screen, laid out by makeMw4HudLayout (code/pilot_hud_layout.h) and drawn with ImDrawList lines,
// shapes and the default font only: bright green on see-through dark green, enemies red, objectives blue, reloading yellow.
// WHY: the owner wants the pilot HUD to read like MechWarrior 4 (owner 12-24). No MW4 art, font, picture or sound enters the repo; every
// value shown is one the standard HUD (pilot_drive.cpp drawHud) already reads, handed over in a Mw4HudFrame.
// Left out because the game has none: the zoom window, the nav point list, the comms / message log, heat sink and coolant flush readouts,
// jump fuel as a quantity (the sim has no fuel: the bar shows ready / in flight / no jets) and groups 5-6 (the pilot has four groups).
#include "pilot_drive.h"
#include "pilot_hud_layout.h"
#include "pilot_targeting.h"
#include "pilot_weapon_groups.h"

#include "render_view.h"
#include "mover.h"
#include "mech.h"
#include "objmgr.h"
#include "team.h"
#include "objective.h"
#include "mc2fmt.h"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

extern float worldUnitsPerMeter;

namespace mc2::pilot {
namespace {

constexpr ImU32 kGreen = IM_COL32(90, 255, 120, 240);
constexpr ImU32 kGreenDim = IM_COL32(50, 170, 75, 210);
constexpr ImU32 kPanel = IM_COL32(0, 45, 12, 110);      // see-through dark green behind every panel
constexpr ImU32 kFrame = IM_COL32(70, 220, 100, 200);
constexpr ImU32 kRed = IM_COL32(255, 70, 55, 245);
constexpr ImU32 kYellow = IM_COL32(255, 210, 60, 240);
constexpr ImU32 kBlue = IM_COL32(90, 170, 255, 245);
constexpr ImU32 kShadow = IM_COL32(0, 0, 0, 170);
constexpr float kRad = 0.01745329252f;

struct Pen {
	ImDrawList* dl;
	float u, fs;
	ImVec2 org;
	void text(float x, float y, ImU32 c, std::string_view s, float size = 0.0f) const {
		if (s.empty()) return;
		const float z = size > 0.0f ? size : fs;
		dl->AddText(ImGui::GetFont(), z, ImVec2(x + 1, y + 1), kShadow, s.data(), s.data() + s.size());
		dl->AddText(ImGui::GetFont(), z, ImVec2(x, y), c, s.data(), s.data() + s.size());
	}
	float width(std::string_view s, float size = 0.0f) const { return ImGui::GetFont()->CalcTextSizeA(size > 0.0f ? size : fs, 1.0e6f, 0.0f, s.data(), s.data() + s.size()).x; }
	void textCentred(float cx, float y, ImU32 c, std::string_view s, float size = 0.0f) const { text(cx - width(s, size) * 0.5f, y, c, s, size); }
	// A panel rectangle of the layout, moved into the visible part of the window.
	HudRect at(const HudRect& r) const { return {org.x + r.x, org.y + r.y, r.w, r.h}; }
	void panel(const HudRect& r) const {
		dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), kPanel, 3.0f * u);
		dl->AddRect(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), kFrame, 3.0f * u, 0, 1.5f * u);
	}
};

ImU32 levelColour(DollLevel l) {
	switch (l) {
	case DollLevel::Full: return IM_COL32(70, 230, 100, 230);
	case DollLevel::Scratched: return IM_COL32(230, 230, 60, 230);
	case DollLevel::Damaged: return IM_COL32(250, 150, 40, 235);
	case DollLevel::Critical: return IM_COL32(240, 50, 40, 240);
	case DollLevel::Destroyed: default: return IM_COL32(40, 40, 40, 220);
	}
}

float frac(float cur, float mx) { return mx > 0.0f ? std::clamp(cur / mx, 0.0f, 1.0f) : 0.0f; }

std::string_view mechName(const BattleMech* m) {
	BattleMech* bm = const_cast<BattleMech*>(m);
	return bm && bm->getIfaceName() ? std::string_view(bm->getIfaceName()) : std::string_view("MECH");
}

// Paper doll by location (head, torsos, arms, legs), each cell coloured by its armour and structure, the standard doll's classification.
// Location rectangles in 0..1 of the doll's box: front view, the rear torsos are drawn as the bars beside it.
struct DollCell { int armor, body; float x, y, w, h; };
constexpr DollCell kDoll[] = {
	{MECH_ARMOR_LOCATION_HEAD, MECH_BODY_LOCATION_HEAD, 0.40f, 0.00f, 0.20f, 0.14f},
	{MECH_ARMOR_LOCATION_CTORSO, MECH_BODY_LOCATION_CTORSO, 0.36f, 0.16f, 0.28f, 0.38f},
	{MECH_ARMOR_LOCATION_LTORSO, MECH_BODY_LOCATION_LTORSO, 0.16f, 0.18f, 0.19f, 0.32f},
	{MECH_ARMOR_LOCATION_RTORSO, MECH_BODY_LOCATION_RTORSO, 0.65f, 0.18f, 0.19f, 0.32f},
	{MECH_ARMOR_LOCATION_LARM, MECH_BODY_LOCATION_LARM, 0.00f, 0.20f, 0.15f, 0.40f},
	{MECH_ARMOR_LOCATION_RARM, MECH_BODY_LOCATION_RARM, 0.85f, 0.20f, 0.15f, 0.40f},
	{MECH_ARMOR_LOCATION_LLEG, MECH_BODY_LOCATION_LLEG, 0.22f, 0.56f, 0.22f, 0.44f},
	{MECH_ARMOR_LOCATION_RLEG, MECH_BODY_LOCATION_RLEG, 0.56f, 0.56f, 0.22f, 0.44f},
};

void drawDoll(const Pen& p, const HudRect& r, const BattleMech* m) {
	for (const DollCell& c : kDoll) {
		const DollLevel l = dollLevel(m->armor[c.armor].curArmor, static_cast<float>(m->armor[c.armor].maxArmor),
			m->body[c.body].curInternalStructure, static_cast<float>(m->body[c.body].maxInternalStructure));
		const ImVec2 a(r.x + c.x * r.w, r.y + c.y * r.h), b(r.x + (c.x + c.w) * r.w, r.y + (c.y + c.h) * r.h);
		p.dl->AddRectFilled(a, b, levelColour(l), 2.0f * p.u);
		p.dl->AddRect(a, b, IM_COL32(0, 0, 0, 200), 2.0f * p.u, 0, 1.0f * p.u);
	}
}

// ---- top centre: heading strip, numbers every 10 degrees over +-45, the own heading boxed, enemy and objective marks under it ----
void drawHeading(const Pen& p, const HudRect& r, const Mw4HudFrame& f, const glm::vec2* objective) {
	const float u = p.u, span = 45.0f;
	p.panel(r);
	const float hdg = std::atan2(f.headingX, f.headingY) / kRad;   // degrees clockwise from north
	const float base = r.y + r.h - 4.0f * u;
	for (int ang = 0; ang < 360; ang += 5) {
		float rel = static_cast<float>(ang) - hdg, fx = 0.0f;
		while (rel > 180.0f) rel -= 360.0f;
		while (rel < -180.0f) rel += 360.0f;
		if (!compassX(rel, span, fx)) continue;
		const float x = r.x + fx * r.w;
		const bool ten = ang % 10 == 0;
		p.dl->AddLine(ImVec2(x, base), ImVec2(x, base - (ten ? 10.0f : 5.0f) * u), kGreen, 1.5f * u);
		if (ten && std::fabs(rel) > 6.0f) {
			char b[8];
			mc2::fmt::to_buf(b, "{}", ang);
			p.textCentred(x, r.y + 6.0f * u, kGreenDim, b, p.fs * 0.9f);
		}
	}
	{   // own heading, boxed in the centre
		char b[8];
		int h = static_cast<int>(std::lround(hdg)) % 360;
		if (h < 0) h += 360;
		mc2::fmt::to_buf(b, "{:03}", h);
		const float tw = p.width(b, p.fs * 1.1f), cx = r.x + r.w * 0.5f;
		p.dl->AddRectFilled(ImVec2(cx - tw * 0.5f - 6.0f * u, r.y + 2.0f * u), ImVec2(cx + tw * 0.5f + 6.0f * u, r.y + 4.0f * u + p.fs * 1.1f), IM_COL32(0, 30, 8, 220));
		p.dl->AddRect(ImVec2(cx - tw * 0.5f - 6.0f * u, r.y + 2.0f * u), ImVec2(cx + tw * 0.5f + 6.0f * u, r.y + 4.0f * u + p.fs * 1.1f), kGreen, 0.0f, 0, 1.5f * u);
		p.textCentred(cx, r.y + 3.0f * u, kGreen, b, p.fs * 1.1f);
		p.dl->AddTriangleFilled(ImVec2(cx - 5.0f * u, base + 4.0f * u), ImVec2(cx + 5.0f * u, base + 4.0f * u), ImVec2(cx, base - 4.0f * u), kGreen);
	}
	const glm::vec3 mp = f.mech->getPosition();
	for (long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i) {   // object manager order: deterministic, read only
		MoverPtr o = ObjectManager->getMover(i);
		if (!o || o == f.mech || o->isDestroyed() || !o->isEnemy(f.mech->getTeam()) || !o->contactView.blip) continue;
		float fx = 0.0f;
		if (!compassX(relBearingDeg(o->getPosition().x - mp.x, o->getPosition().y - mp.y, f.headingX, f.headingY), span, fx)) continue;
		const float x = r.x + fx * r.w, s = (o == f.lock ? 6.0f : 4.0f) * u;
		p.dl->AddTriangleFilled(ImVec2(x - s, base - 12.0f * u - s), ImVec2(x + s, base - 12.0f * u - s), ImVec2(x, base - 12.0f * u + s * 0.5f), kRed);
	}
	if (objective) {
		float fx = 0.0f;
		if (compassX(relBearingDeg(objective->x - mp.x, objective->y - mp.y, f.headingX, f.headingY), span, fx)) {
			const float x = r.x + fx * r.w, s = 5.0f * u;
			p.dl->AddQuadFilled(ImVec2(x, base - 12.0f * u - s), ImVec2(x + s, base - 12.0f * u), ImVec2(x, base - 12.0f * u + s), ImVec2(x - s, base - 12.0f * u), kBlue);
		}
	}
}

// The current objective marker: the first shown, unresolved primary objective of the player's team (else the first secondary), list order.
struct ObjectiveMark { glm::vec2 pos{0.0f}; std::string name; };
std::optional<ObjectiveMark> currentObjective() {
	if (!Team::home) return std::nullopt;
	CObjective* pick = nullptr;
	for (CObjective* o : Team::home->objectives) {
		if (!o || o->IsResolved() || !o->IsActive() || !o->DisplayMarker() || o->IsHiddenTrigger()) continue;
		if (!pick || (o->Priority() == 1 && pick->Priority() != 1)) pick = o;
		if (pick->Priority() == 1) break;
	}
	if (!pick) return std::nullopt;
	ObjectiveMark m;
	m.pos = {pick->MarkerX(), pick->MarkerY()};
	m.name = pick->MarkerText() && *pick->MarkerText() ? std::string(pick->MarkerText()) : pick->LocalizedDescription();
	m.name = m.name.substr(0, 28);
	if (m.name.empty()) m.name = "NAV";
	return m;
}

// ---- under the strip: an arrow turned toward the objective marker, its name and distance ----
void drawObjective(const Pen& p, const HudRect& r, const Mw4HudFrame& f, const glm::vec2& pos, std::string_view name) {
	const float u = p.u;
	const glm::vec3 mp = f.mech->getPosition();
	const float bear = relBearingDeg(pos.x - mp.x, pos.y - mp.y, f.headingX, f.headingY) * kRad;
	const float meters = glm::length(glm::vec2(pos.x - mp.x, pos.y - mp.y)) / worldUnitsPerMeter;
	const ImVec2 c(r.x + 14.0f * u, r.y + r.h * 0.5f);
	const float s = 10.0f * u, sn = std::sin(bear), cs = std::cos(bear);
	auto rot = [&](float x, float y) { return ImVec2(c.x + x * cs - y * sn, c.y + x * sn + y * cs); };   // y up on screen is -y
	p.dl->AddTriangleFilled(rot(0.0f, -s), rot(s * 0.7f, s * 0.8f), rot(-s * 0.7f, s * 0.8f), kBlue);
	char b[64];
	mc2::fmt::to_buf(b, "{}  {:.0f} m", name, meters);
	p.text(r.x + 32.0f * u, r.y + (r.h - p.fs) * 0.5f, kBlue, b);
}

// ---- top left: the lance, one line per mech: pilot and mech, the possessed one marked, coloured by health ----
void drawLance(const Pen& p, const HudRect& r, const Mw4HudFrame& f) {
	const float u = p.u, rowH = p.fs + 5.0f * u;
	p.panel(r);
	p.text(r.x + 8.0f * u, r.y + 4.0f * u, kGreenDim, "LANCE");
	int row = 0;
	for (int i = 0; i < ObjectManager->numMechs && row < 6; ++i) {
		BattleMech* m = ObjectManager->getMech(i);
		if (!m || !Team::home || m->getTeamId() != Team::home->getId()) continue;
		const float y = r.y + 6.0f * u + rowH * static_cast<float>(row + 1);
		if (y + rowH > r.y + r.h) break;
		float cur = 0.0f, mx = 0.0f;
		for (int a = 0; a < NUM_MECH_ARMOR_LOCATIONS; ++a) { cur += m->armor[a].curArmor; mx += static_cast<float>(m->armor[a].maxArmor); }
		for (int b = 0; b < NUM_BODY_LOCATIONS; ++b) { cur += m->body[b].curInternalStructure; mx += static_cast<float>(m->body[b].maxInternalStructure); }
		const float hf = frac(cur, mx);
		MechWarriorPtr pl = m->getPilot();
		const bool gone = m->isDestroyed() || (pl && pl->hasEjected());
		const ImU32 c = gone ? IM_COL32(120, 80, 70, 220) : hf > 0.6f ? kGreen : hf > 0.3f ? kYellow : kRed;
		char b[64];
		mc2::fmt::to_buf(b, "{}{:.12}", m == f.mech ? "> " : "  ", pl && pl->getName() ? pl->getName() : "");
		p.text(r.x + 8.0f * u, y, c, b);
		mc2::fmt::to_buf(b, "{:.12}", m->getVariantName() ? m->getVariantName() : "MECH");
		p.text(r.x + 160.0f * u, y, c, gone ? std::string_view("DESTROYED") : std::string_view(b));
		++row;
	}
}

// ---- top right: the weapon table: group cells 1-4, ready light, weapon, ammunition; the firing group lit, a reloading weapon yellow with a filling bar ----
void drawWeapons(const Pen& p, const HudRect& r, const Mw4HudFrame& f) {
	const float u = p.u;
	p.panel(r);
	const GroupSet& gs = *f.groups;
	const int n = gs.n;
	const float hdrH = p.fs + 8.0f * u;
	const float rowH = n > 0 ? std::min(p.fs + 8.0f * u, (r.h - hdrH - 6.0f * u) / static_cast<float>(n)) : p.fs + 8.0f * u;
	const float cellW = 16.0f * u, gx = r.x + 8.0f * u, lx = gx + kNumGroups * cellW + 8.0f * u, nx = lx + 18.0f * u, ax = r.x + r.w - 46.0f * u;
	for (int q = 0; q < kNumGroups; ++q) {
		char d[2] = {static_cast<char>('1' + q), 0};
		const bool fire = (f.firing & (1u << q)) != 0;
		p.textCentred(gx + cellW * (static_cast<float>(q) + 0.5f), r.y + 4.0f * u, fire ? kYellow : kGreenDim, d);
	}
	p.text(nx, r.y + 4.0f * u, kGreenDim, "WEAPON");
	p.text(ax, r.y + 4.0f * u, kGreenDim, "AMMO");
	p.dl->AddLine(ImVec2(r.x + 4.0f * u, r.y + hdrH), ImVec2(r.x + r.w - 4.0f * u, r.y + hdrH), kGreenDim, 1.0f * u);
	const float now = mc2::render_view::clock().scenarioTime;
	for (int i = 0; i < n; ++i) {
		const long w = f.mech->numOther + i;
		const float y = r.y + hdrH + 3.0f * u + rowH * static_cast<float>(i);
		const auto& inv = f.mech->inventory[w];
		MasterComponent& mc = MasterComponent::masterList[inv.masterID];
		const bool dead = inv.disabled || !inv.health;
		const float rt = mc.getWeaponRecycleTime() > 0.0f ? mc.getWeaponRecycleTime() : 1.0f;
		const float left = inv.readyTime - now;
		const float ready = dead ? 0.0f : left <= 0.0f ? 1.0f : std::clamp(1.0f - left / rt, 0.0f, 1.0f);
		bool firing = false;
		for (int q = 0; q < kNumGroups; ++q) {
			const bool in = (gs.mask[i] & (1u << q)) != 0, fire = in && (f.firing & (1u << q)) != 0;
			firing |= fire;
			const ImVec2 a(gx + cellW * static_cast<float>(q) + 2.0f * u, y + 2.0f * u), b(gx + cellW * static_cast<float>(q + 1) - 2.0f * u, y + rowH - 3.0f * u);
			if (in) p.dl->AddRectFilled(a, b, fire ? kYellow : kGreen);
			else p.dl->AddRect(a, b, kGreenDim, 0.0f, 0, 1.0f * u);
		}
		if (i == gs.highlight) p.dl->AddRect(ImVec2(r.x + 4.0f * u, y), ImVec2(r.x + r.w - 4.0f * u, y + rowH - 1.0f * u), kGreenDim, 0.0f, 0, 1.0f * u);
		const ImU32 light = dead ? kRed : ready >= 1.0f ? kGreen : kYellow;
		p.dl->AddCircleFilled(ImVec2(lx + 6.0f * u, y + rowH * 0.5f), 4.5f * u, light, 12);
		const ImU32 tc = dead ? kRed : ready >= 1.0f ? (firing ? IM_COL32(220, 255, 220, 255) : kGreen) : kYellow;
		char nm[24];
		mc2::fmt::to_buf(nm, "{:.16}", mc.getName() ? mc.getName() : "");
		const float ty = y + (rowH - p.fs) * 0.5f - 1.0f * u;
		p.text(nx, ty, tc, nm);
		if (dead) p.dl->AddLine(ImVec2(nx - 2.0f * u, ty + p.fs * 0.55f), ImVec2(nx + p.width(nm) + 2.0f * u, ty + p.fs * 0.55f), kRed, 1.5f * u);   // struck out
		else if (ready < 1.0f) {   // reloading: a bar filling under the name
			const float bw = ax - nx - 10.0f * u;
			p.dl->AddRectFilled(ImVec2(nx, y + rowH - 4.0f * u), ImVec2(nx + bw, y + rowH - 2.0f * u), IM_COL32(0, 0, 0, 150));
			p.dl->AddRectFilled(ImVec2(nx, y + rowH - 4.0f * u), ImVec2(nx + bw * ready, y + rowH - 2.0f * u), kYellow);
		}
		const long shots = f.mech->getWeaponShots(w);
		char am[16];
		if (shots >= 0 && shots < 9999) mc2::fmt::to_buf(am, "{}", shots); else mc2::fmt::to_buf(am, "--");
		p.text(ax, ty, tc, am);
	}
	if (gs.chain) {
		char ch[32];
		mc2::fmt::to_buf(ch, "CHAIN {}{}{}{}", (gs.chain & 1) ? "1" : "", (gs.chain & 2) ? "2" : "", (gs.chain & 4) ? "3" : "", (gs.chain & 8) ? "4" : "");
		p.text(r.x + 8.0f * u, r.y + r.h + 2.0f * u, kGreenDim, ch, p.fs * 0.85f);
	}
}

// ---- bottom centre: round radar, heading up, range rings with numbers, the view cone; enemies red, friends green, objectives blue ----
void drawRadar(const Pen& p, const HudRect& r, const Mw4HudFrame& f, const glm::vec2* objective) {
	const float u = p.u;
	const ImVec2 c(r.x + r.w * 0.5f, r.y + r.h * 0.5f);
	const float R = r.w * 0.5f - 6.0f * u;
	p.dl->AddCircleFilled(c, R + 5.0f * u, kPanel, 64);
	p.dl->AddCircle(c, R + 5.0f * u, kFrame, 64, 3.0f * u);   // the frame
	p.dl->AddCircle(c, R, kGreenDim, 64, 1.0f * u);
	for (int k = 1; k <= 2; ++k) p.dl->AddCircle(c, R * static_cast<float>(k) / 3.0f, kGreenDim, 48, 1.0f * u);
	for (int k = 1; k <= 3; ++k) {
		char b[12];
		mc2::fmt::to_buf(b, "{:.0f}", f.radarMeters * static_cast<float>(k) / 3.0f);
		p.text(c.x + 3.0f * u, c.y - R * static_cast<float>(k) / 3.0f + 1.0f * u, kGreenDim, b, p.fs * 0.75f);
	}
	{   // view cone: the torso faces up, the cone is the aim arc; a short line marks the legs' heading
		const float half = 35.0f * kRad;
		p.dl->AddLine(c, ImVec2(c.x - std::sin(half) * R, c.y - std::cos(half) * R), kGreen, 1.5f * u);
		p.dl->AddLine(c, ImVec2(c.x + std::sin(half) * R, c.y - std::cos(half) * R), kGreen, 1.5f * u);
		const float legs = f.torsoDeg * kRad;
		p.dl->AddLine(c, ImVec2(c.x + std::sin(legs) * R * 0.25f, c.y - std::cos(legs) * R * 0.25f), kBlue, 2.0f * u);
	}
	const float range = f.radarMeters * worldUnitsPerMeter;
	const glm::vec3 mp = f.mech->getPosition();
	auto place = [&](float wx, float wy) -> std::optional<ImVec2> {   // heading up: forward is up, right is right; none outside the rim
		const float dx = wx - mp.x, dy = wy - mp.y;
		const float fwd = f.headingX * dx + f.headingY * dy, right = f.headingY * dx - f.headingX * dy;
		const float sx = right / range * R, sy = -fwd / range * R;
		if (sx * sx + sy * sy > R * R) return std::nullopt;
		return ImVec2(c.x + sx, c.y + sy);
	};
	for (long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i) {   // object manager order: deterministic, read only
		MoverPtr o = ObjectManager->getMover(i);
		if (!o || o == f.mech || o->isDestroyed()) continue;
		const bool foe = o->isEnemy(f.mech->getTeam());
		if (foe && !o->contactView.blip) continue;   // an undetected enemy has no blip
		const std::optional<ImVec2> at = place(o->getPosition().x, o->getPosition().y);
		if (!at) continue;
		const ImVec2 s = *at;
		const float z = (o == f.lock ? 5.0f : 3.5f) * u;
		p.dl->AddRectFilled(ImVec2(s.x - z, s.y - z), ImVec2(s.x + z, s.y + z), foe ? kRed : kGreen);
		if (o == f.lock) p.dl->AddRect(ImVec2(s.x - z - 3.0f * u, s.y - z - 3.0f * u), ImVec2(s.x + z + 3.0f * u, s.y + z + 3.0f * u), kRed, 0.0f, 0, 1.5f * u);
	}
	if (Team::home)
		for (CObjective* o : Team::home->objectives) {
			if (!o || o->IsResolved() || !o->IsActive() || !o->DisplayMarker() || o->IsHiddenTrigger()) continue;
			const std::optional<ImVec2> at = place(o->MarkerX(), o->MarkerY());
			if (!at) continue;
			const ImVec2 s = *at;
			const float z = 5.0f * u;
			p.dl->AddQuadFilled(ImVec2(s.x, s.y - z), ImVec2(s.x + z, s.y), ImVec2(s.x, s.y + z), ImVec2(s.x - z, s.y), kBlue);
		}
	if (objective) {   // the current objective outside the range: a blue tick on the rim
		if (!place(objective->x, objective->y)) {
			const float b = relBearingDeg(objective->x - mp.x, objective->y - mp.y, f.headingX, f.headingY) * kRad;
			p.dl->AddCircleFilled(ImVec2(c.x + std::sin(b) * R, c.y - std::cos(b) * R), 4.0f * u, kBlue, 10);
		}
	}
	p.dl->AddTriangleFilled(ImVec2(c.x - 5.0f * u, c.y + 5.0f * u), ImVec2(c.x + 5.0f * u, c.y + 5.0f * u), ImVec2(c.x, c.y - 6.0f * u), kGreen);   // own mech
}

// ---- left of the radar: heat, a number in a box; the jump jet bar under it ----
void drawHeat(const Pen& p, const HudRect& r, const Mw4HudFrame& f) {
	const float u = p.u;
	const ImU32 c = f.shutdown || f.heatFrac > 0.8f ? kRed : f.heatFrac > 0.5f ? kYellow : kGreen;
	p.panel(r);
	p.textCentred(r.x + r.w * 0.5f, r.y + 3.0f * u, kGreenDim, f.shutdown ? "SHUTDN" : "HEAT", p.fs * 0.85f);
	char b[8];
	mc2::fmt::to_buf(b, "{:.0f}", std::clamp(f.heatFrac, 0.0f, 9.99f) * 100.0f);
	const float big = p.fs * 1.5f;
	const ImVec2 a(r.x + 8.0f * u, r.y + p.fs + 6.0f * u), e(r.x + r.w - 8.0f * u, r.y + r.h - 4.0f * u);
	p.dl->AddRect(a, e, c, 0.0f, 0, 2.0f * u);
	p.textCentred(r.x + r.w * 0.5f, a.y + (e.y - a.y - big) * 0.5f, c, b, big);
}

void drawJump(const Pen& p, const HudRect& r, const Mw4HudFrame& f) {
	const float u = p.u;
	p.panel(r);
	p.textCentred(r.x + r.w * 0.5f, r.y + 3.0f * u, kGreenDim, "JUMP", p.fs * 0.85f);
	// The sim has no fuel: a ready jet shows a full bar, a jump in flight an empty one, a mech without jets no bar.
	const float fill = !f.jets ? 0.0f : f.inAir ? 0.0f : 1.0f;
	const float bx0 = r.x + r.w * 0.5f - 12.0f * u, bx1 = r.x + r.w * 0.5f + 12.0f * u, by0 = r.y + p.fs + 8.0f * u, by1 = r.y + r.h - 8.0f * u;
	p.dl->AddRect(ImVec2(bx0, by0), ImVec2(bx1, by1), f.jets ? kGreen : kGreenDim, 0.0f, 0, 1.5f * u);
	if (fill > 0.0f) p.dl->AddRectFilled(ImVec2(bx0 + 3.0f * u, by1 - (by1 - by0 - 6.0f * u) * fill - 3.0f * u), ImVec2(bx1 - 3.0f * u, by1 - 3.0f * u), kGreen);
	if (!f.jets) p.textCentred(r.x + r.w * 0.5f, (by0 + by1) * 0.5f - p.fs * 0.5f, kGreenDim, "--");
	else if (f.inAir) p.textCentred(r.x + r.w * 0.5f, (by0 + by1) * 0.5f - p.fs * 0.5f, kYellow, "AIR", p.fs * 0.85f);
}

// ---- right of the radar: the throttle bar (the reverse part below the zero mark), the speed in km/h, the target speed tick ----
void drawThrottle(const Pen& p, const HudRect& r, const Mw4HudFrame& f) {
	const float u = p.u;
	p.panel(r);
	p.textCentred(r.x + r.w * 0.5f, r.y + 3.0f * u, kGreenDim, "THR", p.fs * 0.85f);
	const float bx0 = r.x + r.w * 0.5f - 12.0f * u, bx1 = r.x + r.w * 0.5f + 12.0f * u, by0 = r.y + p.fs + 8.0f * u, by1 = r.y + r.h - 2.0f * p.fs - 10.0f * u;
	const float zero = by1 - (by1 - by0) * 0.25f;   // a quarter of the bar is reverse
	p.dl->AddRect(ImVec2(bx0, by0), ImVec2(bx1, by1), kGreen, 0.0f, 0, 1.5f * u);
	p.dl->AddLine(ImVec2(bx0 - 5.0f * u, zero), ImVec2(bx1 + 5.0f * u, zero), kGreen, 1.5f * u);
	const float t = std::clamp(f.throttle, -1.0f, 1.0f);
	const float y = t >= 0.0f ? zero - (zero - by0) * t : zero + (by1 - zero) * -t;
	p.dl->AddRectFilled(ImVec2(bx0 + 3.0f * u, std::min(y, zero)), ImVec2(bx1 - 3.0f * u, std::max(y, zero)), t < 0.0f ? kYellow : kGreen);
	if (f.maxKph > 0.0f) {
		const float ty = zero - (zero - by0) * std::clamp(f.targetKph / f.maxKph, 0.0f, 1.0f);
		p.dl->AddTriangleFilled(ImVec2(bx1 + 2.0f * u, ty), ImVec2(bx1 + 9.0f * u, ty - 5.0f * u), ImVec2(bx1 + 9.0f * u, ty + 5.0f * u), kGreen);
	}
	char b[16];
	mc2::fmt::to_buf(b, "{:.0f}", f.speedKph);
	p.textCentred(r.x + r.w * 0.5f, by1 + 4.0f * u, f.blocked ? kRed : kGreen, b, p.fs * 1.1f);
	p.textCentred(r.x + r.w * 0.5f, by1 + 6.0f * u + p.fs * 1.1f, kGreenDim, f.blocked ? "BLOCKED" : "KM/H", p.fs * 0.8f);
}

// ---- bottom left: the target box: distance, name, a doll coloured by damage, its weapons (destroyed ones struck out) ----
void drawTarget(const Pen& p, const HudRect& r, const Mw4HudFrame& f) {
	const float u = p.u;
	p.panel(r);
	GameObject* t = f.lock ? f.lock : f.aimTarget;
	if (!t) { p.text(r.x + 8.0f * u, r.y + 6.0f * u, kGreenDim, "NO TARGET"); return; }
	char b[64];
	mc2::fmt::to_buf(b, "{:.0f} m", f.lock ? f.lockMeters : f.aimMeters);
	p.text(r.x + 8.0f * u, r.y + 4.0f * u, f.lock ? kRed : kYellow, b);
	BattleMech* bm = dynamic_cast<BattleMech*>(t);
	if (bm) mc2::fmt::to_buf(b, "{:.22}", mechName(bm));
	else mc2::fmt::to_buf(b, "{:.22}", t->getName() ? t->getName() : "TARGET");
	p.text(r.x + 8.0f * u, r.y + 6.0f * u + p.fs, kGreen, b);
	if (!bm) return;
	const float top = r.y + 2.0f * p.fs + 16.0f * u;
	drawDoll(p, {r.x + 10.0f * u, top, 120.0f * u, r.h - (top - r.y) - 10.0f * u}, bm);
	const float wx = r.x + 145.0f * u, rowH = p.fs * 0.85f + 3.0f * u;
	int row = 0;
	for (long w = bm->numOther, end = bm->numOther + bm->numWeapons; w < end; ++w) {
		const float y = top + rowH * static_cast<float>(row);
		if (y + rowH > r.y + r.h - 4.0f * u) break;
		const auto& inv = bm->inventory[w];
		MasterComponent& mc = MasterComponent::masterList[inv.masterID];
		const bool dead = inv.disabled || !inv.health;
		char nm[24];
		mc2::fmt::to_buf(nm, "{:.16}", mc.getName() ? mc.getName() : "");
		p.text(wx, y, dead ? IM_COL32(150, 90, 80, 220) : kGreen, nm, p.fs * 0.85f);
		if (dead) p.dl->AddLine(ImVec2(wx - 2.0f * u, y + p.fs * 0.47f), ImVec2(wx + p.width(nm, p.fs * 0.85f) + 2.0f * u, y + p.fs * 0.47f), kRed, 1.5f * u);
		++row;
	}
}

// ---- bottom right: the own mech by parts: a doll, and per location the front armour bar and (torsos) the rear one ----
void drawOwn(const Pen& p, const HudRect& r, const Mw4HudFrame& f) {
	const float u = p.u;
	const BattleMech* m = f.mech;
	p.panel(r);
	char b[48];
	mc2::fmt::to_buf(b, "{:.22}", mechName(m));
	p.text(r.x + 8.0f * u, r.y + 4.0f * u, kGreen, b);
	const float top = r.y + p.fs + 12.0f * u;
	drawDoll(p, {r.x + 10.0f * u, top, 110.0f * u, r.h - (top - r.y) - 10.0f * u}, m);
	struct Part { std::string_view tag; int front, rear, body; };
	constexpr Part kParts[] = {
		{"HD", MECH_ARMOR_LOCATION_HEAD, -1, MECH_BODY_LOCATION_HEAD},
		{"CT", MECH_ARMOR_LOCATION_CTORSO, MECH_ARMOR_LOCATION_RCTORSO, MECH_BODY_LOCATION_CTORSO},
		{"LT", MECH_ARMOR_LOCATION_LTORSO, MECH_ARMOR_LOCATION_RLTORSO, MECH_BODY_LOCATION_LTORSO},
		{"RT", MECH_ARMOR_LOCATION_RTORSO, MECH_ARMOR_LOCATION_RRTORSO, MECH_BODY_LOCATION_RTORSO},
		{"LA", MECH_ARMOR_LOCATION_LARM, -1, MECH_BODY_LOCATION_LARM},
		{"RA", MECH_ARMOR_LOCATION_RARM, -1, MECH_BODY_LOCATION_RARM},
		{"LL", MECH_ARMOR_LOCATION_LLEG, -1, MECH_BODY_LOCATION_LLEG},
		{"RL", MECH_ARMOR_LOCATION_RLEG, -1, MECH_BODY_LOCATION_RLEG},
	};
	const float px = r.x + 132.0f * u, bx = px + 26.0f * u, bw = (r.x + r.w - 10.0f * u - bx - 6.0f * u) * 0.5f;
	const float rowH = (r.y + r.h - 8.0f * u - top) / 8.0f;
	p.text(bx, top - p.fs - 2.0f * u, kGreenDim, "FRONT", p.fs * 0.75f);
	p.text(bx + bw + 6.0f * u, top - p.fs - 2.0f * u, kGreenDim, "REAR", p.fs * 0.75f);
	int row = 0;
	for (const Part& pt : kParts) {
		const float y = top + rowH * static_cast<float>(row++);
		const bool gone = m->body[pt.body].maxInternalStructure > 0 && m->body[pt.body].curInternalStructure <= 0.0f;
		p.text(px, y + (rowH - p.fs * 0.8f) * 0.5f, gone ? kRed : kGreen, pt.tag, p.fs * 0.8f);
		auto bar = [&](float x, int loc) {
			const float fr = frac(m->armor[loc].curArmor, static_cast<float>(m->armor[loc].maxArmor));
			const ImU32 c = fr > 0.6f ? kGreen : fr > 0.3f ? kYellow : kRed;
			p.dl->AddRect(ImVec2(x, y + 2.0f * u), ImVec2(x + bw, y + rowH - 2.0f * u), kGreenDim, 0.0f, 0, 1.0f * u);
			p.dl->AddRectFilled(ImVec2(x + 1.0f * u, y + 3.0f * u), ImVec2(x + 1.0f * u + (bw - 2.0f * u) * fr, y + rowH - 3.0f * u), c);
		};
		bar(bx, pt.front);
		if (pt.rear >= 0) bar(bx + bw + 6.0f * u, pt.rear);
	}
}

// ---- centre: the reticle at the aim point: torso twist marks under it, tilt marks beside it, the range above; red corners and the name at the lock ----
void drawReticle(const Pen& p, const HudRect& nominal, const Mw4HudFrame& f) {
	const float u = p.u;
	const ImVec2 c(f.retX, f.retY);
	const ImU32 col = f.aimBears ? kGreen : kRed;
	const float g = 6.0f * u, a = 16.0f * u;
	p.dl->AddLine(ImVec2(c.x - g - a, c.y), ImVec2(c.x - g, c.y), col, 2.0f * u);
	p.dl->AddLine(ImVec2(c.x + g, c.y), ImVec2(c.x + g + a, c.y), col, 2.0f * u);
	p.dl->AddLine(ImVec2(c.x, c.y - g - a), ImVec2(c.x, c.y - g), col, 2.0f * u);
	p.dl->AddLine(ImVec2(c.x, c.y + g), ImVec2(c.x, c.y + g + a), col, 2.0f * u);
	p.dl->AddCircleFilled(c, 1.8f * u, col, 8);
	if (f.missileLock) p.dl->AddCircle(c, g + a + 6.0f * u, kRed, 32, 2.5f * u);
	else if (f.lockDwell > 0.0f) {
		p.dl->PathArcTo(c, g + a + 6.0f * u, -1.5707963f, -1.5707963f + 6.2831853f * std::clamp(f.lockDwell, 0.0f, 1.0f), 32);
		p.dl->PathStroke(kYellow, 0, 2.5f * u);
	}
	// The twist and tilt scales sit at the nominal reticle box (screen centre), so they never wander with the aim.
	const HudRect& n = nominal;
	const float ncx = n.x + n.w * 0.5f, ncy = n.y + n.h * 0.5f;
	{   // torso twist: a scale under the box, the marker at twist / limit
		const float sy = n.y + n.h - 10.0f * u, half = n.w * 0.4f;
		p.dl->AddLine(ImVec2(ncx - half, sy), ImVec2(ncx + half, sy), kGreenDim, 1.5f * u);
		for (int k = -2; k <= 2; ++k) p.dl->AddLine(ImVec2(ncx + half * static_cast<float>(k) * 0.5f, sy - 4.0f * u), ImVec2(ncx + half * static_cast<float>(k) * 0.5f, sy + 4.0f * u), kGreenDim, 1.0f * u);
		const float t = f.torsoLimitDeg > 1.0f ? std::clamp(f.torsoDeg / f.torsoLimitDeg, -1.0f, 1.0f) : 0.0f;
		const float mx = ncx - t * half;   // twist left = marker left (the standard dial's needle sign)
		p.dl->AddTriangleFilled(ImVec2(mx - 5.0f * u, sy + 9.0f * u), ImVec2(mx + 5.0f * u, sy + 9.0f * u), ImVec2(mx, sy + 1.0f * u), std::fabs(t) >= 0.98f ? kYellow : kGreen);
	}
	{   // tilt: a scale right of the box, the marker at the aim pitch
		const float sx = n.x + n.w - 10.0f * u, half = n.h * 0.4f;
		p.dl->AddLine(ImVec2(sx, ncy - half), ImVec2(sx, ncy + half), kGreenDim, 1.5f * u);
		for (int k = -2; k <= 2; ++k) p.dl->AddLine(ImVec2(sx - 4.0f * u, ncy + half * static_cast<float>(k) * 0.5f), ImVec2(sx + 4.0f * u, ncy + half * static_cast<float>(k) * 0.5f), kGreenDim, 1.0f * u);
		const float t = f.pitchDeg >= 0.0f ? (f.pitchUpDeg > 0.0f ? f.pitchDeg / f.pitchUpDeg : 0.0f) : (f.pitchDownDeg > 0.0f ? f.pitchDeg / f.pitchDownDeg : 0.0f);
		const float my = ncy - std::clamp(t, -1.0f, 1.0f) * half;
		p.dl->AddTriangleFilled(ImVec2(sx + 9.0f * u, my - 5.0f * u), ImVec2(sx + 9.0f * u, my + 5.0f * u), ImVec2(sx + 1.0f * u, my), kGreen);
	}
	if (f.aimValid || f.lock) {   // range above the reticle
		char b[16];
		mc2::fmt::to_buf(b, "{:.0f}", f.lock && !f.aimTarget ? f.lockMeters : f.aimMeters);
		p.textCentred(c.x, c.y - g - a - p.fs - 4.0f * u, col, b);
	}
	if (!f.aimBears) p.textCentred(c.x, c.y + g + a + 4.0f * u, kRed, f.shutdown ? "SHUTDOWN" : "CANNOT BEAR");
	else if (f.noLock) p.textCentred(c.x, c.y + g + a + 4.0f * u, kYellow, "NO LOCK");
	if (f.lock && f.lockOnScreen) {
		const float k = std::max(8.0f * u, (f.lockX1 - f.lockX0) * 0.25f);
		auto corner = [&](float x, float y, float dx, float dy) {
			p.dl->AddLine(ImVec2(x, y), ImVec2(x + dx * k, y), kRed, 2.0f * u);
			p.dl->AddLine(ImVec2(x, y), ImVec2(x, y + dy * k), kRed, 2.0f * u);
		};
		corner(f.lockX0, f.lockY0, 1, 1); corner(f.lockX1, f.lockY0, -1, 1); corner(f.lockX0, f.lockY1, 1, -1); corner(f.lockX1, f.lockY1, -1, -1);
		BattleMech* bm = dynamic_cast<BattleMech*>(f.lock);
		char b[48];
		if (bm) mc2::fmt::to_buf(b, "{:.22}", mechName(bm));
		else mc2::fmt::to_buf(b, "{:.22}", f.lock->getName() ? f.lock->getName() : "TARGET");
		p.textCentred((f.lockX0 + f.lockX1) * 0.5f, f.lockY1 + 4.0f * u, kRed, b);
	}
}

}  // namespace

void drawHudMw4(const Mw4HudFrame& f) {
	if (!f.mech || !f.groups || !ImGui::GetCurrentContext()) return;
	const Mw4HudLayout L = makeMw4HudLayout(f.w, f.h);
	const Pen p{ImGui::GetForegroundDrawList(), L.u, 15.0f * L.u, ImVec2(f.orgX, f.orgY)};
	const std::optional<ObjectiveMark> mark = currentObjective();
	const glm::vec2* obj = mark ? &mark->pos : nullptr;
	drawHeading(p, p.at(L.heading), f, obj);
	if (mark) drawObjective(p, p.at(L.objective), f, mark->pos, mark->name);
	drawLance(p, p.at(L.lance), f);
	drawWeapons(p, p.at(L.weapons), f);
	drawRadar(p, p.at(L.radar), f, obj);
	drawHeat(p, p.at(L.heat), f);
	drawJump(p, p.at(L.jump), f);
	drawThrottle(p, p.at(L.throttle), f);
	drawTarget(p, p.at(L.target), f);
	drawOwn(p, p.at(L.ownMech), f);
	drawReticle(p, p.at(L.reticle), f);
}

}  // namespace mc2::pilot
