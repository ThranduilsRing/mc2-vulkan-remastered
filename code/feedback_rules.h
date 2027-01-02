// code/feedback_rules.h -- the rules that decide whether a pilot, a repair offer or Betty answers. Pure and header-only so
// tests/unit/test_order_feedback.cpp checks each case without the engine.
#pragma once

namespace mc2::feedback {

// The radio message ids the rule singles out; the caller fills them from its own enum.
struct RadioIds {
	long weaponsOut, sensorContact, underAttack;
	long targetAck, moveBlocked, illegalOrder;   // exempt from the same-message limit
};

enum class RadioCall {
	Speak,
	Limited,          // dropped before the per-kind time stamp is taken
	LimitedAfterStamp // dropped as a repeat, but the per-kind stamp (weapons-out flag, contact or under-fire time) is still taken
};

// Strict comparisons throughout: a message exactly on its border passes.
inline RadioCall radioCallLimited( long message, long lastMessage, double lastMessageTime, double now, double lastContact,
	double lastUnderFire, bool weaponsOut, const RadioIds& ids )
{
	if ( message == ids.weaponsOut && weaponsOut )
		return RadioCall::Limited;
	if ( message == ids.sensorContact && lastContact > now - 15.0 )
		return RadioCall::Limited;
	if ( message == ids.underAttack && lastUnderFire > now - 20.0 )
		return RadioCall::Limited;

	const bool exempt = message == ids.targetAck || message == ids.moveBlocked || message == ids.illegalOrder;
	if ( !exempt && lastMessage == message && lastMessageTime > now - 10.0 )
		return RadioCall::LimitedAfterStamp;
	return RadioCall::Speak;
}

// A repair offer for a mover: alive, not an enemy, and either in need of a refit or the buddy of the one selected repair unit.
inline bool repairOffered( bool alive, bool enemy, bool needsRefit, bool isOwnBuddy )
{
	if ( enemy || !alive )
		return false;
	return needsRefit || isOwnBuddy;
}

inline bool bayOffered( float refitPoints, bool anySelectedNeedsRefit )
{
	return refitPoints > 0.0f && anySelectedNeedsRefit;
}

// Objective lines wait for a free voice (and replace an older waiting one); every other Betty line is dropped.
enum class BettyLine { Play, Wait, Drop };

inline BettyLine bettyLine( bool isObjectiveLine, bool voicesFree )
{
	if ( voicesFree )
		return BettyLine::Play;
	return isObjectiveLine ? BettyLine::Wait : BettyLine::Drop;
}

}
