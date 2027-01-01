// Co-op order authority (code/coop_authority.h): who may order which unit.
#include "doctest.h"
#include "../../code/coop_authority.h"

#include <array>
#include <cstring>
#include <initializer_list>

namespace {
using namespace mc2::owner;
constexpr Seats pair{{0, 3}};
constexpr Recipient own0{0, 0, true, false, true, true};
constexpr Recipient own3{3, 0, true, false, true, true};
Refusal ask(const Seats& s, int seat, int issuer, std::initializer_list<Recipient> r) {
    return mayOrder(s, seat, issuer, std::span<const Recipient>(r.begin(), r.size()));
}
Recipient with(Recipient r, bool Recipient::*field, bool value) { r.*field = value; return r; }
static_assert(mayOrder(Seats{}, 0, 0, std::span<const Recipient>(&own0, 1)) == Refusal::none);
static_assert(mayOrder(pair, 1, 0, std::span<const Recipient>(&own0, 1)) == Refusal::issuerNotSendersCommander);
}  // namespace

TEST_CASE("coop authority: each player orders the own lance") {
    CHECK(ask(pair, 0, 0, {own0, own0}) == Refusal::none);
    CHECK(ask(pair, 1, 3, {own3}) == Refusal::none);
    CHECK(ask(Seats{}, 0, 0, {own0}) == Refusal::none);
}

TEST_CASE("coop authority: nobody orders as the partner") {
    CHECK(ask(pair, 1, 0, {own0}) == Refusal::issuerNotSendersCommander);
    CHECK(ask(pair, 0, 3, {own3}) == Refusal::issuerNotSendersCommander);
}

TEST_CASE("coop authority: one foreign unit refuses the whole order") {
    CHECK(ask(pair, 0, 0, {own0, own0, own0, own3}) == Refusal::recipientOfOtherCommander);
    CHECK(ask(pair, 0, 0, {own3, own0}) == Refusal::recipientOfOtherCommander);
}

TEST_CASE("coop authority: a unit that cannot take orders now") {
    CHECK(ask(pair, 0, 0, {own0, with(own0, &Recipient::destroyed, true)}) == Refusal::recipientNotPlayable);
    CHECK(ask(pair, 0, 0, {with(own0, &Recipient::awake, false)}) == Refusal::recipientNotPlayable);
    CHECK(ask(pair, 0, 0, {with(own0, &Recipient::onGui, false)}) == Refusal::recipientNotPlayable);
    CHECK(ask(pair, 0, 0, {with(own0, &Recipient::exists, false)}) == Refusal::recipientNotPlayable);
}

TEST_CASE("coop authority: an unresolved recipient is refused before its team or commander is read") {
    const Recipient gone{-1, -1, false, false, false, false};
    CHECK(ask(pair, 0, 0, {own0, gone, own0}) == Refusal::recipientNotPlayable);
}

TEST_CASE("coop authority: team 0 only") {
    Recipient ally = own0;
    ally.team = 1;
    CHECK(ask(pair, 0, 0, {ally}) == Refusal::recipientNotOnTeam0);
}

TEST_CASE("coop authority: the edges") {
    CHECK(ask(pair, 0, 0, {}) == Refusal::noRecipient);
    CHECK(ask(pair, 2, 0, {own0}) == Refusal::senderNotASeat);
    CHECK(ask(pair, -1, 0, {own0}) == Refusal::senderNotASeat);
    CHECK(ask(Seats{}, 1, none, {own0}) == Refusal::senderNotASeat);   // an empty seat never matches issuer none
}

TEST_CASE("coop authority: the first fault wins") {
    CHECK(ask(pair, 1, 0, {with(own0, &Recipient::destroyed, true)}) == Refusal::issuerNotSendersCommander);
    CHECK(ask(pair, 2, 7, {}) == Refusal::senderNotASeat);
    CHECK(ask(pair, 0, 0, {}) == Refusal::noRecipient);
    Recipient bad = own3;
    bad.team = 1;
    bad.destroyed = true;
    CHECK(ask(pair, 0, 0, {bad}) == Refusal::recipientNotOnTeam0);
    bad.team = 0;
    CHECK(ask(pair, 0, 0, {bad}) == Refusal::recipientOfOtherCommander);
}

TEST_CASE("coop authority: every refusal has its sentence") {
    constexpr std::array all{Refusal::senderNotASeat, Refusal::issuerNotSendersCommander, Refusal::noRecipient,
        Refusal::recipientNotOnTeam0, Refusal::recipientOfOtherCommander, Refusal::recipientNotPlayable};
    for (auto r : all) CHECK(std::strlen(text(r)) > 0);
    CHECK(std::strcmp(text(Refusal::recipientNotPlayable), "That unit cannot take orders now.") == 0);
    CHECK(std::strcmp(text(Refusal::noRecipient), "MP forged order source, tick or sequence") == 0);
    static_assert(text(Refusal::none)[0] == '\0');
}
