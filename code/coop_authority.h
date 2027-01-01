// Who may order which unit when two people play one side (co-op): one pure question over the seats, no engine types, so both PCs
// and tests/unit/test_coop_authority.cpp run the same code. It does NOT decide today's match, where both players share commander 0
// (Seats{} = {0, none}): that match must not call it. A caller asks only when the second seat has a commander.
#pragma once
#include "unit_owner.h"

#include <span>

namespace mc2::owner {
// One submitted recipient, read now. Fields other than exists mean nothing while exists is false (an unresolved reference).
struct Recipient { int commander; int team; bool exists, destroyed, awake, onGui; };

enum class Refusal {
    none, senderNotASeat, issuerNotSendersCommander, noRecipient, recipientNotOnTeam0,
    recipientOfOtherCommander, recipientNotPlayable
};

// The first fault, in this fixed order, so both PCs name the same one:
//   a. the sender's seat is a seat of this match (in range, with a commander);
//   b. the issuer is exactly the commander of the sender's seat;
//   c. there is at least one recipient;
//   then every recipient, first to last, and one bad one refuses the whole order:
//   0. it exists (an unresolved one is recipientNotPlayable before its team or commander is read);
//   d. it is on team 0;
//   e. its commander now is the issuer;
//   f. it is playable: not destroyed, awake and on the GUI.
constexpr Refusal mayOrder(const Seats& seats, int senderSeat, int issuerCommander, std::span<const Recipient> recipients) {
    if (senderSeat < 0 || senderSeat >= seatCount || seats.commander[senderSeat] == none) return Refusal::senderNotASeat;
    if (issuerCommander != seats.commander[senderSeat]) return Refusal::issuerNotSendersCommander;
    if (recipients.empty()) return Refusal::noRecipient;
    for (const Recipient& r : recipients) {
        if (!r.exists) return Refusal::recipientNotPlayable;
        if (r.team != 0) return Refusal::recipientNotOnTeam0;
        if (r.commander != issuerCommander) return Refusal::recipientOfOtherCommander;
        if (r.destroyed || !r.awake || !r.onGui) return Refusal::recipientNotPlayable;
    }
    return Refusal::none;
}

// The wire's own sentence for every refusal but one; none has no text.
constexpr const char* text(Refusal refusal) {
    switch (refusal) {
    case Refusal::none: return "";
    case Refusal::recipientNotPlayable: return "That unit cannot take orders now.";
    case Refusal::senderNotASeat:
    case Refusal::issuerNotSendersCommander:
    case Refusal::noRecipient:
    case Refusal::recipientNotOnTeam0:
    case Refusal::recipientOfOtherCommander: return "MP forged order source, tick or sequence";
    }
    return "";
}
}  // namespace mc2::owner
