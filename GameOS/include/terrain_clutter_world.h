// TERRAIN-CLUTTER (research): what the mission loader tells the renderer about the places of the loose pieces.
// Drawing only: written once at load, read by the ground pass. Nothing of it is saved or read by the simulation.
#pragma once
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace mc2::clutter {
// type: 0 tree (hx = crown radius), 1 ruin (a destroyed building: it has walls), 2 wreck (a vehicle or aircraft: thrown
// pieces, no walls), 3 junk (a heap of abandoned things), 4 rock, 5 solid (keep-out only). hull: the convex outline of
// the drawn model near the ground, world x y pairs, counter clockwise.
struct Site { int type; float x, y, hx, hy, yaw; int rubble; std::vector<float> hull; };
enum CellBits : uint8_t { kWalkable = 1, kPaved = 2, kKeepClear = 4, kAsphalt = 8, kRunway = 16 };
struct World {
    std::vector<Site> sites;
    std::vector<uint8_t> cells;   // side * side movement cells, row 0 north
    int side = 0;
    float cell = 1.0f, left = 0.0f, top = 0.0f;
    uint64_t version = 0;
    uint8_t at(float x, float y) const {
        const int c = int((x - left) / cell), r = int((top - y) / cell);
        return side && c >= 0 && r >= 0 && c < side && r < side ? cells[size_t(r) * size_t(side) + size_t(c)] : uint8_t(kWalkable);
    }
    void save(const std::string& path) const {
        std::ofstream out(path);
        out << side << ' ' << cell << ' ' << left << ' ' << top << ' ' << sites.size() << '\n';
        for (uint8_t v : cells) out << char('0' + v);
        out << '\n';
        for (const Site& s : sites) {
            out << s.type << ' ' << s.x << ' ' << s.y << ' ' << s.hx << ' ' << s.hy << ' ' << s.yaw << ' ' << s.rubble << ' ' << s.hull.size();
            for (float v : s.hull) out << ' ' << v;
            out << '\n';
        }
    }
    bool load(const std::string& path) {
        std::ifstream in(path);
        size_t n = 0;
        std::string grid;
        if (!(in >> side >> cell >> left >> top >> n >> grid) || grid.size() != size_t(side) * size_t(side)) return false;
        cells.clear();
        for (char ch : grid) cells.push_back(uint8_t(ch - '0'));
        sites.assign(n, {});
        for (Site& s : sites) {
            size_t points = 0;
            in >> s.type >> s.x >> s.y >> s.hx >> s.hy >> s.yaw >> s.rubble >> points;
            if (!in || points > 256) return false;
            s.hull.resize(points);
            for (float& v : s.hull) in >> v;
        }
        ++version;
        return bool(in);
    }
};
inline World g_world;
}  // namespace mc2::clutter
