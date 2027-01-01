#pragma once

#include "MissionDocument.h"

namespace editor::document {

// Packets of a mission PAK that follow from the ground and the objects: 2 minimap building points,
// 3 minimap picture, 4 to (count - 2) movement data. The last packet (GUID) is never touched.
struct DerivedPackets {
    std::optional<std::vector<std::byte>> points, picture;
    std::optional<std::vector<std::vector<std::byte>>> movement;
};

// Replaced packets are stored raw; the rest keep their stored bytes. A PAK with fewer than 6 packets,
// or an empty `movement` list, is refused (derived_packet_layout).
std::expected<std::vector<std::byte>, LoadError> replaceDerivedPackets(std::span<const std::byte> pak, const DerivedPackets& derived);

// Packet 2: int32 count, then count pairs (x, y) of int32, little endian.
std::vector<std::byte> tacMapPoints(std::span<const std::array<std::int32_t, 2>> pixels);

// Small-map pixel (0 to 115) of a world position on a terrain of terrainSide vertices.
std::array<std::int32_t, 2> tacMapPixel(double worldX, double worldY, std::size_t terrainSide);

}
