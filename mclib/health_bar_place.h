#pragma once

// Where a health bar sits over a unit's overlay rectangle.
struct HealthBarPlace { float leftX; float topY; };

// leftX stays unrounded like the selection brackets: a floor jumps the bar a pixel against them.
constexpr HealthBarPlace healthBarPlace(float rectLeft, float rectTop, float rectRight, float barWidth, float barHeight, float offset) {
	return { (rectLeft + rectRight) / 2.f - barWidth / 2, rectTop - offset - barHeight };
}
