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
    bool active() const { return !gait.empty() || !table.empty() || strip || film; }
    bool recording() const { return strip || film; }
};

bool configure(Options&, std::string& ppm);
int start(const Options&, std::string mech);
void grid(std::vector<uint8_t>& pixels, int& side);
void key(uint32_t code);
bool pose(int index, toy_scene::OrbitCamera&, float aspect);
bool submit();
using Encoder = bool (*)(const std::string&, const std::string&);
bool capture(int index, const std::string& ppm, Encoder encode);
int count();
void stop();
}
