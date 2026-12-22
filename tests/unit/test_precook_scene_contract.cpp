// PRECOOK-03 S1 scene contract: the production post-processing set (mc2mechanim::kImportPostProcessFlags) SEPARATES
// point/line primitives into their own aiMesh entries; it does not remove them (docs/precook/PRECOOK-03-S1-scene-contract.md).
#include "doctest.h"
#include "assimp_import_flags.h"

#include <assimp/Importer.hpp>
#include <assimp/mesh.h>
#include <assimp/scene.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::string base64(const std::vector<uint8_t>& in) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        uint32_t v = in[i] << 16;
        if (i + 1 < in.size()) v |= in[i + 1] << 8;
        if (i + 2 < in.size()) v |= in[i + 2];
        out += t[(v >> 18) & 63];
        out += t[(v >> 12) & 63];
        out += (i + 1 < in.size()) ? t[(v >> 6) & 63] : '=';
        out += (i + 2 < in.size()) ? t[v & 63] : '=';
    }
    return out;
}

// One buffer: 4 positions (a quad's corners), 6 triangle indices, 2 line indices, 1 point index (+2 pad).
std::string mixedPrimitiveGltf() {
    std::vector<uint8_t> buf(68, 0);
    const float pos[12] = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
    std::memcpy(buf.data(), pos, sizeof pos);
    const uint16_t tri[6] = {0, 1, 2, 0, 2, 3};
    std::memcpy(buf.data() + 48, tri, sizeof tri);
    const uint16_t line[2] = {0, 2};
    std::memcpy(buf.data() + 60, line, sizeof line);
    const uint16_t pt[1] = {1};
    std::memcpy(buf.data() + 64, pt, sizeof pt);
    return std::string(R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
        R"("meshes":[{"primitives":[)"
        R"({"attributes":{"POSITION":0},"indices":1,"mode":4},)"
        R"({"attributes":{"POSITION":0},"indices":2,"mode":1},)"
        R"({"attributes":{"POSITION":0},"indices":3,"mode":0}]}],)"
        R"("buffers":[{"byteLength":68,"uri":"data:application/octet-stream;base64,)") + base64(buf) + R"("}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":12},)"
        R"({"buffer":0,"byteOffset":60,"byteLength":4},{"buffer":0,"byteOffset":64,"byteLength":2}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
        R"({"bufferView":1,"componentType":5123,"count":6,"type":"SCALAR"},)"
        R"({"bufferView":2,"componentType":5123,"count":2,"type":"SCALAR"},)"
        R"({"bufferView":3,"componentType":5123,"count":1,"type":"SCALAR"}]})";
}

} // namespace

TEST_CASE("precook scene contract: production flags separate point/line meshes, they do not remove them") {
    const std::string gltf = mixedPrimitiveGltf();
    Assimp::Importer imp;
    const aiScene* scene = imp.ReadFileFromMemory(gltf.data(), gltf.size(), mc2mechanim::kImportPostProcessFlags, "gltf");
    REQUIRE_MESSAGE(scene != nullptr, imp.GetErrorString());

    int triMeshes = 0, lineMeshes = 0, pointMeshes = 0;
    for (unsigned m = 0; m < scene->mNumMeshes; ++m) {
        const aiMesh* mesh = scene->mMeshes[m];
        // SortByPType: every mesh carries exactly one primitive type.
        const unsigned t = mesh->mPrimitiveTypes;
        REQUIRE(((t & aiPrimitiveType_TRIANGLE) != 0) + ((t & aiPrimitiveType_LINE) != 0) + ((t & aiPrimitiveType_POINT) != 0) == 1);
        for (unsigned f = 0; f < mesh->mNumFaces; ++f) {
            if (t & aiPrimitiveType_TRIANGLE) CHECK(mesh->mFaces[f].mNumIndices == 3);
            if (t & aiPrimitiveType_LINE)     CHECK(mesh->mFaces[f].mNumIndices == 2);
            if (t & aiPrimitiveType_POINT)    CHECK(mesh->mFaces[f].mNumIndices == 1);
        }
        if (t & aiPrimitiveType_TRIANGLE) { ++triMeshes;   CHECK(mesh->mNumFaces == 2); }
        if (t & aiPrimitiveType_LINE)     { ++lineMeshes;  CHECK(mesh->mNumFaces == 1); }
        if (t & aiPrimitiveType_POINT)    { ++pointMeshes; CHECK(mesh->mNumFaces == 1); }
    }
    CHECK(triMeshes == 1);
    CHECK(lineMeshes == 1);   // survives: SortByPType separates, AI_CONFIG_PP_SBP_REMOVE is not set
    CHECK(pointMeshes == 1);
    CHECK(scene->mNumMeshes == 3);
}
