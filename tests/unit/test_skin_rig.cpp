// tests/unit/test_skin_rig.cpp
// PRECOOK-03 slice 2: MC2PSKN1 skinned-rig schema (mclib/skin_rig.h): round trip, reader validation, and the Assimp
// extractor compared field by field against a hand-built aiScene. No fixtures on disk.
#include "doctest.h"
#include "skin_rig.h"

#include <assimp/material.h>
#include <assimp/metadata.h>
#include <assimp/scene.h>

#include <cstring>
#include <limits>

using namespace mc2::skin;

namespace {

std::vector<uint8_t> encode(const Rig& r) {
    auto b = writeRig(r);
    REQUIRE(b.has_value());
    return *b;
}

float m16at(int seed, int i) { return static_cast<float>(seed * 100 + i); }

// A small rig exercising every table, cubic triplets with tangents, empty tables and max-length names.
Rig handRig() {
    Rig r;
    r.header.assimpMajor = 6; r.header.assimpMinor = 0; r.header.assimpRevision = 2; r.header.postProcessFlags = 0x1234;
    r.header.sources = {{"a/b.gltf", "digest-1"}, {"a/b.bin", "digest-2"}};
    r.nodes.resize(3);
    r.nodes[0].name = std::string(kMaxString, 'n'); r.nodes[0].parent = -1;
    r.nodes[1].name = "child"; r.nodes[1].parent = 0; r.nodes[1].meshes = {0};
    r.nodes[2].name = "child"; r.nodes[2].parent = 1;
    for (int i = 0; i < 16; ++i) r.nodes[1].rest16[i] = m16at(1, i);
    MetaRec m; m.node = 1; m.key = "position_tg_wu"; m.value.kind = kMetaMeta;
    for (int k = 0; k < 3; ++k) {
        MetaProp p; p.key = std::string(1, char('x' + k)); p.value.kind = kMetaDouble; p.value.d = 0.5 * (k + 1);
        m.value.children.push_back(p);
    }
    r.meta.push_back(m);
    ClipRec c; c.name = "walk"; c.duration = 40; c.ticksPerSecond = 25;
    ChannelRec ch; ch.nodeName = "child";
    for (int t = 0; t < 2; ++t) {                 // CUBIC: raw [in, value, out] triplets at one time
        for (int part = 0; part < 3; ++part) {
            KeyV3 kp; kp.time = t * 10.0; kp.interp = kInterpCubic;
            kp.v[0] = float(t); kp.v[1] = float(part); kp.v[2] = 0.25f * float(part);
            ch.pos.push_back(kp);
            KeyQ kq; kq.time = t * 10.0; kq.interp = kInterpCubic;
            kq.q[0] = 1; kq.q[1] = 0.1f * float(part); kq.q[2] = 0; kq.q[3] = float(t);
            ch.rot.push_back(kq);
        }
    }
    c.channels.push_back(ch);                     // scl stays empty
    c.nodeChannel = {-1, 0, 0};
    r.clips.push_back(c);
    r.clips.push_back(ClipRec{});                 // empty clip (no channels, no node table entries needed -> size 0 invalid)
    r.clips.back().nodeChannel.assign(3, -1);
    BoneRec b; b.name = "bone"; b.node = 2; for (int i = 0; i < 16; ++i) b.offset16[i] = m16at(2, i);
    r.bones.push_back(b);
    PartRec p; p.meshName = "part"; p.boneIdx = 0; p.numBones = 1; p.materialIdx = 0;
    p.pos = {0, 0, 0, 1, 0, 0, 0, 1, 0}; p.nrm = {0, 0, 1, 0, 0, 1, 0, 0, 1}; p.uv0 = {0, 0, 1, 0, 0, 1}; p.idx = {0, 1, 2};
    r.parts.push_back(p);
    PartRec empty; empty.meshName = "empty"; r.parts.push_back(empty);
    MaterialRec mat; mat.name = "mat"; mat.hasName = true; mat.baseTex = "*0"; mat.hasBaseTex = true; mat.baseTexEmbedded = "emb.png";
    r.materials.push_back(mat);
    return r;
}

// Offsets into an encoded handRig-style blob with no header sources: magic 8, version 4, assimp 3x4, flags 4, sources count 4.
constexpr size_t kNodesCountOff = 8 + 4 + 12 + 4 + 4;

Rig minimalRig() {
    Rig r;
    r.nodes.resize(1);
    r.nodes[0].name = "root";
    return r;
}

void put32(std::vector<uint8_t>& b, size_t off, uint32_t v) { for (int i = 0; i < 4; ++i) b[off + i] = uint8_t(v >> (8 * i)); }

}  // namespace

TEST_CASE("skin rig: hand-built round trip keeps every field including cubic triplets")
{
    const Rig rig = handRig();
    const auto blob = encode(rig);
    CHECK(std::memcmp(blob.data(), "MC2PSKN1", 8) == 0);
    const auto back = readRig(blob);
    REQUIRE(back.has_value());
    CHECK(encode(*back) == blob);                                  // bytes survive a second trip (covers every field)
    CHECK(back->nodes[0].name.size() == kMaxString);
    CHECK(back->nodes[1].meshes == std::vector<uint32_t>{0});
    CHECK(back->nodes[1].rest16[5] == m16at(1, 5));
    CHECK(back->header.sources.size() == 2);
    CHECK(back->header.sources[1].digest == "digest-2");
    REQUIRE(back->clips[0].channels[0].pos.size() == 6);
    CHECK(back->clips[0].channels[0].pos[2].interp == kInterpCubic);
    CHECK(back->clips[0].channels[0].pos[2].v[2] == 0.5f);         // out tangent of the first triplet
    CHECK(back->clips[0].channels[0].rot[4].q[1] == 0.1f * 1);
    CHECK(back->clips[0].channels[0].scl.empty());
    CHECK(back->meta[0].value.children[2].value.d == 1.5);
    CHECK(chosenTexturePath(back->materials[0]) == "emb.png");
}

TEST_CASE("skin rig: empty rig round trips")
{
    const Rig empty;
    const auto blob = encode(empty);
    const auto back = readRig(blob);
    REQUIRE(back.has_value());
    CHECK(back->nodes.empty());
    CHECK(encode(*back) == blob);
}

TEST_CASE("skin rig: every truncation length is rejected")
{
    const auto blob = encode(handRig());
    for (size_t n = 0; n < blob.size(); ++n)
        CHECK_FALSE(readRig(std::span<const uint8_t>(blob.data(), n)).has_value());
    CHECK(readRig(blob).has_value());
}

TEST_CASE("skin rig: bad magic, version, counts and trailing bytes are rejected")
{
    const auto good = encode(minimalRig());
    REQUIRE(readRig(good).has_value());
    { auto b = good; b[0] ^= 0xFF; CHECK_FALSE(readRig(b).has_value()); }
    { auto b = good; put32(b, 8, 2); CHECK_FALSE(readRig(b).has_value()); }                       // schema version
    { auto b = good; b.push_back(0); CHECK_FALSE(readRig(b).has_value()); }                       // trailing garbage
    { auto b = good; put32(b, kNodesCountOff, 0xFFFFFFFFu); CHECK_FALSE(readRig(b).has_value()); } // count overflow
    { auto b = good; put32(b, kNodesCountOff, 2); CHECK_FALSE(readRig(b).has_value()); }           // count beyond payload
    { auto b = good; put32(b, kNodesCountOff + 4, kMaxString + 1); CHECK_FALSE(readRig(b).has_value()); }  // string cap
    { auto b = good; put32(b, kNodesCountOff + 4, 0xFFFFFFFFu); CHECK_FALSE(readRig(b).has_value()); }
    { auto b = good; put32(b, 12, 7); /* assimp major: not validated */ CHECK(readRig(b).has_value()); }
}

TEST_CASE("skin rig: huge inner counts fail before allocating")
{
    Rig r = handRig();
    auto blob = encode(r);
    // Locate the first key-array count (pos keys, 6) by value and blow it up; nothing may be allocated for it.
    bool patched = false;
    for (size_t off = kNodesCountOff; off + 4 <= blob.size() && !patched; ++off) {
        uint32_t v = blob[off] | (blob[off + 1] << 8) | (blob[off + 2] << 16) | (uint32_t(blob[off + 3]) << 24);
        if (v == 6) {
            auto b = blob; put32(b, off, 0x7FFFFFFFu);
            CHECK_FALSE(readRig(b).has_value());
            patched = true;
        }
    }
    CHECK(patched);
}

TEST_CASE("skin rig: reader validates references, topology, shapes and tags independent of the round trip")
{
    auto expectBad = [](const char* what, auto&& mutate) {
        Rig r = handRig();
        mutate(r);
        INFO(what);
        CHECK_FALSE(validateRig(r));
        CHECK_FALSE(writeRig(r).has_value());
        if (const auto raw = mc2::skin::detail::encodeRigUnchecked(r)) CHECK_FALSE(readRig(*raw).has_value());
    };
    REQUIRE(validateRig(handRig()));
    expectBad("parent after child", [](Rig& r) { r.nodes[1].parent = 2; });
    expectBad("parent self", [](Rig& r) { r.nodes[1].parent = 1; });
    expectBad("root with parent", [](Rig& r) { r.nodes[0].parent = 0; });
    expectBad("negative parent", [](Rig& r) { r.nodes[1].parent = -2; });
    expectBad("node mesh index", [](Rig& r) { r.nodes[1].meshes = {9}; });
    expectBad("meta node", [](Rig& r) { r.meta[0].node = 3; });
    expectBad("meta kind", [](Rig& r) { r.meta[0].value.kind = kMetaKindCount; });
    expectBad("meta nesting", [](Rig& r) {
        MetaValue* v = &r.meta[0].value;
        for (uint32_t d = 0; d < kMaxMetaDepth + 1; ++d) { v->children.resize(1); v->children[0].key = "k"; v = &v->children[0].value; v->kind = kMetaMeta; }
    });
    expectBad("meta bool value", [](Rig& r) { r.meta[0].value.kind = kMetaBool; r.meta[0].value.children.clear(); r.meta[0].value.i = 5; });
    expectBad("interp tag", [](Rig& r) { r.clips[0].channels[0].pos[0].interp = 4; });
    expectBad("nodeChannel size", [](Rig& r) { r.clips[0].nodeChannel.pop_back(); });
    expectBad("nodeChannel ref", [](Rig& r) { r.clips[0].nodeChannel[1] = 1; });
    expectBad("bone node", [](Rig& r) { r.bones[0].node = 3; });
    expectBad("part bone", [](Rig& r) { r.parts[0].boneIdx = 1; });
    expectBad("part material", [](Rig& r) { r.parts[0].materialIdx = 1; });
    expectBad("pos shape", [](Rig& r) { r.parts[0].pos.pop_back(); });
    expectBad("nrm shape", [](Rig& r) { r.parts[0].nrm.pop_back(); });
    expectBad("uv shape", [](Rig& r) { r.parts[0].uv0.pop_back(); });
    expectBad("idx shape", [](Rig& r) { r.parts[0].idx.pop_back(); });
    expectBad("idx range", [](Rig& r) { r.parts[0].idx[2] = 3; });
    expectBad("string cap", [](Rig& r) { r.nodes[1].name.assign(kMaxString + 1, 'x'); });
}

TEST_CASE("skin rig: findClipIndex returns the first clip with a name")
{
    Rig r = handRig();
    r.clips.push_back(r.clips[0]);
    r.clips.back().duration = 99;
    const auto c = findClipIndex(r, "walk");
    REQUIRE(c.has_value());
    CHECK(*c == 0);
    CHECK_FALSE(findClipIndex(r, "nope").has_value());
}

// ------------------------------------------------------------------------------------------ extractor vs aiScene
namespace {

aiMatrix4x4 offsetMatrix(float seed) {
    aiMatrix4x4 m;
    m.a1 = seed; m.b2 = seed + 1; m.c3 = seed + 2; m.a4 = seed * 0.5f; m.b4 = seed * 0.25f; m.c4 = -seed;
    return m;
}

aiBone* makeBone(const char* name, const aiMatrix4x4& off) {
    auto* b = new aiBone;
    b->mName = name;
    b->mOffsetMatrix = off;
    return b;
}

// triangle (0,1,2) plus a degenerate 2-index face the extractor must skip
aiMesh* makeMesh(const char* name, unsigned material, std::vector<aiBone*> bones, float x) {
    auto* m = new aiMesh;
    m->mName = name;
    m->mMaterialIndex = material;
    m->mNumVertices = 3;
    m->mVertices = new aiVector3D[3]{{x, 0, 0}, {x + 1, 0, 0}, {x, 1, 0}};
    m->mNormals = new aiVector3D[3]{{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    m->mTextureCoords[0] = new aiVector3D[3]{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    m->mNumUVComponents[0] = 2;
    m->mNumFaces = 2;
    m->mFaces = new aiFace[2];
    m->mFaces[0].mNumIndices = 3;
    m->mFaces[0].mIndices = new unsigned[3]{0, 1, 2};
    m->mFaces[1].mNumIndices = 2;
    m->mFaces[1].mIndices = new unsigned[2]{1, 2};
    m->mNumBones = static_cast<unsigned>(bones.size());
    m->mBones = new aiBone*[bones.size()];
    for (size_t i = 0; i < bones.size(); ++i) m->mBones[i] = bones[i];
    return m;
}

aiNode* makeNode(const char* name, aiNode* parent, std::vector<unsigned> meshes = {}) {
    auto* n = new aiNode(name);
    n->mParent = parent;
    n->mNumMeshes = static_cast<unsigned>(meshes.size());
    if (!meshes.empty()) { n->mMeshes = new unsigned[meshes.size()]; for (size_t i = 0; i < meshes.size(); ++i) n->mMeshes[i] = meshes[i]; }
    return n;
}

void setChildren(aiNode* n, std::vector<aiNode*> kids) {
    n->mNumChildren = static_cast<unsigned>(kids.size());
    n->mChildren = new aiNode*[kids.size()];
    for (size_t i = 0; i < kids.size(); ++i) n->mChildren[i] = kids[i];
}

aiMetadata* socketVector(double x, float y, int32_t z) {   // the three accepted numeric kinds
    aiMetadata* md = aiMetadata::Alloc(3);
    md->Set(0, "x", x); md->Set(1, "y", y); md->Set(2, "z", z);
    return md;
}

struct SkinScene {
    aiScene scene;
    SkinScene() {
        // root -> [pelvis#1(mesh 0), spine(meta) -> [pelvis#2(mesh 1), arm]]; two nodes are named "pelvis".
        auto* root = makeNode("root", nullptr);
        auto* pelvis1 = makeNode("pelvis", root, {0});
        auto* spine = makeNode("spine", root);
        auto* pelvis2 = makeNode("pelvis", spine, {1});
        auto* arm = makeNode("arm", spine, {2, 3});
        setChildren(root, {pelvis1, spine});
        setChildren(spine, {pelvis2, arm});
        pelvis1->mTransformation = offsetMatrix(3);
        arm->mTransformation = offsetMatrix(7);
        scene.mRootNode = root;

        aiMetadata* md = aiMetadata::Alloc(10);
        md->Set(0, "mc2_anim_node", true);
        md->Set(1, "mc2_light_schema", aiString("mc2-building-light/1"));
        aiMetadata* pos = socketVector(1.25, 2.5f, 3);
        md->Set(2, "position_tg_wu", *pos); aiMetadata::Dealloc(pos);
        aiMetadata* dir = socketVector(0.0, 1.0f, 0);
        md->Set(3, "direction_tg", *dir); aiMetadata::Dealloc(dir);
        md->Set(4, "range_wu", 12.5f);
        md->Set(5, "mc2_light_outer_cone_degrees", 45.0);
        md->Set(6, "mc2_light_lights_out_on_destroy", uint64_t{0x1'0000'0001ull});
        md->Set(7, "not_a_socket_key", int32_t{7});
        md->Set(8, "mc2_pivot_tg_wu", aiVector3D(4, 5, 6));
        md->Set(9, "mc2_light_active", false);
        spine->mMetaData = md;

        scene.mNumMeshes = 4;
        scene.mMeshes = new aiMesh*[4];
        const aiMatrix4x4 m1 = offsetMatrix(1), m2 = offsetMatrix(2), m3 = offsetMatrix(3);
        scene.mMeshes[0] = makeMesh("partA", 0, {makeBone("spine", m1)}, 0);
        scene.mMeshes[1] = makeMesh("partB", 1, {makeBone("pelvis", m3), makeBone("spine", m3)}, 10);
        scene.mMeshes[2] = makeMesh("partC", 2, {makeBone("arm", m3)}, 20);
        scene.mMeshes[3] = makeMesh("partD", 0, {makeBone("spine", m2)}, 30);   // shares "spine" with a DIFFERENT offset

        scene.mNumTextures = 1;
        scene.mTextures = new aiTexture*[1];
        scene.mTextures[0] = new aiTexture;
        scene.mTextures[0]->mFilename = "embedded_skin.png";

        scene.mNumMaterials = 3;
        scene.mMaterials = new aiMaterial*[3];
        {   // BASE_COLOR embedded image, MASK alpha, a foliage-like name
            auto* m = new aiMaterial;
            aiString tex("*0"), name("Leaf_A"), alpha("MASK");
            m->AddProperty(&tex, AI_MATKEY_TEXTURE(aiTextureType_BASE_COLOR, 0));
            m->AddProperty(&name, AI_MATKEY_NAME);
            m->AddProperty(&alpha, "$mat.gltf.alphaMode", 0, 0);
            scene.mMaterials[0] = m;
        }
        {   // DIFFUSE-only plain path plus a diffuse colour
            auto* m = new aiMaterial;
            aiString tex("skins/body.png");
            aiColor4D c(0.25f, 0.5f, 0.75f, 1.0f);
            m->AddProperty(&tex, AI_MATKEY_TEXTURE(aiTextureType_DIFFUSE, 0));
            m->AddProperty(&c, 1, AI_MATKEY_COLOR_DIFFUSE);
            scene.mMaterials[1] = m;
        }
        {   // untextured: solid base colour only
            auto* m = new aiMaterial;
            aiColor4D c(0.5f, 0.125f, 0.0f, 0.5f);
            m->AddProperty(&c, 1, AI_MATKEY_BASE_COLOR);
            scene.mMaterials[2] = m;
        }

        // clip "walk": channels pelvis(LINEAR pos), arm(CUBIC rot triplets + STEP scale), pelvis again (the winner).
        scene.mNumAnimations = 2;
        scene.mAnimations = new aiAnimation*[2];
        auto* walk = new aiAnimation;
        walk->mName = "walk"; walk->mDuration = 40; walk->mTicksPerSecond = 25;
        walk->mNumChannels = 3;
        walk->mChannels = new aiNodeAnim*[3];
        {
            auto* c = new aiNodeAnim; c->mNodeName = "pelvis";
            c->mNumPositionKeys = 2; c->mPositionKeys = new aiVectorKey[2];
            c->mPositionKeys[0] = aiVectorKey(0, aiVector3D(0, 0, 0)); c->mPositionKeys[1] = aiVectorKey(10, aiVector3D(1, 2, 3));
            for (int i = 0; i < 2; ++i) c->mPositionKeys[i].mInterpolation = aiAnimInterpolation_Linear;
            walk->mChannels[0] = c;
        }
        {
            auto* c = new aiNodeAnim; c->mNodeName = "arm";
            c->mNumRotationKeys = 6; c->mRotationKeys = new aiQuatKey[6];
            for (int i = 0; i < 6; ++i) {
                c->mRotationKeys[i] = aiQuatKey(i < 3 ? 0.0 : 10.0, aiQuaternion(1.0f, 0.1f * i, 0.2f * i, 0.3f * i));
                c->mRotationKeys[i].mInterpolation = aiAnimInterpolation_Cubic_Spline;
            }
            c->mNumScalingKeys = 1; c->mScalingKeys = new aiVectorKey[1];
            c->mScalingKeys[0] = aiVectorKey(0, aiVector3D(2, 2, 2));
            c->mScalingKeys[0].mInterpolation = aiAnimInterpolation_Step;
            walk->mChannels[1] = c;
        }
        {
            auto* c = new aiNodeAnim; c->mNodeName = "pelvis";
            c->mNumPositionKeys = 1; c->mPositionKeys = new aiVectorKey[1];
            c->mPositionKeys[0] = aiVectorKey(5, aiVector3D(9, 8, 7));
            c->mPositionKeys[0].mInterpolation = aiAnimInterpolation_Spherical_Linear;
            walk->mChannels[2] = c;
        }
        auto* dup = new aiAnimation;
        dup->mName = "walk"; dup->mDuration = 99; dup->mTicksPerSecond = 30;
        scene.mAnimations[0] = walk;
        scene.mAnimations[1] = dup;
    }
};

const aiMetadataEntry* findMeta(const aiNode* n, const char* key) {
    for (unsigned i = 0; n->mMetaData && i < n->mMetaData->mNumProperties; ++i)
        if (n->mMetaData->mKeys[i] == aiString(key)) return &n->mMetaData->mValues[i];
    return nullptr;
}

const MetaRec* findRec(const Rig& r, int node, const char* key) {
    for (const MetaRec& m : r.meta)
        if (m.node == node && m.key == key) return &m;
    return nullptr;
}

void compareNodes(const aiNode* n, const Rig& rig, size_t& next, int parent) {
    const size_t me = next++;
    REQUIRE(me < rig.nodes.size());
    const NodeRec& rec = rig.nodes[me];
    CHECK(rec.name == n->mName.C_Str());
    CHECK(rec.parent == parent);
    CHECK(std::memcmp(rec.rest16, &n->mTransformation.a1, sizeof rec.rest16) == 0);
    REQUIRE(rec.meshes.size() == n->mNumMeshes);
    for (unsigned i = 0; i < n->mNumMeshes; ++i) CHECK(rec.meshes[i] == n->mMeshes[i]);
    for (unsigned c = 0; c < n->mNumChildren; ++c) compareNodes(n->mChildren[c], rig, next, static_cast<int>(me));
}

}  // namespace

TEST_CASE("skin rig: extractor output equals the aiScene field by field after a serialize round trip")
{
    SkinScene fx;
    Rig extracted = extractRig(fx.scene);
    extracted.header.sources = {{"hand/built.gltf", "opaque-digest"}};   // caller-supplied, never invented by extractRig
    const auto blob = encode(extracted);
    const auto back = readRig(blob);
    REQUIRE(back.has_value());
    const Rig& rig = *back;
    CHECK(encode(rig) == blob);
    CHECK(rig.header.postProcessFlags != 0);
    CHECK(rig.header.assimpMajor > 0);
    CHECK(extractRig(fx.scene).header.sources.empty());

    // nodes: preorder, parents, rest matrices, node->mesh indices; duplicate node names kept as two nodes
    size_t next = 0;
    compareNodes(fx.scene.mRootNode, rig, next, -1);
    CHECK(next == rig.nodes.size());
    REQUIRE(rig.nodes.size() == 5);

    // bones: first-encounter order across meshes (spine, pelvis, arm), first offset per name, LAST node owns the name
    REQUIRE(rig.bones.size() == 3);
    CHECK(rig.bones[0].name == "spine");
    CHECK(rig.bones[1].name == "pelvis");
    CHECK(rig.bones[2].name == "arm");
    CHECK(std::memcmp(rig.bones[0].offset16, &fx.scene.mMeshes[0]->mBones[0]->mOffsetMatrix.a1, 64) == 0);
    CHECK(rig.bones[0].node == 2);
    CHECK(rig.bones[1].node == 3);   // pelvis#2, not pelvis#1
    CHECK(rig.bones[2].node == 4);

    // parts: one per mesh, bone 0 only, per-part offset even when the bone name is shared
    REQUIRE(rig.parts.size() == 4);
    for (unsigned m = 0; m < 4; ++m) {
        const aiMesh* me = fx.scene.mMeshes[m];
        const PartRec& p = rig.parts[m];
        CHECK(p.meshName == me->mName.C_Str());
        CHECK(p.numBones == me->mNumBones);
        CHECK(p.materialIdx == me->mMaterialIndex);
        CHECK(std::memcmp(p.offset16, &me->mBones[0]->mOffsetMatrix.a1, 64) == 0);
        REQUIRE(p.pos.size() == 9);
        for (unsigned v = 0; v < 3; ++v) {
            CHECK(p.pos[v * 3] == me->mVertices[v].x);
            CHECK(p.nrm[v * 3 + 2] == me->mNormals[v].z);
            CHECK(p.uv0[v * 2 + 1] == me->mTextureCoords[0][v].y);
        }
        CHECK(p.idx == std::vector<uint32_t>{0, 1, 2});   // the 2-index face is not stored
    }
    CHECK(rig.parts[1].boneIdx == 1);
    CHECK(rig.parts[1].numBones == 2);
    CHECK(rig.parts[3].boneIdx == 0);
    CHECK(std::memcmp(rig.parts[3].offset16, rig.bones[0].offset16, 64) != 0);   // D's own offset differs from the deduped bone

    // clips: raw channels kept, last channel wins and is bound to EVERY node of that name, first clip name wins
    REQUIRE(rig.clips.size() == 2);
    const ClipRec& walk = rig.clips[0];
    CHECK(walk.name == "walk");
    CHECK(walk.duration == 40);
    CHECK(walk.ticksPerSecond == 25);
    REQUIRE(walk.channels.size() == 3);
    CHECK(walk.nodeChannel == std::vector<int32_t>{-1, 2, -1, 2, 1});
    CHECK(findClipIndex(rig, "walk") == 0);
    CHECK(rig.clips[1].duration == 99);
    CHECK(rig.clips[1].nodeChannel == std::vector<int32_t>{-1, -1, -1, -1, -1});
    for (unsigned c = 0; c < 3; ++c) {
        const aiNodeAnim* src = fx.scene.mAnimations[0]->mChannels[c];
        const ChannelRec& dst = walk.channels[c];
        CHECK(dst.nodeName == src->mNodeName.C_Str());
        REQUIRE(dst.pos.size() == src->mNumPositionKeys);
        for (unsigned k = 0; k < src->mNumPositionKeys; ++k) {
            CHECK(dst.pos[k].time == src->mPositionKeys[k].mTime);
            CHECK(dst.pos[k].interp == static_cast<int>(src->mPositionKeys[k].mInterpolation));
            CHECK(dst.pos[k].v[1] == src->mPositionKeys[k].mValue.y);
        }
        REQUIRE(dst.rot.size() == src->mNumRotationKeys);
        for (unsigned k = 0; k < src->mNumRotationKeys; ++k) {   // cubic triplets are raw, tangents included
            CHECK(dst.rot[k].time == src->mRotationKeys[k].mTime);
            CHECK(dst.rot[k].interp == static_cast<int>(src->mRotationKeys[k].mInterpolation));
            CHECK(dst.rot[k].q[0] == src->mRotationKeys[k].mValue.w);
            CHECK(dst.rot[k].q[1] == src->mRotationKeys[k].mValue.x);
            CHECK(dst.rot[k].q[3] == src->mRotationKeys[k].mValue.z);
        }
        CHECK(dst.scl.size() == src->mNumScalingKeys);
    }
    CHECK(walk.channels[1].rot.size() == 6);
    CHECK(walk.channels[1].rot[3].interp == kInterpCubic);
    CHECK(walk.channels[1].scl[0].interp == kInterpStep);
    CHECK(walk.channels[2].pos[0].interp == kInterpSlerp);

    // metadata: socket keys only, kind and value, nested vectors recursive, child order kept
    const aiNode* spine = fx.scene.mRootNode->mChildren[1];
    CHECK(rig.meta.size() == 9);                                 // 10 keys on the node minus "not_a_socket_key"
    CHECK(findRec(rig, 2, "not_a_socket_key") == nullptr);
    const MetaRec* anim = findRec(rig, 2, "mc2_anim_node");
    REQUIRE(anim);
    CHECK(anim->value.kind == kMetaBool);
    CHECK(anim->value.i == 1);
    const MetaRec* schema = findRec(rig, 2, "mc2_light_schema");
    REQUIRE(schema);
    CHECK(schema->value.kind == kMetaString);
    CHECK(schema->value.s == "mc2-building-light/1");
    const MetaRec* pos = findRec(rig, 2, "position_tg_wu");
    REQUIRE(pos);
    CHECK(pos->value.kind == kMetaMeta);
    REQUIRE(pos->value.children.size() == 3);
    CHECK(pos->value.children[0].value.kind == kMetaDouble);
    CHECK(pos->value.children[0].value.d == 1.25);
    CHECK(pos->value.children[1].value.kind == kMetaFloat);
    CHECK(pos->value.children[1].value.f == 2.5f);
    CHECK(pos->value.children[2].value.kind == kMetaInt32);
    CHECK(pos->value.children[2].value.i == 3);
    CHECK(pos->value.children[2].key == "z");
    CHECK(findRec(rig, 2, "range_wu")->value.f == 12.5f);
    CHECK(findRec(rig, 2, "mc2_light_outer_cone_degrees")->value.d == 45.0);
    const MetaRec* big = findRec(rig, 2, "mc2_light_lights_out_on_destroy");
    REQUIRE(big);
    CHECK(big->value.kind == kMetaUInt64);
    CHECK(big->value.u == 0x1'0000'0001ull);
    const MetaRec* pivot = findRec(rig, 2, "mc2_pivot_tg_wu");
    REQUIRE(pivot);
    CHECK(pivot->value.kind == kMetaVec3);
    CHECK(pivot->value.v[2] == 6.0f);
    CHECK(findRec(rig, 2, "mc2_light_active")->value.i == 0);
    CHECK(findMeta(spine, "position_tg_wu")->mType == AI_AIMETADATA);

    // materials: raw candidates and the BASE_COLOR -> DIFFUSE rule, embedded "*N" resolved without the importer
    REQUIRE(rig.materials.size() == 3);
    const MaterialRec& m0 = rig.materials[0];
    CHECK(m0.hasBaseTex);
    CHECK(m0.baseTex == "*0");
    CHECK(m0.baseTexEmbedded == "embedded_skin.png");
    CHECK(m0.hasAlphaMode);
    CHECK(m0.alphaMode == "MASK");
    CHECK(m0.hasName);
    CHECK(m0.name == "Leaf_A");
    CHECK(chosenTexturePath(m0) == "embedded_skin.png");
    const MaterialRec& m1 = rig.materials[1];
    CHECK_FALSE(m1.hasBaseTex);
    CHECK(m1.hasDiffTex);
    CHECK(chosenTexturePath(m1) == "skins/body.png");
    CHECK(m1.hasDiffuseColor);
    CHECK(m1.diffuseColor[2] == 0.75f);
    CHECK_FALSE(m1.hasBaseColor);
    const MaterialRec& m2 = rig.materials[2];
    CHECK(chosenTexturePath(m2).empty());
    CHECK(m2.hasBaseColor);
    CHECK(m2.baseColor[0] == 0.5f);
    CHECK(m2.baseColor[3] == 0.5f);
    CHECK_FALSE(m2.hasAlphaMode);
}

// ------------------------------------------------------------------------------------------ clipDurationSec
namespace {

// The importer's scene lookup (assimp_importer.cpp clipDurationSec), restated: it is file-local there. Walks the
// aiScene itself, never the Rig or findClipIndex.
std::optional<float> sceneDuration(const aiScene& s, std::string_view clip) {
    for (unsigned a = 0; a < s.mNumAnimations; ++a) {
        const aiAnimation* an = s.mAnimations[a];
        if (clip == an->mName.C_Str()) {
            double tps = an->mTicksPerSecond != 0.0 ? an->mTicksPerSecond : 1000.0;
            return static_cast<float>((an->mDuration / tps));
        }
    }
    return std::nullopt;
}

// Contained floats only: two nullopts are equal, a float never equals a nullopt.
bool sameBits(const std::optional<float>& a, const std::optional<float>& b) {
    return a.has_value() == b.has_value() && (!a || std::memcmp(&*a, &*b, sizeof(float)) == 0);
}

float secs(const Rig& r, std::string_view clip) {   // REQUIRE, not UB, when a clip that exists is not found
    const auto d = clipDurationSec(r, clip);
    REQUIRE(d.has_value());
    return *d;
}

aiAnimation* makeClip(const char* name, double duration, double tps) {
    auto* a = new aiAnimation;
    a->mName = name;
    a->mDuration = duration;
    a->mTicksPerSecond = tps;
    return a;
}

// A root node and the clips the duration lookup is judged on, in scene order.
struct DurationScene {
    aiScene scene;
    DurationScene() {
        scene.mRootNode = makeNode("root", nullptr);
        scene.mNumAnimations = 9;
        scene.mAnimations = new aiAnimation*[9];
        scene.mAnimations[0] = makeClip("run", 60, 30);          // 2 s
        scene.mAnimations[1] = makeClip("noticks", 1234.5, 0);   // tps 0 -> 1000; NONZERO duration, so a wrong default shows
        scene.mAnimations[2] = makeClip("zero", 0, 30);          // 0 s is an answer, not a miss
        scene.mAnimations[3] = makeClip("dup", 60, 30);          // FIRST "dup" wins
        scene.mAnimations[4] = makeClip("dup", 30, 30);          // would be 1 s
        scene.mAnimations[5] = makeClip("", 5, 25);              // an empty name is a name
        scene.mAnimations[6] = makeClip("walk_loop", 8, 2);      // extends "walk" and sits before it: no prefix match
        scene.mAnimations[7] = makeClip("walk", 7, 7);           // 1 s
        scene.mAnimations[8] = makeClip("fraction", 100.1, 25);  // double division, THEN the float narrowing
    }
};

}  // namespace

TEST_CASE("skin rig: clipDurationSec equals the scene formula bit for bit, raw and after a round trip")
{
    DurationScene fx;
    const Rig extracted = extractRig(fx.scene);
    REQUIRE(extracted.clips.size() == 9);
    const auto back = readRig(encode(extracted));
    REQUIRE(back.has_value());
    CHECK(back->clips[1].duration == 1234.5);   // the raw pair survives extract -> write -> read: tps 0 stays 0
    CHECK(back->clips[1].ticksPerSecond == 0.0);

    // Hand-picked answers
    CHECK(secs(extracted, "run") == 2.0f);
    CHECK(secs(extracted, "noticks") == 1.2345f);
    CHECK(secs(extracted, "zero") == 0.0f);
    CHECK(secs(extracted, "dup") == 2.0f);
    CHECK(secs(extracted, "") == 0.2f);
    CHECK(secs(extracted, "walk") == 1.0f);
    CHECK(secs(extracted, "walk_loop") == 4.0f);
    CHECK_FALSE(clipDurationSec(extracted, "nope").has_value());
    CHECK_FALSE(clipDurationSec(extracted, "wal").has_value());
    CHECK_FALSE(clipDurationSec(Rig{}, "").has_value());

    // "fraction" is where the bits bite: narrowing the duration first lands one ulp away
    const float narrowedFirst = 100.1f / 25.0f;
    const float fraction = secs(extracted, "fraction");
    CHECK(std::memcmp(&narrowedFirst, &fraction, sizeof(float)) != 0);

    // Every clip and a missing one against the restated scene formula, before and after writeRig -> readRig
    for (const char* clip : {"run", "noticks", "zero", "dup", "", "walk", "walk_loop", "fraction", "nope"}) {
        INFO("clip \"" << clip << '"');
        const auto want = sceneDuration(fx.scene, clip);
        CHECK(sameBits(clipDurationSec(extracted, clip), want));
        CHECK(sameBits(clipDurationSec(*back, clip), want));
    }
}
