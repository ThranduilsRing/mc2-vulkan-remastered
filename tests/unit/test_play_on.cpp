// The host plays on when the guest is gone: the table of reasons and the guest's commander after it.
#include "doctest.h"
#include "../../code/net/play_on.h"

#include <iterator>

namespace {
using namespace mc2::net;
using namespace mc2::net::playon;
constexpr StopReason reasons[] = {StopReason::Lost, StopReason::Left, StopReason::Desync, StopReason::Version, StopReason::Fault,
    StopReason::Self, StopReason::LoadStall, StopReason::PeerStall, StopReason::Unconfirmed};
// Written out apart from the code: only these three reasons may play on, and only for the host of a running co-op match.
constexpr bool mayPlayOn(StopReason why) { return why == StopReason::Left || why == StopReason::Lost || why == StopReason::PeerStall; }
static_assert(std::size(reasons) == static_cast<std::size_t>(StopReason::Unconfirmed) + 1, "every StopReason is in the table below");
}

TEST_CASE("play on: every reason, co-op or not, host or guest, running or not") {
    for (const auto why : reasons)
        for (const bool coop : {false, true})
            for (const bool host : {false, true})
                for (const bool running : {false, true}) {
                    const auto want = coop && host && running && mayPlayOn(why) ? After::PlayOn : After::Menu;
                    CHECK(afterStop(why, coop, host, running) == want);
                }
}

TEST_CASE("play on: the reasons that never play on") {
    for (const auto why : {StopReason::Desync, StopReason::Version, StopReason::Fault, StopReason::Self, StopReason::LoadStall, StopReason::Unconfirmed})
        CHECK(afterStop(why, true, true, true) == After::Menu);
    for (const auto why : {StopReason::Left, StopReason::Lost, StopReason::PeerStall})
        CHECK(afterStop(why, true, true, true) == After::PlayOn);
}

TEST_CASE("play on: the guest's commander becomes the host's") {
    mc2::owner::Seats seats;
    seats.commander = {0, 3};
    CHECK(commanderAfter(0, seats) == 0);
    CHECK(commanderAfter(3, seats) == 0);
    CHECK(commanderAfter(1, seats) == 1);
    CHECK(commanderAfter(2, seats) == 2);
}

TEST_CASE("play on: unset seats change no id") {
    const mc2::owner::Seats seats;
    for (const int id : {-1, 0, 1, 2, 3, 7}) CHECK(commanderAfter(id, seats) == id);
}
