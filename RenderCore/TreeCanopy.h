#pragma once
#include "../mclib/fast_hash.h"
#include "CurrentMission.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mc2::canopy {
// Version 1 consumes the restored placement cook. The three V3 stations
// replace the old absolute vertex fan (corner 3 shares the centre station).
struct Leaf {
    uint32_t axes[5], light[3], tag, mean;
};
static_assert(sizeof(Leaf) == 40);
struct Fit {
    uint32_t count;
    uint64_t digest;
    float length, height;
};
struct Species {
    std::string_view appearance, family;
    int distances[3];
    Fit fits[2];
    unsigned firstScan, lastScan;
    unsigned solidBudget{}; // nonzero for individual opaque blades, measured fits only
    std::string_view alternate{};
};
inline constexpr size_t pinnedSpecies = 4;
inline constexpr Species species[] = {
    {"tc1_1","island_tree_01_cells",{1300,2700,3600},
        {{44168,0xd5625d668017bfeeULL,1.981f,68},{11500,0xd36c6b81bd886711ULL,3.749f,68}},8,15},
    {"tc1_2","island_tree_03_cells",{1400,3000,5100},
        {{58696,0x3355fcabc45f4f22ULL,2.063f,58},{15500,0x9049fabeadebc94dULL,3.359f,58}},64,71},
    {"tc1_3","jacaranda_tree_cells",{1500,2600,4200},
        {{60378,0xe7df05ddc897c89fULL,2.936f,70},{11700,0x9617ebe45cbba9abULL,5.930f,70}},72,75},
    {"tc1_4","tree_small_02_cells",{2000,2300,3100},
        {{30250,0x19601e6ebed7a856ULL,2.545f,88},{7400,0xcdbd1f6b8a0671c0ULL,5.719f,89}},76,91},
    // Keep the original scan IDs and their +32 detail partners untouched.
    // Conifer budgets are doubled: at L1 the coarser share read as stars and wide leaves, not needles.
    {"pine1","pine_a_cells",{380,840,1650},{},0,1,30000,"pine_c"},
    {"pine2","fir_a_cells",{380,840,1650},{},2,3,32000,"fir_b"},
    {"pine3","pine_b_cells",{380,840,1650},{},4,5,22000},
    {"pine_c","pine_c_cells",{380,840,1650},{},6,7,27000},
    {"fir_b","fir_b_cells",{380,840,1650},{},16,17,23000},
    {"oak1","poplar1_cells",{380,840,1650},{},18,19,6500},
    {"oak2","poplar2_cells",{380,840,1650},{},20,21,7200},
    {"oak3","poplar3_cells",{380,840,1650},{},22,23,10500,"poplar4"},
    {"poplar4","poplar4_cells",{380,840,1650},{},24,25,9000},
    {"maple1","whitepoplar1_cells",{380,840,1650},{},26,27,9500},
    {"maple2","whitepoplar2_cells",{380,840,1650},{},28,29,8400},
    {"maple3","whitepoplar3_cells",{380,840,1650},{},30,31,12000,"white4"},
    {"white4","whitepoplar4_cells",{380,840,1650},{},92,93,15000}
};
// Stock trees without a model of their own, by lowercase stock name.
// The oaks of the two snowy oak maps are conifers: broad green crowns do not belong in snow.
inline const char* standIn(std::string_view stock, std::string_view mission = {}) {
    if ((mission == "mc2_18" || mission == "mc2_20") && stock.size() == 4 && (stock[0] | 32) == 'o' && (stock[1] | 32) == 'a' && (stock[2] | 32) == 'k') {
        if (stock[3] == '1') return "pine1";
        if (stock[3] == '2') return "fir_b";
        if (stock[3] == '3') return "pine3";
    }
    constexpr std::pair<std::string_view, const char*> pairs[] = {
        {"tc1_2","tc1_1"},{"tc1_3","tc1_1"},{"oak1","tc1_4"},{"oak2","tc1_1"},{"oak3","tc1_4"},{"poplar4","tc1_4"},
        {"maple1","tc1_1"},{"maple2","tc1_1"},{"maple3","tc1_1"},{"white4","tc1_1"},{"willow1","tc1_1"},{"willow2","tc1_1"},{"willow3","tc1_1"},
        {"birch1","tc1_1"},{"birch2","tc1_1"},{"birch3","tc1_1"},{"jungletree1","tc1_1"},{"jungletree2","tc1_1"},
        {"tc2_1","tc1_1"},{"tc2_2","tc1_4"},{"maple","tc1_1"},{"oakclump","tc1_4"},{"birchclump1","tc1_1"}};
    for (const auto& [name, model] : pairs)
        if (std::equal(stock.begin(), stock.end(), name.begin(), name.end(), [](char a, char b) { return (a >= 'A' && a <= 'Z' ? a + 32 : a) == b; })) return model;
    return nullptr;
}
inline constexpr size_t scanBytes = 22369792; // 128 layers, RGBA8, 128x256, nine mip levels
inline constexpr uint64_t scanDigest = 0xf7968bd5874a8db6ULL;
struct Packet {
    uint32_t node, material;
    uint64_t digest; // packed source vertices followed by local indices in primitive order
    bool leaves;
};
inline bool matchesPacket(const Packet& packet, unsigned material, std::span<const uint8_t> vertices,
                          std::span<const uint32_t> indices) {
    if (packet.material != material || indices.empty() || indices.size()%3 || indices.size()/3 > (1u<<18)) return false;
    size_t used = 0;
    for (uint32_t index : indices) {
        if (index >= vertices.size()/40) return false;
        if (size_t(index)+1 > used) used = size_t(index)+1;
    }
    auto hash = content::fastHash(vertices.first(used*40));
    return packet.digest == content::fastHash({reinterpret_cast<const uint8_t*>(indices.data()), indices.size_bytes()}, hash);
}

struct Chain {
    unsigned kind{};
    std::array<Fit,2> fits{};
    uint64_t pictures = scanDigest;
    std::array<std::vector<Packet>,2> packets;
    std::array<std::vector<uint32_t>,2> words;
    std::string directory;
};

inline bool valid(const Leaf& leaf, const Species& tree) {
    const unsigned scan = leaf.tag & 95u;
    if (scan < tree.firstScan || scan > tree.lastScan || !(leaf.tag >> 24) || (leaf.axes[4] >> 17) >= 1296) return false;
    float a[9];
    for (unsigned i = 0; i < 9; ++i) {
        unsigned bits = (leaf.axes[i/2] >> (16*(i%2))) & 65535u;
        unsigned exp = bits >> 10 & 31;
        if (exp == 31) return false;
        a[i] = std::ldexp(float((bits & 1023u) + (exp ? 1024 : 0)), exp ? int(exp)-25 : -24);
        if (bits & 32768u) a[i] = -a[i];
    }
    // A zero cross product has no winding. The sign bit flips the normal,
    // never the two triangles or the UV fan.
    return a[4]*a[8] != a[5]*a[7] || a[5]*a[6] != a[3]*a[8] || a[3]*a[7] != a[4]*a[6];
}

// Version 2 carries measured fits in the provider. Bound both the CPU read
// and the shared two-triangle prefix before allocating GPU storage.
inline bool decodeFit(std::span<const uint8_t> bytes, const Species& tree, const Fit& fit, std::vector<uint32_t>& out) {
    if (!fit.count || fit.count > (4u<<20)/44 || !(fit.length > 0 && fit.length <= 256) ||
        !(fit.height > 0 && fit.height <= 256)) return false;
    if (bytes.size() != size_t(fit.count)*(sizeof(Leaf)+4) || content::fastHash(bytes) != fit.digest) return false;
    for (unsigned i = 0; i < fit.count; ++i) {
        Leaf leaf;
        std::memcpy(&leaf, bytes.data()+sizeof(Leaf)*i, sizeof leaf);
        if (!valid(leaf, tree)) return false;
    }
    out.resize(bytes.size()/4);
    std::memcpy(out.data(), bytes.data(), bytes.size());
    return true;
}

inline bool decode(std::span<const uint8_t> bytes, unsigned kind, unsigned level, std::vector<uint32_t>& out) {
    return kind < pinnedSpecies && level < 2 &&
        decodeFit(bytes, species[kind], species[kind].fits[level], out);
}

// Cook from independent streams so no offsets from another map's VBO or
// concatenated comparison builds become part of the installed format.
inline std::vector<uint8_t> cook(unsigned kind, unsigned level, std::span<const Leaf> leaves,
                                 std::span<const uint32_t> visibility) {
    if (kind >= pinnedSpecies || level >= 2 || leaves.size() != species[kind].fits[level].count ||
        visibility.size() != leaves.size()) return {};
    std::vector<uint8_t> data(leaves.size_bytes()+visibility.size_bytes());
    std::memcpy(data.data(), leaves.data(), leaves.size_bytes());
    std::memcpy(data.data()+leaves.size_bytes(), visibility.data(), visibility.size_bytes());
    std::vector<uint32_t> checked;
    if (!decode(data, kind, level, checked)) return {};
    return data;
}
}

namespace mc2::canopy {
// Only exact static LOD rows may leave the normal lists. Dynamic and
// overlap rows must keep their coverage, blend and damage behaviour.
inline constexpr float staticRow = -1.5f;
inline bool sourceCard(const Fit& fit, const float* m, const float* clip, float width) {
    float z = -clip[3]*m[3] + clip[7]*m[11] + clip[11]*(m[7]+fit.height*m[5]) + clip[15];
    float focal = .5f*width*std::sqrt(clip[0]*clip[0]+clip[4]*clip[4]+clip[8]*clip[8]);
    // pi/4 is the mean projected fraction for isotropic directions.
    return fit.length*std::abs(m[5])*focal*.7853981634f >= 16.f*z;
}

inline bool hasNeedles(const Species& s) { return s.family.starts_with("pine") || s.family.starts_with("fir"); }
// True once the nearest blades of a conifer are about 1.4 pixels wide: from there canopy_geometry.slang opens them into needles.
// A blade is .077 of its length wide in every conifer fit; the crown reaches about .6 of its height toward the eye.
inline bool needlesOpen(const Fit& fit, const float* m, const float* clip, float width) {
    const float size = std::abs(m[5]);
    const float z = -clip[3]*m[3] + clip[7]*m[11] + clip[11]*(m[7]+.5f*fit.height*size) + clip[15];
    const float focal = .5f*width*std::sqrt(clip[0]*clip[0]+clip[4]*clip[4]+clip[8]*clip[8]);
    return z > -fit.height*size && .085f*fit.length*size*focal >= 1.f*(std::max)(z-.6f*fit.height*size, 1.f);
}

inline constexpr uint32_t maxRows = 16384;   // 14 bits in canopy_math.hglsl
// Leaves shorter than this on screen, in pixels, get fewer and larger: they shimmer, and most of the pass is spent on them.
inline constexpr float leafPixels = 4.f;
// How often the number of leaves of this tree is halved, with a fraction for the way between two steps.
inline float leavesHalved(const Fit& fit, const float* m, const float* clip, float width) {
    const float z = -clip[3]*m[3] + clip[7]*m[11] + clip[11]*(m[7]+.5f*fit.height*m[5]) + clip[15];
    const float focal = .5f*width*std::sqrt(clip[0]*clip[0]+clip[4]*clip[4]+clip[8]*clip[8]);
    const float pixels = fit.length*std::abs(m[5])*focal*.7853981634f/(std::max)(z,1.f);
    return std::clamp(2.f*std::log2(leafPixels/(std::max)(pixels,.01f)),0.f,5.f);
}
// Half the leaves would need 1.41 times the size for the same summed area. A little less: fewer leaves hide each other less.
inline float leafGrowth(float halved) { return std::exp2(.4f*halved); }

// Coarser trunks and branches for far trees: step k may move the outline by woodError(k) units, and a tree takes the largest step
// that stays below woodPixels on screen at the side of the crown nearest to the eye. Step 0 is the full wood.
inline constexpr unsigned woodSteps = 5;
inline constexpr float woodPixels = .7f;
inline float woodError(unsigned step) { return .1f*float(1u<<(step-1)); }
inline unsigned woodStep(const Fit& fit, const float* m, const float* clip, float width) {
    const float size = std::abs(m[5]);
    const float z = -clip[3]*m[3] + clip[7]*m[11] + clip[11]*(m[7]+.5f*fit.height*size) + clip[15];
    const float focal = .5f*width*std::sqrt(clip[0]*clip[0]+clip[4]*clip[4]+clip[8]*clip[8]);
    const float unit = size*focal/(std::max)(z-.6f*fit.height*size,1.f);   // pixels per unit
    unsigned step = 0;
    while (step<woodSteps && woodError(step+1)*unit<=woodPixels) ++step;
    return step;
}

// The coarse lists depend only on the models, so they are kept in a side file of the game's cache folder. The key covers every model of
// the set, the step count and the error table; a file that is cut, foreign or holds an index outside its kind's vertices is not used.
using WoodLists = std::array<std::vector<uint32_t>, woodSteps>;
static_assert(std::endian::native == std::endian::little, "the side file holds the lists as they lie in memory");
inline uint64_t woodCacheKey(std::span<const uint64_t> models) {
    std::array<float, woodSteps+1> table{};
    table[0] = float(woodSteps);
    for (unsigned k = 1; k <= woodSteps; ++k) table[k] = woodError(k);
    const uint64_t h = content::fastHash({reinterpret_cast<const uint8_t*>(table.data()), sizeof table}, 0x6d63326e6f6f64ull);
    return content::fastHash({reinterpret_cast<const uint8_t*>(models.data()), models.size_bytes()}, h);
}
inline std::vector<uint8_t> woodCachePack(uint64_t key, std::span<const WoodLists> kinds) {
    std::vector<uint8_t> bytes;
    const auto put = [&](uint64_t word, unsigned count) { for (unsigned i = 0; i < count; ++i) bytes.push_back(uint8_t(word >> (8*i))); };
    put(0x444f4f57u, 4); put(key, 8); put(kinds.size(), 4);
    for (const auto& kind : kinds)
        for (const auto& list : kind) {
            put(list.size(), 4);
            const size_t at = bytes.size();
            bytes.resize(at+4*list.size());
            if (!list.empty()) std::memcpy(bytes.data()+at, list.data(), 4*list.size());
        }
    put(content::fastHash(bytes), 8);
    return bytes;
}
// vertexCounts has one entry per kind, in the order they were packed.
inline bool woodCacheRead(std::span<const uint8_t> bytes, uint64_t key, std::span<const size_t> vertexCounts, std::vector<WoodLists>& out) {
    if (bytes.size() < 24) return false;
    const auto get = [&](size_t at, unsigned count) { uint64_t word = 0; for (unsigned i = 0; i < count; ++i) word |= uint64_t(bytes[at+i]) << (8*i); return word; };
    const size_t end = bytes.size()-8;
    if (get(0,4) != 0x444f4f57u || get(4,8) != key || get(12,4) != vertexCounts.size() ||
        get(end,8) != content::fastHash(bytes.first(end))) return false;
    std::vector<WoodLists> made(vertexCounts.size());
    size_t at = 16;
    for (size_t j = 0; j < made.size(); ++j)
        for (auto& list : made[j]) {
            if (at+4 > end) return false;
            const size_t count = size_t(get(at,4));
            at += 4;
            if (count%3 || count > (end-at)/4) return false;
            list.resize(count);
            if (count) std::memcpy(list.data(), bytes.data()+at, 4*count);
            at += 4*count;
            if (count && *std::max_element(list.begin(), list.end()) >= vertexCounts[j]) return false;
        }
    if (at != end) return false;
    out = std::move(made);
    return true;
}

// Near and far plants of one kind stand mixed, and each change between them is a command of its own: a fern field needs thousands. Past the
// limit the whole view falls back to the ordinary drawing, which is slower and looks different.
inline constexpr uint64_t maxCommands = 12000;
inline bool room(uint64_t slots, uint64_t commands, uint64_t triangles) {
    return slots < maxRows && commands < maxCommands && triangles && triangles <= (1u<<18);
}

inline bool canSplit(bool reflected, bool sun, bool hot) {
    return !reflected && sun && hot;
}

// All packets use the same two triangles per blade. Vertex indices are
// relative to the slot's record base, even when HZB skips earlier slots.
inline std::vector<uint32_t> kiteIndices(uint32_t count) {
    if (!room(0,0,2ull*count)) return {};
    std::vector<uint32_t> words;
    words.reserve(6*count);
    for (uint32_t j=0;j<count;++j)
        for (uint32_t k : {0u,1u,3u,1u,2u,3u}) words.push_back(4*j+k);
    return words;
}

// Keep the original record numbers, split-light offsets and tie order. The
// second index range is only for static L1 kites, never cards or folded blades.
constexpr bool labKites(unsigned level, bool folded, uint32_t count) {
    return level==1 && !folded && count>=4 && count%4==0;
}

inline std::vector<uint32_t> prunedIndices(uint32_t count) {
    if (!room(0,0,2ull*count) || count%4) return {};
    std::vector<uint32_t> words;
    words.reserve(18*(count/4));
    for (uint32_t i=0;i<count;i+=4) {
        // Vary the omission across cage-sorted groups without a frame seed.
        uint32_t skip=((i/4)*2654435761u)>>30;
        for (uint32_t j=0;j<4;++j) if (j!=skip)
            for (uint32_t k : {0u,1u,3u,1u,2u,3u}) words.push_back(4*(i+j)+k);
    }
    return words;
}

inline bool appendWood(std::span<const uint8_t> vertices, std::span<const uint32_t> indices,
                       std::vector<uint32_t>& stream) {
    if (indices.size()%3) return false;
    for (size_t i=0; i<indices.size(); i+=3) {
        auto face=indices.subspan(i,3);
        const uint8_t* p[3];
        for (unsigned k=0; k<3; ++k) {
            if (face[k] >= vertices.size()/40) return false;
            p[k]=vertices.data()+40ull*face[k];
        }
        // Only equal positions share both their cage and their clip
        // position for every instance. Keep all other faces in order.
        if (std::memcmp(p[0],p[1],12) && std::memcmp(p[1],p[2],12) && std::memcmp(p[2],p[0],12))
            stream.insert(stream.end(),face.begin(),face.end());
    }
    return true;
}
}
