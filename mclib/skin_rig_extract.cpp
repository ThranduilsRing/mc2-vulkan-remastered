// skin_rig_extract.cpp -- Assimp aiScene -> mc2::skin::Rig (field reads only, see skin_rig.h). Compiled only with Assimp.
//
// Reads exactly the skinned-path field list of docs/precook/PRECOOK-03-S1-scene-contract.md (a). The material recipe
// mirrors assimp_importer.cpp DeriveMC2TextureName / MaterialTextureName (BASE_COLOR then DIFFUSE texture, embedded "*N"
// resolution, "$mat.gltf.alphaMode", material name, BASE_COLOR / DIFFUSE colour) as RAW candidates; it does not link the
// importer TU and does not derive the final texture name.
#include "skin_rig.h"

#include <assimp/material.h>
#include <assimp/metadata.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/version.h>

#include <cstdlib>
#include <cstring>
#include <map>
#include <span>
#include <string_view>
#include <type_traits>

namespace mc2::skin {
namespace {

// The flag set of the importer's skinned ReadFile (assimp_importer.cpp:2369-2374).
constexpr uint32_t kSkinnedPostFlags = aiProcess_Triangulate | aiProcess_GenSmoothNormals | aiProcess_JoinIdenticalVertices |
                                       aiProcess_ValidateDataStructure | aiProcess_SortByPType;

void copyM16(const aiMatrix4x4& m, float* out16) { std::memcpy(out16, &m.a1, 16 * sizeof(float)); }

void flatten(const aiNode* n, int32_t parent, std::vector<const aiNode*>& order, Rig& rig) {
    const int32_t me = static_cast<int32_t>(order.size());
    order.push_back(n);
    NodeRec rec;
    rec.name = n->mName.C_Str();
    copyM16(n->mTransformation, rec.rest16);
    rec.parent = parent;
    if (n->mMeshes) rec.meshes.assign(n->mMeshes, n->mMeshes + n->mNumMeshes);
    rig.nodes.push_back(std::move(rec));
    for (unsigned i = 0; i < n->mNumChildren; ++i) flatten(n->mChildren[i], me, order, rig);
}

MetaValue dumpValue(const aiMetadataEntry& e) {
    MetaValue v;
    const aiMetadataType tag = e.mType;
    v.kind = static_cast<uint8_t>(tag);
    if (!e.mData) return v;
    switch (tag) {
        case AI_BOOL: v.i = *static_cast<const bool*>(e.mData) ? 1 : 0; break;
        case AI_INT32: v.i = *static_cast<const int32_t*>(e.mData); break;
        case AI_UINT32: v.i = *static_cast<const uint32_t*>(e.mData); break;
        case AI_INT64: v.i = *static_cast<const int64_t*>(e.mData); break;
        case AI_UINT64: v.u = *static_cast<const uint64_t*>(e.mData); break;
        case AI_FLOAT: v.f = *static_cast<const float*>(e.mData); break;
        case AI_DOUBLE: v.d = *static_cast<const double*>(e.mData); break;
        case AI_AISTRING: v.s = static_cast<const aiString*>(e.mData)->C_Str(); break;
        case AI_AIVECTOR3D: {
            const auto* p = static_cast<const aiVector3D*>(e.mData);
            v.v[0] = p->x; v.v[1] = p->y; v.v[2] = p->z;
            break;
        }
        case AI_AIMETADATA: {
            const auto* md = static_cast<const aiMetadata*>(e.mData);
            for (unsigned i = 0; i < md->mNumProperties; ++i)
                v.children.push_back({md->mKeys[i].C_Str(), dumpValue(md->mValues[i])});
            break;
        }
        default: v.kind = kMetaKindCount; break;  // unknown type: fails validation instead of being silently dropped
    }
    return v;
}

// Keys CollectContentSockets (AI:2298-2325) and the rig-helper tests (AI:2269, 2330) read.
bool isSocketKey(std::string_view k) {
    static constexpr std::string_view keys[] = {
        "mc2_anim_node", "mc2_helper", "mc2_pivot_tg_wu", "mc2_light_schema", "mc2_light_type", "mc2_light_intensity_class",
        "mc2_light_active", "mc2_light_lights_out_on_destroy", "position_tg_wu", "direction_tg", "mc2_light_colour_linear",
        "range_wu", "mc2_light_outer_cone_degrees"};
    for (std::string_view s : keys)
        if (s == k) return true;
    return false;
}

void copyKeys(std::span<const aiVectorKey> keys, std::vector<KeyV3>& out) {
    out.resize(keys.size());
    for (size_t i = 0; i < out.size(); ++i) {
        out[i].time = keys[i].mTime;
        out[i].interp = static_cast<uint8_t>(keys[i].mInterpolation);
        out[i].v[0] = keys[i].mValue.x; out[i].v[1] = keys[i].mValue.y; out[i].v[2] = keys[i].mValue.z;
    }
}

void copyKeys(std::span<const aiQuatKey> keys, std::vector<KeyQ>& out) {
    out.resize(keys.size());
    for (size_t i = 0; i < out.size(); ++i) {
        out[i].time = keys[i].mTime;
        out[i].interp = static_cast<uint8_t>(keys[i].mInterpolation);
        out[i].q[0] = keys[i].mValue.w; out[i].q[1] = keys[i].mValue.x;
        out[i].q[2] = keys[i].mValue.y; out[i].q[3] = keys[i].mValue.z;
    }
}

std::string resolveEmbedded(const aiScene& scene, std::string_view raw) {
    if (raw.empty() || raw[0] != '*') return {};
    const unsigned idx = static_cast<unsigned>(std::atoi(std::string(raw.substr(1)).c_str()));
    if (idx < scene.mNumTextures && scene.mTextures[idx] && scene.mTextures[idx]->mFilename.length > 0)
        return scene.mTextures[idx]->mFilename.C_Str();
    return {};
}

MaterialRec extractMaterial(const aiScene& scene, const aiMaterial* mat) {
    MaterialRec m;
    if (!mat) return m;
    aiString s;
    if (mat->GetTexture(aiTextureType_BASE_COLOR, 0, &s) == AI_SUCCESS && s.length > 0) {
        m.hasBaseTex = true; m.baseTex = s.C_Str(); m.baseTexEmbedded = resolveEmbedded(scene, m.baseTex);
    }
    if (mat->GetTexture(aiTextureType_DIFFUSE, 0, &s) == AI_SUCCESS && s.length > 0) {
        m.hasDiffTex = true; m.diffTex = s.C_Str(); m.diffTexEmbedded = resolveEmbedded(scene, m.diffTex);
    }
    if (mat->Get("$mat.gltf.alphaMode", 0, 0, s) == AI_SUCCESS) { m.hasAlphaMode = true; m.alphaMode = s.C_Str(); }
    if (mat->Get(AI_MATKEY_NAME, s) == AI_SUCCESS) { m.hasName = true; m.name = s.C_Str(); }
    aiColor4D c;
    if (mat->Get(AI_MATKEY_BASE_COLOR, c) == AI_SUCCESS) {
        m.hasBaseColor = true; m.baseColor[0] = c.r; m.baseColor[1] = c.g; m.baseColor[2] = c.b; m.baseColor[3] = c.a;
    }
    if (mat->Get(AI_MATKEY_COLOR_DIFFUSE, c) == AI_SUCCESS) {
        m.hasDiffuseColor = true; m.diffuseColor[0] = c.r; m.diffuseColor[1] = c.g; m.diffuseColor[2] = c.b; m.diffuseColor[3] = c.a;
    }
    return m;
}

}  // namespace

Rig extractRig(const aiScene& scene) {
    Rig rig;
    rig.header.assimpMajor = aiGetVersionMajor();
    rig.header.assimpMinor = aiGetVersionMinor();
    rig.header.assimpRevision = aiGetVersionRevision();
    rig.header.postProcessFlags = kSkinnedPostFlags;

    // Nodes: preorder, parent before child (MS:162-170).
    std::vector<const aiNode*> order;
    if (scene.mRootNode) flatten(scene.mRootNode, -1, order, rig);

    std::map<std::string, int32_t> nodeByName;  // LAST node with a name (MS:179-180)
    for (size_t i = 0; i < rig.nodes.size(); ++i) nodeByName[rig.nodes[i].name] = static_cast<int32_t>(i);

    for (size_t i = 0; i < order.size(); ++i) {
        const aiMetadata* md = order[i]->mMetaData;
        for (unsigned k = 0; md && k < md->mNumProperties; ++k)
            if (isSocketKey(md->mKeys[k].C_Str()))
                rig.meta.push_back({static_cast<int32_t>(i), md->mKeys[k].C_Str(), dumpValue(md->mValues[k])});
    }

    // Bones: first-encounter order, first offset per name (MS:113-128).
    std::map<std::string, int32_t> boneIdx;
    for (unsigned m = 0; m < scene.mNumMeshes; ++m) {
        const aiMesh* me = scene.mMeshes[m];
        for (unsigned b = 0; b < me->mNumBones; ++b) {
            const aiBone* bone = me->mBones[b];
            const std::string nm = bone->mName.C_Str();
            if (boneIdx.count(nm)) continue;
            boneIdx[nm] = static_cast<int32_t>(rig.bones.size());
            BoneRec rec;
            rec.name = nm;
            copyM16(bone->mOffsetMatrix, rec.offset16);
            if (const auto it = nodeByName.find(nm); it != nodeByName.end()) {
                const auto& [name, node] = *it;
                rec.node = node;
            }
            rig.bones.push_back(std::move(rec));
        }
    }
    for (unsigned m = 0; m < scene.mNumMeshes; ++m) {
        const aiMesh* me = scene.mMeshes[m];
        PartRec p;
        p.meshName = me->mName.C_Str();
        p.numBones = me->mNumBones;
        p.materialIdx = me->mMaterialIndex;
        if (me->mNumBones > 0) {  // only bone 0 is used by the importer (AI:762-770)
            p.boneIdx = boneIdx[me->mBones[0]->mName.C_Str()];
            copyM16(me->mBones[0]->mOffsetMatrix, p.offset16);
        }
        p.pos.reserve(size_t{me->mNumVertices} * 3);
        for (unsigned v = 0; v < me->mNumVertices; ++v) {
            p.pos.push_back(me->mVertices[v].x); p.pos.push_back(me->mVertices[v].y); p.pos.push_back(me->mVertices[v].z);
            if (me->mNormals) { p.nrm.push_back(me->mNormals[v].x); p.nrm.push_back(me->mNormals[v].y); p.nrm.push_back(me->mNormals[v].z); }
            if (me->HasTextureCoords(0)) { p.uv0.push_back(me->mTextureCoords[0][v].x); p.uv0.push_back(me->mTextureCoords[0][v].y); }
        }
        for (unsigned f = 0; f < me->mNumFaces; ++f) {
            const aiFace& fc = me->mFaces[f];
            if (fc.mNumIndices != 3) continue;
            p.idx.push_back(fc.mIndices[0]); p.idx.push_back(fc.mIndices[1]); p.idx.push_back(fc.mIndices[2]);
        }
        rig.parts.push_back(std::move(p));
    }
    for (unsigned i = 0; i < scene.mNumMaterials; ++i) rig.materials.push_back(extractMaterial(scene, scene.mMaterials[i]));

    // Clips: raw channels in scene order; per-node table with last-channel-wins shared by node name (MS:200-214).
    for (unsigned a = 0; a < scene.mNumAnimations; ++a) {
        const aiAnimation* an = scene.mAnimations[a];
        ClipRec c;
        c.name = an->mName.C_Str();
        c.duration = an->mDuration;
        c.ticksPerSecond = an->mTicksPerSecond;
        std::map<std::string, int32_t> winner;
        for (unsigned ch = 0; ch < an->mNumChannels; ++ch) {
            const aiNodeAnim* na = an->mChannels[ch];
            ChannelRec rec;
            rec.nodeName = na->mNodeName.C_Str();
            copyKeys({na->mPositionKeys, na->mPositionKeys ? na->mNumPositionKeys : 0}, rec.pos);
            copyKeys({na->mRotationKeys, na->mRotationKeys ? na->mNumRotationKeys : 0}, rec.rot);
            copyKeys({na->mScalingKeys, na->mScalingKeys ? na->mNumScalingKeys : 0}, rec.scl);
            winner[rec.nodeName] = static_cast<int32_t>(c.channels.size());
            c.channels.push_back(std::move(rec));
        }
        c.nodeChannel.assign(rig.nodes.size(), -1);
        for (size_t i = 0; i < rig.nodes.size(); ++i) {
            if (const auto it = winner.find(rig.nodes[i].name); it != winner.end()) {
                const auto& [name, channel] = *it;
                c.nodeChannel[i] = channel;
            }
        }
        rig.clips.push_back(std::move(c));
    }
    return rig;
}

}  // namespace mc2::skin
