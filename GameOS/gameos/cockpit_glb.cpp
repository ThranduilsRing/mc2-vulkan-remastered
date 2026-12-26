// cockpit_glb.cpp -- see cockpit_glb.h.

#include "cockpit_glb.h"

#include "utils/Image.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <optional>
#include <string_view>

namespace mc2::cockpit {
namespace {

using json = nlohmann::json;

constexpr uint32_t kGlbMagic = 0x46546C67u, kChunkJson = 0x4E4F534Au, kChunkBin = 0x004E4942u;
constexpr size_t kMaxVertices = 4u << 20, kMaxIndices = 12u << 20, kMaxNodes = 100000;
constexpr uint64_t kMaxInt = 0x7FFFFFFFu;   // INT32_MAX: the largest value any index, count, size or enum field may hold

// THE checked-integer read: a JSON non-negative integer no larger than INT32_MAX, with no narrowing or float conversion;
// nullopt for any other type, a negative or fractional number, or a value past INT32_MAX. Every index/count/enum/size read uses it.
std::optional<uint64_t> asUint(const json& v) {
    if (v.is_number_unsigned()) { const uint64_t u = v.get<uint64_t>(); if (u <= kMaxInt) return u; }
    return std::nullopt;
}

// An optional integer member: `def` when absent, nullopt when present but not a checked integer (asUint).
std::optional<uint64_t> uintField(const json& o, const char* key, uint64_t def) {
    if (!o.is_object()) return std::nullopt;
    const auto it = o.find(key);
    return it == o.end() ? std::optional<uint64_t>(def) : asUint(*it);
}

struct Reader {
    const json& doc;
    const uint8_t* bin;
    size_t binSize;
    std::string* err;

    std::nullopt_t fail(std::string_view msg) { if (err && err->empty()) *err = std::string(msg); return std::nullopt; }

    // A bufferView on buffer 0 whose whole byte range lies inside the binary chunk, or null with the error set.
    const json* bufferView(std::optional<uint64_t> index) {
        if (!index || !doc.contains("bufferViews") || *index >= doc["bufferViews"].size()) { fail("bufferView index"); return nullptr; }
        const json& bv = doc["bufferViews"][static_cast<size_t>(*index)];
        const auto off = uintField(bv, "byteOffset", 0), len = uintField(bv, "byteLength", 0), buffer = uintField(bv, "buffer", 0);
        if (!off || !len || !buffer || *buffer != 0 || *off > binSize || *len > binSize - *off) { fail("bufferView range outside the binary chunk"); return nullptr; }
        return &bv;
    }

    // One accessor's layout in the binary chunk (normalized integer attributes are decoded as glTF defines them).
    struct Accessor { size_t count = 0; int comps = 0, ctype = 0; const uint8_t* base = nullptr; size_t stride = 0; bool normalized = false; };
    std::optional<Accessor> accessorInfo(std::optional<uint64_t> index) {
        Accessor acc;
        auto& [count, comps, ctype, base, stride, normalized] = acc;
        if (!index || !doc.contains("accessors") || *index >= doc["accessors"].size()) return fail("accessor index");
        const json& a = doc["accessors"][static_cast<size_t>(*index)];
        if (a.contains("sparse")) return fail("sparse accessors are not supported");
        if (!a.contains("bufferView")) return fail("accessor without bufferView");
        const json* bvp = bufferView(asUint(a["bufferView"]));
        if (!bvp) return std::nullopt;
        const json& bv = *bvp;
        const auto countField = uintField(a, "count", 0), ctypeField = uintField(a, "componentType", 0), accOffField = uintField(a, "byteOffset", 0);
        const auto viewOffField = uintField(bv, "byteOffset", 0), viewLenField = uintField(bv, "byteLength", 0), strideField = uintField(bv, "byteStride", 0);
        if (!countField || !ctypeField || !accOffField || !viewOffField || !viewLenField || !strideField) return fail("accessor integer field");
        if (*countField > kMaxIndices || *strideField > (1u << 20)) return fail("accessor count or stride too large");
        count = static_cast<size_t>(*countField);
        ctype = static_cast<int>(std::min<uint64_t>(*ctypeField, 0xFFFF));
        normalized = a.value("normalized", false);
        const std::string type = a.value("type", "");
        comps = type == "SCALAR" ? 1 : type == "VEC2" ? 2 : type == "VEC3" ? 3 : type == "VEC4" ? 4 : 0;
        if (!comps) return fail("accessor type");
        const size_t csize = (ctype == 5126 || ctype == 5125) ? 4 : (ctype == 5123 || ctype == 5122) ? 2 : (ctype == 5121 || ctype == 5120) ? 1 : 0;
        if (!csize) return fail("accessor component type");
        const size_t viewOff = static_cast<size_t>(*viewOffField), viewLen = static_cast<size_t>(*viewLenField), accOff = static_cast<size_t>(*accOffField);
        stride = static_cast<size_t>(*strideField);
        if (!stride) stride = csize * comps;
        const size_t len = count ? (count - 1) * stride + csize * comps : 0;
        if (accOff > viewLen || len > viewLen - accOff) return fail("accessor range outside its bufferView");
        base = bin + viewOff + accOff;
        return acc;
    }

    static float comp(const uint8_t* p, int ctype, bool normalized) {
        switch (ctype) {
        case 5126: { float f; std::memcpy(&f, p, 4); return f; }
        case 5125: { uint32_t v; std::memcpy(&v, p, 4); return static_cast<float>(v); }
        case 5123: { uint16_t v; std::memcpy(&v, p, 2); return normalized ? v / 65535.0f : static_cast<float>(v); }
        case 5122: { int16_t v; std::memcpy(&v, p, 2); return normalized ? std::max(v / 32767.0f, -1.0f) : static_cast<float>(v); }
        case 5121: return normalized ? *p / 255.0f : static_cast<float>(*p);
        default:   return normalized ? std::max(static_cast<int8_t>(*p) / 127.0f, -1.0f) : static_cast<float>(static_cast<int8_t>(*p));
        }
    }

    // The accessor's elements as `wantComps` floats each, element-major.
    std::optional<std::vector<float>> readFloats(std::optional<uint64_t> accessor, int wantComps) {
        const std::optional<Accessor> a = accessorInfo(accessor);
        if (!a) return std::nullopt;
        if (a->comps != wantComps) return fail("attribute component count");
        const size_t csize = (a->ctype == 5126 || a->ctype == 5125) ? 4 : (a->ctype == 5123 || a->ctype == 5122) ? 2 : 1;
        std::vector<float> out;
        out.reserve(a->count * static_cast<size_t>(a->comps));
        for (size_t i = 0; i < a->count; ++i) {
            const uint8_t* element = a->base + i * a->stride;
            for (int c = 0; c < a->comps; ++c) out.push_back(comp(element + static_cast<size_t>(c) * csize, a->ctype, a->normalized));
        }
        return out;
    }

    // Index accessors are unsigned 8/16/32-bit integers, decoded directly (no float round trip).
    std::optional<std::vector<uint32_t>> readIndices(std::optional<uint64_t> accessor) {
        const std::optional<Accessor> a = accessorInfo(accessor);
        if (!a) return std::nullopt;
        if (a->comps != 1 || (a->ctype != 5121 && a->ctype != 5123 && a->ctype != 5125)) return fail("index accessor type");
        std::vector<uint32_t> out;
        out.reserve(a->count);
        for (size_t i = 0; i < a->count; ++i) {
            const uint8_t* p = a->base + i * a->stride;
            uint32_t v = *p;
            if (a->ctype == 5123) { uint16_t w; std::memcpy(&w, p, 2); v = w; }
            else if (a->ctype == 5125) std::memcpy(&v, p, 4);
            out.push_back(v);
        }
        return out;
    }
};

glm::mat4 nodeMatrix(const json& n) {
    if (n.contains("matrix") && n["matrix"].size() == 16) {
        glm::mat4 m(1.0f);
        for (int i = 0; i < 16; ++i) m[i / 4][i % 4] = n["matrix"][i].get<float>();
        return m;
    }
    glm::vec3 t(0.0f), s(1.0f);
    glm::quat q(1.0f, 0.0f, 0.0f, 0.0f);
    if (n.contains("translation") && n["translation"].size() == 3) t = {n["translation"][0].get<float>(), n["translation"][1].get<float>(), n["translation"][2].get<float>()};
    if (n.contains("scale") && n["scale"].size() == 3) s = {n["scale"][0].get<float>(), n["scale"][1].get<float>(), n["scale"][2].get<float>()};
    if (n.contains("rotation") && n["rotation"].size() == 4) q = glm::quat(n["rotation"][3].get<float>(), n["rotation"][0].get<float>(), n["rotation"][1].get<float>(), n["rotation"][2].get<float>());
    return glm::translate(glm::mat4(1.0f), t) * glm::mat4_cast(q) * glm::scale(glm::mat4(1.0f), s);
}

// The image a material texture slot samples (Material keeps -1 for none).
// `bad` is set when the texture's "source" is malformed or past the images array.
std::optional<int> imageOfTexture(const json& doc, const json& texInfo, bool& bad) {
    if (!texInfo.is_object() || !texInfo.contains("index")) return std::nullopt;
    const auto t = asUint(texInfo["index"]);
    if (!t || !doc.contains("textures") || *t >= doc["textures"].size()) { bad = true; return std::nullopt; }
    const json& tex = doc["textures"][static_cast<size_t>(*t)];
    if (!tex.contains("source")) return std::nullopt;
    const auto source = asUint(tex["source"]);
    const size_t imageCount = doc.contains("images") ? doc["images"].size() : 0;
    if (!source || *source >= imageCount) { bad = true; return std::nullopt; }
    return static_cast<int>(*source);
}

}  // namespace

namespace {
std::expected<Model, std::string> parseGlbUnchecked(std::span<const std::uint8_t> file, bool decodeImages);
}

// Wrong-typed glTF fields make nlohmann throw; a bad file is an error value, never an exception.
std::expected<Model, std::string> parseGlb(std::span<const std::uint8_t> file, bool decodeImages) {
    try {
        return parseGlbUnchecked(file, decodeImages);
    } catch (const std::exception& e) {
        return std::unexpected(std::string("bad glTF field: ") + e.what());
    }
}

namespace {
std::expected<Model, std::string> parseGlbUnchecked(std::span<const std::uint8_t> file, bool decodeImages) {
    const uint8_t* const data = file.data();
    const size_t size = file.size();
    Model out;
    std::string err;
    if (!data || size < 20) return std::unexpected(std::string("file too small"));
    uint32_t magic, version, total;
    std::memcpy(&magic, data, 4); std::memcpy(&version, data + 4, 4); std::memcpy(&total, data + 8, 4);
    if (magic != kGlbMagic || version != 2 || total > size) return std::unexpected(std::string("not a glb 2.0 file"));
    const uint8_t* jsonData = nullptr; size_t jsonSize = 0;
    const uint8_t* bin = nullptr; size_t binSize = 0;
    for (size_t pos = 12; pos + 8 <= total;) {
        uint32_t len, type;
        std::memcpy(&len, data + pos, 4); std::memcpy(&type, data + pos + 4, 4);
        pos += 8;
        if (pos + len > total) return std::unexpected(std::string("chunk past the end of the file"));
        if (type == kChunkJson && !jsonData) { jsonData = data + pos; jsonSize = len; }
        else if (type == kChunkBin && !bin) { bin = data + pos; binSize = len; }
        pos += (static_cast<size_t>(len) + 3u) & ~static_cast<size_t>(3);
    }
    if (!jsonData || !bin) return std::unexpected(std::string("missing json or binary chunk"));
    json doc = json::parse(jsonData, jsonData + jsonSize, nullptr, false);
    if (doc.is_discarded() || !doc.is_object() || !doc.contains("meshes") || !doc.contains("nodes")) return std::unexpected(std::string("bad glTF json"));
    // Every collection the walk indexes must be an array (an object or number would iterate or size as something else).
    for (const char* key : {"meshes", "nodes", "scenes", "images", "materials", "textures", "bufferViews", "accessors"})
        if (doc.contains(key) && !doc[key].is_array()) return std::unexpected(std::string("glTF collection is not an array: ") + key);
    if (doc["nodes"].size() > kMaxNodes) return std::unexpected(std::string("too many nodes"));

    // Images first: material slots point at them. Only embedded (bufferView) images are read.
    Reader rd{doc, bin, binSize, &err};
    if (doc.contains("images")) {
        for (const json& im : doc["images"]) {
            Image img;
            if (decodeImages && im.contains("bufferView")) {
                const json* bv = rd.bufferView(asUint(im["bufferView"]));
                if (!bv) return std::unexpected(err);
                const size_t off = static_cast<size_t>(*uintField(*bv, "byteOffset", 0)), len = static_cast<size_t>(*uintField(*bv, "byteLength", 0));
                {
                    ::Image decoded;
                    if (decoded.loadPNG(bin + off, len) && decoded.getPixels()) {
                        img.w = decoded.getWidth(); img.h = decoded.getHeight();
                        img.rgba.assign(decoded.getPixels(), decoded.getPixels() + static_cast<size_t>(img.w) * img.h * 4);
                    }
                }
            }
            out.images.push_back(std::move(img));
        }
    }

    if (doc.contains("materials")) {
        for (const json& m : doc["materials"]) {
            Material mat;
            bool badTexture = false;
            mat.name = m.value("name", "");
            if (m.contains("pbrMetallicRoughness")) {
                const json& p = m["pbrMetallicRoughness"];
                if (p.contains("baseColorFactor") && p["baseColorFactor"].size() == 4)
                    for (int i = 0; i < 4; ++i) mat.baseColor[i] = p["baseColorFactor"][i].get<float>();
                mat.roughness = p.value("roughnessFactor", 1.0f);
                mat.metallic = p.value("metallicFactor", 1.0f);
                if (p.contains("baseColorTexture")) mat.baseImage = imageOfTexture(doc, p["baseColorTexture"], badTexture).value_or(-1);
                if (p.contains("metallicRoughnessTexture")) mat.mrImage = imageOfTexture(doc, p["metallicRoughnessTexture"], badTexture).value_or(-1);
            }
            if (m.contains("normalTexture")) { mat.normalImage = imageOfTexture(doc, m["normalTexture"], badTexture).value_or(-1); mat.normalScale = m["normalTexture"].value("scale", 1.0f); }
            float strength = 1.0f;
            if (m.contains("extensions")) {
                const json& ext = m["extensions"];
                if (ext.contains("KHR_materials_emissive_strength")) strength = ext["KHR_materials_emissive_strength"].value("emissiveStrength", 1.0f);
                if (ext.contains("KHR_materials_transmission")) {
                    const float transmission = ext["KHR_materials_transmission"].value("transmissionFactor", 0.0f);
                    if (transmission > 0.0f) {
                        // No refraction target in the post-resolve pass. Approximate transmission
                        // with coverage and retain a small surface reflection on clear panes.
                        mat.glass = true;
                        mat.baseColor[3] *= 1.0f - std::min(0.92f, transmission);
                    }
                }
            }
            if (m.value("alphaMode", "OPAQUE") == "BLEND") mat.glass = true;
            if (m.contains("emissiveFactor") && m["emissiveFactor"].size() == 3)
                for (int i = 0; i < 3; ++i) mat.emissive[i] = m["emissiveFactor"][i].get<float>() * strength;
            if (m.contains("emissiveTexture")) mat.emissiveImage = imageOfTexture(doc, m["emissiveTexture"], badTexture).value_or(-1);
            if (badTexture) return std::unexpected(std::string("texture source index"));
            out.materials.push_back(std::move(mat));
        }
    }
    if (out.materials.empty()) out.materials.emplace_back();

    struct PendingDraw { uint32_t material; std::vector<uint32_t> idx; };
    std::vector<PendingDraw> pending;
    size_t pendingIndices = 0;   // indices held in `pending` across every mesh instance (out.indices is only filled after the walk)
    bool haveBounds = false;

    // Walk the scene's node tree, baking each mesh instance's world transform into its vertices.
    // A node is marked visited when it is PUSHED: a cycle or a node reached twice is refused before it can grow the stack,
    // so the pending stack never holds more than one entry per node (and the node count is capped above).
    const size_t nodeCount = doc["nodes"].size();
    std::vector<bool> visited(nodeCount, false);
    std::vector<std::pair<uint64_t, glm::mat4>> stack;
    const auto pushNode = [&](const json& ref, const glm::mat4& parent) {
        const auto ni = asUint(ref);
        if (!ni || *ni >= nodeCount || visited[static_cast<size_t>(*ni)] || stack.size() >= nodeCount) return false;
        visited[static_cast<size_t>(*ni)] = true;
        stack.push_back({*ni, parent});
        return true;
    };
    const auto sceneField = uintField(doc, "scene", 0);
    if (!sceneField) return std::unexpected(std::string("scene index"));
    if (doc.contains("scenes")) {
        if (*sceneField >= doc["scenes"].size()) return std::unexpected(std::string("scene index"));
        const json& sc = doc["scenes"][static_cast<size_t>(*sceneField)];
        if (sc.is_object() && sc.contains("nodes")) {
            if (!sc["nodes"].is_array()) return std::unexpected(std::string("bad node graph"));
            for (const json& r : sc["nodes"]) if (!pushNode(r, glm::mat4(1.0f))) return std::unexpected(std::string("bad node graph"));
        }
    } else {
        // No scenes: every node that is nobody's child is a root.
        std::vector<bool> isChild(nodeCount, false);
        for (const json& n : doc["nodes"])
            if (n.is_object() && n.contains("children") && n["children"].is_array())
                for (const json& c : n["children"]) if (const auto ci = asUint(c); ci && *ci < nodeCount) isChild[static_cast<size_t>(*ci)] = true;
        for (size_t i = 0; i < nodeCount; ++i) if (!isChild[i]) pushNode(json(static_cast<uint64_t>(i)), glm::mat4(1.0f));
    }
    while (!stack.empty()) {
        auto [ni, parent] = stack.back();
        stack.pop_back();
        const json& node = doc["nodes"][static_cast<size_t>(ni)];
        if (!node.is_object()) return std::unexpected(std::string("bad node graph"));
        const glm::mat4 world = parent * nodeMatrix(node);
        for (int i = 0; i < 16; ++i) if (!std::isfinite(world[i / 4][i % 4])) return std::unexpected(std::string("non-finite node transform"));
        if (node.contains("extras") && node["extras"].contains("attach_bone")) out.attachBone = node["extras"]["attach_bone"].get<std::string>();
        if (node.contains("children")) {
            if (!node["children"].is_array()) return std::unexpected(std::string("bad node graph"));
            for (const json& c : node["children"]) if (!pushNode(c, world)) return std::unexpected(std::string("bad node graph"));
        }
        if (!node.contains("mesh")) continue;
        const glm::mat3 nrmMat = glm::transpose(glm::inverse(glm::mat3(world)));
        const auto meshIndex = asUint(node["mesh"]);
        if (!meshIndex || *meshIndex >= doc["meshes"].size()) return std::unexpected(std::string("mesh index"));
        const json& meshJson = doc["meshes"][static_cast<size_t>(*meshIndex)];
        if (!meshJson.is_object() || !meshJson.contains("primitives")) continue;
        if (!meshJson["primitives"].is_array()) return std::unexpected(std::string("bad primitives"));
        for (const json& prim : meshJson["primitives"]) {
            if (!prim.is_object()) return std::unexpected(std::string("bad primitives"));
            const auto mode = uintField(prim, "mode", 4);
            if (!mode) return std::unexpected(std::string("primitive mode"));
            if (*mode != 4 || !prim.contains("attributes") || !prim["attributes"].is_object() || !prim["attributes"].contains("POSITION")) continue;
            const auto readFailed = [&] { return std::unexpected(err.empty() ? std::string("attribute count mismatch") : err); };
            std::optional<std::vector<float>> posRead = rd.readFloats(asUint(prim["attributes"]["POSITION"]), 3);
            if (!posRead) return readFailed();
            const std::vector<float> pos = std::move(*posRead);
            const size_t n = pos.size() / 3;
            const bool hasN = prim["attributes"].contains("NORMAL"), hasUv = prim["attributes"].contains("TEXCOORD_0");
            std::vector<float> nrm, uv;
            if (hasN) { auto r = rd.readFloats(asUint(prim["attributes"]["NORMAL"]), 3); if (!r || r->size() != n * 3) return readFailed(); nrm = std::move(*r); }
            if (hasUv) { auto r = rd.readFloats(asUint(prim["attributes"]["TEXCOORD_0"]), 2); if (!r || r->size() != n * 2) return readFailed(); uv = std::move(*r); }
            std::vector<uint32_t> idx;
            if (prim.contains("indices")) { auto r = rd.readIndices(asUint(prim["indices"])); if (!r) return readFailed(); idx = std::move(*r); }
            else { idx.reserve(n); for (size_t i = 0; i < n; ++i) idx.push_back(static_cast<uint32_t>(i)); }
            if (idx.size() % 3 != 0) return std::unexpected(std::string("index count is not a multiple of 3"));
            for (uint32_t v : idx) if (v >= n) return std::unexpected(std::string("index past the vertex count"));
            if (out.vertices.size() + n > kMaxVertices || pendingIndices + idx.size() > kMaxIndices) return std::unexpected(std::string("model too large"));
            const uint32_t base = static_cast<uint32_t>(out.vertices.size());
            // Missing normals: area-weighted face normals from the triangle winding (counter-clockwise is the front), in mesh space.
            std::vector<glm::vec3> faceN;
            if (!hasN) {
                faceN.assign(n, glm::vec3(0.0f));
                const auto P = [&](uint32_t k) { return glm::vec3(pos[k * 3], pos[k * 3 + 1], pos[k * 3 + 2]); };
                for (size_t t = 0; t + 2 < idx.size(); t += 3) {
                    const glm::vec3 fn = glm::cross(P(idx[t + 1]) - P(idx[t]), P(idx[t + 2]) - P(idx[t]));
                    for (size_t k = 0; k < 3; ++k) faceN[idx[t + k]] += fn;
                }
            }
            for (size_t i = 0; i < n; ++i) {
                Vertex v{};
                const glm::vec3 p = glm::vec3(world * glm::vec4(pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2], 1.0f));
                glm::vec3 nn = hasN ? glm::vec3(nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]) : faceN[i];
                if (!hasN && !(glm::length(nn) > 1e-12f)) nn = glm::vec3(0.0f, 1.0f, 0.0f);   // unreferenced or degenerate vertex
                nn = nrmMat * nn;
                const float len = glm::length(nn);
                if (len > 1e-8f && std::isfinite(len)) nn /= len;
                else nn = glm::vec3(0.0f, 1.0f, 0.0f);
                v.pos[0] = p.x; v.pos[1] = p.y; v.pos[2] = p.z;
                v.nrm[0] = nn.x; v.nrm[1] = nn.y; v.nrm[2] = nn.z;
                if (hasUv) { v.uv[0] = uv[i * 2]; v.uv[1] = uv[i * 2 + 1]; }
                if (!haveBounds) { for (int k = 0; k < 3; ++k) out.boundsMin[k] = out.boundsMax[k] = v.pos[k]; haveBounds = true; }
                else for (int k = 0; k < 3; ++k) { out.boundsMin[k] = std::min(out.boundsMin[k], v.pos[k]); out.boundsMax[k] = std::max(out.boundsMax[k], v.pos[k]); }
                out.vertices.push_back(v);
            }
            pendingIndices += idx.size();
            for (uint32_t& v : idx) v += base;
            const auto mi = uintField(prim, "material", 0);
            if (!mi || *mi >= out.materials.size()) return std::unexpected(std::string("material index"));
            pending.push_back({static_cast<uint32_t>(*mi), std::move(idx)});
        }
    }
    if (out.vertices.empty() || pending.empty()) return std::unexpected(std::string("no triangles"));

    // Opaque draws first, glass last (stable inside each group).
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1) out.firstGlassDraw = static_cast<uint32_t>(out.draws.size());
        for (const PendingDraw& d : pending) {
            if (out.materials[d.material].glass != (pass == 1)) continue;
            out.draws.push_back({d.material, static_cast<uint32_t>(out.indices.size()), static_cast<uint32_t>(d.idx.size())});
            out.indices.insert(out.indices.end(), d.idx.begin(), d.idx.end());
        }
    }
    return out;
}

}  // namespace

int variantForTonnage(float tonnage) { return tonnage <= 35.0f ? 0 : tonnage <= 55.0f ? 1 : 2; }

const char* variantName(int variant) { return variant <= 0 ? "light" : variant == 1 ? "medium" : "assault"; }

}  // namespace mc2::cockpit
