#include "MissionEnvironmentAdapter.h"
#include "../mclib/camera.h"
#include "../mclib/terrain.h"
#include "../mclib/move.h"
#include "../GameOS/gameos/gos_particle_bridge.h"

extern float worldUnitsPerMeter;

namespace GameAdapters::Environment {
void queuePrecipitation(Camera& camera, const RenderCore::WeatherSample& sample, unsigned long tick) {
    using C = RenderCore::WeatherConditions;
    const auto& c = sample.conditions;
    if (!land || worldUnitsPerMeter <= 0 || c[C::Rain] + c[C::Snow] + c[C::Hail] <= 0) return;
    const auto center = camera.getPosition();
    const float cell = 8 * worldUnitsPerMeter, ceiling = 40 * worldUnitsPerMeter;
    const auto random = [](uint32_t key) {
        key = (key ^ (key >> 16)) * 0x7feb352du;
        key = (key ^ (key >> 15)) * 0x846ca68bu;
        return static_cast<float>(key >> 8) / 16777216.0f;
    };
    static std::vector<float> positions, colors, uvs;
    static std::vector<unsigned short> indices;
    positions.clear();
    colors.clear();
    uvs.clear();
    indices.clear();
    for (int y = -12; y <= 12; ++y) {
        for (int x = -12; x <= 12; ++x) {
            const auto cx = static_cast<int>(std::floor(center.x / cell)) + x;
            const auto cy = static_cast<int>(std::floor(center.y / cell)) + y;
            const uint32_t seed = static_cast<uint32_t>(cx) * 1566083941u ^ static_cast<uint32_t>(cy) * 83492791u;
            for (auto type : {C::Rain, C::Snow, C::Hail}) {
                const uint32_t id = seed + 31u * std::to_underlying(type);
                if (random(id) >= c[type] / 10) continue;
                const bool rain = type == C::Rain;
                const float speed = type == C::Snow ? 2.f : 12.f;
                const float phase = random(id + 3) + tick * speed / (40.f * RenderCore::kMissionWeatherTickHz);
                const float h = (1.f - (phase - std::floor(phase))) * ceiling;
                const glm::vec3 wind(static_cast<float>(c[C::East]), static_cast<float>(c[C::North]), 0.f);
                glm::vec3 bottom((cx + random(id + 1)) * cell, (cy + random(id + 2)) * cell, 0);
                bottom -= wind * (h / speed);
                if (GameMap) {
                    int row, col;
                    land->worldToCell(bottom, row, col);
                    // Buildings and trees already stamp this top-down height field.
                    const auto roofHeight = GameMap->getLocalHeight(row, col) * (4.f * worldUnitsPerMeter);
                    if (h < roofHeight) continue;
                }
                bottom.z = land->getTerrainElevation(bottom) + h;
                const auto top = bottom + (glm::vec3(0, 0, speed) - wind) * (rain ? 0.055f : 0.08f) * worldUnitsPerMeter;
                auto side = glm::cross(top - bottom, renderToMc2(camera.getCameraOrigin()) - bottom);
                const auto length = glm::length(side);
                side = length > 0.001f ? side / length : glm::vec3(1, 0, 0);
                side *= (rain ? 0.023f : 0.085f) * worldUnitsPerMeter;
                const auto base = static_cast<unsigned short>(positions.size() / 3);
                for (auto vertex : {bottom - side, bottom + side, top - side, top + side}) {
                    positions.insert(positions.end(), {vertex.x, vertex.y, vertex.z});
                    colors.insert(colors.end(), {0.72f, 0.80f, 0.92f, rain ? 0.46f : 0.70f});
                    uvs.insert(uvs.end(), {0.f, 0.f});
                }
                for (auto index : {0, 1, 2, 2, 1, 3}) indices.push_back(static_cast<unsigned short>(base + index));
            }
        }
    }
    if (!indices.empty())
        gos_tube_ribbon_enqueue(positions.data(), colors.data(), uvs.data(),
            static_cast<unsigned>(positions.size() / 3), indices.data(), static_cast<unsigned>(indices.size()), 0, 0);
}

} // namespace GameAdapters::Environment
