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
    size_t lineIndex = 0;  // bolts in a split rack share the shot's authored line
    int packet = 0;        // object2.pak packet index of the BeamProjectileData
    float bulge = 1, wiggle = 0, duration = 0.5f, uvRate = 0, uvRepeat = 1, unitLength = 1;
    unsigned midEdge = 0xffffff, middle = 0xffffff;
    unsigned char edgeAlpha = 255, boltAlpha = 255;
    std::string texture;
    glm::vec3 muzzle{-90, -10, 14}, target{90, 20, 6};
    glm::vec3 launch{};
    glm::vec3 missionOrigin{0.0f}; // world position removed when the terrain patch was rebased
    float period = 1.5f;
    bool oneShot = false;
    bool beam = true;      // false: no beam, one gosFX effect (explosion / smoke) started at `target` from effects.csv row `effectRow`
    float flight = 0;      // > 0: a projectile (PPC / missile): flies muzzle -> target; its time of flight is the game's (distance / velocity, missiles twice as fast)
    int boltPacket = 0;    // projectile: object2.pak packet of the BoltProjectileData (effects.csv "Object Number")
    float projLength = 1, bulgeLength = 0, velocity = 1, afterHit = 0;   // projectile: the bolt type's fields WeaponBolt::update reads
    float arcHeight = 0;
    unsigned frontRGB = 0, backRGB = 0;
    int missileCount = 0;  // > 0: a missile salvo (the game's stock rocket models, missile_model.h)
    const char* missileWeapon = nullptr;
    bool loop = false;     // the effect loops (smoke) instead of playing out once per period
    int effectRow = -1;    // data/objects/effects.csv row: names the muzzle flash, hit and miss gosFX effects (-1: none)
    bool water = false;    // the target is on water: the water-miss puff replaces the ground hit (set by the scene)
    bool live = false;     // the gun moves (a mech's weapon node): liveAt is its hardpoint this frame; flash and beam follow it as WeaponBolt::updatePresentation does
    glm::vec3 liveAt{0.0f};
    int node = -1;         // the weapon node the scene fires this shot from
};

// Parses "laser,pulse" or "all"; returns the shots that loaded (empty if the pak is missing).
std::vector<Shot> loadShots(const std::string& list);
// What the gosFX effect layer needs of the scene's camera: the game camera's own cameraOrigin / cameraToClip (a Camera after
// calculateProjectionConstants) and the fog colour the MLR clipper starts a frame with.
struct EffectView {
    const glm::mat4* cameraOrigin = nullptr;
    const glm::mat4* cameraToClip = nullptr;
    unsigned fogColor = 0;
    glm::vec3 right{1, 0, 0}, up{0, 1, 0};   // camera basis in render space (the particle bridge's active camera)
    const float* worldToClip = nullptr;      // 16 floats: the terrain MVP the effect island reads
    int width = 0, height = 0;
};
// Brings up the game's own MLR + gosFX stack (class tables, clipper, mc2.fx effect library, effects.csv): the init InitializeGameEngine does.
// Returns false when mc2.fx or effects.csv is missing; the loop then draws beams only.
bool initEffects();
// Draw one frame of every shot at `time`. Call between the world passes and mc2_color_prop_island_end_frame().
// `view` non-null (and initEffects() true) adds the muzzle flare, hit/miss sparks and water-miss puffs of each shot.
void drawFrame(const std::vector<Shot>& shots, float time, const EffectView* view = nullptr);
// Queue the ground glow of the live beams into the terrain light pool. Call after the frame lighting begins, before PackAndDispatch().
void queueLights(const std::vector<Shot>& shots, float time, bool night);
// Applies a "name=value" tuning line (beam.radius, beam.span ... see toy_fx.cpp); returns false when the key is unknown.
bool setTuning(const std::string& key, float value);
// Tears the MLR + gosFX stack down in the game's order (effects, light manager, effect stream, class tables: the MLR texture pool owns the effect
// images). Call before the renderer is destroyed, or the engine context finds image resources still alive at its destroy. Safe when never initialised.
void shutdownEffects();

}  // namespace toy_fx
