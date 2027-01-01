// mclib/pose_carry.h: the carried gap stays continuous at a cut, only shrinks, and depends on simulation time alone.
#include "doctest.h"
#include "alloc_probe.h"
#include "mclib/pose_carry.h"

#include <chrono>

using namespace mc2carry;

namespace {
constexpr float kSpan = 0.2f;
const glm::vec3 kUp(0.0f, 1.0f, 0.0f);

Pose one(float yawDeg, float scale = 1.0f, std::uint32_t skel = 1)
{
	Pose p;
	p.skeleton = skel;
	p.joints.resize(1);
	p.joints[0].r = glm::angleAxis(glm::radians(yawDeg), kUp);
	p.joints[0].s = glm::vec3(scale);
	return p;
}
// Signed turn from b to a in degrees about the up axis.
float turn(const Pose& a, const Pose& b) { return glm::degrees(detail::rotVec(a.joints[0].r * glm::inverse(b.joints[0].r)).y); }
bool same(const Pose& a, const Pose& b) { return a.joints[0].r == b.joints[0].r && a.joints[0].s == b.joints[0].s; }

struct Out { Pose p; float lift; };

// A displayed joint turning at `rate` until a cut at frame `hz` (and a second one at `second`), then following a target
// that jumped by `jump` degrees and `lift` metres at each cut.
struct Sim {
	float hz = 60, rate = 0, jump = 40, lift = 0, targetRate = 0, scale = 1;
	int second = 0;
	bool flip = false;
	std::uint32_t skel = 1;
	Carry c;

	int cutsBy(int f) const { return (f >= (int)hz) + (second && f >= second); }
	Pose target(float t, int k) const
	{
		Pose p = one(k ? rate + targetRate * (t - 1.0f) + jump * float(k) : rate * t, k ? scale : 1.0f, k ? skel : 1);
		p.joints[0].r = k && flip ? -p.joints[0].r : p.joints[0].r;
		return p;
	}
	Out step(int f)
	{
		const float t = f / hz, dt = 1.0f / hz;
		const int k = cutsBy(f);
		Out o{target(t, k), lift * float(k)};
		if (k && (f == (int)hz || f == second))
			c.cut(o.p, o.lift, target(t - dt, k), o.lift, t, dt, kSpan);
		c.apply(o.p, o.lift, t);
		c.record(o.p, o.lift, t);
		return o;
	}
	std::vector<Out> run(int frames) { std::vector<Out> out; for (int f = 0; f < frames; ++f) out.push_back(step(f)); return out; }
	// Target dt after the cut with the carry on it; the carry state is fixed once the cut is made.
	Pose at(float dt) const { Pose p = target(1.0f + dt, 1); float l = 0; c.apply(p, l, 1.0f + dt); return p; }
};

// Largest picture-to-picture change of `of` over the 30 pictures after the cut.
template <class F> float maxStep(const std::vector<Out>& o, F of)
{
	float m = 0;
	for (int i = 60; i < 90; ++i) m = std::max(m, std::abs(of(o[i], o[i - 1])));
	return m;
}
float yawStep(const Out& a, const Out& b) { return turn(a.p, b.p); }
float liftStep(const Out& a, const Out& b) { return a.lift - b.lift; }

#define ROW(text) MESSAGE("pose carry " << text)
} // namespace

TEST_CASE("pose carry: the cut is smooth and keeps the speed on screen")
{
	Sim s, f{.flip = true}, t{.rate = 120}, l{.jump = 0, .lift = 0.3f}, d{.jump = 0, .lift = 0.3f, .second = 66};
	const float peak = maxStep(s.run(90), yawStep), flipped = maxStep(f.run(90), yawStep);
	ROW("row1 largest step deg " << peak << ", row5 with flipped sign " << flipped);
	CHECK(peak <= 6.5f); CHECK(flipped == doctest::Approx(peak).epsilon(1e-4));

	auto ot = t.run(90);
	const float before = turn(ot[59].p, ot[58].p), at = turn(ot[60].p, ot[59].p);
	ROW("row2 step before / at deg " << before << " / " << at);
	CHECK(std::abs(at - before) <= 0.5f);

	const float rise = maxStep(l.run(90), liftStep);
	ROW("row6 largest step m " << rise);
	CHECK(rise <= 0.05f);
	auto od = d.run(90);
	ROW("row7 height step before / at m " << od[65].lift - od[64].lift << " / " << od[66].lift - od[65].lift);
	CHECK(od[66].lift - od[65].lift <= od[65].lift - od[64].lift + 0.005f);
}

TEST_CASE("pose carry: the gap only shrinks")
{
	for (float rate : {-120.0f, 2000.0f}) {	// away from the target; closing at ten times gap/span
		Sim s{.rate = rate};
		auto o = s.run(90);
		float first = 0, hi = -1e9f, lo = 1e9f;
		for (int i = 60; i < 90; ++i) {
			const float shrink = -turn(o[i].p, s.target(i / s.hz, 1));	// the gap starts at -40
			first = i == 60 ? shrink : first;
			hi = std::max(hi, shrink);
			lo = std::min(lo, shrink);
		}
		ROW("row3/3b rate " << rate << " first / highest / lowest " << first << " / " << hi << " / " << lo);
		CHECK(hi <= first + 1e-3f); CHECK(lo >= -1e-3f);
	}
}

TEST_CASE("pose carry: other skeleton, moving target, time standing, picture rate")
{
	Sim s{.skel = 2}, m{.targetRate = 90}, w, ref{.rate = 120};
	auto os = s.run(90);
	for (int i = 60; i < 90; ++i)
		CHECK(same(os[i].p, s.target(i / s.hz, 1)));
	ROW("row3c skeleton 2 gets the target bit for bit: " << same(os[89].p, s.target(89 / s.hz, 1)));
	auto om = m.run(90);
	const float err = std::abs(turn(om[72].p, m.target(72 / m.hz, 1)));	// span is 12 pictures
	ROW("row4 error deg " << err);
	CHECK(err < 0.01f);

	w.run(66);
	const Out a = w.step(65);
	for (int i = 0; i < 120; ++i)	// two seconds of pictures at one simulation time
		CHECK(same(w.step(65).p, a.p));
	ROW("row8 pose unchanged after 120 pictures at one time: " << same(w.step(65).p, a.p));

	ref.run(61);
	for (float hz : {15.0f, 30.0f, 144.0f, 240.0f}) {	// 15 and 240 are time scale 4 and 0.25 at 60 pictures
		Sim v{.hz = hz, .rate = 120};
		v.run((int)hz + 1);
		const float d = std::abs(turn(v.at(0.1f), ref.at(0.1f)));
		ROW("row9/10 pose at 0.1 s, difference deg at Hz " << hz << ": " << d);
		CHECK(d <= 0.01f);
	}
}

TEST_CASE("pose carry: records, scale, stale history, no cut")
{
	Carry a, b, st;
	const Pose p = one(10), q = one(80);
	Pose ta = one(0), tb = one(0), got = q;
	float lift = 0;
	a.record(p, 0, 1.0f);
	b.record(p, 0, 1.0f);
	b.record(q, 0, 1.0f);	// same time: ignored
	for (Carry* c : {&a, &b}) c->cut(one(0), 0, one(0), 0, 1.01f, 0.0f, kSpan);
	a.apply(ta, lift, 1.05f);
	b.apply(tb, lift, 1.05f);
	CHECK(same(ta, tb));
	CHECK((turn(ta, one(0)) > 0.0f && turn(ta, one(0)) < 10.0f));	// one record: the gap is the displayed pose against the target, still part-way

	Sim s{.jump = 0, .scale = 1.2f}, n;
	auto o = s.run(90);
	CHECK(o[60].p.joints[0].s.x == doctest::Approx(1.0f).epsilon(1e-4));
	CHECK(o[89].p.joints[0].s.x == 1.2f);
	auto on = n.run(60);	// no cut ever
	for (int i = 0; i < 60; ++i)
		CHECK(same(on[i].p, n.target(i / n.hz, 0)));

	st.record(p, 0, 1.0f);
	st.record(p, 0, 1.01f);
	st.cut(q, 0, q, 0, 1.22f, 0.0f, kSpan);	// 0.21 s after the last record
	st.apply(got, lift, 1.23f);
	CHECK(same(got, q));
	ROW("row11 same-time record ignored " << same(ta, tb) << ", row12 scale at cut / end " << o[60].p.joints[0].s.x << " / " << o[89].p.joints[0].s.x << ", row13 stale history " << same(got, q) << ", row14 no cut " << same(on[59].p, n.target(59 / n.hz, 0)));
}

TEST_CASE("pose carry: 100 joints cost little and a cut allocates nothing")
{
	Pose p = one(10, 1.0f, 7), shown = one(50, 1.0f, 7);
	p.joints.assign(100, p.joints[0]);
	shown.joints.assign(100, shown.joints[0]);
	Carry c;
	c.record(shown, 0.1f, 0.9f);
	c.record(shown, 0.1f, 0.95f);
	c.cut(p, 0, p, 0, 1.0f, 0.0f, kSpan);
	Pose work = p; float lift = 0;
	const auto t0 = std::chrono::steady_clock::now();
	for (int i = 0; i < 10000; ++i) { work.joints = p.joints; c.apply(work, lift, 1.1f); }
	const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 10000;
	ROW("row15 microseconds per apply " << us);
	CHECK(us <= 20.0);

	ScopedLeakCheck leak;
	for (int i = 0; i < 1000; ++i) {
		const float now = 2.0f + 0.01f * float(i);
		c.record(shown, 0.1f, now);
		c.cut(p, 0, p, 0, now + 0.005f, 0.01f, kSpan);
	}
	CHECK_FALSE(leak.allocated());
	ROW("row16 allocations in 1000 cuts: " << leak.allocated());
}
