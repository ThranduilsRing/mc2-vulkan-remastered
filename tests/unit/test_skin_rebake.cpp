#include "doctest.h"
#include "skin_rebake.h"
#include <assimp/scene.h>
#include <assimp/material.h>
#include <cstring>

using namespace mc2::skin;
namespace {
aiVector3D point(const float* m, const aiVector3D& v) {
    return {m[0]*v.x + m[1]*v.y + m[2]*v.z + m[3],
            m[4]*v.x + m[5]*v.y + m[6]*v.z + m[7],
            m[8]*v.x + m[9]*v.y + m[10]*v.z + m[11]};
}
aiVector3D direction(const float* m, const aiVector3D& v) {
    return {m[0]*v.x + m[1]*v.y + m[2]*v.z,
            m[4]*v.x + m[5]*v.y + m[6]*v.z,
            m[8]*v.x + m[9]*v.y + m[10]*v.z};
}
}

TEST_CASE("skin_rebake_scene_and_roundtrip_memcmp") {
    aiScene scene;
    scene.mRootNode = new aiNode;
    scene.mRootNode->mName = "bone";
    scene.mNumMaterials = 1;
    scene.mMaterials = new aiMaterial*[1]{new aiMaterial};
    scene.mNumMeshes = 4;
    scene.mMeshes = new aiMesh*[4]{};
    const aiMatrix4x4 off(1, .25f, -.5f, 3, -.75f, 2, .125f, -2,
                          .375f, -.25f, 1.5f, 7, 0, 0, 0, 1);
    for (unsigned i = 0; i < 4; ++i) {
        auto* mesh = scene.mMeshes[i] = new aiMesh;
        if (i == 2) continue; // zero vertices
        mesh->mNumVertices = 3;
        mesh->mVertices = new aiVector3D[3]{{2, -3, 7}, {-.25f, 5, 1}, {9, 2, -4}};
        if (i != 3) mesh->mNormals = new aiVector3D[3]{{1, 2, 6}, {0, 0, 0}, {.1f, .2f, .3f}};
        if (i == 0) {
            mesh->mNumBones = 1;
            mesh->mBones = new aiBone*[1]{new aiBone};
            mesh->mBones[0]->mName = "bone";
            mesh->mBones[0]->mOffsetMatrix = off;
        }
    }
    const Rig extracted = extractRig(scene);
    REQUIRE(validateRig(extracted));
    REQUIRE(std::memcmp(extracted.parts[0].offset16, &off.a1, 16*sizeof(float)) == 0);
    const auto blob = writeRig(extracted);
    REQUIRE(blob.has_value());
    const auto decoded = readRig(*blob);
    REQUIRE(decoded.has_value());
    const float globals[3][16] = {
        {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1},
        {0,-1,0,3, 1,0,0,7, 0,0,1,-2, 0,0,0,1},
        {1,.3f,-.7f,9, -.2f,2,.4f,-3, .6f,-.1f,.9f,2, 0,0,0,1}};
    for (const Rig* rig : {&extracted, &*decoded}) {
        for (const auto& global : globals) {
            for (size_t m = 0; m < rig->parts.size(); ++m) {
                const auto& part = rig->parts[m];
                const auto* mesh = scene.mMeshes[m];
                // ImportPartRec boneIndex is in the clip globals namespace, not Rig bone order.
                for (int boneIndex : {-1, 0, 99}) {
                    const float* rm = boneIndex >= 0 && boneIndex < 1 ? global : nullptr;
                    for (size_t limit : {size_t(0), size_t(2), size_t(9)}) {
                        size_t writes = 0;
                        const bool accepted = rebakePart(part, nullptr, rm, 1.7f, limit,
                            [&](size_t v, const RebakeVertex& actual) {
                                ++writes;
                                aiVector3D p, n;
                                const aiMatrix4x4 offset = m == 0 ? off : aiMatrix4x4();
                                if (rm) {
                                    p = point(rm, offset * mesh->mVertices[v]) * 1.7f;
                                    n = direction(rm, aiMatrix3x3(offset) * mesh->mNormals[v]);
                                } else {
                                    p = mesh->mVertices[v] * 1.7f;
                                    n = mesh->mNormals[v];
                                }
                                n.Normalize();
                                CHECK(std::memcmp(actual.p, &p.x, 3*sizeof(float)) == 0);
                                CHECK(std::memcmp(actual.n, &n.x, 3*sizeof(float)) == 0);
                            });
                        CHECK(accepted == (m != 3));
                        CHECK(writes == (m == 3 ? 0 : std::min(limit, size_t(mesh->mNumVertices))));
                    }
                }
            }
        }
    }
}

TEST_CASE("skin_rebake_normalize_reciprocal_discriminator") {
    const float p[3] = {2, 3, 4};
    const float n[3] = {1, 2, 6};
    const auto actual = rebakeVertex(p, n, nullptr, nullptr, 2);
    aiVector3D expected(1, 2, 6);
    expected.Normalize();
    const float length = std::sqrt(41.0f);
    const float divided[3] = {1.0f/length, 2.0f/length, 6.0f/length};
    REQUIRE(std::memcmp(&expected.x, divided, sizeof(divided)) != 0);
    CHECK(std::memcmp(actual.n, &expected.x, sizeof(divided)) == 0);
    CHECK(actual.p[0] == 4); // a pass-through stub must fail behaviorally
}

TEST_CASE("skin_rebake_malformed_normals_keep_bind") {
    PartRec part;
    part.pos = {1, 2, 3};
    for (const auto& normals : {std::vector<float>{}, std::vector<float>{1, 2}}) {
        part.nrm = normals;
        RebakeVertex bind{{7, 8, 9}, {4, 5, 6}};
        const auto before = bind;
        CHECK_FALSE(rebakePart(part, nullptr, nullptr, 2, 1,
            [&](size_t, const RebakeVertex& v) { bind = v; }));
        CHECK(std::memcmp(&bind, &before, sizeof(bind)) == 0);
    }
}
