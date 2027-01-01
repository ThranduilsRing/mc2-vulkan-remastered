#include "DerivedPackets.h"
#include "MissionDocument.h"

#include <array>
#include <algorithm>
#include <zlib.h>

namespace editor::document {
namespace {
std::uint32_t u32(std::span<const std::byte> bytes, std::size_t offset)
{
    std::uint32_t value{};
    for (unsigned i = 0; i < 4; ++i) value |= std::to_integer<std::uint32_t>(bytes[offset + i]) << (8 * i);
    return value;
}

bool inflatePacket(std::span<const std::byte> input, std::vector<std::byte>& output)
{
    z_stream stream{};
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<std::byte*>(input.data()));
    stream.avail_in = static_cast<uInt>(input.size());
    stream.next_out = reinterpret_cast<Bytef*>(output.data());
    stream.avail_out = static_cast<uInt>(output.size());
    if (inflateInit(&stream) != Z_OK) return false;
    const auto result = inflate(&stream, Z_FINISH);
    const bool complete = result == Z_STREAM_END && stream.total_out == output.size() && stream.total_in == input.size();
    inflateEnd(&stream);
    return complete;
}

// Legacy LZW is an on-disk format; its bounded dictionary belongs to this decoding operation.
bool inflateLegacy(std::span<const std::byte> input, std::vector<std::byte>& output)
{
    if (inflatePacket(input, output)) return true;
    std::array<std::uint16_t, 4096> parents{};
    std::array<std::byte, 4096> suffixes{}, stack{};
    std::size_t read{}, written{};
    std::uint32_t buffer{};
    unsigned available{}, width = 9, free = 258;
    int previous = -1;
    std::byte previousFirst{};
    for (;;) {
        while (available < width) {
            if (read == input.size()) return false;
            buffer |= std::to_integer<std::uint32_t>(input[read++]) << available;
            available += 8;
        }
        const unsigned code = buffer & ((1U << width) - 1);
        buffer >>= width;
        available -= width;
        if (code == 257) return written == output.size();
        if (code == 256) { width = 9; free = 258; previous = -1; continue; }
        unsigned current = code;
        std::size_t count{};
        if (current == free && previous >= 0) { stack[count++] = previousFirst; current = static_cast<unsigned>(previous); }
        else if (current >= free) return false;
        while (current >= 258) {
            if (current >= free || count >= stack.size() - 1 || parents[current] >= current) return false;
            stack[count++] = suffixes[current];
            current = parents[current];
        }
        if (current > 255) return false;
        const auto first = static_cast<std::byte>(current);
        stack[count++] = first;
        if (count > output.size() - written) return false;
        while (count) output[written++] = stack[--count];
        if (previous >= 0 && free < 4096) {
            parents[free] = static_cast<std::uint16_t>(previous);
            suffixes[free++] = first;
            if (free >= (1U << width) && width < 12) ++width;
        }
        previous = static_cast<int>(code);
        previousFirst = first;
    }
}
}

std::expected<PacketArchive, LoadError> decodePak(std::vector<std::byte> bytes)
{
    const auto fail = [](std::string field, std::string reason, std::size_t offset) {
        return std::unexpected(LoadError{std::move(field), std::move(reason), offset});
    };
    if (bytes.size() < 28 || bytes.size() > pakByteLimit) return fail("PAK", "file_size_limit", 0);
    const std::span<const std::byte> source(bytes);
    const auto header = u32(source, 0), tableEnd = u32(source, 4);
    if (tableEnd < 28 || tableEnd > bytes.size() || tableEnd % 4 != 0 || tableEnd / 4 - 2 > nodeLimit)
        return fail("PAK", "invalid_packet_table", 4);
    if (header != 0xfeedfaceU) {
        std::uint32_t checksum{};
        for (std::size_t i = 4; i < bytes.size(); ++i) checksum += std::to_integer<unsigned>(bytes[i]);
        if (header != checksum) return fail("PAK", "checksum_mismatch", 0);
    }
    PacketArchive archive;
    const auto count = tableEnd / 4 - 2;
    std::size_t totalDecoded{};
    for (std::size_t i = 0; i < count; ++i) {
        const auto entry = u32(source, 8 + i * 4);
        const auto begin = entry & 0x1fffffffU;
        const auto end = i + 1 == count ? bytes.size() : u32(source, 12 + i * 4) & 0x1fffffffU;
        const auto type = static_cast<std::uint8_t>(entry >> 29);
        const auto field = "Packet" + std::to_string(i);
        if (begin < tableEnd || end < begin || end > bytes.size() || (i == 0 && begin != tableEnd))
            return fail(field, "packet_bounds", 8 + i * 4);
        Packet packet{type, {begin, end}, {}};
        const auto encoded = source.subspan(begin, end - begin);
        if (type == 7) {
            if (!encoded.empty()) return fail(field, "nonempty_null_packet", begin);
        } else if (type == 0 || type == 1) {
            if (encoded.size() > packetByteLimit || encoded.size() > decodedPakByteLimit - totalDecoded) return fail(field, "packet_size_limit", begin);
            packet.decoded.assign(encoded.begin(), encoded.end());
        } else if (type == 2 || type == 4) {
            if (encoded.size() < 5) return fail(field, "truncated_compressed_packet", begin);
            const auto length = u32(encoded, 0);
            if (length == 0 || length > packetByteLimit || length > decodedPakByteLimit - totalDecoded) return fail(field, "packet_size_limit", begin);
            packet.decoded.resize(length);
            if (!(type == 4 ? inflatePacket(encoded.subspan(4), packet.decoded) : inflateLegacy(encoded.subspan(4), packet.decoded)))
                return fail(field, "invalid_compressed_packet", begin);
        } else return fail(field, "unsupported_compression", begin);
        totalDecoded += packet.decoded.size();
        archive.packets.push_back(std::move(packet));
    }
    archive.originalBytes = std::move(bytes);
    return archive;
}

bool MissionDocument::needsMapRebuild() const
{
    const auto& original = pak_.packets[1].decoded;
    if (terrainPacket_ != pak_.packets[0].decoded || placements_.size() != original.size()) return true;
    // Packet 1 team and parent changes leave footprints and map icons in place.
    for (std::size_t p = 4; p < original.size(); p += 40)
        if (!std::equal(original.begin() + p, original.begin() + p + 24, placements_.begin() + p) ||
            !std::equal(original.begin() + p + 32, original.begin() + p + 40, placements_.begin() + p + 32)) return true;
    return false;
}

namespace {
struct PacketPart { std::span<const std::byte> bytes; std::uint32_t storage{}; };

// One table writer for every saved PAK: the table, the packets back to back, then the checksum
// unless the source carried the fixed 0xfeedface header.
std::expected<std::vector<std::byte>, LoadError> assemblePak(
    const PacketArchive& source, std::span<const PacketPart> parts, const char* field)
{
    const auto tableEnd = 8 + parts.size() * 4;
    std::vector<std::byte> output(source.originalBytes.begin(), source.originalBytes.begin() + 4);
    output.resize(tableEnd);
    const auto put = [&](std::size_t offset, std::uint32_t value) {
        for (unsigned j = 0; j < 4; ++j) output[offset + j] = static_cast<std::byte>(value >> (j * 8));
    };
    put(4, static_cast<std::uint32_t>(tableEnd));
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (parts[i].bytes.size() > pakByteLimit - output.size()) return std::unexpected(LoadError{field, "file_size_limit", 0});
        put(8 + i * 4, static_cast<std::uint32_t>(output.size()) | (parts[i].storage << 29));
        output.insert(output.end(), parts[i].bytes.begin(), parts[i].bytes.end());
    }
    if (u32(source.originalBytes, 0) != 0xfeedfaceU) {
        std::uint32_t checksum{};
        for (std::size_t i = 4; i < output.size(); ++i) checksum += std::to_integer<unsigned>(output[i]);
        put(0, checksum);
    }
    return output;
}

std::span<const std::byte> storedBytes(const PacketArchive& source, const Packet& packet)
{
    return std::span(source.originalBytes).subspan(packet.encoded.begin, packet.encoded.end - packet.encoded.begin);
}
}

std::expected<std::vector<std::byte>, LoadError> encodePlacements(
    const PacketArchive& source, std::span<const std::byte> placements, std::span<const std::byte> terrain)
{
    const auto fail = [](std::string reason) { return std::unexpected(LoadError{"Packet1", std::move(reason), 0}); };
    if (source.packets.size() < 2 || placements.size() > packetByteLimit) return fail("packet_size_limit");
    if (!placements.empty() && (placements.size() < 4 || u32(placements, 0) > nodeLimit ||
        placements.size() != 4 + static_cast<std::size_t>(u32(placements, 0)) * 40)) return fail("placement_count_mismatch");
    const bool terrainChanged = !terrain.empty() && !std::ranges::equal(terrain, source.packets[0].decoded);
    const bool placementsChanged = !std::ranges::equal(placements, source.packets[1].decoded);
    if (!terrainChanged && !placementsChanged) return source.originalBytes;
    std::vector<PacketPart> parts;
    for (std::size_t i = 0; i < source.packets.size(); ++i) {
        const auto& packet = source.packets[i];
        const bool edited = (i == 0 && terrainChanged) || (i == 1 && placementsChanged);
        const auto bytes = edited ? (i == 0 ? terrain : placements) : storedBytes(source, packet);
        parts.push_back({bytes, edited ? (bytes.empty() ? 7U : 0U) : packet.storage});
    }
    return assemblePak(source, parts, "Packet1");
}

std::expected<std::vector<std::byte>, LoadError> replaceDerivedPackets(
    std::span<const std::byte> pak, const DerivedPackets& derived)
{
    auto archive = decodePak(std::vector<std::byte>(pak.begin(), pak.end()));
    if (!archive) return std::unexpected(archive.error());
    const auto& packets = archive->packets;
    const auto last = packets.size() - 1;
    if (packets.size() < 6 || (derived.movement && derived.movement->empty()))
        return std::unexpected(LoadError{"PAK", "derived_packet_layout", 0});
    std::vector<PacketPart> parts;
    for (std::size_t i = 0; i < 4; ++i) parts.push_back({storedBytes(*archive, packets[i]), packets[i].storage});
    if (derived.points) parts[2] = {*derived.points, 0};
    if (derived.picture) parts[3] = {*derived.picture, 0};
    if (derived.movement) {
        for (const auto& moveBytes : *derived.movement) parts.push_back({moveBytes, 0});
    } else {
        for (std::size_t i = 4; i < last; ++i) parts.push_back({storedBytes(*archive, packets[i]), packets[i].storage});
    }
    parts.push_back({storedBytes(*archive, packets[last]), packets[last].storage});
    return assemblePak(*archive, parts, "PAK");
}

std::vector<std::byte> tacMapPoints(std::span<const std::array<std::int32_t, 2>> pixels)
{
    std::vector<std::byte> out;
    const auto put = [&](std::int32_t value) {
        for (unsigned j = 0; j < 4; ++j) out.push_back(static_cast<std::byte>(static_cast<std::uint32_t>(value) >> (j * 8)));
    };
    put(static_cast<std::int32_t>(pixels.size()));
    for (const auto& pixel : pixels) { put(pixel[0]); put(pixel[1]); }
    return out;
}

// Same arithmetic as TacMap::worldToTacMap (mclib/tacmap.cpp:22-45, rotate45 off) for the 0,0,115,115 box,
// with Terrain::worldToCell (mclib/terrain.h:490-497): cell = trunc(offset * 3/128), clamped to 0..3*side.
std::array<std::int32_t, 2> tacMapPixel(double worldX, double worldY, std::size_t terrainSide)
{
    const float half = static_cast<float>(terrainSide) * 128.0f / 2.0f;
    const float cellsPerWorldUnit = (1.0f / 128.0f) * 3.0f;
    const int cells = static_cast<int>(terrainSide) * 3;
    const int column = std::clamp(static_cast<int>((static_cast<float>(worldX) + half) * cellsPerWorldUnit), 0, cells);
    const int row = std::clamp(static_cast<int>((half - static_cast<float>(worldY)) * cellsPerWorldUnit), 0, cells);
    const float scale = 115.0f / static_cast<float>(cells);
    return {static_cast<std::int32_t>(static_cast<float>(column) * scale), static_cast<std::int32_t>(static_cast<float>(row) * scale)};
}
}
