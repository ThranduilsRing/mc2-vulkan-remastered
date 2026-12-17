// cockpit_glb.h -- a small self-contained .glb reader for the cockpit interior draw pass (vulkan_cockpit_interior.cpp).
//
// WHAT: parses a binary glTF 2.0 file into one CPU-side Model: interleaved vertices (position, normal, uv0), a uint32 index
// list grouped into draws per material, the materials the pass shades (base colour, emissive, roughness, glass) and the
// embedded images decoded to RGBA8. Node transforms are baked into the vertices.
// WHY NOT ImportGeometryFromFile: that importer ends in the TG_TypeMultiShape structures the legacy shape path draws; it drops
// emissive screens, glass blending and embedded images, which are what an interior is made of. The interior is its own draw pass
// with its own lighting, so it reads the file directly.
// FRAME: metres, origin = the pilot's eye, glTF +Z forward, +Y up, +X to the pilot's left (tools/cockpit_kit contract).
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace mc2::cockpit {

struct Vertex { float pos[3]; float nrm[3]; float uv[2]; };

struct Image { int w = 0, h = 0; std::vector<uint8_t> rgba; };

struct Material {
    std::string name;
    float baseColor[4] = {1, 1, 1, 1};
    float emissive[3] = {0, 0, 0};   // factor x KHR_materials_emissive_strength
    float roughness = 0.6f;
    float metallic = 0.0f;
    float normalScale = 1.0f;
    bool glass = false;              // KHR_materials_transmission or alphaMode BLEND: drawn last, alpha blended
    int baseImage = -1, emissiveImage = -1, normalImage = -1, mrImage = -1;   // index into Model::images, -1 = none
};

struct Draw { uint32_t material = 0, firstIndex = 0, indexCount = 0; };

struct Model {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<Draw> draws;          // opaque draws first, glass draws last
    uint32_t firstGlassDraw = 0;      // draws[firstGlassDraw..] are glass
    std::vector<Material> materials;
    std::vector<Image> images;
    std::string attachBone;           // cockpit_attach extras: the bone the interior rides (j_COCKPIT)
    float boundsMin[3] = {0, 0, 0}, boundsMax[3] = {0, 0, 0};
    uint32_t triangleCount() const { return static_cast<uint32_t>(indices.size() / 3); }
};

// The model, or why the file is not a usable glb. decodeImages=false skips the PNG/JPEG decode (tests).
std::expected<Model, std::string> parseGlb(std::span<const std::uint8_t> data, bool decodeImages = true);

// The three shipped interiors, by weight class: 0 light, 1 medium, 2 assault (heavy maps to assault).
int variantForTonnage(float tonnage);
const char* variantName(int variant);   // "light" / "medium" / "assault"

}  // namespace mc2::cockpit
