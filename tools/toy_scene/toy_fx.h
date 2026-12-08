// Toy-scene effects: the game's own beam draw path (WeaponBolt::drawPacket -> VFX island) driven by a looping synthetic shot.
// Bolt definitions are read from the stock data/objects/object2.pak; nothing about the look is reimplemented here.
#pragma once
#include "math/glm_config.h"
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace toy_fx {

// One looping shot: a stock beam weapon fired from `muzzle` to `target` (MC2 world space) every `period` seconds.
struct Shot {
    std::string name;      // laser | mlaser | pulse | mpulse | blue (see kPresets)
    int packet = 0;        // object2.pak packet index of the BeamProjectileData
    float bulge = 1, wiggle = 0, duration = 0.5f, uvRate = 0, uvRepeat = 1, unitLength = 1;
    unsigned midEdge = 0xffffff, middle = 0xffffff;
    unsigned char edgeAlpha = 255, boltAlpha = 255;
    std::string texture;
    glm::vec3 muzzle{-90, -10, 14}, target{90, 20, 6};
    float period = 1.5f;
};

// Parses "laser,pulse" or "all"; returns the shots that loaded (empty if the pak is missing).
std::vector<Shot> loadShots(const std::string& list);
// Draw one frame of every shot at `time`. Call between the world passes and mc2_color_prop_island_end_frame().
void drawFrame(const std::vector<Shot>& shots, float time);
// Queue the ground glow of the live beams into the terrain light pool. Call after the frame lighting begins, before PackAndDispatch().
void queueLights(const std::vector<Shot>& shots, float time, bool night);
// Applies a "name=value" tuning line (beam.radius, beam.span ... see toy_fx.cpp); returns false when the key is unknown.
bool setTuning(const std::string& key, float value);

}  // namespace toy_fx
