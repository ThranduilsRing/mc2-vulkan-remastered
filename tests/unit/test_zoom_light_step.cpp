#include "doctest.h"
#include "../../mclib/lighting_state.h"

// Trigger paths: mclib/lighting_state.h, mclib/camera.cpp (missionLightingInputs).
using namespace mc2::lighting;

TEST_CASE("sunColorWord: the state's bytes in either mode, whatever a row was recoloured to") {
	LightingState s;
	s.sun[0] = 0xC4; s.sun[1] = 0x9A; s.sun[2] = 0x5E;
	for (Mode m : {Mode::Fixed, Mode::Live}) {
		s.mode = m;
		CHECK(sunColorWord(s) == 0xC49A5Eu);
	}
}
