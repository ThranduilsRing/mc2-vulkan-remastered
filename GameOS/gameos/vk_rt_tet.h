// vk_rt_tet.h -- Vulkan-free half of the TREE-TT-3 tet canopy proxies: the sidecar parser, the coverage rule, one proxy per tree instance, and the
// staged publish. tools/tree_foliage_cook.py --tet-proxy writes the sidecar; scripts/tests/test_tree_tet_walk.py pins the same bytes the C++ test loads.
#ifndef MC2_VK_RT_TET_H
#define MC2_VK_RT_TET_H

#include <array>
#include <cstdint>
#include <cstring>
#include <istream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace mc2vk::rt::tet {

// TTP1: magic[4], u32 version (1), u32 vertex / tet / hull-triangle counts, u32 reserved, f32 gain, f32 cell, f32 bboxMin[3], f32 bboxMax[3] = 56 bytes
// (the cooker's struct format '<4s5I8f'), then verts f32x3, tets u32x4, adj i32x4, sigma f32, dens f32, hull u32x3, hull_tet i32.
inline constexpr size_t kHeaderBytes = 56;
inline constexpr uint32_t kVersion = 1;

struct Sidecar {
    std::vector<float> verts, sigma;
    std::vector<uint32_t> tets, hull;
    std::vector<int32_t> adj, hullTet;
};

inline std::optional<Sidecar> parseSidecar(std::istream& in) {
    Sidecar out;
    char magic[4];
    uint32_t head[5];   // version, nv, nt, nh, reserved
    float tail[8];
    if (!in.read(magic, 4) || !in.read(reinterpret_cast<char*>(head), sizeof(head)) || !in.read(reinterpret_cast<char*>(tail), sizeof(tail))) return std::nullopt;
    static_assert(4 + sizeof(head) + sizeof(tail) == kHeaderBytes);
    if (std::memcmp(magic, "TTP1", 4) != 0 || head[0] != kVersion) return std::nullopt;
    const size_t nv = head[1], nt = head[2], nh = head[3];
    if (nv == 0 || nt == 0 || nh == 0 || nt > (1u << 22) || nv > (1u << 22) || nh > (1u << 24)) return std::nullopt;
    auto take = [&](auto& v, size_t n) { v.resize(n); return static_cast<bool>(in.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(n * sizeof(v[0])))); };
    std::vector<float> dens;
    if (!(take(out.verts, nv * 3) && take(out.tets, nt * 4) && take(out.adj, nt * 4) && take(out.sigma, nt) && take(dens, nt) && take(out.hull, nh * 3) &&
          take(out.hullTet, nh)))
        return std::nullopt;
    if (in.peek() != std::char_traits<char>::eof()) return std::nullopt;   // trailing bytes: a layout the reader does not know
    return out;
}

// FOLIAGE-LAB S, stand-in B: masked-card proxy. TCC1: magic[4], u32 version (1), cards, mask resolution, reserved, f32 bboxMin[3], bboxMax[3] = 44 bytes,
// then per card 4 corners f32x3 (uv (0,0) (1,0) (1,1) (0,1); the runtime splits (0,1,2) (0,2,3)), then cards * res * res alpha bytes. tools/tree_foliage_cook.py --card-proxy.
struct CardSidecar {
    std::vector<float> verts;
    std::vector<uint8_t> mask;
    uint32_t cards = 0, res = 0;
};

inline std::optional<CardSidecar> parseCardSidecar(std::istream& in) {
    CardSidecar out;
    char magic[4];
    uint32_t head[4];   // version, cards, res, reserved
    float tail[6];
    if (!in.read(magic, 4) || !in.read(reinterpret_cast<char*>(head), sizeof(head)) || !in.read(reinterpret_cast<char*>(tail), sizeof(tail))) return std::nullopt;
    if (std::memcmp(magic, "TCC1", 4) != 0 || head[0] != kVersion) return std::nullopt;
    const size_t cards = head[1], res = head[2];
    if (cards == 0 || cards > 4096 || res == 0 || res > 256) return std::nullopt;
    out.cards = static_cast<uint32_t>(cards), out.res = static_cast<uint32_t>(res);
    out.verts.resize(cards * 12);
    out.mask.resize(cards * res * res);
    if (!in.read(reinterpret_cast<char*>(out.verts.data()), static_cast<std::streamsize>(out.verts.size() * 4)) ||
        !in.read(reinterpret_cast<char*>(out.mask.data()), static_cast<std::streamsize>(out.mask.size())))
        return std::nullopt;
    if (in.peek() != std::char_traits<char>::eof()) return std::nullopt;
    return out;
}

// Publication is all or nothing per scene: the receivers drop the baked / raster tree term globally once the proxy bit is set, so every tree type of the
// scene must have a species (and with it a proxy), else a tree without one would lose its shadow.
inline bool coversEveryTree(const std::set<uint32_t>& treeTypes, const std::map<uint32_t, std::string>& speciesOfType) {
    if (treeTypes.empty()) return false;
    for (uint32_t t : treeTypes)
        if (!speciesOfType.contains(t)) return false;
    return true;
}

// One proxy per tree OBJECT: a tree is several registry nodes (bark, canopy ...) sharing one transform, and the proxy spans the whole species.
class ProxyPlacements {
public:
    bool first(uint32_t slot, const float transform[12]) {
        std::array<float, 12> t;
        std::memcpy(t.data(), transform, sizeof(t));
        const auto [it, inserted] = seen_.emplace(slot, t);
        return inserted;
    }
private:
    std::set<std::pair<uint32_t, std::array<float, 12>>> seen_;
};

// Staged publish: `staged` holds freshly built proxy resources (or an empty replacement). The live state changes only when the TLAS that references them
// is built; on failure the live state stays whole and the staged resources are retired unpublished. Retire receives each Proxies by rvalue.
template <class Proxies, class Retire>
void publishStaged(Proxies& live, std::optional<Proxies>& staged, bool tlasBuilt, Retire&& retire) {
    if (!staged) return;
    if (tlasBuilt) {
        retire(std::move(live));
        live = std::move(*staged);
    } else {
        retire(std::move(*staged));
    }
    staged.reset();
}

}  // namespace mc2vk::rt::tet

#endif
