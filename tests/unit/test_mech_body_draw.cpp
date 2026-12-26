#include "doctest.h"
#include "../../mclib/mech_body_draw.h"

// mechBodyDraw(renderVis, shownModel, cullSkip, cockpitHidden, shadowInView)

TEST_CASE("cockpit eye: the hidden body still casts its raster and RT shadow (Astra 105)") {
    constexpr MechBodyDraw d = mechBodyDraw(true, true, false, true, false);
    CHECK(d.pose);
    CHECK(d.submit);       // the RT mover keeps a fresh key instead of freezing on the last submitted pose
    CHECK(d.shadowOnly);   // ... but nothing of the body reaches depth or colour
    const MechBodyDraw off = mechBodyDraw(false, true, false, true, false);   // eye mech culled by the lagged gate
    CHECK(off.pose);
    CHECK(off.submit);
    CHECK(off.shadowOnly);
    CHECK(off.effects);   // dust, jets and smoke stay drawn with the body out of view
}

TEST_CASE("cockpit eye: effects keep drawing, overlays do not (Astra 107)") {
    constexpr MechBodyDraw d = mechBodyDraw(true, true, false, true, false);
    CHECK(d.effects);
    CHECK_FALSE(d.overlays);
}

TEST_CASE("649c: off the view with the swept shadow in view is posed and submitted shadow-only") {
    constexpr MechBodyDraw d = mechBodyDraw(false, true, false, false, true);
    CHECK(d.pose);
    CHECK(d.submit);
    CHECK(d.shadowOnly);
    CHECK_FALSE(d.effects);
    CHECK_FALSE(d.overlays);
    const MechBodyDraw gone = mechBodyDraw(false, true, false, false, false);
    CHECK_FALSE(gone.pose);
    CHECK_FALSE(gone.submit);
}

TEST_CASE("a drawn mech is unchanged by 649c") {
    constexpr MechBodyDraw d = mechBodyDraw(true, true, false, false, false);
    CHECK(d.pose);
    CHECK(d.submit);
    CHECK_FALSE(d.shadowOnly);
    CHECK(d.effects);
    CHECK(d.overlays);
    CHECK_FALSE(mechBodyDraw(true, true, true, false, false).submit);   // lagged GPU cull skip still gates the drawn submit
    const MechBodyDraw blip = mechBodyDraw(true, false, false, false, true);   // sensor blip: no body, no shadow
    CHECK_FALSE(blip.submit);
    CHECK_FALSE(blip.effects);
}
