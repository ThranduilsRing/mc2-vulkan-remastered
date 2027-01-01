#pragma once
// Pose carry: when the animation target changes (new clip, new state), the pose the player sees must not jump.
// The caller records the pose it DISPLAYED; on a change, cut() measures how far the new target is from where the
// picture would have been, and apply() adds what is left of that gap on top of the new target each picture until
// the gap is gone. Pure glm, no game types; time is elapsed simulation seconds (never a picture count), so frame
// rate, picture interpolation and time scale change nothing.
#include "math/glm_config.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mc2carry {

struct Joint {
	glm::vec3 t{0.0f};		// move to the parent
	glm::quat r{};			// turn to the parent
	glm::vec3 s{1.0f};		// scale to the parent
};

struct Pose {
	std::uint32_t skeleton = 0;	// equal joint counts do not make two skeletons the same
	std::vector<Joint> joints;
};

namespace detail {

// A record older than this means the carry lost its history (pause in the caller, actor off screen).
constexpr float kStaleSeconds = 0.2f;
// Quintic gap with start speed v0 and zero end speed and acceleration stays on one side of zero while
// -v0 * span / gap0 <= 2.5: at 2.5 the polynomial in s has its last root exactly at s = 1.
constexpr float kMaxClosing = 2.5f;
constexpr float kTiny = 1e-12f;

// Shortest-arc rotation vector (axis * angle, angle in [0, pi]); q and -q are the same turn.
inline glm::vec3 rotVec(glm::quat q)
{
	if (q.w < 0.0f)
		q = -q;
	const glm::vec3 v(q.x, q.y, q.z);
	const float len = glm::length(v);
	if (len < 1e-9f)
		return v * 2.0f;
	return v * (2.0f * std::atan2(len, q.w) / len);
}

inline glm::quat expRot(const glm::vec3& v)
{
	const float a = glm::length(v);
	if (a < 1e-9f)
		return glm::quat(1.0f, v.x * 0.5f, v.y * 0.5f, v.z * 0.5f);
	const float half = 0.5f * a;
	const float k = std::sin(half) / a;
	return glm::quat(std::cos(half), v.x * k, v.y * k, v.z * k);
}

} // namespace detail

class Carry {
public:
	void reset()
	{
		m_count = 0;
		m_active = false;
	}

	// Adds what is left of the gap to the freshly computed target pose. Does nothing without a carry.
	void apply(Pose& pose, float& lift, float now) const
	{
		if (!m_active || pose.skeleton != m_skeleton || pose.joints.size() != m_joints)
			return;
		const float tau = now - m_cutTime;
		if (tau < 0.0f || tau >= m_span)
			return;
		const float s = tau / m_span;
		const float s2 = s * s, s3 = s2 * s;
		const float h0 = 1.0f - 10.0f * s3 + 15.0f * s3 * s - 6.0f * s3 * s2;
		const float h1 = s - 6.0f * s3 + 8.0f * s3 * s - 3.0f * s3 * s2;
		for (std::size_t i = 0; i < m_joints; ++i) {
			Joint& j = pose.joints[i];
			const std::size_t g = 3 * i;
			j.t += m_gap[g] * (h0 - m_closing[g] * h1);
			j.r = detail::expRot(m_gap[g + 1] * (h0 - m_closing[g + 1] * h1)) * j.r;
			j.s += m_gap[g + 2] * (h0 - m_closing[g + 2] * h1);
		}
		const std::size_t l = 3 * m_joints;
		lift += m_gap[l].x * (h0 - m_closing[l] * h1);
	}

	// Stores the completed displayed pose (after grounding, torso and weapon turns removed).
	void record(const Pose& pose, float lift, float now)
	{
		if (m_count > 0) {
			if (now <= m_time[1])
				return;
			if (now - m_time[1] > detail::kStaleSeconds || pose.skeleton != m_skeleton || pose.joints.size() != m_joints)
				reset();
		}
		if (m_count == 0) {
			m_skeleton = pose.skeleton;
			m_joints = pose.joints.size();
			m_pose[0].reserve(m_joints);
			m_pose[1].reserve(m_joints);
			m_gap.resize(3 * m_joints + 1);
			m_closing.resize(3 * m_joints + 1);
		}
		m_pose[0] = m_pose[1];
		m_lift[0] = m_lift[1];
		m_time[0] = m_time[1];
		m_pose[1] = pose.joints;
		m_lift[1] = lift;
		m_time[1] = now;
		if (m_count < 2)
			++m_count;
	}

	// The target changed at `now`. targetBefore is the target one sample earlier, targetDt seconds back.
	void cut(const Pose& target, float targetLift, const Pose& targetBefore, float targetLiftBefore, float now,
		float targetDt, float span)
	{
		m_active = false;
		if (m_count == 0 || span <= 0.0f)
			return;
		if (now - m_time[1] > detail::kStaleSeconds || target.skeleton != m_skeleton || target.joints.size() != m_joints) {
			reset();
			return;
		}
		const float ahead = std::max(0.0f, now - m_time[1]);
		const float dtShown = m_time[1] - m_time[0];
		const bool haveShown = m_count == 2 && dtShown > 0.0f;
		const bool haveTarget = targetDt > 0.0f && targetBefore.skeleton == m_skeleton && targetBefore.joints.size() == m_joints;
		const float invShown = haveShown ? 1.0f / dtShown : 0.0f;
		const float invTarget = haveTarget ? 1.0f / targetDt : 0.0f;

		for (std::size_t i = 0; i < m_joints; ++i) {
			const Joint& d2 = m_pose[1][i];
			const Joint& d1 = haveShown ? m_pose[0][i] : d2;
			const Joint& tg = target.joints[i];
			const Joint& tb = haveTarget ? targetBefore.joints[i] : tg;
			const std::size_t g = 3 * i;

			const glm::vec3 shownT = haveShown ? (d2.t - d1.t) * invShown : glm::vec3(0.0f);
			const glm::vec3 shownR = haveShown ? detail::rotVec(d2.r * glm::inverse(d1.r)) * invShown : glm::vec3(0.0f);
			const glm::vec3 shownS = haveShown ? (d2.s - d1.s) * invShown : glm::vec3(0.0f);
			const glm::vec3 tgtT = haveTarget ? (tg.t - tb.t) * invTarget : glm::vec3(0.0f);
			const glm::vec3 tgtR = haveTarget ? detail::rotVec(tg.r * glm::inverse(tb.r)) * invTarget : glm::vec3(0.0f);
			const glm::vec3 tgtS = haveTarget ? (tg.s - tb.s) * invTarget : glm::vec3(0.0f);

			const glm::quat shownNow = detail::expRot(shownR * ahead) * d2.r;
			setGroup(g, (d2.t + shownT * ahead) - tg.t, shownT - tgtT, span);
			setGroup(g + 1, detail::rotVec(shownNow * glm::inverse(tg.r)), shownR - tgtR, span);
			setGroup(g + 2, (d2.s + shownS * ahead) - tg.s, shownS - tgtS, span);
		}
		float shownLift = m_lift[1];
		float shownLiftSpeed = 0.0f;
		if (haveShown)
			shownLiftSpeed = (m_lift[1] - m_lift[0]) * invShown;
		shownLift += shownLiftSpeed * ahead;
		const float tgtLiftSpeed = haveTarget ? (targetLift - targetLiftBefore) * invTarget : 0.0f;
		setGroup(3 * m_joints, glm::vec3(shownLift - targetLift, 0.0f, 0.0f), glm::vec3(shownLiftSpeed - tgtLiftSpeed, 0.0f, 0.0f), span);

		m_cutTime = now;
		m_span = span;
		m_active = true;
	}

private:
	// gap speed is clamped on its component along the gap: it may only close, at most 2.5 gap/span.
	void setGroup(std::size_t at, const glm::vec3& gap, const glm::vec3& speed, float span)
	{
		const float len2 = glm::dot(gap, gap);
		float k = 0.0f;
		if (len2 > detail::kTiny)
			k = std::clamp(-glm::dot(speed, gap) / len2 * span, 0.0f, detail::kMaxClosing);
		m_gap[at] = gap;
		m_closing[at] = k;
	}

	std::vector<Joint> m_pose[2];	// last two completed displayed poses, older first
	float m_lift[2] = {0.0f, 0.0f};
	float m_time[2] = {0.0f, 0.0f};
	int m_count = 0;
	std::uint32_t m_skeleton = 0;
	std::size_t m_joints = 0;
	std::vector<glm::vec3> m_gap;	// per joint: move, turn (rotation vector), scale; last entry: lift in x
	std::vector<float> m_closing;	// start closing speed in gap/span, as a fraction of the gap
	float m_cutTime = 0.0f;
	float m_span = 0.0f;
	bool m_active = false;
};

} // namespace mc2carry
