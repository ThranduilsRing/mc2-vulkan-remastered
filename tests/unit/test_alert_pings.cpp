// ACCESS-06 slice 1: tactical-map alert pings (code/alert_pings.h). Offline, header-only; the radio hook and the tac-map
// rings are proved in game (AlertPings on), not here.
#include "doctest.h"
#include "../../code/alert_pings.h"

using namespace mc2::alerts;

TEST_CASE("alert pings: only calls for help ping") {
    CHECK(isAlertCall(RADIO_UNDER_ATTACK));
    CHECK(isAlertCall(RADIO_UNDER_AIRSTRIKE));
    CHECK(isAlertCall(RADIO_HITTING_MINES));
    CHECK(isAlertCall(RADIO_CRIPPLED));
    for (long id : {static_cast<long>(RADIO_ACK), static_cast<long>(RADIO_TARGET_ACK), static_cast<long>(RADIO_TAUNT),
                    static_cast<long>(RADIO_MECH_DEAD), static_cast<long>(RADIO_CALLSIGN)})
        CHECK_FALSE(isAlertCall(id));
}

TEST_CASE("alert pings: a ping lives kLifeSeconds, pulses and fades") {
    PingList list;
    int pilot = 0;
    list.push(&pilot, 10.f, 20.f, 0.f, 100.0);
    REQUIRE(list.pings().size() == 1);
    CHECK(radiusAt(0.0) == kMinRadius);
    CHECK(radiusAt(kPulseSeconds * 0.5) == doctest::Approx((kMinRadius + kMaxRadius) * 0.5f));
    CHECK(radiusAt(kPulseSeconds) == kMinRadius);   // the next pulse starts small again
    CHECK(alphaAt(0.0) == 1.f);
    CHECK(alphaAt(kLifeSeconds) == 0.f);
    list.expire(100.0 + kLifeSeconds - 0.01);
    CHECK(list.pings().size() == 1);
    list.expire(100.0 + kLifeSeconds);
    CHECK(list.pings().empty());
}

TEST_CASE("alert pings: the same pilot restarts its ping, the list is bounded") {
    PingList list;
    int pilots[kMaxPings + 2] = {};
    list.push(&pilots[0], 1.f, 1.f, 0.f, 0.0);
    list.push(&pilots[0], 5.f, 6.f, 0.f, 2.0);
    REQUIRE(list.pings().size() == 1);
    CHECK(list.pings()[0].x == 5.f);
    CHECK(list.pings()[0].born == 2.0);
    for (std::size_t i = 1; i < kMaxPings + 2; ++i) list.push(&pilots[i], 0.f, 0.f, 0.f, 3.0);
    CHECK(list.pings().size() == kMaxPings);
    CHECK(list.pings().front().key != &pilots[0]);   // the oldest gave way
    list.push(&pilots[2], 0.f, 0.f, 0.f, 3.1);       // a refreshed ping is the newest, not the next to go
    list.push(&pilots[0], 0.f, 0.f, 0.f, 3.2);
    CHECK(list.pings().front().key == &pilots[4]);
}

TEST_CASE("alert pings: requests are bounded and ignore null pilots") {
    pendingPilots().clear();
    request(nullptr, 0.f, 0.f, 0.f, 0.0);
    CHECK(pendingPilots().empty());
    int pilot = 0;
    for (int i = 0; i < 100; ++i) request(&pilot, 0.f, 0.f, 0.f, 0.0);
    CHECK(pendingPilots().size() == 64);
    request(&pilot, 1.f, 2.f, 3.f, 10.0);   // the 64 queued calls ran out: the fresh one is kept, and alone
    REQUIRE(pendingPilots().size() == 1);
    CHECK(pendingPilots()[0].x == 1.f);
    CHECK(pendingPilots()[0].when == 10.0);
    pendingPilots().clear();
}
