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

// Objective lines wait for a free voice (and replace an older waiting one). The repair-complete line waits too, but never
// takes the place of a waiting objective line; every other Betty line is dropped.
enum class BettyLine { Play, Wait, Drop };

inline BettyLine bettyLine( bool isObjectiveLine, bool isRepairComplete, bool voicesFree, bool objectiveWaiting )
{
	if ( voicesFree )
		return BettyLine::Play;
	if ( isObjectiveLine )
		return BettyLine::Wait;
	if ( isRepairComplete && !objectiveWaiting )
		return BettyLine::Wait;
	return BettyLine::Drop;
}

// The accept click sounds only for an order that was issued; a refusal has already played its own refusal sound.
inline bool acceptClickPlays( bool orderIssued )
{
	return orderIssued;
}

enum class PurchaseSound { Select, Refused };

// Select for a mech that was bought; a refusal gets the refusal sound instead.
inline PurchaseSound purchaseSound( bool bought )
{
	return bought ? PurchaseSound::Select : PurchaseSound::Refused;
}

// A salvage click on a target that cannot be salvaged is refused with a sound, only when the player gave the order.
inline bool salvageRefusalPlays( bool canSalvage, bool playerOrder )
{
	return !canSalvage && playerOrder;
}

}
