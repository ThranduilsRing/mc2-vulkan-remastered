#pragma once
#include "ToySceneHost.h"
#include <cstdint>
#include <vector>

namespace toy_anim {
struct Options {
    std::string gait, speed = "own", play = "game", pack, table;
    std::string out = "E:/mc2-live/proofs/1971";
    int strip = 0;
    bool follow = true, film = false, show = false;
    bool check = false;          // --mech-check-all: every rig once, no window, one table
    std::string replay;          // --mech-replay PACK: drawing never feeds the rules, one pack, no window, one table
    bool time40 = false;         // --mech-time40: the drawn pose work of 40 mechs per picture, no window, one table
    bool poison = false;         // --mech-replay-poison: the draw disturbs a simulation joint on purpose, the replay must then fail
    std::string packs;           // --packs: the folder of mech packs the check reads
    bool look = false;           // --mech-look-sheet: every row of the animation at the game's normal camera, one PNG per row
    std::string mechs, base;     // --mechs a,b,stock:c (default: the first stock mech and the first two packs), --base OTHERDIR: a sheet of the same command, drawn on the left
    int shard = 0, shards = 0;   // --shard K/N: a worker of the check (the command starts them itself)
    bool active() const { return !gait.empty() || !table.empty() || strip || film || check || look || noWindow(); }
    bool noWindow() const { return check || !replay.empty() || time40; }
    bool recording() const { return strip || film || look; }
};

bool configure(Options&, std::string& ppm);
int start(const Options&, std::string mech);
// The all-mech check: runs before any window exists. argv0 is this executable, for the workers. 0 = every row present and inside the limits.
int checkAll(const Options&, const char* argv0);
int replayRun(const Options&);
int time40Run(const Options&);
void grid(std::vector<uint8_t>& pixels, int& side);
void key(uint32_t code);
bool pose(int index, toy_scene::OrbitCamera&, float aspect);
bool submit();
using Encoder = bool (*)(const std::string&, const std::string&);
bool capture(int index, const std::string& ppm, Encoder encode);
int count();
void stop();
}
