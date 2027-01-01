#include "../game_editor_internal.h"
#include "../mechcmd2_internal.h"
#include "diagnostic_trace.h"
#include "mapdata.h"
#include "terrtxm.h"
#include "../../GameOS/gameos/gos_terrain_indirect.h"
#include "../../GameOS/gameos/gos_terrain_water_stream.h"
#include "imgui.h"
#include "UiScript.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <mdspan>

namespace game_editor::detail {
void traceTerrain(std::string_view event) {
    if (!land || !land->mapData ||
        document->terrainSide() != static_cast<std::size_t>(land->realVerticesMapSide)) return;
    const auto* blocks = land->mapData->getBlocks();
    std::uint64_t hash = 14695981039346656037ULL;
    bool matches = true;
    if (ui_script::enabled() || mc2_diag::tagRequested("EDITOR_TERRAIN")) {
        for (const auto& tile : document->terrain()) {
            const auto height = std::bit_cast<std::uint32_t>(blocks->elevation);
            hash = (hash ^ height) * 1099511628211ULL;
            hash = (hash ^ blocks->terrainType) * 1099511628211ULL;
            matches &= height == std::bit_cast<std::uint32_t>(tile.elevation) && blocks->terrainType == tile.material;
            ++blocks;
        }
        std::fprintf(stderr, "[EDITOR_TERRAIN v1] %.*s hash=%016llx document_match=%d\n",
            static_cast<int>(event.size()), event.data(), static_cast<unsigned long long>(hash), matches);
    }
}

void drawTerrainTools() {
    constexpr std::array labels{"Select objects", "Raise", "Lower", "Flatten", "Smooth", "Paint tile"};
    const auto mode = static_cast<int>(terrainBrush);
    if (ImGui::BeginCombo("Brush", labels[mode])) {
        for (int i = 0; i < static_cast<int>(labels.size()); ++i)
            if (ImGui::Selectable(labels[i], i == mode)) terrainBrush = static_cast<TerrainBrush>(i);
        ImGui::EndCombo();
    }
    if (terrainBrush == TerrainBrush::select) return;
    if (terrainBrush != TerrainBrush::flatten)
        ImGui::SliderFloat("Radius", &brushRadius, Terrain::worldUnitsPerVertex, Terrain::worldUnitsPerVertex * 8);
    if (terrainBrush == TerrainBrush::raise || terrainBrush == TerrainBrush::lower)
        ImGui::SliderFloat("Strength", &brushStrength, 1, Terrain::worldUnitsPerVertex);
    if (terrainBrush == TerrainBrush::paint && land->terrainTextures) {
        const auto types = static_cast<int>(land->terrainTextures->getNumTypes());
        if (types > 1) {
            brushMaterial = std::clamp(brushMaterial, 1, types - 1);
            ImGui::SliderInt("Terrain type", &brushMaterial, 1, types - 1);
        }
    }
    ImGui::TextWrapped("Drag over the terrain to apply the brush.");
}

namespace {
void invalidateTerrainVertex(int row, int col, int side) {
    for (int y = std::max(0, row - 1); y <= std::min(row, side - 2); ++y)
        for (int x = std::max(0, col - 1); x <= std::min(col, side - 2); ++x)
            gos_terrain_indirect::InvalidateRecipeForVertexNum(y * side + x);
}
}
void paintTerrain(const glm::vec3& hit, bool begin) {
    const auto side = static_cast<int>(document->terrainSide());
    if (side != land->realVerticesMapSide) return;
    auto* blocks = land->mapData->getBlocks();
    const std::mdspan<PostcompVertex, std::dextents<int, 2>> vertices(blocks, side, side);
    const auto step = Terrain::worldUnitsPerVertex;
    const auto x = (hit.x - land->mapTopLeft3d.x) / step;
    const auto y = (land->mapTopLeft3d.y - hit.y) / step;
    const auto centerX = static_cast<int>(std::round(x));
    const auto centerY = static_cast<int>(std::round(y));
    if (begin) {
        terrainBeforeStroke.assign(blocks, blocks + side * side);
        terrainTouched.assign(side * side, false);
    }
    if (terrainBeforeStroke.empty()) return;
    if (terrainBrush == TerrainBrush::flatten) {
        if (centerX < 0 || centerX >= side || centerY < 0 || centerY >= side) return;
        const auto index = centerY * side + centerX;
        if (terrainTouched[index]) return;
        terrainTouched[index] = true;
        float sum = 0;
        int count = 0;
        for (int row = std::max(0, centerY - 1); row <= std::min(centerY + 1, side - 1); ++row)
            for (int col = std::max(0, centerX - 1); col <= std::min(centerX + 1, side - 1); ++col) {
                sum += vertices[row, col].elevation;
                ++count;
            }
        land->setVertexHeight(index, sum / count);
        invalidateTerrainVertex(centerY, centerX, side);
        return;
    }
    const auto range = static_cast<int>(std::ceil(brushRadius / step)) + 1;
    for (int row = std::max(0, centerY - range); row <= std::min(centerY + range, side - 1); ++row) {
        for (int col = std::max(0, centerX - range); col <= std::min(centerX + range, side - 1); ++col) {
            const auto index = row * side + col;
            const auto distance = std::hypot(x - col, y - row) * step;
            if (terrainTouched[index] || distance > brushRadius) continue;
            terrainTouched[index] = true;
            if (terrainBrush == TerrainBrush::paint) {
                if (land->terrainTextures && brushMaterial < land->terrainTextures->getNumTypes())
                    land->setTerrain(row, col, brushMaterial);
                continue;
            }
            const auto t = 1 - distance / brushRadius;
            const auto falloff = t * t * (3 - 2 * t);
            const auto current = blocks[index].elevation;
            auto height = current;
            if (terrainBrush == TerrainBrush::raise || terrainBrush == TerrainBrush::lower) {
                const auto direction = terrainBrush == TerrainBrush::raise ? 1 : -1;
                height = current + direction * brushStrength * falloff;
            } else if (terrainBrush == TerrainBrush::smooth) {
                float sum = 0;
                int count = 0;
                for (const auto& [dx, dy] : {std::pair{-1, 0}, std::pair{1, 0}, std::pair{0, -1}, std::pair{0, 1}}) {
                    if (row + dy < 0 || row + dy >= side || col + dx < 0 || col + dx >= side) continue;
                    sum += vertices[row + dy, col + dx].elevation;
                    ++count;
                }
                height = current + (sum / count - current) * falloff;
            }
            land->setVertexHeight(index, height);
            invalidateTerrainVertex(row, col, side);
        }
    }
}

void finishTerrainStroke() {
    auto* blocks = land->mapData->getBlocks();
    if (std::ranges::equal(terrainBeforeStroke, std::span(blocks, terrainBeforeStroke.size()),
            [](const auto& before, const auto& after) {
                return before.elevation == after.elevation && before.terrainType == after.terrainType &&
                    before.textureData == after.textureData;
            })) {
        terrainBeforeStroke.clear();
        terrainTouched.clear();
        return;
    }
    land->recalcWater();
    land->mapData->calcLight();
    WaterStream::Reset();
    WaterStream::Build();
    land->refreshTerrainTypeSSBO();
    static_assert(sizeof(PostcompVertex) == terrainTileBytes);
    const auto packet = std::as_bytes(std::span(blocks, terrainBeforeStroke.size()));
    auto edit = history->setTerrain(packet);
    if (!edit) {
        std::ranges::copy(terrainBeforeStroke, blocks);
        reload = true;
    } else traceTerrain("stroke");
    liveTerrainRevision = document->terrainRevision();
    result(std::move(edit));
    terrainBeforeStroke.clear();
    terrainTouched.clear();
}

// A stroke still held down is committed first, so exit and close see the edit; no further stroke starts until a new click.
void settleTerrainStroke() {
    if (land && land->mapData && !terrainBeforeStroke.empty()) finishTerrainStroke();
}
}
