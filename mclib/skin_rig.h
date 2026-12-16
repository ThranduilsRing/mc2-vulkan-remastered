// skin_rig.h -- plain-data skinned-mech rig (PRECOOK-03 slice 2): schema, binary writer/reader, Assimp extractor.
//
// Contract: docs/precook/PRECOOK-03-S1-scene-contract.md (a) field table, (b) struct list.
// Nothing in the game loads or calls this yet; it must NOT be included from game paths until slice 3.
//
// The Rig owns everything by value. The blob (magic MC2PSKN1, little-endian) stores Assimp's post-processed,
// un-transformed data: the bake math (scale, axis, toMC2Pos) stays in the loader.
//
// Same-name semantics kept from mclib/mech_skel_import.cpp BuildPlan (MS:178-216):
//   * the LAST node with a name owns the bone (BoneRec::node);
//   * the LAST channel with a name in a clip wins and is bound to EVERY node of that name (ClipRec::nodeChannel);
//   * the FIRST clip with a name wins on lookup (findClip).
// Raw tables (all channels, all clips) are kept in scene order; only the resolved indices apply the rules.
//
// Interpolation: KeyV3/KeyQ::interp is the aiAnimInterpolation key mode (0 STEP, 1 LINEAR, 2 SLERP, 3 CUBIC),
// the mode mclib/clip_sample.h reads. CUBIC tracks are stored as raw [in-tangent, value, out-tangent] triplets,
// uncompacted and in Assimp's component order (quaternions w,x,y,z), tangents per second, exactly as
// clip_sample.h indexes them. Future compaction may only happen in a new schema version.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct aiScene;

namespace mc2::skin {

inline constexpr char kMagic[8] = {'M', 'C', '2', 'P', 'S', 'K', 'N', '1'};
inline constexpr uint32_t kSchemaVersion = 1;
inline constexpr uint32_t kMaxString = 4096;    // longest stored string (Assimp's aiString caps at 1023)
inline constexpr uint32_t kMaxMetaDepth = 8;    // aiMetadata nesting (vectors are depth 1)
inline constexpr size_t kMaxBlobBytes = size_t{1} << 30;

inline constexpr uint8_t kInterpStep = 0, kInterpLinear = 1, kInterpSlerp = 2, kInterpCubic = 3;

// aiMetadataType values, kept as the stable on-disk tags.
inline constexpr uint8_t kMetaBool = 0, kMetaInt32 = 1, kMetaUInt64 = 2, kMetaFloat = 3, kMetaDouble = 4, kMetaString = 5,
                         kMetaVec3 = 6, kMetaMeta = 7, kMetaInt64 = 8, kMetaUInt32 = 9, kMetaKindCount = 10;

struct MetaProp;
struct MetaValue {
    uint8_t kind = kMetaBool;
    int64_t i = 0;       // Bool, Int32, UInt32, Int64
    uint64_t u = 0;      // UInt64
    float f = 0;         // Float
    double d = 0;        // Double
    float v[3] = {0, 0, 0};  // Vec3
    std::string s;       // String
    std::vector<MetaProp> children;  // Meta: ordered properties (a socket vector is a Meta of three numbers)
};
struct MetaProp { std::string key; MetaValue value; };

struct NodeRec {
    std::string name;
    float rest16[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // row-major aiNode::mTransformation
    int32_t parent = -1;             // preorder: parent index < own index
    std::vector<uint32_t> meshes;    // aiNode::mMeshes (scene mesh indices == PartRec indices)
};

struct MetaRec { int32_t node = 0; std::string key; MetaValue value; };

struct KeyV3 { double time = 0; uint8_t interp = kInterpLinear; float v[3] = {0, 0, 0}; };
struct KeyQ { double time = 0; uint8_t interp = kInterpLinear; float q[4] = {1, 0, 0, 0}; };  // w,x,y,z

struct ChannelRec {
    std::string nodeName;
    std::vector<KeyV3> pos, scl;
    std::vector<KeyQ> rot;
};

struct ClipRec {
    std::string name;
    double duration = 0, ticksPerSecond = 0;
    std::vector<ChannelRec> channels;     // raw, scene order (duplicates kept)
    std::vector<int32_t> nodeChannel;     // per NodeRec: index into channels, -1 = none (last-wins, shared by name)
};

struct BoneRec {
    std::string name;
    float offset16[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // first offset seen for the name
    int32_t node = -1;                    // LAST node carrying the name, -1 = no node
};

struct PartRec {                          // one per aiMesh, scene order
    std::string meshName;
    int32_t boneIdx = -1;                 // BoneRec index of mBones[0], -1 = no bone
    uint32_t numBones = 0;
    uint32_t materialIdx = 0;
    float offset16[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // THIS mesh's bone-0 offset (bones dedupe by name)
    std::vector<float> pos, nrm, uv0;     // xyz per vertex, xyz (empty if none), uv (empty if none)
    std::vector<uint32_t> idx;            // triangles only (faces whose index count != 3 are not stored)
};

struct MaterialRec {                      // raw candidates; the texture-name rule runs at load
    std::string name;       bool hasName = false;
    std::string alphaMode;  bool hasAlphaMode = false;      // "$mat.gltf.alphaMode"
    std::string baseTex;    bool hasBaseTex = false;        // GetTexture(BASE_COLOR,0)
    std::string diffTex;    bool hasDiffTex = false;        // GetTexture(DIFFUSE,0)
    std::string baseTexEmbedded, diffTexEmbedded;           // "*N" resolved to scene->mTextures[N]->mFilename, else empty
    float baseColor[4] = {1, 1, 1, 1};    bool hasBaseColor = false;     // AI_MATKEY_BASE_COLOR
    float diffuseColor[4] = {1, 1, 1, 1}; bool hasDiffuseColor = false;  // AI_MATKEY_COLOR_DIFFUSE
};

struct SourceDigest { std::string path, digest; };

struct Header {
    uint32_t assimpMajor = 0, assimpMinor = 0, assimpRevision = 0;
    uint32_t postProcessFlags = 0;
    std::vector<SourceDigest> sources;    // opaque, caller supplied (ContentIO dependencies); extractRig leaves it empty
};

struct Rig {
    Header header;
    std::vector<NodeRec> nodes;
    std::vector<MetaRec> meta;
    std::vector<ClipRec> clips;
    std::vector<BoneRec> bones;           // first-encounter order across meshes
    std::vector<PartRec> parts;
    std::vector<MaterialRec> materials;
};

// Structural validation shared by the writer and the reader: references, topology, shapes, tags, caps.
bool validateRig(const Rig& rig);

std::optional<std::vector<uint8_t>> writeRig(const Rig& rig);
namespace detail {
// Encoder without validateRig: test seam so the reader's own validation can be exercised on structurally bad blobs.
std::optional<std::vector<uint8_t>> encodeRigUnchecked(const Rig& rig);
}
std::optional<Rig> readRig(std::span<const uint8_t> blob);

// Index of the first clip with this name (SkelPlan::animByName emplace semantics).
std::optional<size_t> findClipIndex(const Rig& rig, std::string_view name);
// Clip loop length in seconds, or nullopt if the rig has no such clip. Mirrors the importer's scene lookup
// (assimp_importer.cpp clipDurationSec) bit for bit: first clip with the name, ticksPerSecond 0 means 1000, and the
// division happens in double before the float narrowing. Slice 4b retypes the importer's callers onto this.
std::optional<float> clipDurationSec(const Rig& rig, std::string_view clip);
// The texture path the importer would pick: BASE_COLOR, else DIFFUSE, with an embedded "*N" already resolved.
// Empty when the material has no texture.
std::string chosenTexturePath(const MaterialRec& m);

// Assimp extractor (skin_rig_extract.cpp, compiled only with Assimp). Reads the field list in the contract (a).
Rig extractRig(const aiScene& scene);

}  // namespace mc2::skin
