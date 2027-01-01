#pragma once
// Pilot camera rig and eye placement, pure and unit-tested (tests/unit/test_pilot_camera.cpp). All lengths in metres, z up.
// The tick places one eye and optical axis for tracing and drawing. Collision can shorten the
// slot-to-eye segment, but must never rotate the pilot's aim or move the sight off that axis.
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include "math/sim_math.h"

namespace mc2::pilot::camera {

namespace sim = mc2::sim::math;

struct Vec3 { float x = 0.0f, y = 0.0f, z = 0.0f; };
inline Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 mul(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float len(Vec3 a) { return std::sqrt(dot(a, a)); }
inline float clampf(float v, float lo, float hi) { return std::clamp(v, lo, hi); }
inline float deg(float r) { return r * 180.0f / 3.14159265f; }
inline float rad(float d) { return d * 3.14159265f / 180.0f; }

constexpr float kCockpitFovDeg = 90.0f;

// World to the rigid eye frame (+X left, +Y up, +Z forward). The camera and cage share
// cockpitEye, including walk/jump translation, so only directions need a transform.
inline Vec3 eyeDirection(Vec3 world, float torsoYaw, float aimPitch) {
    const float y = rad(torsoYaw), p = rad(aimPitch);
    const float forward = world.x * sim::sin(y) - world.y * sim::cos(y);
    return {world.x * sim::cos(y) + world.y * sim::sin(y),
            world.z * sim::cos(p) - forward * sim::sin(p),
            forward * sim::cos(p) + world.z * sim::sin(p)};
}

constexpr float kChaseBackM = 30.0f;       // eye behind the mech at neutral aim
constexpr float kChaseEyeM = 12.0f;        // eye height at neutral aim; with a focus 40 m ahead that is the walking rig's pitch
constexpr float kAnchorHeightM = 7.77f;     // the framing point beside the cockpit: the walking rig's view axis passed this high over the mech's foot (13.6 m eye lifted by the engine, aimed 40 m ahead)
constexpr float kArmLengthM = 30.4376f;    // eye to anchor along the view axis (30 / cos(9.7276 deg))
constexpr float kNeutralPitchDeg = 9.7276f;
constexpr float kPitchMinDeg = -89.9f;    // keep yaw defined directly under a flyer
constexpr float kPitchMaxDeg = 50.0f;      // explicit downward aim only, short of a top-down view
constexpr float kCockpitDownDeg = 65.0f;

// Movement can be skipped for a whole jump. Derive elevation from this tick's
// journal input and current view before firing, independently of locomotion.
inline float aimPitch(float normalized, bool chase) {
	const float p = clampf(normalized, -1.f, 1.f);
	const float neutral = chase ? kNeutralPitchDeg : 0.f;
	const float down = chase ? kPitchMaxDeg : kCockpitDownDeg;
	const float limit = p >= 0 ? neutral - kPitchMinDeg : down - neutral;
	const float fine = std::min(limit, p >= 0 ? 45.f : 35.f);
	return p * (fine + (limit - fine) * p * p);
}
constexpr float kFocusAheadM = 71.0345f;    // sqrt(70^2 + 12^2): the walking rig's eye-to-focus distance, kept as the engine's camera range so its scale factor does not move with the arm
constexpr float kMinEyeDistanceM = 8.0f;   // spring arm minimum: the eye stays clear of the own mech and its near plane
constexpr float kEyeMarginM = 1.5f;        // the eye stops this far short of a blocker

// Size scaling: the rig above is tuned for a stock medium mech. A bigger mech (an MW5 assault is half again a stock medium's height) is framed
// like one by scaling the arm and framing height by its size over the reference; a smaller mech keeps the stock rig.
// `radiusM` is the model's bounding radius (from its box, not its tonnage). The owner's wheel zoom multiplies on top, within sane limits.
constexpr float kRefRadiusM = 7.5f;  // the stock medium's model radius (7.53 m measured on the possessed mc2_01 stock mech): it frames at scale 1, a bigger mech scales the rig by its radius ratio
constexpr float kSizeMax = 2.2f;           // largest automatic scale (an assault); the wheel can add on top
constexpr float kZoomMin = 0.6f, kZoomMax = 1.8f;   // the wheel's multiplier range
inline int accumulateWheel(int pending, long delta) {
	// UserInput multiplies SDL notches by -100 for the legacy GUI. Keep
	// its direction and fit the count in the journal's four magnitude bits.
	return std::clamp(pending + static_cast<int>(delta / 100), -15, 15);
}
inline float wheelZoom(float zoom, int steps) {
	for (int i = 0; i < std::abs(steps); ++i)
		zoom = clampf(zoom * (steps > 0 ? 1.1f : 1.0f / 1.1f), kZoomMin, kZoomMax);
	return zoom;
}
inline float sizeScale(float radiusM) { return radiusM > 0.0f ? clampf(radiusM / kRefRadiusM, 1.0f, kSizeMax) : 1.0f; }

struct Rig { Vec3 anchor, slot, eye, focus, forward; float pitchDeg = 0.0f; float yawDeg = 0.0f; };

// Both bracket ends need the same depth. At point blank a world-vertical
// diameter can put one end behind the near plane, even for a ground unit.
inline Vec3 screenUp(float pitch, float yaw) {
	const float p = rad(pitch), y = rad(yaw);
	return {sim::sin(y)*sim::sin(p), -sim::cos(y)*sim::sin(p), sim::cos(p)};
}

// The chase rig for a mech at `ground` (metres), camera yaw `yawDeg` (MC2 convention: the view runs along (sin, -cos)), aim pitch
// `aimPitchDeg` (+ up), `liftM` over the standing pose (a jump) and `shoulderM` (signed: the axis passes this far beside the cockpit).
// slot: the point over the mech the view axis is aimed beside; the spring arm runs from it to the nominal eye.
inline Rig chaseRig(Vec3 ground, float yawDeg, float aimPitchDeg, float liftM, float shoulderM, float size = 1.0f, float zoom = 1.0f) {
	const float p = rad(clampf(kNeutralPitchDeg - aimPitchDeg, kPitchMinDeg, kPitchMaxDeg));
	const float y = rad(yawDeg), cp = sim::cos(p);
	Rig r;
	r.forward = Vec3{sim::sin(y) * cp, -sim::cos(y) * cp, -sim::sin(p)};
	r.pitchDeg = clampf(kNeutralPitchDeg - aimPitchDeg, kPitchMinDeg, kPitchMaxDeg);
	r.yawDeg = yawDeg;
	r.slot = Vec3{ground.x, ground.y, ground.z + kAnchorHeightM * size + liftM};
	// Zoom changes distance, never the height the pilot shoots over. Bring the shoulder
	// in near the zenith so even a small target directly above the mech is reachable.
	const float scale = size * zoom;
	// Scaling the lateral offset too would sweep the sight across nearby
	// contacts by up to 18 m during a wheel sweep on an assault.
	const float side = shoulderM * clampf(cp * 2.0f, 0.0f, 1.0f);
	r.anchor = add(r.slot, Vec3{-sim::cos(y) * side, -sim::sin(y) * side, 0.0f});
	r.eye = sub(r.anchor, mul(r.forward, kArmLengthM * scale));
	r.focus = add(r.eye, mul(r.forward, kFocusAheadM));
	return r;
}

// The same view with the eye `distance` from the slot along the slot-to-eye line: the eye slides toward the mech, so the mech keeps its
// screen position at every arm length (the view direction and the camera range do not change).
inline Rig withArm(const Rig& r, float distance) {
	Rig e = r;
	const Vec3 toEye = sub(r.eye, r.slot);
	const float fraction = distance / len(toEye);
	e.eye = add(r.slot, mul(toEye, fraction));
	e.anchor = add(r.slot, mul(sub(r.anchor, r.slot), fraction));
	e.focus = add(e.eye, mul(r.forward, kFocusAheadM));
	return e;
}

inline Rig cockpitRig(Vec3 eye, float yaw, float aimPitch) {
	Rig r;
	r.eye = r.slot = r.anchor = eye;
	r.pitchDeg = clampf(-aimPitch, kPitchMinDeg, kCockpitDownDeg);
	r.yawDeg = yaw;
	const float p = rad(r.pitchDeg), y = rad(yaw);
	r.forward = {sim::sin(y) * sim::cos(p), -sim::cos(y) * sim::cos(p), -sim::sin(p)};
	r.focus = add(eye, mul(r.forward, kFocusAheadM));
	return r;
}

// h == 0: a sphere (centre c, radius r); h > 0: an upright cylinder (base centre c, radius r, height h).
struct Blocker { Vec3 c; float r = 0.0f; float h = 0.0f; };

// Where the line a + u*t (u unit) first enters the blocker, or -1 when it does not or when `a` is inside it (pulling in toward `a`
// cannot leave such a blocker, so it is not the arm's business).
inline float entryDistance(Vec3 a, Vec3 u, const Blocker& b) {
	if (b.h <= 0.0f) {
		const Vec3 oc = sub(a, b.c);
		const float bq = dot(oc, u), cq = dot(oc, oc) - b.r * b.r;
		if (cq < 0.0f) return -1.0f;
		const float disc = bq * bq - cq;
		return disc < 0.0f ? -1.0f : -bq - std::sqrt(disc);
	}
	const float ex = a.x - b.c.x, ey = a.y - b.c.y, h2 = u.x * u.x + u.y * u.y;
	const float cq = ex * ex + ey * ey - b.r * b.r;
	float col0, col1;   // the upright column's entry and exit along the line
	if (h2 < 1.0e-12f) { if (cq < 0.0f) { col0 = 0.0f; col1 = 1.0e9f; } else return -1.0f; }   // a vertical line: forever inside, or never
	else {
		const float bq = ex * u.x + ey * u.y, disc = bq * bq - h2 * cq;
		if (disc < 0.0f) return -1.0f;
		const float s = std::sqrt(disc);
		col0 = (-bq - s) / h2;
		col1 = (-bq + s) / h2;
	}
	float za, zb;   // the slab's entry and exit, either order
	if (std::fabs(u.z) < 1.0e-6f) {
		if (a.z < b.c.z || a.z > b.c.z + b.h) return -1.0f;
		za = -1.0e9f; zb = 1.0e9f;
	} else { za = (b.c.z - a.z) / u.z; zb = (b.c.z + b.h - a.z) / u.z; }
	const auto [zEnter, zExit] = std::minmax(za, zb);
	const float lo = std::max(col0, zEnter);
	const float hi = std::min(col1, zExit);
	if (hi < 0.0f || lo > hi || lo <= 0.0f) return -1.0f;
	return lo;
}

struct Arm { float distance = 0.0f; bool pulled = false; bool blocked = false; };

// The eye distance from `a` along `u` (unit): the largest clear distance up to `nominal`, never below `minimum`.
// pulled: the eye is nearer than nominal; blocked: the placed eye is still inside a blocker (the mech itself stands in it).
inline Arm springArm(Vec3 a, Vec3 u, float nominal, float minimum, float margin, const std::vector<Blocker>& bs) {
	float d = nominal;
	for (const Blocker& b : bs) { const float t = entryDistance(a, u, b); if (t >= 0.0f) d = std::min(d, t - margin); }
	Arm arm;
	arm.pulled = d < nominal;
	arm.distance = clampf(d, minimum, nominal);
	for (const Blocker& b : bs) { const float t = entryDistance(a, u, b); arm.blocked = t >= 0.0f && t < arm.distance; if (arm.blocked) break; }
	return arm;
}

// Close immediately to avoid a frame inside the obstacle. Ease out only on simulation ticks.
inline float easeArm(float current, float target) {
	return current < 0.0f || target <= current ? target : current + (target - current) * 0.15f;
}

struct Placement { Rig rig; Arm arm; };
constexpr float kClearanceM = 2.0f;

// Sweep from the mech, not just at the far end (an intervening crest can hide the mech).
// The terrain callback returns height in metres. When there is no room even at the usual
// minimum arm, move into the shoulder and suppress the own body instead of adding pitch.
template<class Height>
Placement placeChase(Rig r, float size, float previous, const std::vector<Blocker>& blockers, Height height) {
	const Vec3 delta = sub(r.eye, r.slot);
	const float nominal = len(delta);
	const Vec3 u = mul(delta, 1.0f / nominal);
	Arm arm = springArm(r.slot, u, nominal, kMinEyeDistanceM * size, kEyeMarginM, blockers);
	if (arm.blocked) arm = springArm(r.slot, u, nominal, 0.5f, kEyeMarginM, blockers);
	float clear = 0.0f;
	const auto above = [&](float d) {
		const Vec3 p = add(r.slot, mul(u, d));
		return p.z >= height(p) + kClearanceM;
	};
	// Ease into the shoulder for deliberately low shots near the feet.
	const float down = clampf((r.pitchDeg - 20.0f) / (kPitchMaxDeg - 20.0f), 0.f, 1.f);
	const float close = down * down * (3.f - 2.f * down);
	const float framing = nominal + (12.f * size - nominal) * close;
	const float limit = easeArm(previous, std::min(arm.distance, framing));
	while (clear < limit) {
		float next = std::min(clear + 1.0f, limit);
		if (!above(next)) {
			for (int i = 0; i < 10; ++i) {
				const float mid = (clear + next) * 0.5f;
				if (above(mid)) clear = mid;
				else next = mid;
			}
			break;
		}
		clear = next;
	}
	arm.distance = clear;
	arm.pulled = clear < nominal;
	Rig placed = withArm(r, clear);
	const float lift = std::max(0.0f, height(placed.eye) + kClearanceM - placed.eye.z);
	placed.eye.z += lift;
	placed.focus.z += lift;
	return {placed, arm};
}

// The camera of a frame between two steps. The step's eye stands at the mech's place when that step began, while the mech is drawn
// moving on: without this the mech slid against the camera and snapped back at every step. The eye keeps its place beside the DRAWN
// foot; its offset and the view turn from the last step's to this one's. Drawing only, the sight and the shots keep the step's rig.
inline Rig drawnRig(const Rig& last, Vec3 lastFoot, const Rig& now, Vec3 nowFoot, Vec3 drawnFoot, float t) {
	const auto place = [&](Vec3 a, Vec3 b) {
		const Vec3 from = sub(a, lastFoot);
		return add(drawnFoot, add(from, mul(sub(sub(b, nowFoot), from), t)));
	};
	Rig r = now;
	r.slot = place(last.slot, now.slot);
	r.anchor = place(last.anchor, now.anchor);
	r.eye = place(last.eye, now.eye);
	r.yawDeg = last.yawDeg + std::remainder(now.yawDeg - last.yawDeg, 360.0f) * t;
	r.pitchDeg = last.pitchDeg + (now.pitchDeg - last.pitchDeg) * t;
	const float p = rad(r.pitchDeg), y = rad(r.yawDeg);
	r.forward = {sim::sin(y) * sim::cos(p), -sim::cos(y) * sim::cos(p), -sim::sin(p)};
	r.focus = add(r.eye, mul(r.forward, kFocusAheadM));
	return r;
}

// A visual bake can rise above the gameplay height. First slide along the ray:
// toward an elevated hit, away from a low one. Never cross the hit. For a
// near-level ray, lift only the displayed eye and re-aim at the same point.
// The camera tick and weapon path never call the visual height sampler.
template<class Height>
Rig displayRig(const Rig& view, Vec3 hit, float maxPitch, Height floor) {
	const float raise = floor(view.eye) - view.eye.z;
	if (!(raise > 0)) return view;
	const Vec3 delta = sub(hit, view.eye);
	const float reach = len(delta);
	if (std::fabs(view.forward.z) > 0.01f) {
		const float maxSlide = view.forward.z > 0 ? std::min(4.f, reach - 0.25f) : 4.f;
		float lift = raise;
		for (int i = 0; i < 4 && maxSlide > 0; ++i) {
			const float d = clampf(lift / view.forward.z, -maxSlide, maxSlide);
			const Vec3 eye = add(view.eye, mul(view.forward, d));
			const float minimum = floor(eye);
			if (eye.z >= minimum) {
				Rig out = view;
				out.eye = eye;
				out.focus = add(eye, mul(view.forward, kFocusAheadM));
				return out;
			}
			if (std::fabs(d) >= maxSlide) break;
			lift = minimum - view.eye.z;
		}
	}
	Vec3 eye = add(view.eye, {0, 0, raise});
	const float pitch = deg(sim::atan2(eye.z - hit.z, std::sqrt(delta.x * delta.x + delta.y * delta.y)));
	Rig out = cockpitRig(eye, view.yawDeg, -std::min(maxPitch, pitch));
	out.slot = view.slot;
	return out;
}

// Air movers often keep their map position on the ground. Missing hit nodes
// resolve to the root. Prefer the paired hit points, then the cockpit, then the
// elevated skeleton of a model with no named anchors. All inputs are sim poses.
struct FlightCentre {
	Vec3 root, sum{};
	int count = 0;
	void include(Vec3 node) {
		const Vec3 d = sub(node, root);
		if (d.z > 0.1f && std::isfinite(d.z) && d.x*d.x + d.y*d.y < 100.0f*100.0f &&
			(node.x != 0 || node.y != 0 || node.z != 0)) {
			sum = add(sum, node);
			++count;
		}
	}
	Vec3 centre(bool alreadyFlying, float fallbackHeight) const {
		if (count) return mul(sum, 1.0f / count);
		return add(root, {0, 0, alreadyFlying ? 0.0f : fallbackHeight});
	}
};

// Some imported helicopters use the ground path map. Their skeleton is
// suspended above the map anchor. Ignore the anchor itself and require a
// raised cluster, so a tank's antenna alone cannot move its hit volume.
inline bool raisedHull(const auto& nodes, float rootZ, float diameter) {
	int raised = 0;
	for (const auto& node : nodes) {
		const float dz = node.z - rootZ;
		if (!std::isfinite(dz) || dz <= 0.0f) continue;
		if (dz < diameter) return false;
		++raised;
	}
	return raised >= 2;
}

// The map anchor is already on the ground. Lose only the height built
// into the model, and use mission seconds so pause also freezes the fall.
inline float wreckDrop(float height, float seconds) {
	return seconds > 0 ? std::min(height, 4.905f * seconds * seconds) : 0.f;
}

// Only the animated rise above this chassis's standing pose belongs on
// the arm. A rise already carried by the map root is in the rig's base.
struct JumpHeight {
	float standing = 0;
	float sample(float relativeHeight, bool jumping, float fallback, bool fallen = false) {
		if (!jumping && !fallen && relativeHeight > 0.5f) standing = relativeHeight;
		return jumping ? std::max(0.f, relativeHeight - (standing > 0 ? standing : fallback)) : 0.f;
	}
};

// The camera can start inside the proxy at point-blank range. Aim through the
// nearest point on the ray in that case rather than dropping the contact.
inline std::optional<float> moverHit(Vec3 eye, Vec3 direction, Vec3 centre, float radius) {
	const Vec3 delta = sub(centre, eye);
	const float along = dot(delta, direction);
	if (along <= 0) return std::nullopt;
	const Vec3 miss = sub(delta, mul(direction, along));
	const float chord2 = radius * radius - dot(miss, miss);
	if (chord2 < 0) return std::nullopt;
	const float entry = along - std::sqrt(chord2);
	return entry > 0 ? entry : along;
}

// A chase camera can see behind its pilot. Start picking at the pilot's
// depth, so a hidden enemy crossing the arm cannot take the shot, and a
// close sphere straddling the muzzle plane does not send the bolt backwards.
inline std::optional<float> sightHit(const Rig& view, Vec3 centre, float radius, float halfHeight) {
	const float start = std::max(0.f, dot(sub(view.slot, view.eye), view.forward));
	const Vec3 origin = add(view.eye, mul(view.forward, start));
	if (halfHeight == radius) {
		return moverHit(origin, view.forward, centre, radius).transform([start](float t) { return start + t; });
	}
	// Flatten the proxy of a fallen mech while retaining its footprint.
	Vec3 delta = sub(centre, origin), axis = view.forward;
	delta.z *= radius / halfHeight;
	axis.z *= radius / halfHeight;
	const float scale = len(axis);
	return moverHit({}, mul(axis, 1.f / scale), delta, radius).transform([start, scale](float t) { return start + t / scale; });
}

// A sky miss must end at weapon range measured from the shooter. Counting
// from the eye loses an arm length in chase and exceeds range looking up.
inline float skyDistance(const Rig& view, Vec3 shooter, float reach) {
	const Vec3 delta = sub(shooter, view.eye);
	const float along = dot(delta, view.forward);
	const Vec3 side = sub(delta, mul(view.forward, along));
	const float halfChord = std::sqrt(std::max(0.f, reach * reach - dot(side, side)));
	return std::max(0.f, along + halfChord);
}

// Required elevation at the firing node, independent of the chase arm.
inline float shotElevation(Vec3 muzzle, Vec3 point) {
	const auto d = sub(point, muzzle);
	return deg(sim::atan2(d.z, std::sqrt(d.x * d.x + d.y * d.y)));
}

// MapData interpolates triangles on an XY grid, split along either diagonal.
// Between consecutive edge crossings both ray and ground are linear. A fixed
// stride alone can jump right over a crest, even on a very broad hill.
template<class Height>
std::optional<float> surfaceHit(Vec3 eye, Vec3 dir, float reach, float grid, float water, Height ground) {
	const auto buried = [&](float d) {
		const Vec3 p = add(eye, mul(dir, d));
		return p.z <= water || p.z <= ground(p);
	};
	if (buried(0)) return 0.f;
	struct Edge { float next, stride; };
	const auto edge = [&](float x, float v) -> Edge {
		if (std::abs(v) < 1.e-8f) return {reach, reach};
		const float boundary = v > 0 ? std::floor(x / grid) + 1 : std::ceil(x / grid) - 1;
		return {(boundary * grid - x) / v, grid / std::abs(v)};
	};
	Edge edges[] = {edge(eye.x, dir.x), edge(eye.y, dir.y),
		edge(eye.x + eye.y, dir.x + dir.y), edge(eye.x - eye.y, dir.x - dir.y)};
	float lo = 0;
	while (lo < reach) {
		float hi = std::min(reach, lo + 3.f);   // retain sampling for legacy curved surfaces
		for (auto e : edges) hi = std::min(hi, e.next);
		if (buried(hi)) {
			for (int i = 0; i < 12; ++i) {
				const float mid = (lo + hi) * 0.5f;
				(buried(mid) ? hi : lo) = mid;
			}
			return hi;
		}
		for (auto& e : edges) if (e.next <= hi) e.next += e.stride;
		lo = hi;
	}
	return std::nullopt;
}

// Leave both ends open. A missing hardpoint can resolve to the root on
// the ground, and the terrain hit rounds to the buried side.
template<class Trace>
bool surfaceBlocks(Vec3 from, Vec3 to, Trace trace) {
	const Vec3 delta = sub(to, from);
	const float distance = len(delta);
	if (distance <= 0.04f) return false;
	const auto dir = mul(delta, 1.f / distance);
	return trace(add(from, mul(dir, 0.02f)), dir, distance - 0.04f).has_value();
}

// Only draw-time occlusion. Keep a hostile target in front of the pilot visible even
// when it fills the sight. A friendly crossing the sight can be just beyond the slot.
inline bool obscuresPilot(Vec3 eye, Vec3 slot, Vec3 forward, const Blocker& body, bool friendly) {
	const Vec3 toMech = sub(slot, eye);
	const float arm = len(toMech);
	const Vec3 centre = add(body.c, {0, 0, body.h * 0.5f});
	const float depth = dot(sub(centre, eye), forward);
	const float mechDepth = dot(toMech, forward);
	if (!friendly && depth >= mechDepth) return false;
	const float dx = body.c.x - eye.x, dy = body.c.y - eye.y;
	if (dx*dx + dy*dy <= body.r * body.r && eye.z >= body.c.z && eye.z <= body.c.z + body.h) return true;
	if (depth < 0) return false;
	if (arm > 0.01f) {
		const float crossing = entryDistance(eye, mul(toMech, 1.0f / arm), body);
		if (crossing >= 0 && crossing <= arm) return true;
	}
	const float sight = entryDistance(eye, forward, body);
	return sight >= 0 && (sight <= mechDepth || (friendly && sight <= 4.0f * body.r));
}

// Foliage fade: a tree's leafy crown as an upright cylinder (foot xy, radius, z range in metres). The pilot view hides a whole tree while the line from
// the eye to the mech (or the eye alone) runs through its crown, so a mech standing in or under foliage stays visible.
struct Crown { Vec3 foot; float radius = 0.0f; float z0 = 0.0f; float z1 = 0.0f; };
inline bool pointInCrown(Vec3 p, const Crown& c, float margin) {
	const float dx = p.x - c.foot.x, dy = p.y - c.foot.y, r = c.radius + margin;
	return dx * dx + dy * dy <= r * r && p.z >= c.z0 - margin && p.z <= c.z1 + margin;
}
inline bool segmentTouchesCrown(Vec3 a, Vec3 b, const Crown& c, float margin) {
	const Vec3 d = sub(b, a);
	const float L = len(d);
	const int steps = static_cast<int>(clampf(L / 0.5f, 1.0f, 240.0f));
	for (int i = 0; i <= steps; ++i)
		if (pointInCrown(add(a, mul(d, static_cast<float>(i) / static_cast<float>(steps))), c, margin)) return true;
	return false;
}

}
