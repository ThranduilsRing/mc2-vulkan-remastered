// Lane 757/1044 (Astra HIGH 12-19 #78): pure mover sim rules. Trigger: code/mover_sim_rules.h, code/mech_move.cpp.
#include "doctest.h"
#include "mover_sim_rules.h"

// #78: a forward pivot turns toward the waypoint, limited to the per-frame rate, for either side.
TEST_CASE("mover sim rules/#78 forward pivot turns toward the waypoint") {
    using mc2::mover_sim::clampPivotTurn;
    CHECK(clampPivotTurn(-30.0f, 2.0f) == doctest::Approx(-2.0f));   // waypoint at +30 deg: turn -2, not +2
    CHECK(clampPivotTurn(30.0f, 2.0f) == doctest::Approx(2.0f));
    CHECK(clampPivotTurn(-1.5f, 2.0f) == doctest::Approx(-1.5f));
    CHECK(clampPivotTurn(1.5f, 2.0f) == doctest::Approx(1.5f));
    CHECK(clampPivotTurn(-30.0f, 0.0f) == doctest::Approx(0.0f));
}

// #78: the pivotTo loop (turn while the waypoint is more than 5 deg off) with a wanted turn of -30 deg ends after
// about 25 deg of turning the short way, not after 330 deg the long way.
TEST_CASE("mover sim rules/#78 a wanted turn of -30 deg turns the short way") {
    using mc2::mover_sim::clampPivotTurn;
    float relFacing = 30.0f;   // turnRate = -relFacing = -30
    float turned = 0.0f;
    int frames = 0;
    while ((relFacing < -5.0f || relFacing > 5.0f) && frames < 1000) {
        const float turn = clampPivotTurn(-relFacing, 2.0f);
        relFacing += turn;
        if (relFacing > 180.0f) relFacing -= 360.0f;
        if (relFacing < -180.0f) relFacing += 360.0f;
        turned += turn;
        ++frames;
    }
    CHECK(turned == doctest::Approx(-26.0f));
    CHECK(frames == 13);
}
