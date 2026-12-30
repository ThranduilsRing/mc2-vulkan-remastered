// Pilot mode, MechWarrior 4 style display: every shape and line is drawn here with ImDrawList (bright green on see-through dark green).
// WHAT: heading strip with objective arrow, round radar, heat / jump / throttle gauges, weapon group table, target box, own mech by parts,
// lance list, reticle with torso twist and tilt marks, locked-target corners. Values arrive in Mw4Frame (pilot_hud_layout.h), read by pilot_drive.cpp.
// WHY: owner 12-24: the cockpit can be a HUD recreation. No third-party art, fonts or pictures: the doll textures are the game's own mech icons.
#include "pilot_hud_layout.h"
#include "../GuiRuntime/GuiRuntime.h"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace mc2::pilot {
namespace {

constexpr ImU32 kGreen = IM_COL32(70, 255, 70, 255), kDim = IM_COL32(50, 190, 50, 240), kPanel = IM_COL32(0, 62, 14, 235), kPlate = IM_COL32(0, 20, 4, 215);
constexpr float kFont = 1.22f;   // owner 12-24: letters larger; every font size below is multiplied by it
constexpr ImU32 kRed = IM_COL32(255, 60, 50, 250), kYellow = IM_COL32(255, 230, 60, 250), kBlue = IM_COL32(70, 140, 255, 250), kShadow = IM_COL32(0, 0, 0, 160);

struct Pen {
	ImDrawList* dl; ImVec2 o; float u; ImFont* font = nullptr;   // font: the shipped plain sans (Roboto), as the weapon names of the original
	ImVec2 p(float x, float y) const { return ImVec2(o.x + x, o.y + y); }
	void rect(const HudRect& r, ImU32 fill = kPanel, ImU32 edge = kDim) const {
		dl->AddRectFilled(p(r.x, r.y), p(r.x + r.w, r.y + r.h), fill);
		if (edge) dl->AddRect(p(r.x, r.y), p(r.x + r.w, r.y + r.h), edge, 0.0f, 0, 1.5f * u);
	}
	void line(float x0, float y0, float x1, float y1, ImU32 c, float th = 1.5f) const { dl->AddLine(p(x0, y0), p(x1, y1), c, th * u); }
	ImFont* face() const { return font ? font : ImGui::GetFont(); }
	ImVec2 size(float fs, const char* s) const { return face()->CalcTextSizeA(fs * kFont * u, 1.0e6f, 0.0f, s); }
	// Text left-aligned (al 0), centred (1) or right-aligned (2) at x.
	void text(float x, float y, float fs, ImU32 c, const char* s, int al = 0) const {
		const float w = al ? size(fs, s).x : 0.0f, x0 = al == 1 ? x - w * 0.5f : al == 2 ? x - w : x;
		dl->AddText(face(), fs * kFont * u, p(x0 + 1.0f, y + 1.0f), kShadow, s);
		dl->AddText(face(), fs * kFont * u, p(x0, y), c, s);
	}
	// Text on a dark plate, so it stays readable over fire and bright ground (target distance and name).
	void label(float x, float y, float fs, ImU32 c, const char* s, int al = 1) const {
		const ImVec2 z = size(fs, s);
		const float x0 = al == 1 ? x - z.x * 0.5f : al == 2 ? x - z.x : x, pad = 3.0f * u;
		dl->AddRectFilled(p(x0 - pad, y - 1.0f * u), p(x0 + z.x + pad, y + z.y + 1.0f * u), kPlate, 3.0f * u);
		text(x, y, fs, c, s, al);
	}
	// A vertical gauge filled from the bottom.
	void gauge(const HudRect& r, float frac, ImU32 fill, bool ticks) const {
		rect(r, IM_COL32(0, 25, 5, 170));
		const float f = std::clamp(frac, 0.0f, 1.0f), hh = r.h - 6.0f * u;
		dl->AddRectFilled(p(r.x + 3.0f * u, r.y + 3.0f * u + hh * (1.0f - f)), p(r.x + r.w - 3.0f * u, r.y + 3.0f * u + hh), fill);
		if (ticks) for (int i = 1; i < 10; ++i) { const float y = r.y + 3.0f * u + hh * i / 10.0f; line(r.x + 3.0f * u, y, r.x + r.w - 3.0f * u, y, IM_COL32(0, 30, 5, 200), 1.0f); }
	}
};

struct FittedName { std::string text; float scale = 1.0f; };

// A name that is still too long shrinks to fit, not below 70 %, then ends with "...".
FittedName fitName(const Pen& d, float fs, float maxW, const char* raw) {
	std::string s = mw4DisplayText(raw ? raw : "");
	auto width = [&](const std::string& t, float scale) { return d.size(fs * scale, t.c_str()).x; };
	if (maxW <= 0.0f || width(s, 1.0f) <= maxW) return {s, 1.0f};
	constexpr float kMin = 0.7f;
	if (width(s, kMin) <= maxW) {
		float lo = kMin, hi = 1.0f;
		for (int i = 0; i < 12; ++i) { const float mid = (lo + hi) * 0.5f; if (width(s, mid) <= maxW) lo = mid; else hi = mid; }
		return {s, lo};
	}
	const std::string dots = "...";
	std::size_t n = s.size();
	while (n > 0 && width(s.substr(0, n) + dots, kMin) > maxW) --n;
	s.resize(n);
	s += dots;
	return {s, kMin};
}

void drawName(const Pen& d, float x, float y, float fs, ImU32 c, const char* raw, float maxW, int al = 0) {
	const FittedName n = fitName(d, fs, maxW, raw);
	d.text(x, y, fs * n.scale, c, n.text.c_str(), al);
}

void headingStrip(const Pen& d, const Mw4Layout& L, const Mw4Frame& f) {
	const HudRect& r = L.heading;
	const float span = 40.0f, cx = r.x + r.w * 0.5f, ty = r.y + 52.0f * L.u, perDeg = r.w / (2.0f * span);
	char b[32];
	d.rect({cx - 30.0f * L.u, r.y, 60.0f * L.u, 24.0f * L.u});
	std::snprintf(b, sizeof b, "%03.0f", std::fmod(f.headingDeg + 360.0f, 360.0f));
	d.text(cx, r.y + 3.0f * L.u, 18.0f, kGreen, b, 1);
	d.line(r.x, ty, r.x + r.w, ty, kGreen, 1.5f);
	const int first = static_cast<int>(std::floor((f.headingDeg - span) / 5.0f)) * 5;
	for (int a = first; a <= f.headingDeg + span; a += 5) {
		const float x = cx + (static_cast<float>(a) - f.headingDeg) * perDeg;
		if (x < r.x || x > r.x + r.w) continue;
		const bool ten = ((a % 10) + 10) % 10 == 0;
		d.line(x, ty, x, ty - (ten ? 9.0f : 5.0f) * L.u, kGreen, 1.5f);
		if (ten) { std::snprintf(b, sizeof b, "%d", ((a % 360) + 360) % 360); d.text(x, ty - 30.0f * L.u, 18.0f, kGreen, b, 1); }
	}
	d.dl->AddTriangleFilled(d.p(cx - 5.0f * L.u, ty + 1.0f), d.p(cx + 5.0f * L.u, ty + 1.0f), d.p(cx, ty - 7.0f * L.u), kGreen);
	if (!f.hasObjective) return;
	float rel = f.objRelDeg;
	while (rel > 180.0f) rel -= 360.0f;
	while (rel < -180.0f) rel += 360.0f;
	const bool off = std::fabs(rel) > span;
	const float ax = std::clamp(cx + rel * perDeg, r.x + 12.0f * L.u, r.x + r.w - 12.0f * L.u), dir = off ? (rel > 0.0f ? 1.0f : -1.0f) : 0.0f;
	const float ay = ty + 6.0f * L.u, s = 7.0f * L.u;
	if (off) d.dl->AddTriangleFilled(d.p(ax + dir * s, ay + s), d.p(ax - dir * s, ay), d.p(ax - dir * s, ay + 2.0f * s), kGreen);
	else d.dl->AddTriangleFilled(d.p(ax - s, ay), d.p(ax + s, ay), d.p(ax, ay + 1.6f * s), kGreen);
	const FittedName obj = fitName(d, 15.0f, r.w - 24.0f * L.u, f.objName);
	const float nx = mw4KeepInside(ax, d.size(15.0f * obj.scale, obj.text.c_str()).x * 0.5f, r.x + 12.0f * L.u, r.x + r.w - 12.0f * L.u);
	d.text(nx, ay + 14.0f * L.u, 15.0f * obj.scale, kGreen, obj.text.c_str(), 1);
	std::snprintf(b, sizeof b, "%.0f", f.objMeters);
	d.text(mw4KeepInside(ax, d.size(14.0f, b).x * 0.5f, r.x, r.x + r.w), ay + 34.0f * L.u, 14.0f, kGreen, b, 1);
}

void radar(const Pen& d, const Mw4Layout& L, const Mw4Frame& f) {
	const HudRect& r = L.radar;
	const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, R = r.w * 0.5f - 3.0f * L.u;
	d.dl->AddCircleFilled(d.p(cx, cy), R + 3.0f * L.u, kPanel, 48);
	d.dl->AddCircle(d.p(cx, cy), R + 3.0f * L.u, kGreen, 48, 2.5f * L.u);
	char b[16];
	for (int i = 1; i <= 3; ++i) {
		d.dl->AddCircle(d.p(cx, cy), R * i / 3.0f, kDim, 40, 1.0f * L.u);
		std::snprintf(b, sizeof b, "%.0f", f.radarRangeM * i / 3.0f);
		d.text(cx + 3.0f * L.u, cy - R * i / 3.0f + 1.0f * L.u, 12.0f, kGreen, b);
	}
	const float cone = f.coneHalfDeg * 0.0174533f;
	for (int sg = -1; sg <= 1; sg += 2) d.line(cx, cy, cx + std::sin(sg * cone) * R, cy - std::cos(sg * cone) * R, kGreen, 1.5f);
	for (int i = 0; i < f.nBlips; ++i) {
		const Mw4Blip& k = f.blips[i];
		if (k.label) continue;
		float x = k.right / f.radarRangeM * R, y = -k.fwd / f.radarRangeM * R;
		const float m = std::sqrt(x * x + y * y);
		if (m > R) { if (k.kind != 'o') continue; x *= R / m; y *= R / m; }   // an objective beyond the range sits on the rim
		const ImU32 c = k.kind == 'e' ? kRed : k.kind == 'o' ? kBlue : kGreen;
		const float s = 3.0f * L.u;
		if (k.kind == 'o') d.dl->AddRectFilled(d.p(cx + x - s, cy + y - s), d.p(cx + x + s, cy + y + s), c);
		else d.dl->AddCircleFilled(d.p(cx + x, cy + y), s, c, 10);
	}
	d.dl->AddTriangleFilled(d.p(cx - 4.0f * L.u, cy + 5.0f * L.u), d.p(cx + 4.0f * L.u, cy + 5.0f * L.u), d.p(cx, cy - 6.0f * L.u), kYellow);
	// Contacts can occupy the very point we are trying to label.
	for (int i = 0; i < f.nBlips; ++i) {
		const auto& k = f.blips[i];
		if (!k.label) continue;
		const float range = std::hypot(k.right, k.fwd);
		if (range > f.radarRangeM && k.kind != 'o') continue;
		const float scale = R / std::max(f.radarRangeM, range / 0.9f);
		d.label(cx + k.right * scale, cy - k.fwd * scale - 8 * L.u, 13, k.kind == 'o' ? kYellow : kBlue, k.label);
	}
}

void gauges(const Pen& d, const Mw4Layout& L, const Mw4Frame& f) {
	char b[24];
	d.gauge(L.heatBar, f.heatFrac, f.heatFrac > 0.8f ? kRed : IM_COL32(255, 170, 40, 235), true);
	d.rect(L.heatBox);
	std::snprintf(b, sizeof b, f.shutdown ? "SHUT" : "%d", f.heatPct);
	d.text(L.heatBox.x + L.heatBox.w * 0.5f, L.heatBox.y + 6.0f * L.u, 17.0f, f.heatFrac > 0.8f || f.shutdown ? kRed : kGreen, b, 1);
	d.text(L.heatBar.x + L.heatBar.w * 0.5f, L.heatBar.y - 18.0f * L.u, 11.0f, kGreen, "HEAT", 1);
	d.gauge(L.jumpBar, f.hasJets && !f.inFlight && !f.shutdown ? 1.0f : 0.0f, kGreen, true);   // the sim has no jump fuel: the bar says whether a hop is ready
	d.text(L.jumpBar.x + L.jumpBar.w * 0.5f, L.jumpBar.y - 18.0f * L.u, 11.0f, f.hasJets ? kGreen : kDim, "JUMP", 1);
	d.gauge(L.throttleBar, f.throttle, f.reverse ? kYellow : kGreen, true);
	d.text(L.throttleBar.x + L.throttleBar.w * 0.5f, L.throttleBar.y - 18.0f * L.u, 11.0f, kGreen, f.reverse ? "REV" : "THR", 1);
	d.rect(L.speedBox);
	std::snprintf(b, sizeof b, "%.0f km/h", f.kph);
	d.text(L.speedBox.x + L.speedBox.w * 0.5f, L.speedBox.y + 7.0f * L.u, 15.0f, kGreen, b, 1);
}

void weaponTable(const Pen& d, const Mw4Layout& L, const Mw4Frame& f) {
	const HudRect& r = L.weapons;
	const float u = L.u, rowH = 24.0f * u, head = 28.0f * u, cell = 15.0f * u, gx = r.x + 6.0f * u;
	const float rx = gx + cell * f.numGroups + 10.0f * u, nx = rx + 24.0f * u;
	d.rect(r);
	d.text(gx, r.y + 4.0f * u, 15.0f, kGreen, "Group");
	d.text(rx - 2.0f * u, r.y + 4.0f * u, 15.0f, kGreen, "R");
	d.text(nx, r.y + 4.0f * u, 15.0f, kGreen, "Weapon");
	d.text(r.x + r.w - 8.0f * u, r.y + 4.0f * u, 15.0f, kGreen, "Ammo", 2);
	d.line(r.x, r.y + head - 2.0f * u, r.x + r.w, r.y + head - 2.0f * u, kDim, 1.0f);
	for (int i = 0; i < f.nWeapons && i < 16; ++i) {
		const Mw4Weapon& w = f.weapons[i];
		const float y = r.y + head + rowH * i;
		for (int q = 0; q < f.numGroups; ++q) {
			const bool in = (w.groupMask >> q) & 1u;
			const float x = gx + cell * q;
			const ImU32 c = in ? (q == f.firingGroup ? kYellow : kGreen) : IM_COL32(0, 70, 15, 200);
			d.dl->AddRectFilled(d.p(x + 1.0f * u, y + 3.0f * u), d.p(x + cell - 1.0f * u, y + rowH - 4.0f * u), c);
			char g[2] = {static_cast<char>('1' + q), 0};
			d.text(x + cell * 0.5f, y + 2.0f * u, 12.0f, in ? IM_COL32(0, 30, 0, 255) : kDim, g, 1);
		}
		const bool reload = !w.dead && w.fill < 1.0f;
		d.dl->AddRectFilled(d.p(rx, y + 5.0f * u), d.p(rx + 16.0f * u, y + rowH - 6.0f * u), w.dead ? IM_COL32(110, 30, 30, 220) : reload ? kYellow : w.empty ? kDim : kGreen);   // ready light
		const ImU32 tc = w.dead ? IM_COL32(150, 70, 70, 230) : reload ? kYellow : kGreen;
		const float nameMax = r.x + r.w - 8.0f * u - d.size(16.0f, w.ammo).x - 8.0f * u - nx;
		drawName(d, nx, y + 1.0f * u, 17.0f, tc, w.name, nameMax);
		if (reload) d.dl->AddRectFilled(d.p(nx, y + rowH - 5.0f * u), d.p(nx + (r.x + r.w - 70.0f * u - nx) * w.fill, y + rowH - 2.0f * u), kYellow);   // the filling bar
		d.text(r.x + r.w - 8.0f * u, y + 1.0f * u, 16.0f, tc, w.ammo, 2);
	}
}

void lanceList(const Pen& d, const Mw4Layout& L, const Mw4Frame& f) {
	HudRect r = L.lance;
	r.h = (f.nLance < 8 ? f.nLance : 8) * 30.0f * L.u + 8.0f * L.u;   // the panel is as tall as the lance
	if (f.nLance > 0) d.rect(r);
	for (int i = 0; i < f.nLance && i < 8; ++i) {
		const Mw4Roster& m = f.lance[i];
		const float y = r.y + 4.0f * L.u + 30.0f * L.u * i;
		const ImU32 c = m.dead ? IM_COL32(150, 70, 70, 230) : kGreen;
		const float inner = r.w - 16.0f * L.u;
		const FittedName mech = fitName(d, 13.0f, inner * 0.45f, m.mech);
		const float mechW = d.size(13.0f * mech.scale, mech.text.c_str()).x;
		const FittedName pilot = fitName(d, 21.0f, inner - mechW - 10.0f * L.u, m.name);
		d.text(r.x + 8.0f * L.u, y, 21.0f * pilot.scale, c, pilot.text.c_str());
		d.text(r.x + r.w - 8.0f * L.u, y + 7.0f * L.u, 13.0f * mech.scale, c, mech.text.c_str(), 2);
		if (m.me) d.line(r.x + 2.0f * L.u, y + 3.0f * L.u, r.x + 2.0f * L.u, y + 25.0f * L.u, kYellow, 3.0f);
	}
}

void dollImage(const Pen& d, const HudRect& r, const Mw4Doll& k) {
	if (!k.tex) return;
	const float aspect = 32.0f / 38.0f, w = std::min(r.w, r.h * aspect), h = w / aspect;
	const float x = r.x + (r.w - w) * 0.5f, y = r.y + (r.h - h) * 0.5f;
	// The game's mech icons are blue: tinted to the green channel (drawn twice for brightness) so the picture is green as in the original.
	for (int pass = 0; pass < 2; ++pass)
		d.dl->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(k.tex)), d.p(x, y), d.p(x + w, y + h), ImVec2(k.u0, k.v0), ImVec2(k.u1, k.v1), IM_COL32(40, 255, 40, 255));
}

void targetBox(const Pen& d, const Mw4Layout& L, const Mw4Frame& f) {
	const HudRect& r = L.target;
	const float u = L.u;
	d.rect(r);
	if (!f.hasTarget) { d.text(r.x + 10.0f * u, r.y + 8.0f * u, 16.0f, kDim, "NO TARGET"); return; }
	char b[32];
	std::snprintf(b, sizeof b, "%.0fm", f.targetMeters);
	d.text(r.x + 8.0f * u, r.y + 5.0f * u, 18.0f, f.targetLocked ? kRed : kGreen, b);
	drawName(d, r.x + r.w - 8.0f * u, r.y + 5.0f * u, 17.0f, kGreen, f.targetName, r.w - 16.0f * u - d.size(18.0f, b).x - 8.0f * u, 2);
	d.line(r.x, r.y + 28.0f * u, r.x + r.w, r.y + 28.0f * u, kDim, 1.0f);
	dollImage(d, {r.x + 6.0f * u, r.y + 32.0f * u, r.w * 0.45f, r.h - 38.0f * u}, f.targetDoll);
	for (int i = 0; i < f.nTargetWeapons && i < 8; ++i) {
		const Mw4Weapon& w = f.targetWeapons[i];
		const float y = r.y + 34.0f * u + 17.0f * u * i, x = r.x + r.w * 0.5f + 6.0f * u;
		const ImU32 c = w.dead ? IM_COL32(150, 70, 70, 230) : kGreen;
		const FittedName wn = fitName(d, 13.0f, r.x + r.w - 6.0f * u - x, w.name);
		d.text(x, y, 13.0f * wn.scale, c, wn.text.c_str());
		if (w.dead) d.line(x, y + 8.0f * u, x + d.size(13.0f * wn.scale, wn.text.c_str()).x, y + 8.0f * u, kRed, 1.5f);   // destroyed: struck out
	}
}

void ownMech(const Pen& d, const Mw4Layout& L, const Mw4Frame& f) {
	static const char* const part[8] = {"HD", "CT", "LT", "RT", "LA", "RA", "LL", "RL"};
	const HudRect& r = L.own;
	const float u = L.u;
	d.rect(r);
	drawName(d, r.x + 8.0f * u, r.y + 4.0f * u, 15.0f, kGreen, f.ownName, r.w - 16.0f * u);
	dollImage(d, {r.x + 4.0f * u, r.y + 30.0f * u, r.w * 0.5f, r.h - 34.0f * u}, f.ownFront);
	const float x0 = r.x + r.w * 0.55f, bw = (r.x + r.w - 6.0f * u - x0 - 22.0f * u) * 0.5f, rowH = (r.h - 50.0f * u) / 8.0f, y0 = r.y + 44.0f * u;
	d.text(x0 + 22.0f * u, r.y + 26.0f * u, 12.0f, kGreen, "Front");
	d.text(x0 + 22.0f * u + bw + 2.0f * u, r.y + 26.0f * u, 12.0f, kGreen, "Rear");
	for (int i = 0; i < 8; ++i) {
		const float y = y0 + rowH * i;
		d.text(x0, y, 12.0f, kGreen, part[i]);
		for (int s = 0; s < 2; ++s) {
			if (s == 1 && (i == 0 || i > 3)) continue;   // only the torso has rear armour
			const float x = x0 + 22.0f * u + s * (bw + 2.0f * u), v = std::clamp(s ? f.armorRear[i] : f.armorFront[i], 0.0f, 1.0f);
			d.dl->AddRectFilled(d.p(x, y + 2.0f * u), d.p(x + bw - 2.0f * u, y + rowH - 3.0f * u), IM_COL32(0, 30, 5, 200));
			d.dl->AddRectFilled(d.p(x, y + 2.0f * u), d.p(x + (bw - 2.0f * u) * v, y + rowH - 3.0f * u), v > 0.5f ? kGreen : v > 0.2f ? kYellow : kRed);
		}
	}
}

// Reticle: crosshair with a gap, range above, a twist mark under it (the tick moves with the torso twist) and a tilt mark beside it.
void reticle(const Pen& d, float u, const Mw4Frame& f) {
	const float x = f.retX, y = f.retY, g = 7.0f * u, a = 15.0f * u;
	const ImU32 c = f.fireWarning ? kRed : kGreen;
	d.line(x - g - a, y, x - g, y, c, 2.0f); d.line(x + g, y, x + g + a, y, c, 2.0f);
	d.line(x, y - g - a, x, y - g, c, 2.0f); d.line(x, y + g, x, y + g + a, c, 2.0f);
	if (f.aimValid) {
		char b[16];
		std::snprintf(b, sizeof b, "%.0fm", f.aimMeters);
		d.label(x, y - g - a - 26.0f * u, 15.0f, c, b, 1);
	}
	const float lim = f.torsoLimitDeg > 1.0f ? f.torsoLimitDeg : 90.0f, tw = std::clamp(f.torsoDeg / lim, -1.0f, 1.0f) * 30.0f * u;
	const float ty = y + g + a + 14.0f * u;
	d.line(x - 30.0f * u, ty, x + 30.0f * u, ty, kDim, 1.5f);
	d.line(x, ty - 4.0f * u, x, ty + 4.0f * u, kGreen, 1.5f);
	d.line(x - tw, ty - 7.0f * u, x - tw, ty + 7.0f * u, kGreen, 3.0f);   // positive torsoDeg is a twist to the left (the standard needle: sin(-twist))
	const float px = x - g - a - 22.0f * u, ph = 30.0f * u, py = y - std::clamp(f.pitchNorm, -1.0f, 1.0f) * ph;
	d.line(px, y - ph, px, y + ph, kDim, 1.5f);
	d.line(px - 4.0f * u, y, px + 4.0f * u, y, kGreen, 1.5f);
	d.line(px - 7.0f * u, py, px + 7.0f * u, py, kGreen, 3.0f);
	float wy = ty + 16.0f * u;   // the stock display's warnings, stacked under the twist mark
	auto warn = [&](const char* t, ImU32 c) { d.label(x, wy, 15.0f, c, t, 1); wy += 24.0f * u; };
	if (f.missileLock) warn("LOCK", kRed);
	if (f.noLock) warn("NO LOCK", kYellow);
	if (f.fireWarning) warn(f.fireWarning, kRed);
	if (f.blocked) warn("BLOCKED", kRed);
	if (f.torsoLimitDeg > 1.0f && std::fabs(f.torsoDeg) >= f.torsoLimitDeg - 1.0f) warn("TWIST LIMIT", kYellow);
}

void lockCorners(const Pen& d, float u, const Mw4Frame& f) {
	if (!f.locked) return;
	const float k = std::max(10.0f * u, (f.lockY1 - f.lockY0) * 0.22f);
	const float xs[2] = {f.lockX0, f.lockX1}, ys[2] = {f.lockY0, f.lockY1};
	for (int i = 0; i < 2; ++i) for (int j = 0; j < 2; ++j) {
		const float dx = i ? -k : k, dy = j ? -k : k;
		d.line(xs[i], ys[j], xs[i] + dx, ys[j], kRed, 2.5f);
		d.line(xs[i], ys[j], xs[i], ys[j] + dy, kRed, 2.5f);
	}
	char meters[16], b[96];
	std::snprintf(meters, sizeof meters, "%.0fm", f.targetMeters);
	const FittedName tn = fitName(d, 15.0f, 420.0f * u - d.size(15.0f, meters).x - 14.0f * u, f.targetName);
	std::snprintf(b, sizeof b, "%s  %s", tn.text.c_str(), meters);   // name and distance on a plate: readable over a burning target
	d.label((f.lockX0 + f.lockX1) * 0.5f, f.lockY1 + 4.0f * u, 15.0f * tn.scale, kRed, b, 1);
}

}  // namespace

void drawMw4Hud(ImDrawList* dl, float orgX, float orgY, float w, float h, const Mw4Frame& f) {
	const Mw4Layout L = makeMw4Layout(w, h, f.nWeapons);
	ImFont* const face = static_cast<ImFont*>(GuiRuntime::FindUiFont("roboto", 24));
	const Pen d{dl, ImVec2(orgX, orgY), L.u, face};
	headingStrip(d, L, f);
	lanceList(d, L, f);
	weaponTable(d, L, f);
	radar(d, L, f);
	gauges(d, L, f);
	targetBox(d, L, f);
	ownMech(d, L, f);
	const Pen screen{dl, ImVec2(0.0f, 0.0f), L.u, face};   // reticle and lock corners arrive in screen coordinates
	reticle(screen, L.u, f);
	lockCorners(screen, L.u, f);
}

}  // namespace mc2::pilot
