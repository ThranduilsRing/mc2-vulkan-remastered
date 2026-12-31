#pragma once
#include "RenderCore/TreeCanopy.h"
#include <glm/glm.hpp>
#include <algorithm>
#include <filesystem>
#include <stdexcept>

namespace mc2::canopy::tool {
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;
using glm::vec2;
using glm::vec3;
using Pixel = std::array<uint8_t,4>;
static_assert(std::endian::native == std::endian::little);

inline void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}
template<class T> std::span<const uint8_t> bytes(const std::vector<T>& v) {
    return {reinterpret_cast<const uint8_t*>(v.data()),v.size()*sizeof(T)};
}
struct Image {
    unsigned w, h;
    std::vector<Pixel> pixels;
    Pixel sample(vec2 uv) const;
};
struct Vertex {
    vec3 p, n;
    vec2 uv;
    uint32_t light{};
};
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<unsigned> indices;
};
struct Model {
    Mesh crown, wood[2];
    Image diffuse;
    Bytes bark[2];
};
struct Blade {
    vec3 centre, width, halfLength, normal;
    vec2 low, extent;
    unsigned scan{}, cell{};
    float coverage{};
};
struct Crown {
    std::vector<Blade> blades;
    Image sheet;
    Bytes pictures;
    size_t nearCount=SIZE_MAX;
    std::array<size_t,4> limbCap{84000,18600,3600,800};
    // Preserve the broadleaf reductions, including rounding at L3.
    std::array<float,4> aspectLimit{0,9,7.f-1.6f*2,7.f-1.6f*3};
    std::array<float,4> radius{1,1,1,1};
    std::array<unsigned,4> exposure{128,128,128,128};
};
struct Level {
    Mesh meshes[3];
    std::vector<Leaf> leaves;
    std::vector<uint32_t> split;
    Fit fit{};
};
Bytes read(const fs::path& path, size_t limit);
Model load(const fs::path& glb, const fs::path& textures);
void fitStand(Model& model,const Species& tree);
unsigned cageCell(vec3 point);
Crown fitCrown(const Model& model, const Species& tree);
Level reduce(const Model& model, const Crown& crown, const Species& tree, unsigned level);
void light(Level& level,bool solid);
Bytes encode(const Level& level, const std::array<std::string,3>& textures);
std::vector<Packet> packets(const Bytes& glb);
Bytes tga(const Image& image);
void cookProvider(const fs::path& output, const fs::path& textures,
                  const std::vector<std::pair<unsigned,fs::path>>& inputs);
}
