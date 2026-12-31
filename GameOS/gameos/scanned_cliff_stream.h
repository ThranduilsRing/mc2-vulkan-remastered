#pragma once
#include "scanned_cliff.h"

namespace mc2::cliff {
// Matches TerrainPatchConstants and VkDrawIndexedIndirectCommand. Offsets
// count float4s from each LOD's first patch, the address pushed for DrawID 0.
struct Record {
    int32_t vertex, pose, unused[3], visualMode, pad[2];
};
struct Draw {
    uint32_t count, instances, firstIndex;
    int32_t vertexOffset;
    uint32_t firstInstance;
};
static_assert(sizeof(Record)==32 && sizeof(Draw)==20);
// Mesh headers are interleaved with the payloads. Seek past them until the packed draws, height planes and BC7 levels fit.
inline std::optional<unsigned> planUpload(size_t size, unsigned asked, size_t budget, const auto& read) {
    refused = "file size or header";
    if (size < 8 || size > maxListBytes) return {};
    size_t at = 0, end = size;
    const auto skip = [&](size_t n) {
        if (n > end - at) return false;
        at += n;
        return true;
    };
    const auto take = [&](auto& v) { return sizeof(v) <= end - at && read(at, &v, sizeof(v)) && skip(sizeof(v)); };
    char magic[4];
    uint32_t count = 1;
    if (!take(magic)) return {};
    const bool list = !std::memcmp(magic, "M1CL", 4);
    if (list) {
        if (!take(count) || !count || count > maxEntries) return {};
    } else at = 0;

    size_t table = 1;
    size_t fixed = width * height * sizeof(float);
    if (list) table += nearSide * nearSide + 16 * (count - 1);
    unsigned headLayers = 0, layers = 0;
    for (unsigned entry = 0; entry < count; ++entry) {
        end = size;
        uint32_t bytes = static_cast<uint32_t>(size);
        if (list && !take(bytes)) return {};
        if (bytes > maxBytes || bytes > size - at) return {};
        end = at + bytes;
        if (!take(magic) || std::memcmp(magic, entry ? "M1R7" : "M1R6", 4) || !skip(4)) return {};
        size_t planes = 0;
        if (entry) {
            float p[16];
            if (!skip(6 * sizeof(float)) || !take(p) || !validParams(p)) return {};
            planes = 3 * size_t(p[3]) * size_t(p[4]) * sizeof(float);
            if (entry == 1 && p[15] > .5f) headLayers = 1;
        }
        for (unsigned l = 0; l < levels; ++l) {
            uint32_t parts = meshes;
            if (entry && (!take(parts) || !parts || parts > 4096)) return {};
            for (unsigned k = 0; k < parts; ++k) {
                uint32_t counts[3], share = ~0u;
                if (!take(counts) || (entry && (!take(share) || !skip(6 * sizeof(float))))) return {};
                const auto [nv, ni, np] = counts;
                if (nv < 3 || nv > 65535 || !ni || ni % 3 || ni > 600000 || !np || np > 4096 || (share != ~0u && share >= k)) return {};
                size_t payload = np * sizeof(Pose);
                if (share == ~0u) payload += nv * sizeof(Vertex) + ni * sizeof(uint16_t);
                if (!skip(payload)) return {};
                fixed += payload + sizeof(Record) + 2 * sizeof(Draw);
            }
        }
        if (!entry) {
            if (!skip(width * height * sizeof(float))) return {};
            for (unsigned n : {2u, 3u, photoLayers}) if (end - at == chartBytes(n)) headLayers = n;
            if (!headLayers || (list && headLayers != photoLayers)) return {};
        } else {
            if (!skip(planes)) return {};
            table += planes / sizeof(float);
            if (table >= (1u << 24)) return {};
            const size_t chart = end - at;
            if (chart == chartBytes(2)) layers += 2;
            else if (chart == chart4kBytes()) layers += 8;
            else if (chart == chartBytes(16)) layers += 16;
            else return {};
        }
        at = end;
    }
    if (at != size) return {};
    size_t total = fixed + table * sizeof(float) + chartBytes(headLayers) + chartBytes(layers);
    constexpr unsigned maxDrop = 4;
    for (unsigned i = 0; i <= maxDrop; ++i) {
        if (i >= std::min(asked, maxDrop) && total <= budget) return i;
        total -= levelBytes(i, layers);
    }
    refused = "over card memory budget";
    return {};
}

// A further asset's draw: its record and command share the index `record`; the record's offsets count from its own address,
// so each is drawn alone with that address pushed.
struct Item { uint32_t record, asset, level; float box[6]; };
struct Stream {
    std::vector<uint8_t> bytes;
    size_t commands, stripCommands, indices;
    std::vector<Item> items;
};

// The join strip (the ground shader over the scan) only has to draw triangles that can carry a weight below 1: those come first in every
// wall mesh's indices and the strip's commands count only them. Returns that index count.
// Can any pixel of this triangle fade by headlandCrest? It needs height above the sea + 20 (mc2_01 water: z 350) and an
// interpolated normal with up > .48. Renormalised, that can exceed every corner's nz: bounded by the corners' spread.
inline bool crestTriangle(const Vertex& a, const Vertex& b, const Vertex& c, const Pose* q) {
    const Vertex* v[3] = {&a, &b, &c};
    float n[3][3], top = -1e30f, up = -1.f;
    for (int i = 0; i < 3; ++i) {
        const Vertex& p = *v[i];
        const float len = std::sqrt(p.nx * p.nx + p.ny * p.ny + p.nz * p.nz) + 1e-9f;
        n[i][0] = p.nx / len, n[i][1] = p.ny / len, n[i][2] = p.nz / len;
        float z = p.z, nz = n[i][2];
        if (q) {
            const auto& r = q->row[2];
            z = r[0] * p.x + r[1] * p.y + r[2] * p.z + r[3];
            nz = (r[0] * n[i][0] + r[1] * n[i][1] + r[2] * n[i][2]) / (std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]) + 1e-9f);
        }
        top = std::max(top, z), up = std::max(up, nz);
    }
    float spread = 1.f;
    for (int i = 0; i < 3; ++i) {
        const float* m = n[(i + 1) % 3];
        spread = std::min(spread, n[i][0] * m[0] + n[i][1] * m[1] + n[i][2] * m[2]);
    }
    return top > 370.f && up > 0.f && up > .48f * std::sqrt(std::max(0.f, (1.f + 2.f * spread) / 3.f));
}
template <class Need> uint32_t stripFirst(const Mesh& m, std::vector<uint16_t>& out, Need need, bool crest = false) {
    std::vector<uint16_t> rest;
    const size_t first = out.size();
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const uint16_t* t = &m.indices[i];
        const bool strip = need(m.vertices[t[0]]) || need(m.vertices[t[1]]) || need(m.vertices[t[2]])
            || (crest && m.vertices[t[0]].uv != 0 && crestTriangle(m.vertices[t[0]], m.vertices[t[1]], m.vertices[t[2]], nullptr));
        auto& to = strip ? out : rest;
        to.insert(to.end(), t, t + 3);
    }
    const auto count = static_cast<uint32_t>(out.size() - first);
    out.insert(out.end(), rest.begin(), rest.end());
    return count;
}
// Headland (asset 0): full rock is certain 151 units inside its rectangle (rim band 85 + noise 65), above the sea (mc2_01 water: z 350) and off
// flat facets (the walkable-top rule needs up > .48).
inline bool headlandStripVertex(const Vertex& v) {
    return std::min({v.x + 720.f, 600.f - v.x, v.y - 370.f, 1280.f - v.y}) < 155.f || v.z < 355.f || v.nz > .40f;
}
// A further asset: only its inland join fades (headlandWeight), rimHi + noise + the small noise inside.
inline bool joinPoint(const Extra& e, float x, float y, float margin) {
    const float qx = (x - e.param[0]) * e.param[2], qy = (y - e.param[1]) * e.param[2];
    const int nx = int(e.param[3]), ny = int(e.param[4]);
    if (!(qx >= 0 && qy >= 0 && qx < float(nx - 1) && qy < float(ny - 1))) return true;
    return e.planes[size_t(nx) * ny + size_t(int(qy)) * nx + int(qx)] < e.param[8] + e.param[9] + 8.f + margin;
}

inline Stream pack(const Asset& asset) {
    constexpr unsigned draws = levels * meshes;
    size_t total = draws;
    for (const auto& e : asset.extra) for (const auto& l : e->lod) total += l.size();
    std::vector<Record> records(total);
    std::vector<Draw> commands(total), strips(total);
    Stream out{};
    out.bytes.resize(total*sizeof(Record));
    std::vector<uint16_t> indices;
    const auto append = [&](const auto& range) {
        const auto src = std::as_bytes(std::span(range));
        const size_t offset = out.bytes.size();
        out.bytes.resize(offset + src.size());
        std::memcpy(out.bytes.data()+offset, src.data(), src.size());
    };
    for (unsigned l = 0; l < levels; ++l) {
        const size_t base = l * meshes * sizeof(Record);
        for (unsigned k = 0; k < meshes; ++k) {
            const auto& m = asset.lod[l][k];
            const unsigned id = l * meshes + k;
            auto& r = records[id];
            r.visualMode = -5;
            r.vertex = static_cast<int32_t>((out.bytes.size()-base)/16);
            append(m.vertices);
            r.pose = static_cast<int32_t>((out.bytes.size()-base)/16);
            append(m.instances);
            commands[id] = {static_cast<uint32_t>(m.indices.size()), static_cast<uint32_t>(m.instances.size()),
                            static_cast<uint32_t>(indices.size()), 0, 0};
            strips[id] = commands[id];
            if (k < chunks) strips[id].count = stripFirst(m, indices, headlandStripVertex);
            else indices.insert(indices.end(), m.indices.begin(), m.indices.end());
        }
    }
    uint32_t id = draws;
    for (uint32_t a = 0; a < asset.extra.size(); ++a)
        for (unsigned l = 0; l < levels; ++l) {
            const auto& parts = asset.extra[a]->lod[l];
            struct Data { size_t vertex; uint32_t first, count, strip; };
            const Extra& e = *asset.extra[a];
            std::vector<Data> data(parts.size());
            for (size_t k = 0; k < parts.size(); ++k, ++id) {
                const Part& p = parts[k];
                if (p.share < 0) {
                    data[k] = {out.bytes.size(), static_cast<uint32_t>(indices.size()), static_cast<uint32_t>(p.mesh.indices.size()), 0};
                    append(p.mesh.vertices);
                    // The headland's stand-in joins by its turf weight alone (real ground where it is turf on flat ground).
                    data[k].strip = stripFirst(p.mesh, indices, [&](const Vertex& v) {
                        return v.uv != 0 && (e.param[15] > .5f ? (v.pigment & 16383) != 0 : joinPoint(e, v.x, v.y, 0.f));
                    }, e.param[14] > .5f);
                } else data[k] = data[p.share];
                const size_t base = id*sizeof(Record);
                auto& r = records[id];
                r.visualMode = -5;
                r.unused[0] = static_cast<int32_t>(a + 1);
                r.vertex = static_cast<int32_t>((data[k].vertex-base)/16);
                r.pose = static_cast<int32_t>((out.bytes.size()-base)/16);
                append(p.mesh.instances);
                commands[id] = {data[k].count, static_cast<uint32_t>(p.mesh.instances.size()), data[k].first, 0, 0};
                strips[id] = commands[id];
                const Part& src = p.share < 0 ? p : parts[p.share];
                // Rocks, curtain and floor fade by the crest too: the whole part joins the strip if one placed triangle can.
                auto crestPlaced = [&] {
                    const auto& ix = src.mesh.indices;
                    for (const Pose& q : p.mesh.instances)
                        for (size_t i = 0; i + 2 < ix.size(); i += 3)
                            if (crestTriangle(src.mesh.vertices[ix[i]], src.mesh.vertices[ix[i + 1]], src.mesh.vertices[ix[i + 2]], &q)) return true;
                    return false;
                };
                if (src.mesh.vertices.front().uv != 0) strips[id].count = data[k].strip;
                else if (e.param[14] > .5f && crestPlaced()) strips[id].count = data[k].count;
                else if (e.param[15] > .5f) strips[id].count = 0;   // no turf on the curtain and floor
                else if (std::none_of(p.mesh.instances.begin(), p.mesh.instances.end(), [&](const Pose& q) { return joinPoint(e, q.row[0][3], q.row[1][3], 25.f); }))
                    strips[id].count = 0;
                Item item{id, a, l, {}};
                std::copy_n(p.box, 6, item.box);
                out.items.push_back(item);
            }
        }
    std::memcpy(out.bytes.data(), records.data(), total*sizeof(Record));
    out.commands = out.bytes.size();
    append(commands);
    out.stripCommands = out.bytes.size();
    append(strips);
    out.indices = out.bytes.size();
    append(indices);
    return out;
}

// Cull only when every corner is outside the same clip plane. The box
// encloses both the cut and its lowered overlap, including the linked rocks.
inline bool boxVisible(const float* m, const float* box) {
    unsigned outside = 15;
    for (int c = 0; c < 8; ++c) {
        const float x = box[c & 1 ? 3 : 0], y = box[c & 2 ? 4 : 1], z = box[c & 4 ? 5 : 2];
        const auto clip = [&](int j) { return x*m[j] + y*m[4+j] + z*m[8+j] + m[12+j]; };
        const float a = clip(0), b = clip(1), w = clip(3);
        outside &= (a < -w ? 1u : 0u) | (a > w ? 2u : 0u) | (b < -w ? 4u : 0u) | (b > w ? 8u : 0u);
        if (!outside) return true;
    }
    return false;
}
inline unsigned boxLevel(const float* box, float x, float y, float z) {
    const auto gap = [](float v, float lo, float hi) { return v < lo ? lo - v : v > hi ? v - hi : 0.f; };
    return level(gap(x, box[0], box[3]), gap(y, box[1], box[4]), gap(z, box[2], box[5]));
}
inline bool visible(const float* m) {
    unsigned outside = 15;
    for (float x : {-900.f,800.f}) for (float y : {200.f,1500.f}) for (float z : {-320.f,820.f}) {
        const auto clip = [&](int j) { return x*m[j] + y*m[4+j] + z*m[8+j] + m[12+j]; };
        const float a = clip(0), b = clip(1), w = clip(3);
        outside &= (a < -w ? 1u : 0u) | (a > w ? 2u : 0u) | (b < -w ? 4u : 0u) | (b > w ? 8u : 0u);
        if (!outside) return true;
    }
    return false;
}
} // namespace mc2::cliff
