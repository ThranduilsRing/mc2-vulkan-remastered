// assimp_importer.cpp — Track D Assimp-backed FBX/GLB mech importer.
//
// Geometry-only MVP slice. Populates TG_TypeMultiShape / TG_TypeShape from a
// .glb (preferred) or .fbx source, identically to what ParseASEFile produces
// for the same geometry. Animation, LOD swap, shadow mesh, palette swap, and
// .tglc cache are all M2 — see findings doc.
//
// Architectural invariant: import terminates at TG_TypeMultiShape. Renderer is
// downstream and unchanged. No Assimp types in any TG header.
//
// Spec: docs/superpowers/specs/2026-04-27-assimp-mech-importer-design.md
// Plan: docs/superpowers/plans/2026-04-27-assimp-mech-importer.md
// Findings: docs/superpowers/explorations/2026-05-02-track-d-mvp-adversarial-findings.md
#include "mc2_czstring.h"
#include <chrono>
#include <tracy/Tracy.hpp>
#include "assimp_importer.h"
#include "assimp_import_flags.h"
#include "skin_rebake.h"
#include "unit_anim_state.h"
#include "mech_model_delta.h"
#include "mech_selection_bounds.h"
#include "content_ir.h"
#include "mech_texname_derive.h"  // GLB-TEXNAME-DERIVE-EXTRACT-1 pure name rules
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "mc2fmt.h"
#include "diagnostic_trace.h"

#ifdef ENABLE_ASSIMP_IMPORTER

#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <assimp/material.h>
#include <assimp/version.h>
#include <assimp/IOSystem.hpp>
#include <assimp/IOStream.hpp>

#include <memory>
#include <tuple>
#include <vector>
#include <string>
#include <string_view>
#include <set>
#include <map>
#include <unordered_map>
#include <array>
#include <cstring>
#include <atomic>
#include <cstdint>
#include <functional>
#include "vfs.h"
#include <cmath>
#include <limits>
#include <cstdio>
#include <algorithm>

namespace {
// Source resolution belongs to the frontend: Assimp must see the same mod/FST bytes
// as stock loading and cache identity, including external glTF buffers.
class ContentStream final : public Assimp::IOStream {
public:
    std::vector<uint8_t> bytes;
    size_t position = 0;
    size_t Read(void* buffer, size_t size, size_t count) override {
        if (!size) return 0;
        count = std::min(count, (bytes.size() - position) / size);
        std::memcpy(buffer, bytes.data() + position, count * size);
        position += count * size;
        return count;
    }
    size_t Write(const void*, size_t, size_t) override { return 0; }
    aiReturn Seek(size_t offset, aiOrigin origin) override {
        const int64_t base = origin == aiOrigin_CUR ? static_cast<int64_t>(position) :
            (origin == aiOrigin_END ? static_cast<int64_t>(bytes.size()) : 0);
        const int64_t delta = static_cast<int64_t>(offset);
        if (delta < -base || delta > static_cast<int64_t>(bytes.size()) - base) return aiReturn_FAILURE;
        position = static_cast<size_t>(base + delta); return aiReturn_SUCCESS;
    }
    size_t Tell() const override { return position; }
    size_t FileSize() const override { return bytes.size(); }
    void Flush() override {}
};

class ContentIO final : public Assimp::IOSystem {
public:
    std::vector<std::pair<std::string, uint64_t>> dependencies;
    bool Exists(mc2::czstring path) const override { return fileExists(path) != 0; }
    char getOsSeparator() const override { return '/'; }
    Assimp::IOStream* Open(mc2::czstring path, mc2::czstring mode) override {
        if (!mode || mode[0] != 'r') return nullptr;
        File source;
        if (source.open(path) != NO_ERR) return nullptr;
        if (source.fileSize() > (256u << 20)) {
            mc2::fmt::print_err("[TREE_IMPORT] error: {} is {} bytes, over the {} byte import limit; the override falls back to stock\n",
                mc2::fmt::safe(path), mc2::fmt::as_u64(source.fileSize()), mc2::fmt::as_u64(256u << 20));
            return nullptr;
        }
        auto stream = std::make_unique<ContentStream>();
        stream->bytes.resize(source.fileSize());
        if (!stream->bytes.empty() && source.read(stream->bytes.data(), static_cast<long>(stream->bytes.size())) !=
            static_cast<long>(stream->bytes.size())) return nullptr;
        const uint64_t digest = mc2::content::sourceBytesDigest(path, stream->bytes);
        const std::pair<std::string, uint64_t> identity{path, digest};
        if (std::find(dependencies.begin(), dependencies.end(), identity) == dependencies.end()) dependencies.push_back(identity);
        return stream.release();  // Assimp takes ownership until Close.
    }
    void Close(Assimp::IOStream* stream) override { std::unique_ptr<Assimp::IOStream> owner(stream); }
};

static std::string ContentFloatKey(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return std::to_string(bits);
}
}
#include <optional>
#include <ranges>
#include <algorithm>

#include "msl.h"
#include "tgl.h"
#include "mech_skel_import.h"  // BT2018-SKEL-ENGINE-1A: shared FK/skeleton math
#include "rig_plan.h"
#include "rig_blob_cache.h"
#include "mech_anim_preview.h"
#include "mech_anim_runtime.h" // BT2018-SKEL-ENGINE-1B-RUNTIME: per-frame re-bake API
#include "mech_guest.h"        // 2289: guest pruning kind and the simulation-user count
#include "file.h"              // ModCapabilityMounted (package capability)
#include "mech_import_scale.h"
#include "mech_clip_state.h"   // P9: gesture -> clip state machine + stride matching
#include "mech_grounding.h"
#include "mech_contact_passes.h"
#include "foot_grounding.h"

// BT2018-SKEL-ENGINE-1A — bind-pose bake trace (default OFF). MC2_MECH_SKEL_TRACE=1.
static const bool s_mechSkelTrace = false;
#define MECH_SKEL_TRACE(fmt, ...) \
    do { if (s_mechSkelTrace) { \
        fprintf(stderr, "[MECH_SKEL] " fmt "\n", ##__VA_ARGS__); \
        fflush(stderr); } } while (0)


namespace {

//-----------------------------------------------------------------------------
// Coordinate transforms (spec §6).
//
// glTF is Y-up, right-handed (X-right, Y-up, Z-toward-viewer). The engine's
// world-up in Stuff space is stuff.Y (stock ASE trees load their up axis into
// position.y; the static_prop shader maps stuff.z->GL.up via MC2). The previous
// mapping (mc2.y=src.z, mc2.z=src.y) was written for an ASE/Max Z-up source and
// put the glTF up-axis (Y) into stuff.z -> every imported override mesh rendered
// LYING ON ITS SIDE. Correct mapping for Y-up glTF: up (Y) -> stuff.y. We negate
// X AND Z (two axis flips) so triangle winding / handedness is preserved (a
// single flip would invert winding and backface-cull the mesh).
// MC2_GLTF_AXIS (0..3) selects the axis mapping at runtime so orientation can be
// dialed in-game without rebuilds; MC2_GLTF_YOFF nudges the up component (stuff.y)
// to lift a buried mesh (pivot-not-at-base). All four mappings are even-parity
// (winding preserved). Bake the winning combo as the default once confirmed.
static inline int s_gltfAxis() { return mc2::gate::get<"MC2_GLTF_AXIS">(); }
static inline float s_gltfYoff() { static float o = 0.0f; return o; }
static inline float s_gltfYawDeg() { return mc2::gate::get<"MC2_GLTF_YAW_DEG">(); }
static inline void applyYaw(float& X, float& Z) {
	const float yaw = s_gltfYawDeg();
	if (fabsf(yaw) < 0.001f)
		return;
	const float r = yaw * 0.017453292519943295769f;
	const float c = cosf(r);
	const float s = sinf(r);
	const float x = X * c - Z * s;
	const float z = X * s + Z * c;
	X = x;
	Z = z;
}
static inline void axisMap(const aiVector3D& v, float& X, float& Y, float& Z, int axis) {
	switch (axis) {
	default:
	case 0: X=-v.x; Y=-v.y; Z= v.z; break;  // -x,-y,z
	case 1: X=-v.x; Y= v.z; Z= v.y; break;  // -x,z,y (original 'on-side')
	case 2: X=-v.x; Y= v.y; Z=-v.z; break;  // -x,y,-z ('upside down')
	case 3: X=-v.x; Y=-v.z; Z=-v.y; break;  // -x,-z,-y
	}
	applyYaw(X, Z);
}
inline glm::vec3 toMC2Pos(const aiVector3D& v, int axis = s_gltfAxis()) {
	glm::vec3 p; float X,Y,Z; axisMap(v,X,Y,Z,axis);
	p.x = X; p.y = Y + s_gltfYoff(); p.z = Z;
	return p;
}
inline glm::vec3 toMC2Vec(const aiVector3D& v, int axis = s_gltfAxis()) {
	glm::vec3 n; float X,Y,Z; axisMap(v,X,Y,Z,axis);
	n.x = X; n.y = Y; n.z = Z;   // normals: no translation
	return n;
}
// UV V-flip (spec §6).
inline float toMC2V(float v) { return 1.0f - v; }

//-----------------------------------------------------------------------------
// BT2018-SKEL-ENGINE-1A — bind-pose bake context.
//
// When the source GLB is skinned (mech with a skeleton), each mesh-part's
// vertices live in bone-local space and only the skeleton assembles them. The
// rig stores a DIFFERENT inverse-bind per part for the same bone (proven in the
// harness), so we bake each part's OWN offset into its vertices at import, then
// apply the joint GLOBAL rest transform: v_world = restGlobal(bone) * offset * v
// (all in glTF space, BEFORE toMC2Pos). Result = the assembled bind pose, the
// same geometry the Python fk_bake static export produced. Animation is M2.
//
// Buildings/props/trees import with NO bones -> bake disabled -> unchanged path.
// BT2018-SKEL-ENGINE-1B-RUNTIME — per-part record for the per-frame re-bake.
// Captures, during the one-time merge, exactly what TickImportedMechs needs to
// re-pose this part from a clip global each frame: which source mesh, which bone
// (index into SkelBake::names), that part's bone offset, and where the part's
// vertices landed in the merged listOfTypeVertices. boneIndex < 0 => rigid stray
// (no bone) baked with scale only, mirroring PopulateMergedSkinnedShape.
struct ImportPartRec {
    unsigned meshIndex;
    int      boneIndex;
    aiMatrix4x4 off;
    unsigned vOff;
    unsigned vCount;
};

struct SkelBake {
    bool active = false;
    std::vector<std::string> names;
    std::vector<int> parents;
    std::vector<std::array<float, 16>> invBind;
    std::vector<mc2skel::GpuBone> rest;       // joint-global rest matrices, parallel to names
    std::map<std::string, int> nameIdx;
    float scale = 1.0f;                        // auto-scale bind pose to MC2 size
    float simScale = 1.0f;                     // legacy maximum-extent scale, independent of calibration
    std::vector<glm::vec3> simVertices;         // legacy rest VBO, for fixed socket grounding
    float simGroundDy = 0.0f;
    // Package "atlasStack": the deployed albedo/AO/normal carry the base atlas in the top half and the
    // *_weapons atlas in the bottom half (tools/bt2018_mechs/stack_weapons_atlas.py), so weapon-material
    // parts sample their own art through the single mech skin slot.
    bool atlasStack = false;
    std::string forcedClip;                    // 1B: posed-clip bake (empty = rest)
    int forcedFrame = 0;
    // 1B-RUNTIME: when non-null, PopulateMergedSkinnedShape records each part's
    // layout here so the import can register a per-frame re-bake (see below).
    std::vector<ImportPartRec>* recParts = nullptr;
    // counters (trace)
    int importedParts = 0, partsSingleBone = 0, partsOffsetBaked = 0, droppedParts = 0;
};

// Apply a row-major float[16] (joint global) to an Assimp point (w=1).
inline aiVector3D applyRowMajor16(const float* m, const aiVector3D& v) {
    return aiVector3D(
        m[0] * v.x + m[1] * v.y + m[2] * v.z + m[3],
        m[4] * v.x + m[5] * v.y + m[6] * v.z + m[7],
        m[8] * v.x + m[9] * v.y + m[10] * v.z + m[11]);
}
// Direction transform (3x3 part only; for normals).
inline aiVector3D rotRowMajor16(const float* m, const aiVector3D& v) {
    return aiVector3D(
        m[0] * v.x + m[1] * v.y + m[2] * v.z,
        m[4] * v.x + m[5] * v.y + m[6] * v.z,
        m[8] * v.x + m[9] * v.y + m[10] * v.z);
}

// Fixed mech orientation (glTF Y-up -> MC2), confirmed in-game (== MC2_GLTF_AXIS=2:
// X=-x, Y=+y, Z=-z) and baked as the skinned-mech default. Even parity (two flips)
// so triangle winding is preserved. Buildings/props keep the global axisMap default;
// the mech's own up-axis differs, so it carries its own fixed mapping here.
inline glm::vec3 mechToMC2Pos(const aiVector3D& v) {
    glm::vec3 p; p.x = -v.x; p.y = v.y; p.z = -v.z; return p;
}
inline glm::vec3 mechToMC2Vec(const aiVector3D& v) {
    glm::vec3 n; n.x = -v.x; n.y = v.y; n.z = -v.z; return n;
}

// Damage/destruction/UI parts excluded from the intact bind-pose import (they
// overlap the intact geometry; needed later for damage states — POC drops them).
inline bool skelMeshDropped(mc2::czstring n) {
    // GLB-TEXNAME-DERIVE-EXTRACT-1: shared with the game-free harness.
    return mech_texname::isDroppedMeshName(n);
}

//-----------------------------------------------------------------------------
// The importer binds every mesh part rigidly to ONE bone (mBones[0]) and
// stores the bone index in a byte. A skinned mesh with several influences loses its
// weights; more than 256 bones wraps. Neither is supported: say so once (diag tag CONFIG,
// default-on) instead of silently rendering a wrong pose. Stock BT2018 GLBs never trigger it.
static void noteUnsupportedSkin(std::string_view what, std::string_view meshName) {
	static bool once = false;
	if (once) return;
	once = true;
	if (mc2_diag::tagRequested("CONFIG"))
		mc2::fmt::print_err("[CONFIG] glTF import: {} (mesh '{}'): imported rigidly on one bone, per-vertex skin weights dropped; further occurrences not logged\n",
			std::string(what).c_str(), std::string(meshName).c_str());
}

//-----------------------------------------------------------------------------
// Validator. Returns -1 on hard error; 0 on pass.
// Hard errors abort the import (no cache write equivalent here for MVP):
//   - any node name longer than 24 chars (TG_NODE_ID-1 — silent truncation
//     would break animation binding; spec §5)
//   - any duplicate node name (would break node ID lookup)
//   - no renderable mesh (numMeshes == 0)
// Helper-object-style nodes (handle_*, World*) are not flagged for now —
// the importer only consumes scene->mMeshes anyway.
bool ValidateScene(const aiScene* scene, std::string_view pathView) {
	const std::string pathStore(pathView);
	const char* path = pathStore.c_str();   // printf-style diagnostics below
	if (!scene || !scene->mRootNode) {
		PAUSE(("[importer] %s: Assimp returned null scene", path));
		return false;
	}
	if (scene->mNumMeshes == 0) {
		PAUSE(("[importer] %s: no meshes", path));
		return false;
	}

	// Walk the scene graph; collect node names; flag length and duplicates.
	std::set<std::string> seen;
	std::vector<const aiNode*> stack;
	stack.push_back(scene->mRootNode);
	while (!stack.empty()) {
		const aiNode* n = stack.back();
		stack.pop_back();
		const char* name = n->mName.C_Str();
		const size_t len = strlen(name);
		// VALIDATE-SCENE-ASSIMP-NAME-LEN-1: GLB/FBX node names routinely exceed
		// the legacy TG_NODE_ID (24-char) field (e.g. BT2018 'mad_centre_torso_
		// pelvis_dmg' = 27). That length cap is an MC2/ASE runtime-field limit, not
		// a glTF constraint — rejecting valid GLB names here is wrong. Do NOT abort;
		// the importer truncates only where the name is written into the fixed-size
		// nodeId (TG_TypeShape::InitFromImportedMesh, which logs original->truncated).
		// Node names only drive animation binding (M2); bind-pose/static import does
		// not bind by name.
		if (len > 0) {
			if (const auto [seenAt, isNew] = seen.insert(name); !isNew) {
				mc2::fmt::print_err("[importer] {}: duplicate node name '{}' (breaks node-ID lookup)\n",
					path, name);
				return false;
			}
		}
		for (unsigned i = 0; i < n->mNumChildren; i++)
			stack.push_back(n->mChildren[i]);
	}

	return true;
}

//-----------------------------------------------------------------------------
// Find the aiNode that references mesh index `meshIdx`. Walks the scene graph
// recursively; returns nullopt if no node owns the mesh (rare but possible in
// malformed files — caller falls back to root-level identity).
std::optional<const aiNode*> FindNodeForMesh(const aiNode* node, unsigned meshIdx) {
	for (unsigned i = 0; i < node->mNumMeshes; i++)
		if (node->mMeshes[i] == meshIdx) return node;
	for (unsigned i = 0; i < node->mNumChildren; i++) {
		if (auto found = FindNodeForMesh(node->mChildren[i], meshIdx)) return found;
	}
	return std::nullopt;
}

//-----------------------------------------------------------------------------
// Strip leading directory components from a texture path. Assimp can return
// absolute Windows paths, relative paths, or bare filenames depending on the
// source authoring tool; legacy texture manager looks up by base name.
const char* StripPath(mc2::czstring p) {
	const char* slash1 = strrchr(p, '/');
	const char* slash2 = strrchr(p, '\\');
	const char* base = (slash1 > slash2) ? slash1 + 1 : (slash2 ? slash2 + 1 : p);
	return base;
}

//-----------------------------------------------------------------------------
// MODEL-OVERRIDE texture binding: derive an MC2 texture NAME from a glTF/FBX
// material's base-color image so legacy texture manager can resolve it by name to a
// loose data/tgl/<size>/<name>.tga (file.cpp strips the size subdir) or BC7
// .ktx2 sidecar. MC2 stores the diffuse texture name WITH its ".tga" extension
// (see msl.cpp ParseASEFile + the shadow-X strlen-4 logic). So:
//   1. resolve the material's base-color/diffuse image to a filename,
//   2. strip any directory, strip the source extension (.png/.jpg/...),
//   3. sanitize to MC2-safe chars and lowercase,
//   4. append ".tga", clamped to the TG_Texture::textureName[256] field.
// Returns false when the material has NO base-color image (caller keeps the
// "NULLTXM" sentinel — truly-untextured material).
//
// Embedded GLB images: Assimp reports the texture path as "*<index>" into
// scene->mTextures[]. We resolve that to the embedded image's mFilename so the
// derived name matches the authored image stem, not an opaque index.
std::optional<std::string> DeriveMC2TextureName(const aiScene* scene, const aiMaterial* mat) {
	aiString path;
	bool have = false;
	// glTF baseColor lands on BASE_COLOR in newer Assimp, DIFFUSE in the
	// compatibility mapping. Try both.
	if (mat->GetTexture(aiTextureType_BASE_COLOR, 0, &path) == AI_SUCCESS && path.length > 0)
		have = true;
	else if (mat->GetTexture(aiTextureType_DIFFUSE, 0, &path) == AI_SUCCESS && path.length > 0)
		have = true;
	if (!have)
		return std::nullopt;

	const char* raw = path.C_Str();

	// Resolve embedded "*N" to the source image filename when available.
	std::string resolved;
	if (raw[0] == '*' && scene != nullptr) {
		const unsigned idx = static_cast<unsigned>(atoi(raw + 1));
		if (idx < scene->mNumTextures && scene->mTextures[idx] != nullptr
		    && scene->mTextures[idx]->mFilename.length > 0) {
			resolved = scene->mTextures[idx]->mFilename.C_Str();
		}
	}
	const char* src = resolved.empty() ? raw : resolved.c_str();

	// Alpha-cutout detection. MC2's texture loader uses an "a_" name prefix as
	// the alpha-channel convention (bdactor.cpp LoadOverrideRenderShapeTextures:
	// names starting "a_" → gos_Texture_Alpha + SetTextureAlpha(true) → the
	// static-prop batcher flags STATIC_PROP_FLAG_ALPHA_TEST for the packet).
	// A glTF leaf-card material is alphaMode MASK/BLEND; prefix "a_" so the
	// deployed RGBA TGA is loaded with its alpha channel and cuts out. Detect
	// via the glTF alphaMode key, falling back to a foliage name heuristic.
	bool wantAlpha = false;
	aiString alphaMode;
	// glTF alphaMode is exposed as the importer string key "$mat.gltf.alphaMode".
	if (mat->Get("$mat.gltf.alphaMode", 0, 0, alphaMode) == AI_SUCCESS) {
		const char* am = alphaMode.C_Str();
		if (am && (strcmp(am, "MASK") == 0 || strcmp(am, "BLEND") == 0))
			wantAlpha = true;
	}
	if (!wantAlpha) {
		aiString matName;
		if (mat->Get(AI_MATKEY_NAME, matName) == AI_SUCCESS) {
			std::string mn = matName.C_Str();
			for (auto & mnElem : mn)
				if (mnElem >= 'A' && mnElem <= 'Z') mnElem = static_cast<char>((mnElem - 'A' + 'a'));
			if (mn.find("leaf") != std::string::npos ||
			    mn.find("leaves") != std::string::npos ||
			    mn.find("foliage") != std::string::npos)
				wantAlpha = true;
		}
	}

	// GLB-TEXNAME-DERIVE-EXTRACT-1: pure stem->sanitize->clamp->.tga->a_ rules in
	// mech_texname_derive.h (same arithmetic), exercised game-free by
	// tools/mech_texname_harness/. Empty stem -> no texture (legacy returned false).
	std::string name = mech_texname::deriveName(src, wantAlpha);
	if (name.empty())
		return std::nullopt;

	return name;
}

// The texture name a material draws with: its base-colour image, else (no image) a synthetic solid-colour name for a
// non-white glTF baseColorFactor, else nullopt (the stock "NULLTXM" white). See mech_texname::solidColourName.
std::optional<std::string> MaterialTextureName(const aiScene* scene, const aiMaterial* mat) {
	if (auto named = DeriveMC2TextureName(scene, mat))
		return named;
	aiColor4D c(1.0f, 1.0f, 1.0f, 1.0f);
	if (mat->Get(AI_MATKEY_BASE_COLOR, c) != AI_SUCCESS)
		mat->Get(AI_MATKEY_COLOR_DIFFUSE, c);
	auto name = mech_texname::solidColourName(c.r, c.g, c.b, c.a);
	if (name.empty())
		return std::nullopt;
	return name;
}

//-----------------------------------------------------------------------------
// Build the multi-shape's TG_Texture[] from scene materials. One slot per
// Assimp material (one-to-one mapping); per-material diffuse texture name is
// extracted via aiTextureType_DIFFUSE channel 0. Materials with no diffuse
// texture get "NULLTXM" (matches ParseASEFile's empty-name fallback).
//
// Note: MVP skips ASE's Nx-base + Nx-shadow-X texture-list doubling. The
// shadow-X variant is engaged when a separate shadow shape file is present
// (existing engine path); the GLB-embedded shadow node is M2.
void BuildTextureList(const aiScene* scene, mc2::content::Asset& out) {
    for (unsigned i = 0; i < scene->mNumMaterials; ++i)
        out.materials.push_back({MaterialTextureName(scene, scene->mMaterials[i]).value_or("NULLTXM"), false});
}

//-----------------------------------------------------------------------------
// Populate one TG_TypeShape from one aiMesh. Builds vertex/triangle vectors,
// then transfers ownership via the narrow construction API on TG_TypeShape.
//
// Returns 0 on success, -1 on failure.
// Older kit cooks split a physical pane at hard-normal/UV seams, giving its
// bevels independent on/off hashes. Join only coincident tagged glass vertices;
// retain the lowest authored ID and leave the render vertices untouched.
std::vector<DWORD> windowCellIds(const aiMesh& mesh) {
    std::vector<DWORD> ids(mesh.mNumVertices, 0);
    std::unordered_map<DWORD, DWORD> parent;
    std::multimap<float, std::pair<aiVector3D, DWORD>> positions;
    float scale = 1.0f;
    for (unsigned v = 0; v < mesh.mNumVertices; ++v) {
        const auto& p = mesh.mVertices[v];
        if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z))
            scale = std::max({scale, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
    }
    const float tolerance = 4.0f * std::numeric_limits<float>::epsilon() * scale;
    auto root = [&](DWORD id) {
        while (parent[id] != id) { parent[id] = parent[parent[id]]; id = parent[id]; }
        return id;
    };
    for (unsigned v = 0; v < mesh.mNumVertices; ++v) {
        const float value = mesh.mTextureCoords[1][v].x;
        if (!std::isfinite(value) || value < 1.0f || value > 16777215.0f || value != std::floor(value)) continue;
        const DWORD id = static_cast<DWORD>(value);
        ids[v] = id;
        parent.try_emplace(id, id);
        const auto& p = mesh.mVertices[v];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) continue;
        for (auto at = positions.lower_bound(p.x - tolerance); at != positions.end(); ++at) {
            const auto& [sortedX, candidate] = *at;
            if (sortedX > p.x + tolerance) break;
            const auto& [position, canonicalId] = candidate;
            if (std::abs(p.y - position.y) > tolerance || std::abs(p.z - position.z) > tolerance) continue;
            const DWORD a = root(id), b = root(canonicalId);
            const auto [low, high] = std::minmax(a, b);
            parent[high] = low;
        }
        positions.emplace(p.x, std::pair{p, id});
    }
    for (auto& id : ids) if (id) id = root(id);
    return ids;
}

long ImportShapeFromMesh(const aiScene* scene, unsigned meshIdx,
                         mc2::content::Node& outShape, TG_TypeMultiShape* outMulti,
                         SkelBake* bake = nullptr, bool authoredColors = false,
                         const aiNode* instanceNode = nullptr, const aiMatrix4x4* instanceWorld = nullptr,
                         int axis = s_gltfAxis()) {
	const aiMesh* mesh = scene->mMeshes[meshIdx];
	if (mesh->mNumVertices == 0 || mesh->mNumFaces == 0) {
		// Empty mesh — leave shape inited but do not populate. Engine treats
		// zero-vertex shapes as no-op renders (numVisibleFaces stays 0).
		return 0;
	}

	// BT2018-SKEL-ENGINE-1A: skinned-mech import. Drop damage/debris/UI parts,
	// then per-part decide the bind-pose bake (single bone, rigid).
	bool doMeshBake = false;
	const float* restM = nullptr;     // joint-global rest (row-major) for this part's bone
	aiMatrix4x4 partOffset;           // this part's own inverse-bind
	if (bake && bake->active) {
		if (skelMeshDropped(mesh->mName.C_Str())) {
			++bake->droppedParts;
			return 0;  // leave an empty shape (renders nothing)
		}
		++bake->importedParts;
		if (mesh->mNumBones >= 1) {
			if (mesh->mNumBones == 1) ++bake->partsSingleBone;
			else noteUnsupportedSkin("multi-bone mesh", mesh->mName.C_Str());
			const aiBone* bone = mesh->mBones[0];
			if (auto it = bake->nameIdx.find(bone->mName.C_Str()); it != bake->nameIdx.end()) {
				const auto& [name, index] = *it;
				restM = bake->rest[index].m;
				partOffset = bone->mOffsetMatrix;
				doMeshBake = true;
				++bake->partsOffsetBaked;
			}
		}
	}
	if (mesh->mNormals == nullptr) {
		// Should not happen because we pass aiProcess_GenSmoothNormals, but
		// belt-and-braces — the engine's lighting kernel reads .normal.
		PAUSE(("[importer] mesh %u has no normals after Generate pass", meshIdx));
		return -1;
	}

	// Resolve node identity by walking the scene graph for the node that
	// references this mesh. Multi-mesh-per-node is allowed; we just take the
	// first hit (the renderer iterates shapes, not nodes).
	const aiNode* meshNode = instanceNode ? instanceNode : FindNodeForMesh(scene->mRootNode, meshIdx).value_or(nullptr);
	const char* nodeNm = (meshNode && meshNode->mName.length > 0)
	                     ? meshNode->mName.C_Str() : "";
	const char* parentNm = "None";
	if (meshNode && meshNode->mParent && meshNode->mParent != scene->mRootNode
	    && meshNode->mParent->mName.length > 0) {
		parentNm = meshNode->mParent->mName.C_Str();
	}

	// Node pivot: decompose the node's local transform; take the translation
	// component, flipped to MC2 space. (Rotation/scale are not propagated to
	// TG_TypeShape — those live in the per-instance TG_ShapeRec / animation
	// channels, which are M2.)
	glm::vec3 center;
	center.x = center.y = center.z = 0.0f;
	if (meshNode && !instanceWorld) {
		aiVector3D pos, scale;
		aiQuaternion rot;
		meshNode->mTransformation.Decompose(scale, rot, pos);
		center = toMC2Pos(pos, axis);
	}
	const bool keepPivot = instanceWorld &&
		(S_strnicmp(nodeNm, "SpotLight_", 10) == 0 || S_strnicmp(nodeNm, "LitWin", 6) == 0
		 || (meshNode && meshNode->mMetaData && meshNode->mMetaData->HasKey("mc2_pivot_tg_wu")));
	if (keepPivot) {
		center = toMC2Pos(aiVector3D(instanceWorld->a4, instanceWorld->b4, instanceWorld->c4), axis);
		// Material splits below an animated source follow the same stock track.
		if (!(meshNode && meshNode->mParent && meshNode->mParent->mMetaData
		      && meshNode->mParent->mMetaData->HasKey("mc2_anim_node")))
			parentNm = "None";
	}
	// Baked instance: positions by the world matrix, normals by its inverse transpose; a mirroring
	// transform reverses winding so faces stay front-facing.
	aiMatrix3x3 normalXform;
	bool mirrored = false;
	if (instanceWorld) {
		const aiMatrix3x3 linear(*instanceWorld);
		normalXform = aiMatrix3x3(linear).Inverse().Transpose();
		mirrored = linear.Determinant() < 0.0f;
	}

	// Zeroed vertex + triangle vectors, moved into the shape once filled.
	std::vector<TG_TypeVertex> verts(mesh->mNumVertices);
	std::vector<TG_TypeTriangle> tris(mesh->mNumFaces);
	const auto windowCells = instanceWorld && mesh->HasTextureCoords(1) ? windowCellIds(*mesh) : std::vector<DWORD>{};

	// Per-vertex: position + normal in MC2 space; aRGBLight init to opaque
	// black (matches ParseASEFile's default — engine's lighting kernel
	// overwrites this every frame anyway).
	for (unsigned v = 0; v < mesh->mNumVertices; v++) {
		if (doMeshBake) {
			// Bind-pose bake: v_world = restGlobal(bone) * (offset_part * v),
			// normal by the same rotation. All in glTF space; toMC2* applies the
			// MC2 axis flip after, identical to the static (pre-baked) GLB path.
			aiVector3D pLocal = partOffset * mesh->mVertices[v];
			verts[v].position = toMC2Pos(applyRowMajor16(restM, pLocal) * bake->scale);
			aiVector3D nLocal = aiMatrix3x3(partOffset) * mesh->mNormals[v];
			aiVector3D nWorld = rotRowMajor16(restM, nLocal);
			nWorld.Normalize();
			verts[v].normal = toMC2Vec(nWorld);
		} else if (instanceWorld) {
			verts[v].position = toMC2Pos((*instanceWorld) * mesh->mVertices[v], axis);
			if (keepPivot) verts[v].position -= center;
			aiVector3D n = normalXform * mesh->mNormals[v];
			n.Normalize();
			verts[v].normal = toMC2Vec(n, axis);
		} else {
			verts[v].position  = toMC2Pos(mesh->mVertices[v]);
			verts[v].normal    = toMC2Vec(mesh->mNormals[v]);
		}
		// Init OPAQUE WHITE, not black. Override render shapes (treeRenderShape/
		// bldgRenderShape) are drawn by the GPU static-prop batcher, which reads
		// a_aRGBLight from the type-level VBO (bdactor.cpp ~2698). The per-vertex
		// CPU lighting bake runs on the STOCK shape (treeShape), never on the
		// imported override shape, so its aRGBLight is never overwritten. Black
		// init => texture * 0 = solid-black tree. White init => the cooked albedo
		// shows (unlit, matching the "draw foliage UNLIT" prior art). When a bake
		// DOES run it overwrites this, so stock-lit shapes are unaffected.
		verts[v].aRGBLight = 0xffffffff;
        // No COLOR_0 means the same neutral baked fill as an untagged imported
        // prop. Explicit authored black and hot-colour tags still win.
        if (authoredColors && mesh->HasVertexColors(0)) {
            verts[v].aRGBLight = 0xff000000;
            const auto& color = mesh->mColors[0][v];
            auto channel = [](float value) -> uint32_t {
                if (!std::isfinite(value)) return 0;
                return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
            };
            verts[v].aRGBLight |= (channel(color.r) << 16) | (channel(color.g) << 8) | channel(color.b);
        }
		// Kit TEXCOORD_1 marks glass cells (zero elsewhere). Reuse the light word
		// for black/white seeds so stock geometry and the GPU vertex stride stay unchanged.
		if (!windowCells.empty()) {
			const DWORD id = windowCells[v];
			const DWORD seed = verts[v].aRGBLight;
			if (id != 0
			    && (seed == 0xff000000 || seed == 0xffffffff))
				verts[v].aRGBLight = (seed == 0xff000000 ? 0x7e000000u : 0x7d000000u)
				    | id;
		}

	}

	// UV channel 0 remains the diffuse channel; static glass cell IDs use UV1 above.
	const bool hasUV = mesh->HasTextureCoords(0);

	for (unsigned f = 0; f < mesh->mNumFaces; f++) {
		const aiFace& face = mesh->mFaces[f];
		// aiProcess_Triangulate guarantees 3-vertex faces; defensive check.
		if (face.mNumIndices != 3) {
			PAUSE(("[importer] mesh %u face %u has %u indices (expected 3)",
			       meshIdx, f, face.mNumIndices));
			return -1;
		}
		TG_TypeTriangle& t = tris[f];
		const unsigned c1 = mirrored ? 2u : 1u, c2 = mirrored ? 1u : 2u;
		t.Vertices[0] = face.mIndices[0];
		t.Vertices[1] = face.mIndices[c1];
		t.Vertices[2] = face.mIndices[c2];

		// Material index → texture slot: 1:1 mapping per BuildTextureList
		// (MVP scope; mech materials don't share atlases).
		t.localTextureHandle = mesh->mMaterialIndex;
		t.renderStateFlags   = 0;  // backface bit 0 = front-facing default

		// Face normal: average the three vertex normals. Same approximation
		// the renderer uses for lighting; sufficient for MVP. Per-face
		// recompute via cross-product would be more accurate but the engine
		// re-uses faceNormal mainly for backface culling, which is sign-only.
		glm::vec3 fn;
		fn.x = verts[face.mIndices[0]].normal.x
		     + verts[face.mIndices[1]].normal.x
		     + verts[face.mIndices[2]].normal.x;
		fn.y = verts[face.mIndices[0]].normal.y
		     + verts[face.mIndices[1]].normal.y
		     + verts[face.mIndices[2]].normal.y;
		fn.z = verts[face.mIndices[0]].normal.z
		     + verts[face.mIndices[1]].normal.z
		     + verts[face.mIndices[2]].normal.z;
		// Don't bother normalising — the renderer normalises on use.
		t.faceNormal = fn;

		if (hasUV) {
			t.uvdata.u0 = mesh->mTextureCoords[0][face.mIndices[0]].x;
			t.uvdata.v0 = toMC2V(mesh->mTextureCoords[0][face.mIndices[0]].y);
			t.uvdata.u1 = mesh->mTextureCoords[0][face.mIndices[c1]].x;
			t.uvdata.v1 = toMC2V(mesh->mTextureCoords[0][face.mIndices[c1]].y);
			t.uvdata.u2 = mesh->mTextureCoords[0][face.mIndices[c2]].x;
			t.uvdata.v2 = toMC2V(mesh->mTextureCoords[0][face.mIndices[c2]].y);
		}
	}

	// Hand ownership of the vectors to the shape (no copy).
	outShape.name = nodeNm; outShape.parent = parentNm;
	outShape.center = outShape.relativeCenter = center;
	if (keepPivot && strcmp(parentNm, "None") != 0)
	{
		aiMatrix4x4 parentWorld;
		for (const aiNode* ancestor = meshNode->mParent; ancestor; ancestor = ancestor->mParent)
			parentWorld = ancestor->mTransformation * parentWorld;
		outShape.relativeCenter -= toMC2Pos(aiVector3D(parentWorld.a4, parentWorld.b4, parentWorld.c4), axis);
	}
	outShape.vertices = std::move(verts); outShape.triangles = std::move(tris);
	return 0;
}

//-----------------------------------------------------------------------------
// BT2018-SKEL-ENGINE-1A: skinned mech -> ONE merged, bind-pose-baked shape.
//
// A skinned GLB has many mesh-parts (69 for the marauder); importing them as
// per-mesh shapes left dropped parts as empty (NULL-vertex) shapes, which the
// mech GPU/recipe path chokes on (crash + no render). The proven-good static
// path is a SINGLE shape, so merge every intact baked part into one combined
// vertex/triangle buffer (per-triangle material index preserved), matching the
// fk_bake static export exactly. Caller has already done AllocateImportedShapes(1)
// + BuildTextureList + ResetBoundingBox.
long PopulateMergedSkinnedShape(const aiScene* scene, mc2::content::Asset& out, SkelBake& bake) {
	std::vector<unsigned> parts;
	DWORD totalV = 0, totalT = 0;
	for (unsigned m = 0; m < scene->mNumMeshes; ++m) {
		const aiMesh* me = scene->mMeshes[m];
		if (me->mNumVertices == 0 || me->mNumFaces == 0) continue;
		if (skelMeshDropped(me->mName.C_Str())) { ++bake.droppedParts; continue; }
		if (me->mNumBones == 0) continue;  // skinned scene: skip any unrigged stray
		parts.push_back(m); totalV += me->mNumVertices; totalT += me->mNumFaces;
	}
	if (parts.empty() || totalV == 0) { PAUSE(("[importer] skinned merge: no intact parts")); return -1; }

	auto& shape = out.nodes.front();

	std::vector<TG_TypeVertex> verts(totalV);
	std::vector<TG_TypeTriangle> tris(totalT);

	DWORD vOff = 0, tOff = 0;
	for (unsigned m : parts) {
		const aiMesh* me = scene->mMeshes[m];
		++bake.importedParts;
		if (me->mNumBones == 1) ++bake.partsSingleBone;
		else noteUnsupportedSkin("multi-bone mesh", me->mName.C_Str());
		const aiBone* bone = me->mBones[0];
		const float* rm = nullptr;
		int boneIndex = -1;
		if (auto it = bake.nameIdx.find(bone->mName.C_Str()); it != bake.nameIdx.end()) {
			const auto& [name, index] = *it;
			rm = bake.rest[index].m;
			boneIndex = index;
		}
		aiMatrix4x4 off = bone->mOffsetMatrix;
		if (rm) ++bake.partsOffsetBaked;
		// 1B-RUNTIME: record this part's layout for the per-frame re-bake. The
		// vOff/vCount range is this part's slice of the merged listOfTypeVertices;
		// boneIndex indexes SkelBake::names (the clip-global array TickImportedMechs
		// re-evaluates each frame). -1 = no bone match (scale-only, as below).
		if (bake.recParts) {
			ImportPartRec pr;
			pr.meshIndex = m;
			pr.boneIndex = boneIndex;
			pr.off       = off;
			pr.vOff      = vOff;
			pr.vCount    = me->mNumVertices;
			bake.recParts->push_back(pr);
		}
		const bool hasUV = me->HasTextureCoords(0);
		// Stacked atlas: glTF V runs top-down, so the base maps to V/2 and the weapons atlas to 0.5 + V/2.
		float vScale = 1.0f, vBias = 0.0f;
		if (bake.atlasStack) {
			aiString matName; scene->mMaterials[me->mMaterialIndex]->Get(AI_MATKEY_NAME, matName);
			std::string mn(matName.C_Str()); for (char& c : mn) c = static_cast<char>(tolower(c));
			vScale = 0.5f;
			if (mn.find("weapons") != std::string::npos) vBias = 0.5f;
		}

		bake.simVertices.resize(verts.size());
		for (unsigned v = 0; v < me->mNumVertices; ++v) {
			aiVector3D p, n;
			// Skinned point/line primitives carry no normals (GenSmoothNormals only covers faces): up is the neutral stand-in.
			const aiVector3D srcNormal = me->mNormals ? me->mNormals[v] : aiVector3D(0.0f, 1.0f, 0.0f);
			if (rm) {
				p = applyRowMajor16(rm, off * me->mVertices[v]);
				n = rotRowMajor16(rm, aiMatrix3x3(off) * srcNormal);
			} else {
				p = me->mVertices[v];
				n = srcNormal;
			}
			n.Normalize();
			bake.simVertices[vOff + v] = mechToMC2Pos(p * bake.simScale);
			p *= bake.scale;
			TG_TypeVertex& vt = verts[vOff + v];
			vt.position  = mechToMC2Pos(p);   // fixed mech axis (== MC2_GLTF_AXIS=2)
			vt.normal    = mechToMC2Vec(n);
			vt.aRGBLight = 0xffffffff;
		}
		for (unsigned f = 0; f < me->mNumFaces; ++f) {
			const aiFace& fc = me->mFaces[f];
			if (fc.mNumIndices != 3) continue;
			TG_TypeTriangle& t = tris[tOff + f];
			t.Vertices[0] = vOff + fc.mIndices[0];
			t.Vertices[1] = vOff + fc.mIndices[1];
			t.Vertices[2] = vOff + fc.mIndices[2];
			// Single skin slot 0 (the base atlas): resetPaintScheme binds the mech
			// skin from texture slot 0, and the GLB's material 0 is a blip atlas.
			t.localTextureHandle = 0;
			t.renderStateFlags = 0;
			glm::vec3 fn;
			fn.x = verts[t.Vertices[0]].normal.x + verts[t.Vertices[1]].normal.x + verts[t.Vertices[2]].normal.x;
			fn.y = verts[t.Vertices[0]].normal.y + verts[t.Vertices[1]].normal.y + verts[t.Vertices[2]].normal.y;
			fn.z = verts[t.Vertices[0]].normal.z + verts[t.Vertices[1]].normal.z + verts[t.Vertices[2]].normal.z;
			t.faceNormal = fn;
			if (hasUV) {
				t.uvdata.u0 = me->mTextureCoords[0][fc.mIndices[0]].x;
				t.uvdata.v0 = toMC2V(me->mTextureCoords[0][fc.mIndices[0]].y * vScale + vBias);
				t.uvdata.u1 = me->mTextureCoords[0][fc.mIndices[1]].x;
				t.uvdata.v1 = toMC2V(me->mTextureCoords[0][fc.mIndices[1]].y * vScale + vBias);
				t.uvdata.u2 = me->mTextureCoords[0][fc.mIndices[2]].x;
				t.uvdata.v2 = toMC2V(me->mTextureCoords[0][fc.mIndices[2]].y * vScale + vBias);
			}
		}
		vOff += me->mNumVertices; tOff += me->mNumFaces;
	}

	glm::vec3 zero; zero.x = zero.y = zero.z = 0.0f;
	shape.name = "imported_mech"; shape.parent = "None";
	shape.center = shape.relativeCenter = zero;
	shape.vertices = std::move(verts); shape.triangles = std::move(tris);
	return 0;
}

//-----------------------------------------------------------------------------
// Multi-shape bounding box (min/max corner + extentRadius). Mirrors what the
// ASE path does in LoadBinaryCopy: vertex-tight over every transformed vertex
// (accumulated in ImportShapeFromMesh in multi-shape-local space), then
// finalized here for extentRadius. Sets `out->maxBox`, `minBox`, `extentRadius`.
//
// Reset the multi-shape box to "empty" extremes before the per-mesh vertex
// accumulation in ImportShapeFromMesh. Call once before the mesh loop.
void ResetBoundingBox(TG_TypeMultiShape* out) {
	out->maxBox.x = out->maxBox.y = out->maxBox.z = -1.0e9f;
	out->minBox.x = out->minBox.y = out->minBox.z =  1.0e9f;
}

// Finalize the multi-shape box after every mesh has expanded min/max over its
// vertices (vertex-tight, see ImportShapeFromMesh). Handles the empty-mesh
// sentinel and computes the bounding-sphere radius.
void ComputeBoundingBox(TG_TypeMultiShape* out) {
	// Sentinel if no vertices contributed (no mesh expanded the box).
	if (out->maxBox.x < out->minBox.x) {
		out->maxBox.x = out->maxBox.y = out->maxBox.z = 0.0f;
		out->minBox.x = out->minBox.y = out->minBox.z = 0.0f;
	}

	const float dx = out->maxBox.x - out->minBox.x;
	const float dy = out->maxBox.y - out->minBox.y;
	const float dz = out->maxBox.z - out->minBox.z;
	out->extentRadius = 0.5f * sqrtf(dx * dx + dy * dy + dz * dz);
	out->extentRadius = std::max(out->extentRadius, 1.0f);  // defensive floor
}

} // anonymous namespace

//=============================================================================
// BT2018-SKEL-ENGINE-1B-RUNTIME — per-frame imported-mech animation.
//
// The merge above bakes ONE static pose into the shared TG type geometry. This
// re-poses that same merged `listOfTypeVertices` every frame from a looping clip
// (same FK/offset math, clip global per frame) so the imported mech MOVES. The
// CPU TransformMultiShape then re-reads the type verts into the instance each
// frame. Scope (1B): one forced clip, CPU mech path (MC2_GPU_MECHS=0), shared
// type → actors animate in lockstep. Per-actor + GPU path are later slices.
namespace {

// PER-ACTOR animation state (BT2018-SKEL-GPU-PER-ACTOR-1). Each imported-mech actor
// advances its OWN clip/time and produces its OWN model-delta palette, so two mechs of
// the same chassis no longer animate in lockstep. The type entry below holds the shared
// STATIC data (scene, skeleton, invMWrest, per-vertex bone…); this holds the per-frame
// mutable state. (The CPU re-bake path uses one shared instance — it mutates the shared
// listOfTypeVertices, so it cannot be per-actor without per-instance vertex buffers.)
struct ActorAnimState : mc2::sim::ImportedAnimState {
    mc2clip::DrawClock visual;
    bool guest = false;                      // ticked for a guest body: counts pictures, not turns (see the clean-up)
    unsigned tick = 0, cut = 0;             // ticks so far, and cuts among them (see beginHold)
    float cutAge = 0, cutFade = 0;           // seconds since the last cut, and how long its fade takes
    struct Hold {                            // of a drawn actor: what it showed last, and what the running cut fades from
        std::vector<mc2skel::GpuBone> shown, from;
        struct Height { float pose, slope; };   // gpuLift and the ground's fallenLift
        std::optional<Height> lift, liftFrom;
        unsigned tick = 0, cut = 0;
        float in = 1;
    } hold;
    mc2clip::DrawKey drawKey;                // of a drawn actor: what the last picture showed; decides nothing yet
    std::vector<float> modelDelta;          // jointCount*16 row-major (placement-free)
    float gpuLift = 0.0f;                    // world-up foot-ground lift (per-frame)
    float turnRate = 0.0f, groundSpeed = 0.0f;   // draw side: last tick's heading rate (deg/s) and ground speed (world units/s)
    // World lock of the planted feet (mc2ground::advanceAnchors): per-foot anchors, the last tick's body travel and turn,
    // and whether the lock ran at that tick. anchorMiss, anchorLift and lockWeight only feed the MECH_STRIDE audit.
    std::array<mc2ground::FootAnchor, 2> anchors{};
    mc2ground::AnchorStep anchorStep;
    bool anchorLocked = false;
    std::array<float, 2> anchorMiss{}, anchorLift{};
    float lockWeight = 1.0f;
    // Render-only stride gain of the active and the fading-out clip (mc2clip::strideGain); 1 = authored stride.
    float strideGain = 1.0f, previousGain = 1.0f;
    float tickEndPhase = -1.0f;   // clip phase the last tick ended at: this tick's start, whether or not the lock ran then
    // P9 jump/land memory (phase), Once-clip hold (mode) and stride-matched playback (locomotion) live in ImportedAnimState: they are serialized sim state.
    std::vector<mc2skel::GpuBone> lastGlobals;  // 1A: last-frame clip bone GLOBALS (FK),
                                                // parallel to ImportedAnimEntry::names —
                                                // read by GetImportedNodeWorld for firepoints.
};

struct ImportedAnimEntry {
    std::string sourcePath;
    struct Drift {
        std::array<glm::vec3, 2> previous{}, touchdown{};
        std::array<bool, 2> contact{};
        std::array<float, 2> velocity{}, stance{}, miss{}, jump{};
        std::array<float, 2> soleZ{};   // the lowest sole point's fore-aft place in the body frame at the last audit (world units)
        std::array<bool, 2> soleLow{};  // and whether it was within 15 cm of the ground
        std::chrono::steady_clock::time_point last{}, report{};
    };
    std::map<const void*, Drift> drift;
    float driftPeakTurn = 0.0f;   // largest |heading rate| of any actor since the last audit report
    std::unique_ptr<Assimp::Importer> imp;   // owns scene; freed with the entry (UnregisterImportedType)
    std::shared_ptr<const mc2::skin::Rig> rig;
    const aiScene*      scene = nullptr;
    TG_TypeShape*       shape = nullptr;   // merged slot-0 shape (listOfTypeVertices)
    TG_TypeMultiShape*  multi = nullptr;   // for per-frame bbox refresh
    std::vector<std::string> names;        // skeleton, parallel to clip globals
    std::shared_ptr<const mc2skel::SkelPlan> plan;  // scene fallback, borrowing from imp
    std::shared_ptr<const mc2::skin::RigPlan> rigPlan;
    mc2skel::LocalRotation torsoTwist;
    std::string         pinnedClip;        // MC2_MECH_IMPORT_FORCE_CLIP (empty = 1C dynamic)
    std::string         initialClip;       // clip seeded into each new actor state
    std::string         showcaseClip;      // optional package clips.showcase
    std::map<std::string, std::string> groundingRoles; // package clip -> feet/body/none
    std::map<std::string_view, mc2clip::Cycle> cycles;   // forward and reverse loops as the clip has them (draw only)
    std::map<std::string, float> ownSpeed;               // package ownSpeeds: the clip's own ground speed (source units/s)
    std::map<std::string, float> strideSpeed;  // P9: locomotion clip -> planted-foot speed (world units/s)
    std::map<std::string, mc2clip::DistanceCurve> distanceCurves;
    std::map<std::string, float> clipHold;     // locomotion clip -> share of samples with no foot travel (before refinement)
    std::map<std::string, std::string> nodeManifest;  // 1A: MC2 node name -> source joint
    std::map<std::string, aiVector3D> socketOffsets;  // P10: socket name -> point in its joint's local frame
                                            // (from bt2018_mech_package.json "nodes").
    std::string ormTexName;                 // materials.orm.tga: linear R=AO, G=roughness, B=metal.
    std::string aoTexName;                  // AO-1: materials.ao.tga (deriveName stem +
                                            // .tga); empty = no AO. Loaded -> unit 6.
    std::string normalTexName;              // NORMALS-1: materials.normal.tga; empty = no
                                            // normal map. Loaded -> unit 7.
    float               scale    = 1.0f;
    float               groundDy = 0.0f;   // MC2-space Y offset applied at import
    float               initialDuration = 1.0f;
    std::vector<ImportPartRec> parts;
    // 1B-GPU static data (shared across actors).
    bool                       gpuMode = false;
    std::vector<unsigned char> perVertexBone;   // per type-vertex bone index (0..N-1)
    std::vector<aiMatrix4x4>   invMWrest;        // (A2·S·R_i)^-1 per bone (A2 = VBO axis)
    aiMatrix4x4                AS1;              // A1·S (Z-up clip-side axis · scale)
    aiMatrix4x4                simAS1;           // legacy socket transform
    float                      simScale = 1.0f;
    float                      simRestLift = 0.0f;
    // Per-bone extreme rest VBO vertices along 26 directions (model space): the lowest
    // point of a rigid part under any rotation, for grounding fallen poses.
    std::vector<std::vector<aiVector3D>> boneSupport;
    float                      restLift = 0.0f;  // static ground lift from REST pose (steady torso)
    mc2ground::Rig              grounding;
    std::map<std::string, mc2ground::PlantTrack> plants;
    // Per-frame state: GPU = one ActorAnimState per actor instance; CPU = one shared.
    std::map<const void*, ActorAnimState> actors;  // keyed by actor instance (mechShape*)
    ActorAnimState             cpuState;
};
std::vector<ImportedAnimEntry> g_importedAnims;
// Prune actor states untouched for this many frames (dead/despawned actors).
const unsigned ACTOR_STATE_STALE_FRAMES = 600u;

// BT2018-FIRST-CLASS P3: a mounted package with the "imported_mechs" capability ships its
// imported mechs animated on the GPU path (per-actor palettes); the env gates stay as
// opt-in for loose imports and an explicit =0 kills the package default.
static bool importedMechPackageMounted() {
    static const bool v = ModCapabilityMounted("imported_mechs");
    return v;
}

bool mechImportAnimateEnabled() {
    if (mc2::vfs::matchDataActive()) return true;
    // Opt-in, default OFF (static FORCE_CLIP bake stays the safe path) unless a package asks.
    static const bool v = mc2::gate::get<"MC2_MECH_IMPORT_ANIMATE">() ||
        (importedMechPackageMounted() && mc2::gate::state<"MC2_MECH_IMPORT_ANIMATE">() != mc2::gate::Tri::Off);
    return v;
}

// 1B-GPU: route the imported mech through the GPU skinned-mech path (default OFF unless a package asks).
bool mechImportGpuEnabled() {
    if (mc2::vfs::matchDataActive()) return true;
    static const bool v = mc2::gate::get<"MC2_MECH_IMPORT_GPU">() ||
        (importedMechPackageMounted() && mc2::gate::state<"MC2_MECH_IMPORT_GPU">() != mc2::gate::Tri::Off);
    return v;
}
// GPU palette clip-side axis case. Default 2 (== mechToMC2Pos, the VBO axis): with
// the actor shapeToWorld_root composed by the batcher, axis 2 stands the mech upright
// (user-confirmed in-engine). Tunable for other rigs.
int mechImportGpuAxis() {
    static int v = 2;
    return v;
}
// World-up (Stuff.z, the shader's up after its (-x,z,y) swap) lift applied to the
// imported GPU palette so the mech's feet sit on the terrain. Imported GLBs are
// pelvis-origin (not foot-origin like stock ASE), so placement grounds the pelvis
// and the feet sink; this lifts by the model's below-origin foot drop. Override/dial
// with MC2_MECH_IMPORT_GPU_LIFT (world units); 0 (default) uses the auto value.
float mechImportGpuLiftOverride(bool* hasOverride) {
    static const bool has = mc2::gate::isSet<"MC2_MECH_IMPORT_GPU_LIFT">();
    static const float v = mc2::gate::get<"MC2_MECH_IMPORT_GPU_LIFT">();
    if (hasOverride) *hasOverride = has;
    return v;
}
// Which world translation component the lift adds to (0=Stuff.x, 1=Stuff.y, 2=Stuff.z).
// Default 1 (Stuff.y) — tuning which axis is world-up for the placed imported mech.
int mechImportGpuLiftAxis() {
    static int v = 1;
    return v;
}

// Apply one of the four even-parity axis cases (mirrors the anon axisMap()).
inline void applyAxisCase(int c, const aiVector3D& v, float& X, float& Y, float& Z) {
    switch (c) {
        case 0: X=-v.x; Y=-v.y; Z= v.z; break;
        case 1: X=-v.x; Y= v.z; Z= v.y; break;   // Z-up (glTF Y -> Stuff Z)
        default:
        case 2: X=-v.x; Y= v.y; Z=-v.z; break;   // Y-up (== mechToMC2Pos, the VBO)
        case 3: X=-v.x; Y=-v.z; Z=-v.y; break;
    }
}
// Affine A for an axis case, with groundDy applied along the mapped up-axis
// (= A·(0,1,0)). Row-major aiMatrix4x4; A·p == axis-mapped point + ground.
aiMatrix4x4 buildAffineAxis(int c, float groundDy) {
    float x1,y1,z1, x2,y2,z2, x3,y3,z3, gx,gy,gz;
    applyAxisCase(c, aiVector3D(1,0,0), x1,y1,z1);
    applyAxisCase(c, aiVector3D(0,1,0), x2,y2,z2);
    applyAxisCase(c, aiVector3D(0,0,1), x3,y3,z3);
    applyAxisCase(c, aiVector3D(0,1,0), gx,gy,gz);   // up direction
    aiMatrix4x4 A;
    A.a1=x1; A.a2=x2; A.a3=x3; A.a4=groundDy*gx;
    A.b1=y1; A.b2=y2; A.b3=y3; A.b4=groundDy*gy;
    A.c1=z1; A.c2=z2; A.c3=z3; A.c4=groundDy*gz;
    A.d1=0;  A.d2=0;  A.d3=0;  A.d4=1;
    return A;
}
inline aiMatrix4x4 rowMajorToAi(const float* m) {
    aiMatrix4x4 r;
    r.a1=m[0];  r.a2=m[1];  r.a3=m[2];  r.a4=m[3];
    r.b1=m[4];  r.b2=m[5];  r.b3=m[6];  r.b4=m[7];
    r.c1=m[8];  r.c2=m[9];  r.c3=m[10]; r.c4=m[11];
    r.d1=m[12]; r.d2=m[13]; r.d3=m[14]; r.d4=m[15];
    return r;
}
inline void aiToRowMajor(const aiMatrix4x4& M, float* out16) {
    out16[0]=M.a1; out16[1]=M.a2; out16[2]=M.a3; out16[3]=M.a4;
    out16[4]=M.b1; out16[5]=M.b2; out16[6]=M.b3; out16[7]=M.b4;
    out16[8]=M.c1; out16[9]=M.c2; out16[10]=M.c3; out16[11]=M.c4;
    out16[12]=M.d1; out16[13]=M.d2; out16[14]=M.d3; out16[15]=M.d4;
}

// The bones between the loop as made and the solved pose (mc2clip::kLoopFade).
void mixBones(std::vector<mc2skel::GpuBone>& to, const std::vector<mc2skel::GpuBone>& from, float weight) {
    for (size_t i = 0; i < std::min(to.size(), from.size()); ++i) {
        aiVector3D sa, pa, sb, pb;
        aiQuaternion qa, qb, q;
        rowMajorToAi(from[i].m).Decompose(sa, qa, pa);
        rowMajorToAi(to[i].m).Decompose(sb, qb, pb);
        aiQuaternion::Interpolate(q, qa, qb, weight);
        aiToRowMajor(aiMatrix4x4(sa + (sb - sa) * weight, q.Normalize(), pa + (pb - pa) * weight), to[i].m);
    }
}

// Clip loop length in seconds, or nullopt if the scene has no such clip.
std::optional<float> clipDurationSec(const aiScene* scene, std::string_view clip) {
    for (unsigned a = 0; a < scene->mNumAnimations; ++a) {
        const aiAnimation* an = scene->mAnimations[a];
        if (clip == an->mName.C_Str()) {
            double tps = an->mTicksPerSecond != 0.0 ? an->mTicksPerSecond : 1000.0;
            return static_cast<float>((an->mDuration / tps));
        }
    }
    return std::nullopt;
}

// PRECOOK-03 S4c-1: an entry's clip table (names, count, loop lengths) is read from its owned Rig when it has one, else from the scene.
// Bit-identical: the Rig keeps the scene's clips in scene order with the same names, and mc2::skin::clipDurationSec(Rig) equals the scene
// formula above bit for bit (S4a, tests/unit/test_skin_rig.cpp). After S4c no caller reads e.scene for clips; the scene fallback goes then.
std::optional<float> entryClipDurationSec(const ImportedAnimEntry& e, std::string_view clip) {
    return e.rig ? mc2::skin::clipDurationSec(*e.rig, clip) : clipDurationSec(e.scene, clip);
}
unsigned entryClipCount(const ImportedAnimEntry& e) {
    return e.rig ? static_cast<unsigned>(e.rig->clips.size()) : e.scene->mNumAnimations;
}
std::string_view entryClipName(const ImportedAnimEntry& e, unsigned i) {
    return e.rig ? std::string_view(e.rig->clips[i].name) : std::string_view(e.scene->mAnimations[i]->mName.C_Str());
}

mc2skel::Carrier entryCarryingBones(const ImportedAnimEntry& e, std::string_view name) {
    if (e.rigPlan) return mc2::skin::carryingBones(*e.rigPlan, name);
    return mc2skel::carryingBones(*e.plan, name);
}

bool evaluateEntryClip(const ImportedAnimEntry& e, std::string_view clip, float frame,
                       std::vector<mc2skel::GpuBone>& out, double* time = nullptr, double* duration = nullptr) {
    if (e.rigPlan) return mc2::skin::EvaluateRigClipGpuBones(*e.rigPlan, clip, frame, out, time, duration);
    return mc2skel::EvaluateClipGpuBones(*e.plan, clip, frame, out, time, duration);
}

void beginEntryFade(const ImportedAnimEntry& e, mc2::sim::ImportedAnimState& state) {
    if (e.rigPlan) mc2::skin::BeginActorClipFade(*e.rigPlan, state);
    else mc2skel::BeginActorClipFade(*e.plan, state);
}

bool evaluateEntryActorClip(const ImportedAnimEntry& e, mc2::sim::ImportedAnimState& state,
                            std::vector<mc2skel::GpuBone>& out, const mc2skel::LocalRotation* extra) {
    if (e.rigPlan) return mc2::skin::EvaluateActorClipGpuBones(*e.rigPlan, state, out, extra);
    return mc2skel::EvaluateActorClipGpuBones(*e.plan, state, out, extra);
}

using DrawLocals = std::vector<std::array<float, 16>>;
bool sampleCycle(const ImportedAnimEntry& e, mc2clip::Gait g, float phase, mc2skel::LocalRotation twist,
                 std::vector<mc2skel::GpuBone>& out, DrawLocals* save = nullptr, const DrawLocals* from = nullptr) {
    twist.cycleMotion = true;
    const auto a = g.a.frame(phase), b = g.b.frame(phase);
    if (e.rigPlan) return mc2::skin::EvaluateRigClipBlendGpuBones(*e.rigPlan, g.a.name, a, g.b.name, b,
        g.weight, out, &twist, from, save);
    return mc2skel::EvaluateClipBlendGpuBones(*e.plan, g.a.name, a, g.b.name, b, g.weight, out, &twist, from, save);
}

void measureCycles(ImportedAnimEntry& e) {
    const int l = entryCarryingBones(e, "j_LFoot").bone, r = entryCarryingBones(e, "j_RFoot").bone;
    for (unsigned i = 0; i < entryClipCount(e); ++i) {
        const auto name = entryClipName(e, i);
        if (e.cycles.contains(name)) continue;
        if (name != "atlas_moveCoreWalkFwd" && name != "atlas_moveCoreRunFwd" && name != "atlas_moveCoreSprintFwd" &&
            name != "atlas_moveCoreWalkBwd") continue;
        const float t = entryClipDurationSec(e, name).value_or(0);
        if (!(t > 0 && std::isfinite(t))) continue;
        // The clip's own speed: the pack's ownSpeeds, else the standing foot of the pose as played (pelvis included), else the
        // import's measure on the rotations alone (strideSpeed); never the travel curve.
        const std::string key(name);
        const float stored = e.strideSpeed.contains(key) ? e.strideSpeed.at(key) : 0.0f;
        mc2clip::Cycle c{name, t, e.ownSpeed.contains(key) ? e.ownSpeed.at(key) * e.scale : stored};
        const int n = l < 0 || r < 0 ? 0 : static_cast<int>(std::clamp(std::ceil(t * 30), 8.0f, 600.0f));
        const int hip = e.grounding.legs[0].thigh;
        std::vector<glm::vec3> feet[2];
        std::vector<mc2skel::GpuBone> bones, plain;
        glm::vec3 low(1e30f), high(-1e30f);   // the travel the clip's pelvis track gives the hip
        float best = -1e30f, left = 0;
        const auto at = [](const std::vector<mc2skel::GpuBone>& from, int b) {
            const auto& m = from[static_cast<size_t>(b)].m;
            return glm::vec3(m[3], m[7], m[11]);
        };
        for (int f = 0; f < n; ++f) {
            const float phase = float(f) / n;
            if (!sampleCycle(e, {c, c}, phase, {}, bones) || bones.size() <= static_cast<size_t>(std::max({l, r, hip}))) break;
            feet[0].push_back(at(bones, l));
            feet[1].push_back(at(bones, r));
            const float split = feet[0].back().z - feet[1].back().z;
            if (split > best) { best = split; left = phase; }
            if (hip < 0 || !evaluateEntryClip(e, name, phase * t * 30, plain)) continue;
            low = glm::min(low, at(bones, hip) - at(plain, hip));
            high = glm::max(high, at(bones, hip) - at(plain, hip));
        }
        if (n > 0 && feet[0].size() == static_cast<size_t>(n)) {
            c.left = left;
            c.bare = hip >= 0 && glm::length(high - low) * e.scale < 0.02f;   // half a centimetre: numeric noise, not a track
            if (!e.ownSpeed.contains(key) && (!c.bare || !(stored > 0.5f))) {
                auto stride = mc2clip::measureStride(feet, t);
                stride.planted *= static_cast<float>(n) / (t * 30.0f);
                if (stride.speed() * e.scale > 0.5f) c.speed = stride.speed() * e.scale;
            }
        }
        if (c.speed > 0.5f) e.cycles[name] = c;
    }
}

// The loop the draw plays this tick, or none (idle, turn on the spot, event clips: the solved path draws those).
// gesture: the sim's gait; event: the clip a hit, fall, death or jump cuts to this tick (empty: none): the loop stands still
// and fades no longer than that cut's own fade.
void advanceVisual(const ImportedAnimEntry& e, ActorAnimState& s, int gesture, float dt, std::string_view event = {}) {
    mc2clip::Gait g;
    if (event.empty() && s.locomotion && s.groundSpeed > 1.0f) {
        std::array<mc2clip::Cycle, 3> store;
        size_t count = 0;
        const auto add = [&](std::string_view n) { if (const auto c = e.cycles.find(n); c != e.cycles.end()) store[count++] = c->second; };
        if (gesture == mc2clip::kGestureReverse) {
            add("atlas_moveCoreWalkBwd");
            // A walk backward far slower than the unit glides: the forward loops run back instead, where the pack has one.
            const float most = s.visual.gait.a.back ? 1.4f : mc2clip::kOwnRateMax;
            if (!count || s.groundSpeed > most * store[0].speed) {
                const size_t slow = count;
                add("atlas_moveCoreWalkFwd");
                add("atlas_moveCoreRunFwd");
                if (count > slow) {
                    std::shift_left(store.begin(), store.begin() + count, slow);
                    count -= slow;
                    for (size_t i = 0; i < count; ++i) store[i].back = true;
                }
            }
        } else if (gesture == mc2clip::kGestureWalk || gesture == mc2clip::kGestureRun) {
            // A run never plays the walk clip unless the pack has nothing faster.
            if (gesture == mc2clip::kGestureWalk) add("atlas_moveCoreWalkFwd");
            add("atlas_moveCoreRunFwd");
            add("atlas_moveCoreSprintFwd");
            if (!count) add("atlas_moveCoreWalkFwd");
        }
        const std::span<const mc2clip::Cycle> clips(store.data(), count);
        int current = -1;
        for (int i = 0; i < static_cast<int>(clips.size()); ++i) if (clips[i].same(s.visual.gait.a)) current = i;
        g = mc2clip::fitGait(clips, mc2clip::nearestOwnClip(clips, s.groundSpeed, current), s.groundSpeed);
    }
    if (std::abs(g.slip) > .03f && std::abs(s.visual.gait.slip) <= .03f && mc2_diag::tagRequested("MECH_STRIDE"))
        mc2::fmt::print_err("[GAIT] {} {} speed {:.1f} beyond the clip's own rate range, slide {:.1f}%\n", e.sourcePath,
            g.a.name, s.groundSpeed, 100 * g.slip);
    // The loop takes over at the phase the solved pose is in, so the same foot stays in front.
    if (s.visual.gait.a.name.empty() && !g.a.name.empty() && s.durationSec > 0)
        if (const auto c = e.cycles.find(s.activeClip); c != e.cycles.end()) {
            s.visual.start = s.clipTimeSec / s.durationSec - c->second.left;
            s.visual.step = 0;
        }
    if (event.empty()) s.visual.tick(g, dt, mc2clip::kLoopFade, s.groundSpeed > 1.0f);
    else s.visual.tick({}, dt, mc2clip::fadeDuration(s.activeClip, event), false);
}

// The outgoing loop as it was drawn when it was cut: `old` at `phase` and, under it, the gait it was cut from (frozen), at
// their shares without the solved pose's. `save` gets the local pose for a blend over it.
bool sampleOutgoing(const ImportedAnimEntry& e, const mc2clip::DrawClock& v, float phase, const mc2skel::LocalRotation& twist,
                    std::vector<mc2skel::GpuBone>& out, DrawLocals* save) {
    if (!(v.underShare > 0)) return sampleCycle(e, v.old, phase, twist, out, save);
    const float top = 1 - v.underShare - v.underSolved, all = top + v.underShare;
    thread_local DrawLocals below;
    const mc2clip::Gait& g = v.old;
    if (!sampleCycle(e, v.under, v.underPhase, twist, out, &below)) return false;
    const float share = top / all;   // the old gait over the one it was cut from
    if (g.a.name == g.b.name) return sampleCycle(e, {g.a, g.a, share}, phase, twist, out, save, &below);
    thread_local DrawLocals part;
    const float second = g.weight * share, first = second < 1 ? 1 - (1 - share) / (1 - second) : 0;
    return sampleCycle(e, {g.a, g.a, first}, phase, {}, out, &part, &below) &&
           sampleCycle(e, {g.b, g.b, second}, phase, twist, out, save, &part);
}

bool drawCycle(const ImportedAnimEntry& e, ActorAnimState& s, mc2skel::LocalRotation twist) {
    const auto& v = s.visual;
    if (v.gait.a.name.empty()) return false;
    auto now = v.gait;
    now.weight = std::lerp(v.lastWeight, now.weight, s.presentAlpha);
    float p = v.phase(s.presentAlpha), q = v.oldPhase;
    const float fade = v.gaitShare(s.presentAlpha);   // the solved pose a cut kept is mixed in by poseLoop
    if (fade >= 1) return sampleCycle(e, now, p, twist, s.lastGlobals);
    // Both sides can be a mix of two clips: the old mix, then each new clip over it, with the shares of a blend of two mixes.
    thread_local DrawLocals locals, part;
    if (!sampleOutgoing(e, v, q, {}, s.lastGlobals, &locals)) return false;
    if (now.a.name == now.b.name) return sampleCycle(e, {now.a, now.a, fade}, p, twist, s.lastGlobals, nullptr, &locals);
    const float second = now.weight * fade, first = second < 1 ? 1 - (1 - fade) / (1 - second) : 0;
    return sampleCycle(e, {now.a, now.a, first}, p, {}, s.lastGlobals, &part, &locals) &&
           sampleCycle(e, {now.b, now.b, second}, p, twist, s.lastGlobals, nullptr, &part);
}

// ---- the clean target and the finished pose as joints to the parent (mc2carry) ------------------------------------------------
mc2skel::NodeTree entryTree(const ImportedAnimEntry& e) {
    if (e.rigPlan) return {&e.rigPlan->parent, &e.rigPlan->boneNode, e.rigPlan->anchorX, e.rigPlan->anchorZ};
    return mc2skel::DescribeTree(*e.plan);
}
std::uint32_t skeletonOf(const ImportedAnimEntry& e) {
    return static_cast<std::uint32_t>(std::hash<std::string>{}(e.sourcePath)) | 1u;
}
mc2carry::Joint jointOf(const aiMatrix4x4& local) {
    aiVector3D s, t;
    aiQuaternion q;
    local.Decompose(s, q, t);
    mc2carry::Joint j;
    j.t = {t.x, t.y, t.z};
    j.r = glm::quat(q.w, q.x, q.y, q.z);
    j.s = {s.x, s.y, s.z};
    return j;
}
aiMatrix4x4 localOf(const mc2carry::Joint& j) {
    return aiMatrix4x4(aiVector3D(j.s.x, j.s.y, j.s.z), aiQuaternion(j.r.w, j.r.x, j.r.y, j.r.z), aiVector3D(j.t.x, j.t.y, j.t.z));
}
aiMatrix4x4 twistMatrix(const mc2skel::LocalRotation& twist) {
    return aiMatrix4x4(aiQuaternion(aiVector3D(twist.axis[0], twist.axis[1], twist.axis[2]), twist.degrees * 0.01745329252f).GetMatrix());
}

// The pose the actor is heading for, without any fade: the loop pair at its weight (the phase and the cycle translation the
// draw uses), else the active clip alone at its clip time (the caller has applied the travel-curve time already). The local
// sampling is the plans' own (the locals they save for a fade), not a second copy.
bool sampleTarget(const ImportedAnimEntry& e, const ActorAnimState& s, mc2carry::Pose& out) {
    thread_local DrawLocals locals;
    thread_local std::vector<mc2skel::GpuBone> bones;
    const auto& v = s.visual;
    bool ok;
    if (!v.gait.a.name.empty()) {
        auto now = v.gait;
        now.weight = std::lerp(v.lastWeight, now.weight, s.presentAlpha);
        ok = sampleCycle(e, now, v.phase(s.presentAlpha), {}, bones, &locals);
    } else {
        const float frame = s.clipTimeSec * 30;
        ok = e.rigPlan ? mc2::skin::EvaluateRigClipBlendGpuBones(*e.rigPlan, s.activeClip, frame, s.activeClip, frame, 0, bones, nullptr, nullptr, &locals)
                       : mc2skel::EvaluateClipBlendGpuBones(*e.plan, s.activeClip, frame, s.activeClip, frame, 0, bones, nullptr, nullptr, &locals);
    }
    if (!ok) return false;
    out.skeleton = skeletonOf(e);
    out.joints.resize(locals.size());
    for (size_t i = 0; i < locals.size(); ++i) out.joints[i] = jointOf(rowMajorToAi(locals[i].data()));
    return true;
}

// Joints over the FULL node tree to the bone output: the torso twist once, then the emitted bones with the root centred. Nodes
// that are no bones still carry their parents' motion.
bool composePose(const ImportedAnimEntry& e, const mc2carry::Pose& pose, const mc2skel::LocalRotation& twist,
                 std::vector<mc2skel::GpuBone>& globals) {
    const auto tree = entryTree(e);
    const auto& parent = *tree.parent;
    const auto& boneNode = *tree.boneNode;
    if (pose.joints.size() != parent.size()) return false;
    thread_local std::vector<aiMatrix4x4> g;
    g.resize(parent.size());
    for (size_t i = 0; i < parent.size(); ++i) {
        aiMatrix4x4 local = localOf(pose.joints[i]);
        if (twist.node == static_cast<int>(i) && twist.degrees != 0.0f) local = local * twistMatrix(twist);
        g[i] = parent[i] >= 0 ? g[parent[i]] * local : local;
    }
    globals.assign(boneNode.size(), mc2skel::GpuBone{});
    for (size_t b = 0; b < boneNode.size(); ++b) {
        aiMatrix4x4 m = boneNode[b] >= 0 ? g[boneNode[b]] : aiMatrix4x4();
        if (boneNode[b] >= 0) { m.a4 -= tree.anchorX; m.c4 -= tree.anchorZ; }
        aiToRowMajor(m, globals[b].m);
    }
    return true;
}

// How far two bone matrices are apart: turn in degrees (from the normalised axes), move in units, scale (the axis lengths).
struct BoneMiss { double degrees = 0, units = 0, scale = 0; };
BoneMiss boneMiss(const float* a, const float* b) {
    BoneMiss miss;
    aiMatrix3x3 ra, rb;
    for (int c = 0; c < 3; ++c) {
        const aiVector3D va(a[c], a[4 + c], a[8 + c]), vb(b[c], b[4 + c], b[8 + c]);
        const float la = va.Length(), lb = vb.Length();
        miss.scale = std::max(miss.scale, static_cast<double>(std::abs(la - lb)));
        const aiVector3D na = la > 1e-8f ? va / la : aiVector3D(c == 0, c == 1, c == 2), nb = lb > 1e-8f ? vb / lb : aiVector3D(c == 0, c == 1, c == 2);
        ra[0][c] = na.x; ra[1][c] = na.y; ra[2][c] = na.z;
        rb[0][c] = nb.x; rb[1][c] = nb.y; rb[2][c] = nb.z;
    }
    for (int r = 0; r < 3; ++r) miss.units = std::max(miss.units, static_cast<double>(std::abs(a[4 * r + 3] - b[4 * r + 3])));
    aiQuaternion qa(ra), qb(rb);
    qa.Normalize(); qb.Normalize();
    const aiQuaternion d = aiQuaternion(qa.w, -qa.x, -qa.y, -qa.z) * qb;   // the turn from a to b; atan2 keeps small turns exact
    miss.degrees = 2.0 * std::atan2(std::sqrt(static_cast<double>(d.x * d.x + d.y * d.y + d.z * d.z)), std::abs(static_cast<double>(d.w))) * 57.29577951308232;
    return miss;
}

struct FinishedPose {
    mc2carry::Pose joints;
    BoneMiss miss;
    bool carryable = false;
};
// The drawn bones as joints to the parent over the same node tree, the torso twist taken out again. A node with no bone keeps
// the target's joint. The drawn matrices are the truth: the joints are composed again and must land on them, else the pose is
// not carryable (a blended bone under an uneven scale holds a shear that t, r, s cannot).
bool finishPose(const ImportedAnimEntry& e, const std::vector<mc2skel::GpuBone>& drawn, const mc2skel::LocalRotation& twist,
                const mc2carry::Pose& target, FinishedPose& out) {
    const auto tree = entryTree(e);
    const auto& parent = *tree.parent;
    const auto& boneNode = *tree.boneNode;
    if (target.joints.size() != parent.size() || drawn.size() != boneNode.size()) return false;
    thread_local std::vector<int> boneAt;
    thread_local std::vector<aiMatrix4x4> g;
    boneAt.assign(parent.size(), -1);
    g.resize(parent.size());
    for (size_t b = boneNode.size(); b-- > 0;) if (boneNode[b] >= 0) boneAt[boneNode[b]] = static_cast<int>(b);
    out.joints.skeleton = target.skeleton;
    out.joints.joints.resize(parent.size());
    const aiMatrix4x4 turn = twistMatrix(twist);
    aiMatrix4x4 turnBack = turn;
    turnBack.Inverse();
    for (size_t i = 0; i < parent.size(); ++i) {
        const aiMatrix4x4 above = parent[i] >= 0 ? g[parent[i]] : aiMatrix4x4();
        const bool twisted = twist.node == static_cast<int>(i) && twist.degrees != 0.0f;
        aiMatrix4x4 local;
        if (boneAt[i] >= 0) {
            aiMatrix4x4 m = rowMajorToAi(drawn[static_cast<size_t>(boneAt[i])].m);
            m.a4 += tree.anchorX; m.c4 += tree.anchorZ;
            g[i] = m;
            aiMatrix4x4 inverse = above;
            inverse.Inverse();
            local = inverse * m;
            if (twisted) local = local * turnBack;
        } else {
            local = localOf(target.joints[i]);
            g[i] = above * (twisted ? local * turn : local);
        }
        out.joints.joints[i] = jointOf(local);
    }
    thread_local std::vector<mc2skel::GpuBone> again;
    if (!composePose(e, out.joints, twist, again)) return false;
    out.miss = {};
    for (size_t b = 0; b < boneNode.size(); ++b) {
        if (boneNode[b] < 0) continue;
        const BoneMiss m = boneMiss(drawn[b].m, again[b].m);
        out.miss.degrees = std::max(out.miss.degrees, m.degrees);
        out.miss.units = std::max(out.miss.units, m.units);
        out.miss.scale = std::max(out.miss.scale, m.scale);
    }
    out.carryable = out.miss.degrees <= 0.01 && out.miss.units <= 0.01 && out.miss.scale <= 0.01;
    return true;
}

// What the last picture of an actor showed. It decides nothing yet.
mc2clip::DrawKey drawKeyOf(const ImportedAnimEntry& e, const ActorAnimState& s) {
    mc2clip::DrawKey key;
    key.cut = s.cut;
    const auto& gait = s.visual.gait;
    if (!gait.a.name.empty()) { key.a = gait.a.name; key.b = gait.b.name; key.backward = gait.a.back; }
    else { key.a = s.activeClip; key.b = s.previousClip; }
    key.locomotion = s.locomotion;
    key.role = mc2clip::groundingRole(e.groundingRoles, s.activeClip);
    return key;
}

// The drawn actor takes over the simulation's state and keeps what only a drawn actor has: its hold and the last draw key.
void takeSimState(ActorAnimState& draw, const ActorAnimState& sim) {
    auto hold = std::move(draw.hold);
    auto key = std::move(draw.drawKey);
    draw = sim;
    draw.hold = std::move(hold);
    draw.drawKey = std::move(key);
}

// Every locomotion clip's travel curve and plant track for a registered mech. One function so the offline drift harness
// measures exactly what the game builds. Installed MW5 and BT2018 packs carry no distanceCurves (the pack tool's curve
// postdates the MW5 install; BT never had one): a locomotion clip's travel is derived from its feet (+Z forward), so its
// phase follows the ground. Every clip gets a plant track: the world lock holds a planted foot from the body's own
// travel, so it does not depend on a clip's contacts measuring clean. The contact table only picks the clips whose
// clock is refined from their grounded feet. The knees' hinges come from the most bent pose of all planted clips, so
// every pose is gathered before any track solves.
void buildImportedPlants(ImportedAnimEntry& e, std::string_view path) {
    const int feet[2] = {entryCarryingBones(e, "j_LFoot").bone, entryCarryingBones(e, "j_RFoot").bone};
    auto matrix = [](const mc2skel::GpuBone& bone) {
        glm::mat4 m;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) m[c][r] = bone.m[r * 4 + c];
        return m;
    };
    for (unsigned a = 0; a < entryClipCount(e) && feet[0] >= 0 && feet[1] >= 0; ++a) {
        const std::string clip(entryClipName(e, a));
        if (e.distanceCurves.contains(clip) || (!clip.starts_with("atlas_moveCoreWalk") &&
            !clip.starts_with("atlas_moveCoreRun") && !clip.starts_with("atlas_moveCoreSprint"))) continue;
        const auto duration = entryClipDurationSec(e, clip);
        if (!duration || !(*duration > 0)) continue;
        const int frames = std::max(1, static_cast<int>(std::ceil(*duration * 30.0f)));
        std::vector<std::array<glm::vec3, 2>> track(frames + 1);
        std::vector<mc2skel::GpuBone> bones;
        for (int f = 0; f <= frames; ++f) {
            if (!evaluateEntryClip(e, clip, f * *duration * 30.0f / frames, bones) ||
                static_cast<size_t>(feet[1]) >= bones.size() || static_cast<size_t>(feet[0]) >= bones.size()) {
                track.clear();
                break;
            }
            for (int k = 0; k < 2; ++k)
                track[f][k] = glm::vec3(bones[feet[k]].m[3], bones[feet[k]].m[7], bones[feet[k]].m[11]);
        }
        if (track.empty()) continue;
        auto curve = mc2clip::footTravelCurve(track, *duration, clip == "atlas_moveCoreWalkBwd");
        if (curve.valid()) e.distanceCurves[clip] = std::move(curve);
    }
    std::vector<std::pair<std::string, std::vector<std::vector<glm::mat4>>>> clipPoses;
    for (auto& [clip, curve] : e.distanceCurves) {
        e.clipHold[clip] = curve.holdFraction();
        std::vector<std::vector<glm::mat4>> poses;
        for (size_t f = 0; f < curve.distance.size(); ++f) {
            std::vector<mc2skel::GpuBone> bones;
            evaluateEntryClip(e, clip,
                static_cast<float>(f) * curve.duration * 30 / static_cast<float>(curve.distance.size() - 1), bones);
            std::vector<glm::mat4> pose;
            for (const auto& bone : bones) pose.push_back(matrix(bone));
            poses.push_back(std::move(pose));
        }
        mc2ground::learnHinges(e.grounding, poses);
        clipPoses.emplace_back(clip, std::move(poses));
    }
    for (const auto& [clip, poses] : clipPoses)
        e.plants[clip] = mc2ground::buildPlants(e.grounding, poses, e.distanceCurves[clip].distance,
            clip == "atlas_moveCoreWalkBwd", mc2ground::contactCurveAllowed(path, clip));
}

// 1C/P9: per-frame clip choice lives in mclib/mech_clip_state.h (mc2clip::select): gesture
// state + measured speed -> clip, one-shot vs loop, stride-matched locomotion.

// Lift that puts the lowest point of the posed mech on the ground (model space, up = y). With `low`, also reports up to
// maxLow of the lowest bone points, lowest and mutually at least kSpread apart first (model space): the footprint a
// fallen pose rests on. *written receives how many.
float groundLift(const ImportedAnimEntry& e, const std::vector<mc2skel::GpuBone>& globals,
                 aiVector3D* low = nullptr, int maxLow = 0, int* written = nullptr) {
    constexpr float kSpread = 3.0f;
    float lowestY = 1e30f;
    int count = 0;
    const size_t n = std::min({globals.size(), e.invMWrest.size(), e.boneSupport.size()});
    for (size_t i = 0; i < n; ++i) {
        if (e.boneSupport[i].empty()) continue;
        const aiMatrix4x4 D = (e.AS1 * rowMajorToAi(globals[i].m)) * e.invMWrest[i];
        aiVector3D point;
        float y = 1e30f;
        for (const aiVector3D& v : e.boneSupport[i]) {
            const aiVector3D p = D * v;
            point = p.y < y ? p : point;
            y = point.y;
        }
        lowestY = std::min(lowestY, y);
        if (!low || maxLow <= 0) continue;
        int same = -1;
        for (int k = 0; k < count; ++k)
            if ((low[k] - point).SquareLength() < kSpread * kSpread) { same = k; break; }
        if (same >= 0) { low[same] = point.y < low[same].y ? point : low[same]; }
        else if (count < maxLow || point.y < low[count - 1].y) low[count < maxLow ? count++ : count - 1] = point;
        for (int k = 1; k < count; ++k) {   // lowest first
            const aiVector3D p = low[k];
            int j = k;
            for (; j > 0 && low[j - 1].y > p.y; --j) low[j] = low[j - 1];
            low[j] = p;
        }
    }
    if (written) *written = count;
    return lowestY < 1e29f ? -lowestY : 0.0f;
}

// P9: planted-foot speed of each locomotion clip, measured once at import. A clip plays in
// place, so while a foot is planted it slides backwards under the root at exactly the ground
// speed the clip was authored for. Measure in source Y-up space, then apply the import
// scale to obtain world units/s (before the Z-up GPU axis conversion).
void measureClipStrides(ImportedAnimEntry& e) {
    static const char* const kClips[] = {
        "atlas_moveCoreWalkFwd", "atlas_moveCoreRunFwd", "atlas_moveCoreSprintFwd", "atlas_moveCoreWalkBwd",
        "atlas_moveCoreWalkLimpFwdLeft", "atlas_moveCoreWalkLimpFwdRight" };
    // The feet are rig NODES: an installed MW5 pack animates j_LFoot but skins a coincident child (Foot0_Left_DM0).
    const int feet[2] = {entryCarryingBones(e, "j_LFoot").bone, entryCarryingBones(e, "j_RFoot").bone};
    if (feet[0] < 0 || feet[1] < 0) return;
    for (const char* clip : kClips) {
        // MW5 packs carry offline stance measurements in source glTF units/s.
        if (e.strideSpeed.contains(clip)) {
            e.strideSpeed[clip] *= e.scale;
            continue;
        }
        auto dur = entryClipDurationSec(e, clip);
        if (!dur || *dur < 0.1f) continue;
        const int frames = static_cast<int>(*dur * 30.0f);
        std::vector<aiVector3D> pos[2];
        std::vector<mc2skel::GpuBone> g;
        for (int f = 0; f <= frames; ++f) {
            double tt = 0, dd = 0;
            if (!evaluateEntryClip(e, clip, static_cast<float>(f), g, &tt, &dd)) break;
            for (int k = 0; k < 2; ++k) {
                const aiMatrix4x4 M = rowMajorToAi(g[feet[k]].m);
                pos[k].push_back(aiVector3D(M.a4, M.b4, M.c4));
            }
        }
        const auto stride = mc2clip::measureStride(pos, *dur);
        if (stride.speed() * e.scale > 0.5f) {
            e.strideSpeed[clip] = stride.speed() * e.scale;
            mc2::fmt::print_err("[MECH_IMPORT] stride '{}' planted={:.4f} estimate={:.4f} local u/s selected={:.2f} u/s (cycle {:.2f}s)\n",
                clip, stride.planted, stride.estimate, e.strideSpeed[clip], *dur);
        }
    }
}

// True when the mech's <stem>.package.json declares "atlasStack" (stacked base + weapons atlas).
bool PackageDeclaresAtlasStack(mc2::czstring glbPath, float& chassisHeight) {
    if (!glbPath) return false;
    std::string p(glbPath);
    const size_t dot = p.rfind(".glb");
    const std::string side = (dot != std::string::npos ? p.substr(0, dot) : p) + ".package.json";
    File source;
    if (source.open(side.c_str()) != NO_ERR) return false;
    std::string buf(source.fileSize(), '\0');
    if (source.read(reinterpret_cast<MemoryPtr>(buf.data()), static_cast<long>(buf.size())) != static_cast<long>(buf.size())) return false;
    const size_t key = buf.find("\"chassisId\"");
    const size_t colon = key == std::string::npos ? key : buf.find(':', key);
    const size_t first = colon == std::string::npos ? colon : buf.find('"', colon + 1);
    const size_t last = first == std::string::npos ? first : buf.find('"', first + 1);
    if (last != std::string::npos)
        chassisHeight = mc2mechscale::targetHeight(std::string_view(buf).substr(first + 1, last - first - 1));
    return buf.find("\"atlasStack\"") != std::string::npos;
}

// BT2018-MECH-NODE-MANIFEST-1A: load the per-mech package's "nodes" map
// (MC2 semantic name -> source joint) from the GLB's sidecar
// <stem>.package.json. Minimal flat-map scan (no JSON dependency; the generator
// controls the format). Leaves the map empty (→ legacy node lookup) if absent.
void LoadMechPackage(mc2::czstring glbPath, std::map<std::string, std::string>& out,
                     std::string& aoOut, std::string& normalOut, std::string& ormOut,
                     std::map<std::string, aiVector3D>* socketOut = nullptr,
                     std::string* showcaseOut = nullptr,
                     std::map<std::string, std::string>* groundingOut = nullptr,
                     std::map<std::string, float>* strideOut = nullptr,
                     std::map<std::string, mc2clip::DistanceCurve>* distanceOut = nullptr,
                     std::map<std::string, float>* ownOut = nullptr) {
    if (!glbPath) return;
    std::string p(glbPath);
    size_t dot = p.rfind(".glb");
    std::string side = (dot != std::string::npos ? p.substr(0, dot) : p) + ".package.json";
    File source;
    if (source.open(side.c_str()) != NO_ERR) return;
    std::string buf(source.fileSize(), '\0');
    if (source.read(reinterpret_cast<MemoryPtr>(buf.data()), static_cast<long>(buf.size())) != static_cast<long>(buf.size())) return;
    if (showcaseOut) {
        const size_t clips = buf.find("\"clips\"");
        const size_t start = clips == std::string::npos ? clips : buf.find('{', clips);
        const size_t end = start == std::string::npos ? start : buf.find('}', start);
        const size_t key = start == std::string::npos ? start : buf.find("\"showcase\"", start);
        if (key < end) {
            const size_t colon = buf.find(':', key);
            const size_t v0 = colon == std::string::npos ? colon : buf.find('"', colon + 1);
            const size_t v1 = v0 == std::string::npos ? v0 : buf.find('"', v0 + 1);
            if (v1 < end) *showcaseOut = buf.substr(v0 + 1, v1 - v0 - 1);
        }
    }
    // Both package maps contain flat string pairs.
    auto readMap = [&](std::string_view key, std::map<std::string, std::string>& values) {
    size_t b = buf.find(key);
    if (b != std::string::npos) {
        b = buf.find('{', b);
        size_t end = (b == std::string::npos) ? std::string::npos : buf.find('}', b);
        if (b != std::string::npos && end != std::string::npos) {
            size_t i = b + 1;
            while (i < end) {
                size_t k0 = buf.find('"', i); if (k0 == std::string::npos || k0 >= end) break;
                size_t k1 = buf.find('"', k0 + 1); if (k1 == std::string::npos || k1 >= end) break;
                size_t colon = buf.find(':', k1 + 1); if (colon == std::string::npos || colon >= end) break;
                size_t v0 = buf.find('"', colon + 1); if (v0 == std::string::npos || v0 >= end) break;
                size_t v1 = buf.find('"', v0 + 1); if (v1 == std::string::npos || v1 > end) break;
                values[buf.substr(k0 + 1, k1 - k0 - 1)] = buf.substr(v0 + 1, v1 - v0 - 1);
                i = v1 + 1;
            }
        }
    }
    };
    readMap("\"nodes\"", out);
    if (groundingOut) readMap("\"grounding\"", *groundingOut);
    if (distanceOut) {
        std::map<std::string, std::string> encoded;
        readMap("\"distanceCurves\"", encoded);
        for (const auto& [clip, values] : encoded) {
            mc2clip::DistanceCurve curve;
            const char* p = values.c_str();
            char* end = nullptr;
            curve.duration = strtof(p, &end);
            p = end;
            while (*p) {
                const float d = strtof(p, &end);
                if (end == p) break;
                curve.distance.push_back(d);
                p = end;
            }
            if (curve.valid()) (*distanceOut)[clip] = std::move(curve);
        }
    }
    const auto readSpeeds = [&](const char* name, std::map<std::string, float>& values) {
        const size_t key = buf.find(name);
        const size_t start = key == std::string::npos ? key : buf.find('{', key);
        const size_t end = start == std::string::npos ? start : buf.find('}', start);
        size_t i = start == std::string::npos ? start : start + 1;
        while (i < end) {
            const size_t k0 = buf.find('"', i);
            const size_t k1 = k0 == std::string::npos ? k0 : buf.find('"', k0 + 1);
            const size_t colon = k1 == std::string::npos ? k1 : buf.find(':', k1 + 1);
            if (colon >= end) break;
            float speed = 0;
            if (sscanf(buf.c_str() + colon + 1, "%f", &speed) == 1 && std::isfinite(speed) && speed > 0)
                values[buf.substr(k0 + 1, k1 - k0 - 1)] = speed;
            const size_t comma = buf.find(',', colon + 1);
            i = comma < end ? comma + 1 : end;
        }
    };
    if (strideOut) readSpeeds("\"strideSpeeds\"", *strideOut);
    if (ownOut) readSpeeds("\"ownSpeeds\"", *ownOut);
    // P10: "socketOffsets" flat map, socket -> "x y z" in the joint's local frame
    // (tools/bt2018_mechs/sockets.py). Muzzles sit on the geometry, not at joint centres.
    if (socketOut) {
        size_t so = buf.find("\"socketOffsets\"");
        size_t b2 = (so == std::string::npos) ? so : buf.find('{', so);
        size_t e2 = (b2 == std::string::npos) ? b2 : buf.find('}', b2);
        for (size_t i = (b2 == std::string::npos ? 0 : b2 + 1); b2 != std::string::npos && i < e2; ) {
            size_t k0 = buf.find('"', i); if (k0 == std::string::npos || k0 >= e2) break;
            size_t k1 = buf.find('"', k0 + 1); if (k1 == std::string::npos || k1 >= e2) break;
            size_t v0 = buf.find('"', k1 + 1); if (v0 == std::string::npos || v0 >= e2) break;
            size_t v1 = buf.find('"', v0 + 1); if (v1 == std::string::npos || v1 > e2) break;
            float x = 0, y = 0, z = 0;
            if (sscanf(buf.substr(v0 + 1, v1 - v0 - 1).c_str(), "%f %f %f", &x, &y, &z) == 3)
                (*socketOut)[buf.substr(k0 + 1, k1 - k0 - 1)] = aiVector3D(x, y, z);
            i = v1 + 1;
        }
    }
    ormOut = mech_texname::importedOrmName(buf);
    // AO-1: materials.ao.tga (runtime texture name; .ktx2 sidecar resolves it).
    size_t mat = buf.find("\"materials\"");
    if (mat != std::string::npos) {
        size_t aoKey = buf.find("\"ao\"", mat);
        if (aoKey != std::string::npos) {
            size_t tga = buf.find("\"tga\"", aoKey);
            if (tga != std::string::npos) {
                size_t colon = buf.find(':', tga);
                size_t v0 = (colon != std::string::npos) ? buf.find('"', colon + 1) : std::string::npos;
                size_t v1 = (v0 != std::string::npos) ? buf.find('"', v0 + 1) : std::string::npos;
                if (v0 != std::string::npos && v1 != std::string::npos)
                    aoOut = buf.substr(v0 + 1, v1 - v0 - 1);
            }
        }
        // NORMALS-1: materials.normal.tga (mirror the AO key; .ktx2 sidecar resolves it).
        size_t nrmKey = buf.find("\"normal\"", mat);
        if (nrmKey != std::string::npos) {
            size_t tga = buf.find("\"tga\"", nrmKey);
            if (tga != std::string::npos) {
                size_t colon = buf.find(':', tga);
                size_t v0 = (colon != std::string::npos) ? buf.find('"', colon + 1) : std::string::npos;
                size_t v1 = (v0 != std::string::npos) ? buf.find('"', v0 + 1) : std::string::npos;
                if (v0 != std::string::npos && v1 != std::string::npos)
                    normalOut = buf.substr(v0 + 1, v1 - v0 - 1);
            }
        }
    }
    mc2::fmt::print_err("[MECH_IMPORT] package '{}': {:d} nodes, ao='{}' normal='{}'\n", side.c_str(), mc2::fmt::as_size(out.size()), aoOut.c_str(), normalOut.c_str());
}

// Keep the import's own parse alive for the runtime re-bake (the GLB is parsed once; the caller
// hands over its Importer). Ownership transfers only once the entry is stored.
void RegisterImportedAnim(mc2::czstring path, TG_TypeMultiShape* out, const SkelBake& bake,
                          const std::vector<ImportPartRec>& parts, float groundDy,
                          std::unique_ptr<Assimp::Importer>& imp,
                          const std::vector<std::pair<std::string, uint64_t>>& sourceDeps) {
    TG_TypeNodePtr slot = out->GetTypeNode(0);
    if (!slot || slot->GetNodeType() != SHAPE_NODE) return;
    const aiScene* scene = imp->GetScene();
    if (!scene) return;
    ImportedAnimEntry e;
    e.imp = std::move(imp); e.scene = scene;
    std::shared_ptr<mc2::skin::Rig> rig;
    const int rigBlobMode = mc2::gate::get<"MC2_PRECOOK_RIG_BLOB">();
    if (rigBlobMode == 1 || rigBlobMode == 2) {
        mc2::skin::RigKeyInputs keyIn{aiGetVersionMajor(), aiGetVersionMinor(), aiGetVersionRevision(),
                                      mc2mechanim::kImportPostProcessFlags, sourceDeps};
        auto loaded = mc2::skin::loadRig(mc2::skin::kRigCacheDir, mc2::skin::rigCacheKey(keyIn), rigBlobMode,
                                         [&] { return mc2::skin::extractRig(*scene); });
        if (mc2_diag::tagRequested("PRECOOK_RIG"))
            mc2::fmt::print_err("[PRECOOK_RIG v1] mech={} hit={:d} equal={:d} bytes={:d} read_ms={:.2f} extract_ms={:.2f}\n", path,
                                loaded.hit ? 1 : 0, loaded.equal ? 1 : 0, mc2::fmt::as_size(loaded.bytes), loaded.readMs, loaded.extractMs);
        rig = std::make_shared<mc2::skin::Rig>(std::move(loaded.rig));
    } else {
        rig = std::make_shared<mc2::skin::Rig>(mc2::skin::extractRig(*scene));
    }
    if (rig->parts.size() == scene->mNumMeshes)
        e.rigPlan = mc2::skin::BuildRigPlan(rig, bake.names);
    if (e.rigPlan) {
        for (const auto& part : rig->parts)
            if (part.nrm.size() != part.pos.size() && mc2_diag::tagRequested("MECH_IMPORT"))
                mc2::fmt::print_err("[MECH_IMPORT] missing normals in '{}'; keeping bind vertices\n", part.meshName);
        e.rig = std::move(rig);
    } else if (mc2_diag::tagRequested("MECH_IMPORT")) {
        mc2::fmt::print_err("[MECH_IMPORT] invalid rebake rig; retaining scene rebake\n");
    }
    e.shape = static_cast<TG_TypeShape*>(slot);
    e.multi = out;
    e.names = bake.names;
    if (mc2::gate::get<"MC2_MECH_IMPORT_FORCE_POSE">()) e.rigPlan.reset();
    if (e.rigPlan) {
        e.torsoTwist = mc2::skin::ResolveTorsoTwist(*e.rigPlan);
    } else {
        e.plan = mc2skel::BuildPlan(scene, e.names);
        e.torsoTwist = mc2skel::ResolveTorsoTwist(*e.plan);
    }
    LoadMechPackage(path, e.nodeManifest, e.aoTexName, e.normalTexName, e.ormTexName, &e.socketOffsets, &e.showcaseClip, &e.groundingRoles, &e.strideSpeed, &e.distanceCurves, &e.ownSpeed);
    if (!e.showcaseClip.empty() && !entryClipDurationSec(e, e.showcaseClip)) {
        if (mc2_diag::tagRequested("MECH_IMPORT"))
            mc2::fmt::print_err("[MECH_IMPORT] unknown showcase clip '{}' in '{}'; using fallback\n", e.showcaseClip, path);
        e.showcaseClip.clear();
    }
    e.pinnedClip = bake.forcedClip;   // empty -> 1C dynamic selection
    // Initial clip: the pinned clip if any, else idle. Fall back to whatever the
    // scene's first clip is when even idle is absent, so the tick always animates.
    e.initialClip = !bake.forcedClip.empty() ? bake.forcedClip : std::string("atlas_moveCoreIdle");
    auto d = entryClipDurationSec(e, e.initialClip);
    if (!d && entryClipCount(e) > 0) {
        e.initialClip = std::string(entryClipName(e, 0));
        d = entryClipDurationSec(e, e.initialClip);
    }
    e.scale = bake.scale;
    e.sourcePath = path;
    e.simScale = bake.simScale;
    e.groundDy = groundDy;
    e.initialDuration = (d && *d > 1e-4f) ? *d : 1.0f;
    e.parts = parts;

    // BT's prefab enables GrounderIK + LimbIK. Reconstruct sole support from the
    // actual intact meshes, including articulated toes, rather than a height dial.
    auto matrix = [](const mc2skel::GpuBone& bone) {
        glm::mat4 m;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) m[c][r] = bone.m[r * 4 + c];
        return m;
    };
    e.grounding.floor = 1e30f;
    for (int side = 0; side < 2; ++side) {
        auto& leg = e.grounding.legs[side];
        const std::string prefix = side == 0 ? "j_L" : "j_R";
        // Leg roles are rig nodes; the solver poses the skin bones that carry them (all of them under the foot).
        const auto thigh = entryCarryingBones(e, prefix + "Thigh");
        const auto calf = entryCarryingBones(e, prefix + "Calf");
        const auto foot = entryCarryingBones(e, prefix + "Foot");
        leg.thigh = thigh.bone; leg.calf = calf.bone; leg.foot = foot.bone;
        if (leg.thigh < 0 || leg.calf < 0 || leg.foot < 0) continue;
        leg.restFoot = matrix(bake.rest[leg.foot]);
        leg.children = foot.below;
        for (const auto& part : parts) {
            const int b = part.boneIndex;
            if (b != leg.foot && std::find(leg.children.begin(), leg.children.end(), b) == leg.children.end()) continue;
            const aiMesh* mesh = scene->mMeshes[part.meshIndex];
            for (unsigned v = 0; v < mesh->mNumVertices; ++v) {
                const aiVector3D local = part.off * mesh->mVertices[v];
                leg.sole.push_back({b, {local.x, local.y, local.z}});
                e.grounding.floor = std::min(e.grounding.floor,
                    applyRowMajor16(bake.rest[b].m, local).y);
            }
        }
    }

    // 1B-GPU: precompute the model-delta inputs. VBO = A2·S·R_i·p̃ (A2 = mechToMC2Pos,
    // Y-up, axis case 2). Per-frame model delta D_i = (A1·S·C_i)·(A2·S·R_i)^-1 maps the
    // Y-up rest vertex to the Z-up animated MODEL pose (A1 = case `gpuAxis`). The batcher
    // then composes the live shapeToWorld_root for placement.
    // Reuse package travel, but lock the final grounded feet rather than raw ankles.
    {
        buildImportedPlants(e, path);
        const int feet[2] = {entryCarryingBones(e, "j_LFoot").bone, entryCarryingBones(e, "j_RFoot").bone};
        // Measured stride per forward clip from its own foot travel, scaled to this mech (world units, metres).
        if (mc2_diag::tagRequested("MECH_STRIDE")) {
            for (const char* clip : {"atlas_moveCoreWalkFwd", "atlas_moveCoreRunFwd", "atlas_moveCoreSprintFwd"}) {
                const auto found = e.distanceCurves.find(clip);
                const auto plant = e.plants.find(clip);
                const auto dur = entryClipDurationSec(e, clip);
                const mc2clip::DistanceCurve* c = found != e.distanceCurves.end() ? &std::get<1>(*found) : nullptr;
                const float cycle = c ? c->distance.back() * e.scale : 0.0f, wu = mc2mechscale::worldUnitsPerMetre;
                const float leg = plant != e.plants.end() ? std::get<1>(*plant).legLength * e.scale / wu : 0.0f;
                mc2::fmt::print_err("[STRIDE_MEASURED] chassis={} clip={} curve={} feet={},{} duration={:.3f} valid={} cycle_world={:.1f} "
                                    "cycle_m={:.2f} stride_speed={:.1f} leg_m={:.2f} hold={:.2f} max_gain={:.2f} plant={}\n", path, clip,
                                    c ? "derived" : "none", feet[0], feet[1], c ? c->duration : (dur ? *dur : -1.0f), c && c->valid(),
                                    cycle, cycle / wu, c && c->duration > 0 ? cycle / c->duration : 0.0f, leg, c ? c->holdFraction() : 0.0f,
                                    plant != e.plants.end() ? std::get<1>(*plant).maxGain : 0.0f, plant != e.plants.end());
            }
        }
    }
    if (mechImportGpuEnabled() && !bake.rest.empty()) {
        e.gpuMode = true;
        aiMatrix4x4 S; S.a1 = S.b2 = S.c3 = bake.scale; S.d4 = 1.0f;
        const aiMatrix4x4 A2 = buildAffineAxis(2, groundDy);                  // VBO axis (Y-up)
        const aiMatrix4x4 A1 = buildAffineAxis(mechImportGpuAxis(), groundDy); // clip axis (Z-up)
        e.AS1 = A1 * S;
        aiMatrix4x4 simS; simS.a1 = simS.b2 = simS.c3 = e.simScale;
        e.simAS1 = buildAffineAxis(mechImportGpuAxis(), bake.simGroundDy) * simS;
        const aiMatrix4x4 A2S = A2 * S;
        e.invMWrest.resize(bake.rest.size());
        for (size_t i = 0; i < bake.rest.size(); ++i) {
            aiMatrix4x4 MW = A2S * rowMajorToAi(bake.rest[i].m);
            MW.Inverse();
            e.invMWrest[i] = MW;
        }
        if (bake.rest.size() > 256) noteUnsupportedSkin("more than 256 bones (bone index wraps)", path);
        const int nv = e.shape->GetNumTypeVertices();
        e.perVertexBone.assign(nv > 0 ? nv : 0, 0);
        for (const ImportPartRec& pr : parts) {
            const int bi = (pr.boneIndex >= 0) ? pr.boneIndex : 0;
            for (unsigned v = 0; v < pr.vCount && static_cast<int>((pr.vOff + v)) < nv; ++v)
                e.perVertexBone[pr.vOff + v] = static_cast<unsigned char>((bi & 0xFF));
        }
        // Ground support: each bone's extreme rest VBO vertices (model space,
        // world-up = Stuff.y) along 26 directions, so the lowest point of any rotated
        // rigid part is one of them.
        {
            std::vector<aiVector3D> dirs;
            for (float x = -1; x <= 1; ++x)
                for (float y = -1; y <= 1; ++y)
                    for (float z = -1; z <= 1; ++z)
                        if (x != 0 || y != 0 || z != 0) dirs.emplace_back(x, y, z);
            std::vector<std::vector<float>> best(bake.rest.size(), std::vector<float>(dirs.size(), -1e30f));
            e.boneSupport.assign(bake.rest.size(), std::vector<aiVector3D>(dirs.size()));
            const TG_TypeVertex* tv = e.shape->GetTypeVertices();
            const int ntv = e.shape->GetNumTypeVertices();
            for (int vi = 0; vi < ntv && vi < static_cast<int>(e.perVertexBone.size()); ++vi) {
                const size_t b = e.perVertexBone[vi];
                if (b >= e.boneSupport.size()) continue;
                const aiVector3D p(tv[vi].position.x, tv[vi].position.y, tv[vi].position.z);
                for (size_t d = 0; d < dirs.size(); ++d) {
                    const float reach = p * dirs[d];
                    if (reach <= best[b][d]) continue;
                    best[b][d] = reach;
                    e.boneSupport[b][d] = p;  // the extreme vertex itself, not just its reach
                }
            }
            for (size_t b = 0; b < best.size(); ++b)
                if (best[b][0] < -1e29f) e.boneSupport[b].clear();  // bone owns no vertices
            // Static ground lift from the REST pose. Using the rest lift every frame
            // (instead of recomputing the lowest animated vertex) keeps the torso
            // vertically steady — the per-frame lowest oscillates as legs articulate,
            // which caused a per-step "jack-in-a-box" bob. See buildGpuModelDelta.
            e.restLift = groundLift(e, bake.rest);
            // Reproduce legacy rest grounding from legacy vertices, without deriving
            // simulation coordinates from the calibrated VBO (or its rounding).
            float simLowest = 1e30f;
            for (size_t b = 0; b < bake.rest.size(); ++b) {
                const auto rest = rowMajorToAi(bake.rest[b].m);
                auto inv = buildAffineAxis(2, bake.simGroundDy) * simS * rest;
                inv.Inverse();
                const auto delta = (e.simAS1 * rest) * inv;
                for (size_t v = 0; v < bake.simVertices.size(); ++v) {
                    if (e.perVertexBone[v] != b) continue;
                    const auto p = bake.simVertices[v] + glm::vec3(0, bake.simGroundDy, 0);
                    simLowest = std::min(simLowest, (delta * aiVector3D(p.x, p.y, p.z)).y);
                }
            }
            e.simRestLift = simLowest < 1e29f ? -simLowest : 0.0f;
        }
        measureClipStrides(e);
        if (e.pinnedClip.empty() && !mc2::gate::get<"MC2_MECH_IMPORT_FORCE_POSE">()) measureCycles(e);
        MECH_SKEL_TRACE("file='%s' 1B-GPU registered joints=%zu verts=%d axis=%d (bbox y[%.2f..%.2f])",
                        path, bake.rest.size(), nv, mechImportGpuAxis(),
                        out->minBox.y, out->maxBox.y);
    }

    MECH_SKEL_TRACE("file='%s' 1B-RUNTIME registered pinned='%s' active='%s' dur=%.3fs parts=%zu gpu=%d",
                    path, bake.forcedClip.c_str(), e.initialClip.c_str(), e.initialDuration, parts.size(),
                    static_cast<int>(mechImportGpuEnabled()));
    g_importedAnims.push_back(std::move(e));
}

} // namespace

bool mc2mechanim::AnyImportedAnim() { return !g_importedAnims.empty(); }

bool mc2mechanim::IsImportedType(const void* typeKey)
{
    for (const ImportedAnimEntry& e : g_importedAnims)
        if (static_cast<const void*>(e.multi) == typeKey) return true;
    return false;
}

namespace { mc2::guest::SimUsers g_simUsers; }
void mc2mechanim::AddSimImportedUser(const void* typeKey, int delta) { g_simUsers.add(typeKey, delta); }
bool mc2mechanim::AnySimImportedAnim() { return g_simUsers.any(); }

// IMPORTED-ACTOR-STABLE-KEY-1: erase this actor's per-frame state from every imported
// type so a freed-then-reused instance address can't inherit a stale pose. Idempotent.
// IMPORTED-TYPE-LIFETIME-1: an entry holds raw shape/multi pointers into a type that the
// type list frees; drop the entry (and its aiScene) when that type dies, else a reused
// address resolves to a stale entry (wrong skeleton / use-after-free). Idempotent.
void mc2mechanim::UnregisterImportedType(const void* multi) {
    if (!multi) return;
    std::erase_if(g_importedAnims, [multi](const ImportedAnimEntry& e) {
        return static_cast<const void*>(e.multi) == multi;
    });
}

void mc2mechanim::UnregisterImportedActor(const void* actorKey) {
    if (!actorKey) return;
    for (ImportedAnimEntry& e : g_importedAnims)
        e.actors.erase(actorKey);
}

namespace {
void buildGpuModelDelta(const ImportedAnimEntry&, ActorAnimState&, const std::vector<mc2skel::GpuBone>&);
}
static void rebakeImportedPresentation(ImportedAnimEntry& e, const std::vector<mc2skel::GpuBone>& globals) {
    TG_TypeVertex* vt = e.shape->GetTypeVerticesMutable();
    if (!vt) return;
    ResetBoundingBox(e.multi);
    if (e.rig) {
        for (const ImportPartRec& pr : e.parts) {
            const auto& part = e.rig->parts[pr.meshIndex];
            const float* rm = (pr.boneIndex >= 0 && pr.boneIndex < static_cast<int>(globals.size()))
                                  ? globals[pr.boneIndex].m : nullptr;
            mc2::skin::rebakePart(part, part.offset16, rm, e.scale, pr.vCount,
                [&](size_t v, const mc2::skin::RebakeVertex& vertex) {
                    auto& d = vt[pr.vOff + v];
                    d.position = mechToMC2Pos(aiVector3D(vertex.p[0], vertex.p[1], vertex.p[2]));
                    d.position.y += e.groundDy;
                    d.normal = mechToMC2Vec(aiVector3D(vertex.n[0], vertex.n[1], vertex.n[2]));
                });
            // Include unchanged bind vertices for parts without normals.
            for (size_t v = 0; v < std::min(static_cast<size_t>(pr.vCount), part.pos.size() / 3); ++v) {
                const auto& d = vt[pr.vOff + v];
                e.multi->minBox.x = std::min(e.multi->minBox.x, d.position.x);
                e.multi->minBox.y = std::min(e.multi->minBox.y, d.position.y);
                e.multi->minBox.z = std::min(e.multi->minBox.z, d.position.z);
                e.multi->maxBox.x = std::max(e.multi->maxBox.x, d.position.x);
                e.multi->maxBox.y = std::max(e.multi->maxBox.y, d.position.y);
                e.multi->maxBox.z = std::max(e.multi->maxBox.z, d.position.z);
            }
        }
    } else {
        // Legacy scene path; deleted in S4c when the scene is freed.
        for (const ImportPartRec& pr : e.parts) {
            const aiMesh* me = e.scene->mMeshes[pr.meshIndex];
            const float* rm = (pr.boneIndex >= 0 && pr.boneIndex < static_cast<int>(globals.size()))
                                  ? globals[pr.boneIndex].m : nullptr;
            for (unsigned v = 0; v < pr.vCount && v < me->mNumVertices; ++v) {
                aiVector3D p, n;
                if (rm) {
                    p = applyRowMajor16(rm, pr.off * me->mVertices[v]) * e.scale;
                    n = rotRowMajor16(rm, aiMatrix3x3(pr.off) * me->mNormals[v]);
                } else {
                    p = me->mVertices[v] * e.scale;
                    n = me->mNormals[v];
                }
                n.Normalize();
                TG_TypeVertex& d = vt[pr.vOff + v];
                d.position   = mechToMC2Pos(p);
                d.position.y += e.groundDy;          // preserve the import-grounded offset
                d.normal     = mechToMC2Vec(n);
                e.multi->minBox.x = std::min(e.multi->minBox.x, d.position.x);
                e.multi->minBox.y = std::min(e.multi->minBox.y, d.position.y);
                e.multi->minBox.z = std::min(e.multi->minBox.z, d.position.z);
                e.multi->maxBox.x = std::max(e.multi->maxBox.x, d.position.x);
                e.multi->maxBox.y = std::max(e.multi->maxBox.y, d.position.y);
                e.multi->maxBox.z = std::max(e.multi->maxBox.z, d.position.z);
            }
        }
    }
    ComputeBoundingBox(e.multi);
}

namespace {
void groundActorPose(const ImportedAnimEntry& e, ActorAnimState& s,
                      std::vector<mc2skel::GpuBone>& globals, unsigned frameStamp,
                     const mc2mechanim::VisualGround* ground = nullptr, bool allowLock = true) {
    if (mc2clip::groundingRole(e.groundingRoles, s.activeClip) == "feet") {
        ZoneScopedN("Mech.FootLockIK");
        thread_local std::vector<glm::mat4> pose;
        pose.resize(globals.size());
        for (size_t b = 0; b < globals.size(); ++b)
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) pose[b][c][r] = globals[b].m[r * 4 + c];
        // FOOT-GROUNDING-1 (draw side): each leg rides as far above the shared floor as the surface under its foot is
        // above the surface under the root. Clip Y is model Y before the import scale.
        float legLift[2] = {0.0f, 0.0f};
        std::array<glm::vec3, 2> targets;
        std::array<glm::quat, 2> rotations;
        const auto plant = e.plants.find(s.activeClip);
        const mc2ground::PlantTrack* track = nullptr;
        if (plant != e.plants.end()) {
            const auto& [clip, values] = *plant;
            track = &values;
        }
        const bool locking = allowLock && s.locomotion && track && !track->feet.empty();
        if (locking) {
            const float phase = s.clipTimeSec / s.durationSec;
            // Planted feet stay where they touched down in the WORLD; the body is drawn presentAlpha of the way along its tick.
            mc2ground::anchorTargets(s.anchors, s.anchorStep, *track, phase, s.strideGain, s.presentAlpha, targets, rotations);
            // The anchors carry on through a clip change, and a lock that starts from an unlocked clip starts from the
            // feet as drawn (advanceAnchors), so the lock holds in full from its first frame: a fade-in dragged the feet.
            s.lockWeight = 1.0f;
        }
        // A locked foot stands on the ground under its ANCHOR, not under the authored ankle: the ankle moves with the
        // body while the anchor stays put in the world, and a lift sampled under the moving ankle rode the planted foot
        // up and down every slope the body crossed (sliding it, and pushing it out of the leg's reach).
        if (ground && !e.grounding.legs[0].sole.empty() && !e.grounding.legs[1].sole.empty())
            for (int side = 0; side < 2; ++side) {
                const glm::vec3 at = locking ? targets[side] : glm::vec3(pose[e.grounding.legs[side].foot][3]);
                const aiVector3D model = e.AS1 * aiVector3D(at.x, at.y, at.z);
                legLift[side] = ground->under(ground->ctx, &model.x) / e.scale;
            }
        mc2ground::solve(e.grounding, pose, ground ? legLift : nullptr, locking ? &targets : nullptr,
            locking ? &rotations : nullptr);
        if (locking) for (int side = 0; side < 2; ++side) {
            s.anchorLift[side] = legLift[side];
            s.anchorMiss[side] = glm::length(glm::vec3(pose[e.grounding.legs[side].foot][3]) - targets[side]);
        }
        if (s_mechSkelTrace && frameStamp % 6 == 0) {
            float soles[2] = {1e30f, 1e30f};
            for (int side = 0; side < 2; ++side)
                for (const auto& p : e.grounding.legs[side].sole)
                    soles[side] = std::min(soles[side], (pose[p.bone] * glm::vec4(p.local, 1)).y);
            const auto torso = std::find(e.names.begin(), e.names.end(), "j_Spine2");
            const size_t b = static_cast<size_t>(torso - e.names.begin());
            const float pitch = b < pose.size() ? std::atan2(pose[b][1].z, pose[b][1].y) * 57.29578f : 0;
            MECH_SKEL_TRACE("ground frame=%u clip=%s time=%.4f soles=(%.4f,%.4f) pitch=%.3f",
                frameStamp, s.activeClip.c_str(), s.clipTimeSec, (soles[0] - e.grounding.floor) * e.scale,
                (soles[1] - e.grounding.floor) * e.scale, pitch);
        }
        for (size_t b = 0; b < globals.size(); ++b)
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) globals[b].m[r * 4 + c] = pose[b][c][r];
    }
}
// The drawn loop on its ground. A clip without pelvis motion (packs made before the importer kept it) hangs at the bind height:
// the body is set down until its lowest sole stands, which is the height the clip's own pelvis had. bare: the share of such
// clips in the pose. The feet then follow uneven ground (mc2ground::followGround); on flat ground the clip stays as made.
void groundLoop(const ImportedAnimEntry& e, std::vector<mc2skel::GpuBone>& globals, const mc2mechanim::VisualGround* ground, float bare) {
    thread_local std::vector<glm::mat4> pose;
    pose.resize(globals.size());
    for (size_t b = 0; b < globals.size(); ++b)
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) pose[b][c][r] = globals[b].m[r * 4 + c];
    const float gap = bare > 0 ? bare * mc2ground::soleGap(e.grounding, pose) : 0.0f;
    if (gap != 0) for (auto& bone : pose) bone[3].y -= gap;
    const auto under = [&](const glm::vec3& at) {
        const aiVector3D model = e.AS1 * aiVector3D(at.x, at.y, at.z);
        return ground->under(ground->ctx, &model.x) / e.scale;
    };
    const bool followed = ground && e.scale > 0 && mc2ground::followGround(e.grounding, pose, under);
    if (!followed && gap == 0) return;
    for (size_t b = 0; b < globals.size(); ++b)
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) globals[b].m[r * 4 + c] = pose[b][c][r];
}

// A cut (a hit, a fall, a stop, or the walk after one of them) changes the grounding and the foot lock with the clip. What was
// drawn of that pose last stays and fades out over the new clip: no cut can move a foot in one picture.
void beginHold(ActorAnimState& s) {
    auto& h = s.hold;
    if (h.cut != s.cut) {
        const bool seen = s.tick - h.tick <= 6;   // a mech that was not drawn for 0.2 s has nothing to go on from
        h.from = seen ? h.shown : decltype(h.from){};
        h.liftFrom = seen ? h.lift : decltype(h.lift){};
        h.cut = s.cut;
    }
    h.tick = s.tick;
    h.in = s.cutFade > 0 ? std::clamp((s.cutAge - (1 - s.presentAlpha) * s.visual.tickSec) / s.cutFade, 0.0f, 1.0f) : 1.0f;
}

// The pose of the clip state on its ground.
bool solvedPose(const ImportedAnimEntry& e, ActorAnimState& s, std::vector<mc2skel::GpuBone>& out, const mc2skel::LocalRotation& twist,
                const mc2mechanim::VisualGround* ground) {
    if (!evaluateEntryActorClip(e, s, out, &twist)) return false;
    groundActorPose(e, s, out, s.lastFrame, ground);
    if (s.hold.in < 1 && s.hold.from.size() == out.size()) mixBones(out, s.hold.from, s.hold.in);
    s.hold.shown = out;
    return true;
}

// The loop as drawn, on its ground, fading in over the solved pose; false when no loop plays.
bool poseLoop(const ImportedAnimEntry& e, ActorAnimState& s, const mc2skel::LocalRotation& twist,
              const mc2mechanim::VisualGround* ground) {
    if (!drawCycle(e, s, twist)) return false;
    const auto& v = s.visual;
    groundLoop(e, s.lastGlobals, ground, v.drawnBare(s.presentAlpha));
    // The share of the drawn loops against the solved pose: rising from it at the start, or what a cut kept of it.
    const float fade = v.old.a.name.empty() ? v.fadeShare(s.presentAlpha)
        : 1 - v.underSolved * (1 - std::clamp((v.elapsed + v.tickSec * s.presentAlpha) / .15f, 0.0f, 1.0f));
    thread_local std::vector<mc2skel::GpuBone> solved;
    if (fade < 1 && solvedPose(e, s, solved, twist, ground)) mixBones(s.lastGlobals, solved, fade);
    if (fade >= 1) s.hold.shown.clear();   // only the loop is seen: a later cut has no such pose to go on from
    return true;
}

// The loop just left fades out over the solved pose.
void fadeLeftLoop(const ImportedAnimEntry& e, ActorAnimState& s, const mc2skel::LocalRotation& twist,
                  const mc2mechanim::VisualGround* ground) {
    const auto& v = s.visual;
    const float fade = v.fadeShare(s.presentAlpha);
    thread_local std::vector<mc2skel::GpuBone> loop;
    if (v.old.a.name.empty() || fade >= 1 || 1 - v.underSolved < 1e-6f ||
        !sampleOutgoing(e, v, v.oldPhase + v.oldStep * s.presentAlpha, twist, loop, nullptr)) return;
    groundLoop(e, loop, ground, v.outgoingBare());
    mixBones(s.lastGlobals, loop, fade + (1 - fade) * v.underSolved);
}

// FOOT-GROUNDING-1 (draw side): extra lift for a fallen clip. The pose rests on its lowest bone points; each of them
// stays on or above the visual surface under itself, against the surface under the root.
float fallenPoseLift(const ImportedAnimEntry& e, const ActorAnimState& s,
                     const std::vector<mc2skel::GpuBone>& globals, const mc2mechanim::VisualGround& ground) {
    if (mc2clip::groundingRole(e.groundingRoles, s.activeClip) != "body") return 0.0f;
    aiVector3D low[4];
    int count = 0;
    groundLift(e, globals, low, 4, &count);
    float offset[4] = {}, height[4] = {};
    for (int i = 0; i < count; ++i) {
        offset[i] = ground.under(ground.ctx, &low[i].x);
        height[i] = low[i].y - low[0].y;
    }
    return mc2foot::restLift({offset, static_cast<size_t>(count)}, {height, static_cast<size_t>(count)});
}

mc2mechanim::PoseObserver g_poseObserver = nullptr;
void* g_poseObserverContext = nullptr;
std::atomic<unsigned> g_uncarryablePoses{0};   // observed poses whose joints could not be composed onto the drawn bones

// The pose of an actor as drawn: what the observer and the FOOT_DRIFT audit read. The sole points live in `points` for the call.
mc2mechanim::DrawnPose drawnPose(const ImportedAnimEntry& e, const ActorAnimState& s, const void* key, std::string_view clip,
                                 float phase, bool loop, std::vector<float> (&points)[2]) {
    mc2mechanim::DrawnPose d;
    d.actor = key;
    d.clip = clip;
    d.phase = phase - std::floor(phase);
    d.clipSeconds = entryClipDurationSec(e, clip).value_or(0.0f);
    d.loop = loop;
    d.scale = e.scale;
    d.rootHeight = s.gpuLift;
    d.groundSpeed = s.groundSpeed;
    d.jointCount = static_cast<int>(s.lastGlobals.size());
    d.joints = s.lastGlobals.empty() ? nullptr : s.lastGlobals[0].m;
    for (int side = 0; side < 2; ++side) {
        points[side].clear();
        for (const auto& p : e.grounding.legs[side].sole) {
            if (p.bone < 0 || static_cast<size_t>(p.bone) >= s.lastGlobals.size()) continue;
            const float* m = s.lastGlobals[static_cast<size_t>(p.bone)].m;
            points[side].push_back((m[0] * p.local.x + m[1] * p.local.y + m[2] * p.local.z + m[3]) * e.scale);
            points[side].push_back((m[4] * p.local.x + m[5] * p.local.y + m[6] * p.local.z + m[7]) * e.scale + s.gpuLift);
            points[side].push_back((m[8] * p.local.x + m[9] * p.local.y + m[10] * p.local.z + m[11]) * e.scale);
        }
        d.soleCount[side] = static_cast<int>(points[side].size() / 3);
        d.sole[side] = points[side].data();
    }
    return d;
}
}

void mc2mechanim::SetPoseObserver(PoseObserver observer, void* context) {
    g_poseObserver = observer;
    g_poseObserverContext = context;
}

unsigned mc2mechanim::UncarryablePoseCount() { return g_uncarryablePoses.load(std::memory_order_relaxed); }

void mc2mechanim::CopyImportedActorPose(const void* source, const void* destination,
                                       const mc2::sim::ImportedAnimState& presentation, float torsoYawDeg,
                                       VisualGround* ground) {
    ZoneScopedN("Mech.ImportedPresentationPose");
    if (!source || !destination) return;
    if (ground) ground->fallenLift = 0.0f;
    for (auto& entry : g_importedAnims) {
        const auto found = entry.actors.find(source);
        if (found != entry.actors.end()) {
            const auto& [foundKey, foundState] = *found;
            auto& draw = entry.actors[destination];
            takeSimState(draw, foundState);
            static_cast<mc2::sim::ImportedAnimState&>(draw) = presentation;
            beginHold(draw);
            draw.drawKey = drawKeyOf(entry, draw);
            const auto holdHeight = [&] {   // the height passes over with the pose
                auto& h = draw.hold;
                float slope = ground ? ground->fallenLift : 0.0f;
                if (h.in < 1 && h.liftFrom) {
                    draw.gpuLift = std::lerp(h.liftFrom->pose, draw.gpuLift, h.in);
                    slope = std::lerp(h.liftFrom->slope, slope, h.in);
                }
                if (ground) ground->fallenLift = slope;
                h.lift = {draw.gpuLift, slope};
            };
            // The planted feet of the drawn pose against the world: `clip` at `phase` says which foot stands.
            // Reads only the pose as drawn (DrawnPose). The solved clip has its plant track and anchors; a drawn loop has neither, so its
            // contact is the lowest sole point near the ground (15 cm) moving back against the body evenly at the ground speed.
            const auto audit = [&](const mc2mechanim::DrawnPose& pose, bool anchored) {
                if (!ground || !ground->world || !mc2_diag::tagRequested("MECH_STRIDE")) return;
                const std::string clip(pose.clip);
                const float phase = pose.phase;
                auto& foot = entry.drift[destination];
                const auto now = std::chrono::steady_clock::now();
                const float dt = std::chrono::duration<float>(now - foot.last).count();
                const auto track = anchored && entry.plants.contains(clip) ? &entry.plants.at(clip) : nullptr;
                const bool lock = anchored && track && !track->feet.empty();
                const float standHeight = .15f * mc2mechscale::worldUnitsPerMetre;
                for (int side = 0; side < 2; ++side) {
                    const int count = pose.soleCount[side];
                    if (count <= 0) continue;
                    const float* points = pose.sole[side];
                    int low = 0;
                    for (int i = 1; i < count; ++i) if (points[3 * i + 1] < points[3 * low + 1]) low = i;
                    const float height = points[3 * low + 1], fore = points[3 * low + 2];
                    const auto model = entry.AS1 * aiVector3D(points[3 * low] / pose.scale, (height - pose.rootHeight) / pose.scale, fore / pose.scale);
                    glm::vec3 world;
                    ground->world(ground->ctx, &model.x, &world.x);
                    bool planted = false;
                    if (!lock && pose.loop && dt > 0 && dt < .5f && height <= standHeight && foot.soleLow[side]) {
                        const float back = (foot.soleZ[side] - fore) / dt, speed = pose.groundSpeed;
                        planted = speed < .3f * mc2mechscale::worldUnitsPerMetre ? std::abs(back) < .3f * mc2mechscale::worldUnitsPerMetre
                                                                                 : back > .5f * speed && back < 1.5f * speed;
                    }
                    foot.soleZ[side] = fore;
                    foot.soleLow[side] = height <= standHeight;
                    if (lock) {
                        const auto& contacts = track->contact;
                        const size_t f = static_cast<size_t>((phase - std::floor(phase)) * contacts.size()) % contacts.size();
                        // A step the body forced is the foot leaving its stance on purpose, not a planted foot sliding.
                        planted = contacts[f][side] && contacts[(f + 1) % contacts.size()][side] &&
                                  !(anchored && mc2ground::steppingAt(draw.anchors[side], phase));
                    }
                    if (planted && foot.contact[side] && dt > 0 && dt < .5f) {
                        // Sliding is the foot's travel ALONG the ground (render Y is up); the rise and fall of a foot over
                        // uneven ground is reported separately as the lift and the anchor miss.
                        const glm::vec3 along(1.0f, 0.0f, 1.0f);
                        foot.jump[side] = std::max(foot.jump[side], glm::length((world - foot.previous[side]) * along));
                        foot.velocity[side] = std::max(foot.velocity[side], glm::length((world - foot.previous[side]) * along) / dt);
                        foot.stance[side] = std::max(foot.stance[side], glm::length((world - foot.touchdown[side]) * along));
                    } else foot.touchdown[side] = world;
                    foot.previous[side] = world;
                    foot.contact[side] = planted;
                    foot.miss[side] = std::max(foot.miss[side], draw.anchorMiss[side]);
                }
                foot.last = now;
                entry.driftPeakTurn = std::max(entry.driftPeakTurn, std::abs(draw.turnRate));
                if (std::chrono::duration<float>(now - foot.report).count() >= 1 && mc2_diag::tagRequested("MECH_STRIDE")) {
                    const float cm = 100.0f / mc2mechscale::worldUnitsPerMetre;
                    mc2::fmt::print_err("[FOOT_DRIFT] actor={} chassis={} clip={} lock={} gpu={} curve={} scale={:.4f} rate={:.3f} gain={:.2f} phase={:.4f} contact={},{} velocity_cm_s={:.3f},{:.3f} stance_cm={:.3f},{:.3f} turn_deg_s={:.1f} peak_turn_deg_s={:.1f} speed={:.1f} weight={:.2f} miss_cm={:.3f},{:.3f} lift_cm={:.3f},{:.3f} jump_cm={:.3f},{:.3f}\n",
                        destination, entry.sourcePath, clip, lock, entry.gpuMode,
                        mc2ground::contactCurveAllowed(entry.sourcePath, clip), entry.scale, draw.playRate, draw.strideGain,
                        phase, foot.contact[0], foot.contact[1],
                        foot.velocity[0] * cm, foot.velocity[1] * cm, foot.stance[0] * cm, foot.stance[1] * cm,
                        draw.turnRate, entry.driftPeakTurn, draw.groundSpeed, draw.lockWeight,
                        foot.miss[0] * entry.scale * cm, foot.miss[1] * entry.scale * cm,
                        draw.anchorLift[0] * entry.scale * cm, draw.anchorLift[1] * entry.scale * cm, foot.jump[0] * cm, foot.jump[1] * cm);
                    entry.driftPeakTurn = 0;
                    foot.report = now; foot.velocity = {}; foot.stance = {}; foot.miss = {}; foot.jump = {};
                }
            };
            // The one observation point: after both drawing paths, the pose really drawn goes to the observer and the audit.
            auto twist = entry.torsoTwist;
            twist.degrees = torsoYawDeg;
            const auto observe = [&](std::string_view clip, float phase, bool loop, bool anchored) {
                const bool audited = ground && ground->world && mc2_diag::tagRequested("MECH_STRIDE");
                if (!g_poseObserver && !audited) return;
                thread_local std::vector<float> points[2];
                auto pose = drawnPose(entry, draw, destination, clip, phase, loop, points);
                thread_local mc2carry::Pose target;
                thread_local FinishedPose finished;
                if (g_poseObserver) {
                    // Only an observer pays for the extra sampling: the clean target, the drawn bones as joints, the check.
                    if (sampleTarget(entry, draw, target) && finishPose(entry, draw.lastGlobals, twist, target, finished)) {
                        pose.finished = &finished.joints;
                        pose.carryable = finished.carryable;
                        pose.missDegrees = static_cast<float>(finished.miss.degrees);
                        pose.missUnits = static_cast<float>(finished.miss.units);
                        pose.missScale = static_cast<float>(finished.miss.scale);
                    }
                    if (!pose.carryable) g_uncarryablePoses.fetch_add(1, std::memory_order_relaxed);
                    pose.poseLift = draw.gpuLift;
                    pose.slopeLift = ground ? ground->fallenLift : 0.0f;
                    pose.time = (static_cast<float>(draw.tick) - (1.0f - draw.presentAlpha)) * draw.visual.tickSec;
                    g_poseObserver(g_poseObserverContext, pose);
                }
                if (audited) audit(pose, anchored);
            };
            if (poseLoop(entry, draw, twist, ground)) {
                const auto& v = draw.visual;
                const auto& loop = v.gait.weight < .5f ? v.gait.a : v.gait.b;
                if (entry.gpuMode) {
                    buildGpuModelDelta(entry, draw, draw.lastGlobals);
                    if (!entry.grounding.legs[0].sole.empty() && !entry.grounding.legs[1].sole.empty()) draw.gpuLift = entry.restLift;
                    holdHeight();
                } else rebakeImportedPresentation(entry, draw.lastGlobals);
                observe(loop.name, loop.frame(v.phase(draw.presentAlpha)) / (30 * loop.seconds), true, false);
                continue;
            }
            if (draw.presentTravel)
                if (const auto found = entry.distanceCurves.find(draw.activeClip); found != entry.distanceCurves.end())
                    draw.clipTimeSec = std::get<1>(*found).advanceWorld(draw.previousTickClipTimeSec,
                        draw.presentAlpha * draw.travelStep, entry.scale);
            const bool solved = solvedPose(entry, draw, draw.lastGlobals, twist, ground);
            if (solved) {
                fadeLeftLoop(entry, draw, twist, ground);
                if (ground) ground->fallenLift = fallenPoseLift(entry, draw, draw.lastGlobals, *ground);
            }
            if (entry.gpuMode) {
                buildGpuModelDelta(entry, draw, draw.lastGlobals);
                holdHeight();
            } else rebakeImportedPresentation(entry, draw.lastGlobals);
            if (solved) observe(draw.activeClip, draw.clipTimeSec / draw.durationSec, false, draw.locomotion);
        }
    }
}

bool mc2mechanim::ImportedGpuEnabled() { return mechImportGpuEnabled(); }

int mc2mechanim::ImportedGpuTypeInfo(const void* typeMulti,
                                     const unsigned char** perVertexBone, int* numVerts) {
    for (const ImportedAnimEntry& e : g_importedAnims) {
        if (e.gpuMode && static_cast<const void*>(e.multi) == typeMulti) {
            if (perVertexBone) *perVertexBone = e.perVertexBone.empty() ? nullptr : e.perVertexBone.data();
            if (numVerts) *numVerts = static_cast<int>(e.perVertexBone.size());
            return static_cast<int>(e.invMWrest.size());   // joint count
        }
    }
    return 0;
}

int mc2mechanim::ImportedGpuModelDelta(const void* actorKey, const float** mats16) {
    for (const ImportedAnimEntry& e : g_importedAnims) {
        if (!e.gpuMode) continue;
        auto it = e.actors.find(actorKey);
        if (it != e.actors.end()) {
            const auto& [stateKey, state] = *it;
            if (mats16) *mats16 = state.modelDelta.empty() ? nullptr : state.modelDelta.data();
            return static_cast<int>((state.modelDelta.size() / 16));
        }
    }
    return 0;
}

float mc2mechanim::ImportedGpuLift(const void* actorKey) {
    bool ovr = false;
    float v = mechImportGpuLiftOverride(&ovr);
    if (ovr) return v;
    for (const ImportedAnimEntry& e : g_importedAnims) {
        if (!e.gpuMode) continue;
        auto it = e.actors.find(actorKey);
        if (it != e.actors.end()) {
            const auto& [stateKey, state] = *it;
            return state.gpuLift;
        }
    }
    return 0.0f;
}

int mc2mechanim::ImportedGpuLiftAxis() { return mechImportGpuLiftAxis(); }

bool mc2mechanim::VisitImportedSelectionBounds(const void* actorKey, const float* rootToWorld,
                                               void* context, void (*visit)(void*, const float*)) {
    for (const ImportedAnimEntry& e : g_importedAnims) {
        if (!e.gpuMode) continue;
        const auto actor = e.actors.find(actorKey);
        if (actor == e.actors.end()) continue;
        const auto& [key, state] = *actor;
        const auto& delta = state.modelDelta;
        bool visited = false;
        for (size_t b = 0; b < e.boneSupport.size() && (b+1)*16 <= delta.size(); ++b) {
            const auto& support = e.boneSupport[b];
            if (support.empty()) continue;
            // Axial support vertices contain the exact min/max of the rest VBO.
            aiVector3D lo = support.front(), hi = lo;
            for (const auto& p : support) {
                lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
                hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
            }
            mc2selection::placedBox(lo, hi, delta.data() + b*16, rootToWorld,
                ImportedGpuLift(actorKey), ImportedGpuLiftAxis(), [&](const aiVector3D& p) {
                    const float xyz[3] = {p.x, p.y, p.z};
                    visit(context, xyz);
                });
            visited = true;
        }
        return visited;
    }
    return false;
}

// ORM replaces the imported grayscale AO in slot 6 when declared.
const char* mc2mechanim::ImportedMechOrmTexName(const void* typeKey) {
    for (const ImportedAnimEntry& e : g_importedAnims)
        if (static_cast<const void*>(e.multi) == typeKey)
            return e.ormTexName.empty() ? nullptr : e.ormTexName.c_str();
    return nullptr;
}

// Legacy AO-only packages retain their existing slot-6 texture and flags.
const char* mc2mechanim::ImportedMechAoTexName(const void* typeKey) {
    for (const ImportedAnimEntry& e : g_importedAnims)
        if (static_cast<const void*>(e.multi) == typeKey)
            return e.aoTexName.empty() ? nullptr : e.aoTexName.c_str();
    return nullptr;
}

// NORMALS-1: the imported mech's normal-map texture name (materials.normal.tga from the
// package), or nullptr if this type isn't imported / declares no normal. The caller
// (mech3d resetPaintScheme) loads it via mc2::textures::ready() and binds it on unit 7.
const char* mc2mechanim::ImportedMechNormalTexName(const void* typeKey) {
    for (const ImportedAnimEntry& e : g_importedAnims)
        if (static_cast<const void*>(e.multi) == typeKey)
            return e.normalTexName.empty() ? nullptr : e.normalTexName.c_str();
    return nullptr;
}

// BT2018-MECH-NODE-MANIFEST-1A: resolve an MC2 semantic node name to the imported
// mech's animated joint WORLD position. Read-only: no FK mutation, no clip change.
//   model pos = translation of (AS1 * C_i)   [C_i = live clip global of the joint]
//   world pos = Msw * model pos              [Msw = actor root shapeToWorld 3x4]
//   + foot-ground lift on the world-up axis  [matches the GPU batcher placement]
// Returns false (caller -> legacy TG node lookup) when not an imported mech, no
// manifest, the name is unmapped, or the joint/globals are absent.
bool mc2mechanim::GetImportedNodeWorld(const void* actorKey, const void* typeKey,
                                       const char* mc2Name, const float* rootToWorld12,
                                       float outXYZ[3], bool presentation) {
    if (!mc2Name || !rootToWorld12 || !outXYZ) return false;
    const bool diag = false;
    for (ImportedAnimEntry& e : g_importedAnims) {
        if (static_cast<const void*>(e.multi) != typeKey) continue;
        if (e.nodeManifest.empty()) {
            if (diag) { static int w=0; if (w++<8) mc2::fmt::print_err("[NODE-DIAG] '{}': manifest EMPTY\n", mc2::fmt::safe(mc2Name)); }
            return false;
        }
        auto mit = e.nodeManifest.find(mc2Name);
        if (mit == e.nodeManifest.end()) {
            // De-numbered fallback: chassis name extra slots (weapon_lefttorso2,
            // weapon_rightarm3, ...) map to the same joint as the base node name.
            std::string base(mc2Name);
            while (!base.empty() && base.back() >= '0' && base.back() <= '9') base.pop_back();
            if (base != mc2Name) mit = e.nodeManifest.find(base);
        }
        if (mit == e.nodeManifest.end()) {
            static int s_warnName = 0;
            if (s_warnName++ < 8)
                mc2::fmt::print_err("[MECH_IMPORT] node '{}' not in manifest (-> legacy)\n", mc2::fmt::safe(mc2Name));
            return false;
        }
        const auto& [manifestNode, jointName] = *mit;
        int idx = -1;
        for (size_t i = 0; i < e.names.size(); ++i)
            if (e.names[i] == jointName) { idx = static_cast<int>(i); break; }
        if (idx < 0) {
            static int s_warnJoint = 0;
            if (s_warnJoint++ < 8)
                mc2::fmt::print_err("[MECH_IMPORT] node '{}' joint '{}' absent (-> legacy)\n", mc2::fmt::safe(mc2Name), jointName.c_str());
            return false;
        }
        ActorAnimState* s = nullptr;
        auto ait = e.actors.find(actorKey);
        if (ait != e.actors.end()) {
            auto& [stateKey, state] = *ait;
            s = &state;
        }
        else if (!actorKey && !e.cpuState.lastGlobals.empty()) s = &e.cpuState;
        if (!s || idx >= static_cast<int>(s->lastGlobals.size())) {
            if (diag) { static int w=0; if (w++<8) mc2::fmt::print_err("[NODE-DIAG] '{}' joint '{}' idx={:d}: no actor state / lastGlobals empty (actors={:d})\n", mc2::fmt::safe(mc2Name), jointName.c_str(), mc2::fmt::as_i32(idx), mc2::fmt::as_size(e.actors.size())); }
            return false;
        }
        // F = Msw * (AS1 * C_i); its translation (gx,gy,gz) = F[3],F[7],F[11] — the
        // SAME composed node-world translation the batcher writes. The stock weapon
        // node path (msl.cpp TG_MultiShape::GetTransformedNodePosition) reads a node's
        // shapeToWorld.entries[3,7,11] and returns:
        //     result.x = -entries[3];  result.z = entries[7];  result.y = entries[11];
        // i.e. NEGATE x, and (.y,.z) = (entries[11], entries[7]). Mirror that exactly so
        // an imported firepoint is in the identical frame callers (mover.cpp) consume
        // (.z = world elevation). Lift is applied in the pre-permute frame on the
        // liftAxis component, matching the batcher (F[3+4*liftAxis] += lift).
        aiMatrix4x4 M = (presentation ? e.AS1 : e.simAS1) * rowMajorToAi(s->lastGlobals[idx].m);
        float mx = M.a4, my = M.b4, mz = M.c4;
        // P10: a socket with an authored local point fires from actor x posed joint x point.
        if (e.socketOffsets.contains(mc2Name)) {
            const aiVector3D p = M * e.socketOffsets.at(mc2Name);
            mx = p.x; my = p.y; mz = p.z;
        }
        const float* w = rootToWorld12;
        float gx = w[0]*mx + w[1]*my + w[2]*mz  + w[3];
        float gy = w[4]*mx + w[5]*my + w[6]*mz  + w[7];
        float gz = w[8]*mx + w[9]*my + w[10]*mz + w[11];
        gy += presentation ? e.restLift : e.simRestLift;
        outXYZ[0] = -gx;   // result.x = -entries[3]
        outXYZ[1] =  gz;   // result.y =  entries[11]
        outXYZ[2] =  gy;   // result.z =  entries[7]  (world elevation)
        if (diag) { static int w=0; if (w++<16) mc2::fmt::print_err("[NODE-DIAG] '{}'->'{}' OK world=({:.1f},{:.1f},{:.1f}) lift={:.2f}\n", mc2::fmt::safe(mc2Name), jointName.c_str(), outXYZ[0], outXYZ[1], outXYZ[2], s->gpuLift); }
        return true;
    }
    if (diag) { static int w=0; if (w++<8) mc2::fmt::print_err("[NODE-DIAG] '{}': no imported entry matched typeKey={:016X} (registered={:d})\n", mc2::fmt::safe(mc2Name), mc2::fmt::as_ptr(typeKey), mc2::fmt::as_size(g_importedAnims.size())); }
    return false;
}

namespace {
// Advance `s`'s clip selection (1C) + clip time one frame, then sample the active
// clip's bone globals. Shared by the per-actor GPU path and the shared CPU path.
// Returns false if the clip can't be evaluated (caller skips this frame).
bool sampleActorClip(const ImportedAnimEntry& e, ActorAnimState& s, float dt,
                     const mc2mechanim::MechMotion& motion, std::vector<mc2skel::GpuBone>& globals,
                     bool advanceClock) {
    // ASSIMP-MECH-PAUSE-GATE-1: when the game is paused (advanceClock==false) freeze
    // BOTH the clip clock and the motion-driven clip selection, then fall through to
    // re-sample the pose at the frozen clipTimeSec. This re-bakes the SAME pose every
    // paused frame (geometry/skinning still runs) instead of striding in place.
    if (!advanceClock) s.visual.tick(s.visual.gait, 0);
    else { ++s.tick; s.cutAge += dt; }
    auto* preview = motion.preview ? mc2mechanim::previewAnimation : nullptr;
    bool adopted = false;
    mc2ground::AnchorStep bodyStep;   // this tick's body travel and turn, in the clip's frame: carries the planted feet
    if (preview) {
        const auto clip = mc2clip::resolveClip(preview->clip, s.activeClip,
            [&](std::string_view name) { return entryClipDurationSec(e, name).has_value(); });
        if (s.activeClip != clip) { s.activeClip = clip; s.clipTimeSec = 0; }
        s.durationSec = entryClipDurationSec(e, s.activeClip).value_or(0);
        s.mode = preview->loop ? mc2clip::Mode::Loop : mc2clip::Mode::Once;
        s.playRate = preview->playing ? preview->rate : 0;
        if (preview->seek >= 0) { s.clipTimeSec = preview->seek; preview->seek = -1; }
        if (preview->clips.empty()) for (unsigned i = 0; i < entryClipCount(e); ++i) {
            const std::string_view name = entryClipName(e, i);
            preview->clips.push_back({std::string(name), entryClipDurationSec(e, name).value_or(0)});
        }
    } else if (advanceClock && motion.preview) {
        const auto clip = mc2clip::previewClip(e.showcaseClip, entryClipCount(e) ? entryClipName(e, 0) : std::string_view(""),
            [&](std::string_view name) { return entryClipDurationSec(e, name).has_value(); });
        if (s.activeClip != clip) { s.activeClip = clip; s.clipTimeSec = 0; }
        s.durationSec = entryClipDurationSec(e, s.activeClip).value_or(1.0f);
        s.mode = mc2clip::Mode::Loop;
        s.playRate = 1.0f;
    } else if (advanceClock && e.pinnedClip.empty()) {
        float speed = 0.0f, turnRate = 0.0f;
        if (s.havePrev) {
            const float ddx = motion.px - s.prevPx, ddy = motion.py - s.prevPy;
            speed = sqrtf(ddx*ddx + ddy*ddy) / dt;
            float dh = motion.legHeadingDeg - s.prevHeading;
            while (dh > 180.0f) dh -= 360.0f;
            while (dh < -180.0f) dh += 360.0f;
            turnRate = dh / dt;
            // The sim moves the body along its heading before it turns (BattleMech::update, then updateDynamics), so the
            // travel is read in the frame of the last heading: forward (sin h, -cos h) is the clip's +Z, (cos h, sin h)
            // its +X. A world point turns back against the body's turn (hence minus).
            if (e.scale > 0.0f) {
                const float h = s.prevHeading * (3.14159265f / 180.0f);
                bodyStep.travel = glm::vec3(ddx * std::cos(h) + ddy * std::sin(h), 0.0f, ddx * std::sin(h) - ddy * std::cos(h)) / e.scale;
            }
            bodyStep.turn = -dh;
        }
        s.prevPx = motion.px; s.prevPy = motion.py; s.prevPz = motion.pz;
        s.prevHeading = motion.legHeadingDeg; s.havePrev = true;
        s.turnRate = turnRate; s.groundSpeed = speed;
        const bool standing = (motion.gestureId != 4 && motion.gestureId != 7 &&
                               motion.gestureId != 9 && motion.gestureId != 20);
        s.turnStreak = (standing && speed < 1.0f && fabsf(turnRate) > 12.0f) ? (s.turnStreak + 1) : 0;
        // P9: event clips (hits, falls, get-up, death, jump phases) switch at once and play
        // from their first frame; locomotion keeps the 4-frame debounce and its phase.
        const bool finished = (s.mode == mc2clip::Mode::Once) && s.clipTimeSec >= s.durationSec - 1e-4f;
        mc2clip::Choice want = mc2clip::select(motion.gestureId, speed, turnRate, s.turnStreak,
                                                     motion.destroyed, finished, s.activeClip.c_str(), s.phase);
        advanceVisual(e, s, motion.gestureId, dt, want.immediate ? std::string_view(want.clip) : std::string_view());
        want.clip = mc2clip::resolveClip(want.clip, s.activeClip,
            [&](std::string_view name) { return entryClipDurationSec(e, name).has_value(); }).data();
        want.clip = mc2clip::standingClip(want.clip,
            [&](std::string_view name) { return entryClipDurationSec(e, name).has_value(); }).data();
        // Forward gestures play the walk/run/sprint clip whose cadence (speed / stride, with the render stride gain) sits in
        // that gait's natural band for this mech's leg length (mc2clip::pickCadenceClip); the rate then follows from
        // stride and speed.
        if (motion.gestureId == mc2clip::kGestureWalk || motion.gestureId == mc2clip::kGestureRun) {
            static constexpr const char* kForward[3] = {"atlas_moveCoreWalkFwd", "atlas_moveCoreRunFwd", "atlas_moveCoreSprintFwd"};
            mc2clip::CadenceClip clips[3];
            std::optional<int> current;   // the forward clip playing now, if any
            float legLength = 0.0f;
            for (int i = 0; i < 3; ++i) {
                const auto curve = e.distanceCurves.find(kForward[i]);
                if (curve == e.distanceCurves.end() || !std::get<1>(*curve).valid()) continue;
                clips[i].name = kForward[i];
                clips[i].cycleWorld = std::get<1>(*curve).distance.back() * e.scale;
                const auto plant = e.plants.find(kForward[i]);
                if (plant != e.plants.end()) {
                    clips[i].maxGain = std::get<1>(*plant).maxGain;
                    legLength = std::max(legLength, std::get<1>(*plant).legLength);
                }
                const auto hold = e.clipHold.find(kForward[i]);
                clips[i].hold = hold != e.clipHold.end() && std::get<1>(*hold) >= mc2clip::kHoldClipLimit;
                if (s.activeClip == kForward[i]) current = i;
            }
            const float legMetres = legLength * e.scale / mc2mechscale::worldUnitsPerMetre;
            const auto pick = mc2clip::pickCadenceClip(clips, motion.gestureId == mc2clip::kGestureRun ? 1 : 0,
                motion.gestureSpeed, mc2clip::cadenceLegScale(legMetres), current);
            if (pick) want.clip = clips[*pick].name.data();
        }
        const auto cut = [&](std::string_view next) {
            ++s.cut;
            s.cutAge = 0;
            s.cutFade = mc2clip::fadeDuration(s.activeClip, next);
        };
        auto adopt = [&](const mc2clip::Choice& c, bool restart) {
            if (auto nd = entryClipDurationSec(e, c.clip)) {
                const float nextTime = mc2clip::locomotionPhase(s.clipTimeSec, s.durationSec, *nd);
                const bool keepPhase = s.locomotion && c.locomotion && !restart;
                // From a standing, one-shot or turn clip a locomotion clip starts at the phase whose stance already passes
                // under the feet as they are: the foot it has down stays, the other lifts (mc2ground::adoptionPhase).
                float entry = s.clipTimeSec;
                const auto plant = e.plants.find(c.clip);
                if (c.locomotion && !keepPhase && plant != e.plants.end()) {
                    std::vector<mc2skel::GpuBone> bones;
                    bool solved = evaluateEntryClip(e, s.activeClip, s.clipTimeSec * 30.0f, bones);
                    std::array<glm::vec3, 2> feet;
                    for (int side = 0; side < 2 && solved; ++side) {
                        const int bone = e.grounding.legs[side].foot;
                        solved = bone >= 0 && static_cast<size_t>(bone) < bones.size();
                        const auto& m = bones[std::max(bone, 0)].m;
                        feet[side] = glm::vec3(m[3], m[7], m[11]);
                    }
                    const float phase = solved ? mc2ground::adoptionPhase(std::get<1>(*plant), feet) : -1.0f;
                    if (phase >= 0.0f) entry = phase * *nd;
                }
                if (c.immediate || mc2clip::groundingRole(e.groundingRoles, c.clip) != mc2clip::groundingRole(e.groundingRoles, s.activeClip))
                    cut(c.clip);
                beginEntryFade(e, s);
                adopted = true;
                s.previousGain = s.strideGain;
                s.strideGain = 1.0f;
                s.activeClip = c.clip;
                s.durationSec = *nd > 1e-4f ? *nd : 1.0f;
                s.mode = c.mode;
                s.locomotion = c.locomotion;
                s.playRate = c.mode == mc2clip::Mode::Once
                    ? mc2clip::onceRate(c.clip, s.durationSec, motion.gestureFrames, motion.gestureRate) : 1.0f;
                if (c.locomotion) s.clipTimeSec = keepPhase ? nextTime : entry;
                else if (restart) s.clipTimeSec = 0.0f;
            }
            s.pendingStreak = 0;
        };
        if (s.activeClip == want.clip) {
            s.pendingStreak = 0;
            if (s.locomotion != want.locomotion) cut(want.clip);   // an event the pack has no clip for: the clip stays, its foot lock goes
            s.locomotion = want.locomotion;
        } else if (want.immediate || (s.activeClip == "atlas_moveJumpDownLand" && speed > 1.0f)) {
            adopt(want, true);
        } else {
            if (s.pendingClip == want.clip) ++s.pendingStreak;
            else { s.pendingClip = want.clip; s.pendingStreak = 1; }
            if (s.pendingStreak >= 4) adopt(want, s.mode == mc2clip::Mode::Once);
        }
        if (s.locomotion) {
            s.playRate = 1.0f;
            if (e.strideSpeed.contains(s.activeClip))
                s.playRate = mc2clip::strideRate(speed, e.strideSpeed.at(s.activeClip));
            if (e.strideSpeed.contains(s.previousClip))
                s.previousPlayRate = mc2clip::strideRate(speed, e.strideSpeed.at(s.previousClip));
            static unsigned strideLogTick = 0;
            if ((++strideLogTick % 120u) == 0 && mc2_diag::tagRequested("MECH_STRIDE"))
                mc2::fmt::print_err("[MECH_STRIDE] clip={} speed={:.1f} stride={:.1f} rate={:.2f} dt={:.4f}\n", s.activeClip, speed,
                    e.strideSpeed.contains(s.activeClip) ? e.strideSpeed.at(s.activeClip) : 0.0f, s.playRate, dt);
        }
        // Curves are in source metres. Convert measured ground travel using the
        // same pack scale as the skeleton. Both sides of a walk/run fade match it.
        const auto matchDistance = [&](std::string_view clip, float& time, float& rate, float gain) {
            const auto it = e.distanceCurves.find(std::string(clip));
            if (it == e.distanceCurves.end() || e.scale <= 0) return;
            const auto& [name, curve] = *it;
            time = curve.advanceWorld(time, speed * dt / gain, e.scale);
            rate = 0;
        };
        s.travelStep = 0.0f;
        s.strideGain = 1.0f;
        if (s.locomotion) {
            // Stride gain: lengthen a planted forward clip's stride so a light mech's cycle is not a shuffle.
            const auto curve = e.distanceCurves.find(s.activeClip);
            const auto plant = e.plants.find(s.activeClip);
            const bool forward = s.activeClip == "atlas_moveCoreWalkFwd" || s.activeClip == "atlas_moveCoreRunFwd" ||
                                 s.activeClip == "atlas_moveCoreSprintFwd";
            if (forward && curve != e.distanceCurves.end() && e.scale > 0) {
                const auto& [curveName, curveData] = *curve;
                const float cycleWorld = curveData.distance.empty() ? 0.0f : curveData.distance.back() * e.scale;
                float maxGain = 1.0f;
                if (plant != e.plants.end()) {
                    const auto& [plantName, plantTrack] = *plant;
                    maxGain = plantTrack.maxGain;
                }
                if (plant != e.plants.end() && curveData.valid() &&
                    (motion.gestureId == mc2clip::kGestureWalk || motion.gestureId == mc2clip::kGestureRun))
                    s.strideGain = mc2clip::strideGain(motion.gestureSpeed, cycleWorld, maxGain);
                static unsigned gainLogTick = 0;
                if (speed > 1.0f && cycleWorld > 0 && (++gainLogTick % 60u) == 0 && mc2_diag::tagRequested("MECH_STRIDE"))
                    mc2::fmt::print_err("[MECH_GAIN] chassis={} clip={} speed={:.1f} cycle_world={:.1f} gain={:.2f} max_gain={:.2f} cadence_hz={:.2f}\n",
                        e.sourcePath, s.activeClip, speed, cycleWorld, s.strideGain, maxGain, speed / (s.strideGain * cycleWorld));
            }
            matchDistance(s.activeClip, s.clipTimeSec, s.playRate, s.strideGain);
            if (curve != e.distanceCurves.end() && e.scale > 0) s.travelStep = speed * dt / s.strideGain;
        }
        if (!adopted) matchDistance(s.previousClip, s.previousClipTimeSec, s.previousPlayRate, s.previousGain);
    }
    const bool holdAtEnd = (preview || e.pinnedClip.empty()) && s.mode == mc2clip::Mode::Once;
    const float fadeFromSec = s.previousClipTimeSec;
    const auto fadeWeight = [&] {
        const float duration = mc2clip::fadeDuration(s.previousClip, s.activeClip);
        return duration > 0.0f ? std::clamp(s.fadeTimeSec / duration, 0.0f, 1.0f) : 1.0f;
    };
    const float fadeFromWeight = fadeWeight();
    if (advanceClock) {
        s.clipTimeSec = mc2clip::advanceClipTime(s.clipTimeSec, dt,
            (preview || e.pinnedClip.empty()) ? s.playRate : 1.0f, s.durationSec,
            holdAtEnd ? mc2clip::Mode::Once : mc2clip::Mode::Loop);
        if (!s.previousClip.empty() && !adopted) {
            s.previousClipTimeSec = mc2clip::advanceClipTime(s.previousClipTimeSec, dt,
                s.previousPlayRate, s.previousDurationSec,
                s.previousOnce ? mc2clip::Mode::Once : mc2clip::Mode::Loop);
            s.fadeTimeSec += dt;
        }
    }
    if (preview) {
        preview->active = s.activeClip; preview->time = s.clipTimeSec; preview->duration = s.durationSec;
        preview->paletteBones = static_cast<int>(e.invMWrest.size());
    }
    auto twist = e.torsoTwist;
    twist.degrees = motion.torsoYawDeg;
    const bool evaluated = evaluateEntryActorClip(e, s, globals, &twist);
    if (advanceClock) {
        // World lock: each planted foot stays where it touched down, through the body's travel and turn. A lock that
        // begins now starts from the feet of the pose as drawn (any fade from the last clip included).
        const auto plant = e.plants.find(s.activeClip);
        const bool locking = s.locomotion && plant != e.plants.end() && !std::get<1>(*plant).feet.empty();
        if (locking) {
            std::array<glm::vec3, 2> start{};
            bool haveStart = !s.anchorLocked && evaluated;
            for (int side = 0; side < 2 && haveStart; ++side) {
                const int bone = e.grounding.legs[side].foot;
                haveStart = bone >= 0 && static_cast<size_t>(bone) < globals.size();
                if (haveStart) start[side] = glm::vec3(globals[bone].m[3], globals[bone].m[7], globals[bone].m[11]);
            }
            // The pose still fading from the last clip has legs blended from both clips' (their lengths can be animated).
            mc2ground::FadeReach fade;
            if (!s.previousClip.empty() && !adopted && s.previousDurationSec > 0.0f)
                if (const auto from = e.plants.find(s.previousClip); from != e.plants.end())
                    fade = {&std::get<1>(*from), fadeFromSec / s.previousDurationSec, s.previousClipTimeSec / s.previousDurationSec,
                            fadeFromWeight, fadeWeight()};
            mc2ground::advanceAnchors(s.anchors, std::get<1>(*plant), s.clipTimeSec / s.durationSec, s.strideGain, bodyStep,
                                      s.anchorLocked, !adopted, haveStart ? &start : nullptr, fade, adopted ? -1.0f : s.tickEndPhase);
        }
        s.tickEndPhase = s.durationSec > 0.0f ? s.clipTimeSec / s.durationSec : -1.0f;
        s.anchorStep = bodyStep;
        s.anchorLocked = locking;
    }
    return evaluated;
}

// Build the GPU per-bone MODEL delta from sampled globals into s.modelDelta, plus the
// per-frame foot-ground lift into s.gpuLift.
void buildGpuModelDelta(const ImportedAnimEntry& e, ActorAnimState& s,
                        const std::vector<mc2skel::GpuBone>& globals) {
    mc2mechanim::sizeModelDelta(s.modelDelta, e.invMWrest.size());
    const size_t n = (globals.size() < e.invMWrest.size()) ? globals.size() : e.invMWrest.size();
    for (size_t i = 0; i < n; ++i) {
        aiMatrix4x4 D = (e.AS1 * rowMajorToAi(globals[i].m)) * e.invMWrest[i];
        aiToRowMajor(D, &s.modelDelta[i * 16]);
    }
    // Upright clips keep the static rest lift (a per-frame lowest point bobs each step).
    // Falls are played rotation-only, which drops their pelvis descent, so they are
    // grounded per frame instead: BT lowers the pelvis at runtime with GrounderIK too.
    const bool legsSolved = !e.grounding.legs[0].sole.empty() && !e.grounding.legs[1].sole.empty();
    const bool perFrame = mc2clip::liftFollowsPose(mc2clip::groundingRole(e.groundingRoles, s.activeClip), legsSolved);
    s.gpuLift = perFrame ? groundLift(e, globals) : e.restLift;
}
} // namespace

void mc2mechanim::TickImportedMechs(float dt, unsigned frameStamp, const MechMotion& motion,
                                    const void* actorKey, const void* typeKey, bool advanceClock,
                                    mc2::sim::ImportedAnimState* authoritative) {
    if (g_importedAnims.empty()) return;
    if (dt <= 0.0f) dt = 1.0f / 30.0f;   // defensive: never divide by zero below
    // Find the type entry for this actor's chassis (keyed by its TG_TypeMultiShape).
    ImportedAnimEntry* te = nullptr;
    for (ImportedAnimEntry& en : g_importedAnims)
        if (static_cast<const void*>(en.multi) == typeKey) { te = &en; break; }
    if (!te) return;
    ImportedAnimEntry& e = *te;

    {
        // PER-ACTOR: each actor instance advances its OWN clip + model-delta palette.
        ActorAnimState& s = e.actors[actorKey];
        if (authoritative) static_cast<mc2::sim::ImportedAnimState&>(s) = *authoritative;
        s.guest = motion.guest;
        if (!entryClipDurationSec(e, s.activeClip) ||
            !std::isfinite(s.durationSec) || s.durationSec <= 1e-4f) {
            // Restored state may refer to a clip absent from this scene.
            s.activeClip   = e.initialClip;
            s.durationSec  = e.initialDuration;
            s.clipTimeSec  = 0.0f;
            s.mode = mc2clip::Mode::Loop;
            s.locomotion = false;
        }
        if (s.lastFrame == frameStamp && !s.lastGlobals.empty()) return;
        s.lastFrame = frameStamp;
        thread_local std::vector<mc2skel::GpuBone> globals;
        globals.clear();
        if (sampleActorClip(e, s, dt, motion, globals, advanceClock)) {
            groundActorPose(e, s, globals, frameStamp, nullptr, motion.preview);
            s.lastGlobals.swap(globals);   // retain the previous buffer for the next sample
            mc2clip::publishPreviewPose(motion.preview, e.gpuMode,
                [&] { buildGpuModelDelta(e, s, s.lastGlobals); },
                [&] { rebakeImportedPresentation(e, s.lastGlobals); });
        }
        if (authoritative) *authoritative = static_cast<const mc2::sim::ImportedAnimState&>(s);
        // Prune despawned actors' states (untouched for a while).
        for (auto it = e.actors.begin(); it != e.actors.end(); ) {
            const auto& [pruneKey, pruneState] = *it;
            const unsigned age = frameStamp - pruneState.lastFrame;
            if (pruneKey != actorKey && mc2::guest::prunable(pruneState.guest, motion.guest, age, ACTOR_STATE_STALE_FRAMES))
                it = e.actors.erase(it);
            else ++it;
        }
        return;
    }


}

//=============================================================================
// Public entry point.
// Every (node, mesh) pair under the root with its accumulated world transform, in depth-first
// node order: the instance list a static import bakes (a mesh used by two nodes appears twice).
static void CollectMeshInstances(const aiNode* node, const aiMatrix4x4& parent,
                                 std::vector<std::tuple<unsigned, const aiNode*, aiMatrix4x4>>& out) {
	const aiMatrix4x4 world = parent * node->mTransformation;
	for (unsigned i = 0; i < node->mNumMeshes; ++i)
		out.emplace_back(node->mMeshes[i], node, world);
	if (!node->mNumMeshes && node->mMetaData && node->mMetaData->HasKey("mc2_anim_node"))
		out.emplace_back(~0u, node, world);
	for (unsigned c = 0; c < node->mNumChildren; ++c)
		CollectMeshInstances(node->mChildren[c], world, out);
}

static bool ContentNumber(const aiMetadata* metadata, unsigned index, float& out) {
    if (!metadata || index >= metadata->mNumProperties) return false;
    double d = 0; float f = 0; int32_t i = 0; uint64_t u = 0;
    if (metadata->Get(index, d)) out = static_cast<float>(d);
    else if (metadata->Get(index, f)) out = f;
    else if (metadata->Get(index, i)) out = static_cast<float>(i);
    else if (metadata->Get(index, u)) out = static_cast<float>(u);
    else return false;
    return std::isfinite(out);
}

static bool ContentVector(const aiMetadata* metadata, std::string_view key, glm::vec3& out) {
    aiMetadata values;
    return metadata && metadata->Get(std::string(key), values) && values.mNumProperties == 3 &&
        ContentNumber(&values, 0, out.x) && ContentNumber(&values, 1, out.y) && ContentNumber(&values, 2, out.z);
}

static float ContentScalar(const aiMetadata* metadata, std::string_view key, float fallback) {
    for (unsigned i = 0; metadata && i < metadata->mNumProperties; ++i)
        if (metadata->mKeys[i] == aiString(std::string(key))) { float value; return ContentNumber(metadata, i, value) ? value : fallback; }
    return fallback;
}

static void CollectContentSockets(const aiNode* node, mc2::content::Asset& asset) {
    const auto* md = node->mMetaData;
    aiString schema;
    if (S_strnicmp(node->mName.C_Str(), "SpotLight_", 10) == 0 || S_strnicmp(node->mName.C_Str(), "LitWin", 6) == 0) {
        mc2::content::Socket legacy;
        if (ContentVector(md, "mc2_pivot_tg_wu", legacy.position)) {
            legacy.name = legacy.parent = node->mName.C_Str();
            legacy.type = S_strnicmp(legacy.name.c_str(), "SpotLight_", 10) == 0 ? "spot" : "point";
            legacy.intensityClass = "legacy";
            asset.sockets.push_back(std::move(legacy));
        }
    }
    if (md && md->Get(std::string("mc2_light_schema"), schema) && schema == aiString("mc2-building-light/1")) {
        mc2::content::Socket socket;
        socket.name = node->mName.C_Str(); socket.parent = socket.name;
        aiString type, intensity;
        if (md->Get(std::string("mc2_light_type"), type)) socket.type = type.C_Str();
        if (md->Get(std::string("mc2_light_intensity_class"), intensity)) socket.intensityClass = intensity.C_Str();
        md->Get(std::string("mc2_light_active"), socket.active);
        md->Get(std::string("mc2_light_lights_out_on_destroy"), socket.lightsOutOnDestroy);
        if (ContentVector(md, "position_tg_wu", socket.position) && ContentVector(md, "direction_tg", socket.direction)) {
            ContentVector(md, "mc2_light_colour_linear", socket.colour);
            socket.range = ContentScalar(md, "range_wu", 0);
            socket.outerConeDegrees = ContentScalar(md, "mc2_light_outer_cone_degrees", 0);
            asset.sockets.push_back(std::move(socket));
        }
    }
    for (unsigned c = 0; c < node->mNumChildren; ++c) CollectContentSockets(node->mChildren[c], asset);
}

// A flagged empty node ({"extras": {"mc2_helper": true}}) opts a rigid mech glb into the stock-style node tree.
static bool IsRigHelper(const aiNode* node) {
	return node->mNumMeshes == 0 && node->mMetaData && node->mMetaData->HasKey("mc2_helper");
}

static bool HasRigHelperNodes(const aiNode* node) {
	if (IsRigHelper(node)) return true;
	for (unsigned c = 0; c < node->mNumChildren; ++c)
		if (HasRigHelperNodes(node->mChildren[c])) return true;
	return false;
}

// Parent-first list of the scene's mesh nodes and flagged helpers (the scene root itself is never listed).
static void CollectRigNodes(const aiNode* node, const aiNode* root, std::vector<const aiNode*>& out) {
	if (node != root && (node->mNumMeshes > 0 || IsRigHelper(node))) out.push_back(node);
	for (unsigned c = 0; c < node->mNumChildren; ++c) CollectRigNodes(node->mChildren[c], root, out);
}

long ImportGeometryFromFile(mc2::czstring path, TG_TypeMultiShape* out, bool autoGround, bool authoredColors,
                            bool bakeNodeTransforms, bool positiveYUp) {
	if (!path || !out) return -1;
	const int axis = positiveYUp ? 2 : s_gltfAxis();
	// Every .glb checks the native cook cache before any parse (S1). Only unskinned, self-contained
	// GLBs ever store under this key (see the staticParameters assignment after the parse), so a hit
	// is always a valid unskinned IR; skinned GLBs and external-buffer GLBs never hit.
	const bool staticGlb = std::string_view(path).ends_with(".glb");
	const std::string staticParameters = std::to_string(axis) + ":" + ContentFloatKey(s_gltfYoff()) + ":" +
		ContentFloatKey(s_gltfYawDeg()) + ":" + std::to_string(authoredColors) +
		(bakeNodeTransforms ? ":static-glb/5-pane-cells" : ":flat-glb/1");
	if (staticGlb) {
		mc2::content::Asset cached;
		cached.ground = autoGround ? 2 : 0;
		cached.parameters = staticParameters;
		if (mc2::content::loadCached(cached, path)) return out->BuildContentIR(std::move(cached), path);
	}
	const auto importT0 = std::chrono::steady_clock::now();
	auto impOwner = std::make_unique<Assimp::Importer>();
	Assimp::Importer& imp = *impOwner;
	auto io = std::make_unique<ContentIO>();
	auto* sources = io.get();
	imp.SetIOHandler(io.release());
	const aiScene* scene = imp.ReadFile(path, mc2mechanim::kImportPostProcessFlags);
	const auto readMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - importT0).count();
	mc2::content::addLap("assimp", static_cast<uint64_t>(readMs * 1e6));
	const auto convertT0 = std::chrono::steady_clock::now();

	if (!scene) {
		PAUSE(("[importer] %s: Assimp ReadFile failed: %s",
		       path, imp.GetErrorString()));
		return -1;
	}

	if (!ValidateScene(scene, path)) {
		return -1;
	}

	// BT2018-SKEL-ENGINE-1A: if the scene is skinned (a mech with a skeleton),
	// build the shared skeleton + rest-pose joint globals so each mesh-part can
	// be baked to the assembled bind pose below. Static GLB/props (no bones) skip
	// this entirely -> unchanged import path.
	SkelBake bake;
	// 1B-RUNTIME state (used only on the skinned mech path).
	std::vector<ImportPartRec> animParts;
	bool animateImport = false;
	float groundDyApplied = 0.0f;
	bool sceneHasBones = false;
	for (unsigned m = 0; m < scene->mNumMeshes; ++m)
		if (scene->mMeshes[m]->mNumBones > 0) { sceneHasBones = true; break; }
	if (sceneHasBones) {
		mc2skel::BuildSkeleton(scene, bake.names, bake.parents, bake.invBind);
		// BT2018-SKEL-ENGINE-1B: by default bake the REST (bind) pose. If
		// MC2_MECH_IMPORT_FORCE_CLIP=<clipName> is set (+ optional
		// MC2_MECH_IMPORT_FORCE_FRAME=<n>, default 0), bake that clip frame's pose
		// instead — a STATIC posed import (no per-frame runtime yet). Same joint-
		// global path (mc2skel::EvaluateClipGpuBones) the harness oracle uses, so
		// mech_bone_parity --clip/--frame proves they match. Unknown clip -> rest.
		const bool hasForceClip = !mc2::vfs::matchDataActive() && mc2::gate::isSet<"MC2_MECH_IMPORT_FORCE_CLIP">();
		const std::string forceClipStr = hasForceClip ? mc2::gate::str<"MC2_MECH_IMPORT_FORCE_CLIP">() : std::string();
		const char* fc = hasForceClip ? forceClipStr.c_str() : nullptr;
		if (mechImportGpuEnabled()) {
			// 1B-GPU: VBO must be the assembled REST pose (the runtime model delta is
			// relative to rest); ignore FORCE_CLIP for the static bake. The clip still
			// drives the per-frame palette at runtime.
			mc2skel::EvaluateRestGpuBones(scene, bake.names, bake.rest);
			if (fc) bake.forcedClip = fc;   // FORCE_CLIP still pins the runtime clip
			MECH_SKEL_TRACE("file='%s' GPU mode -> REST bake (runtime model-delta palette)", path);
		} else if (fc) {
			int ff = 0;
			ff = mc2::gate::get<"MC2_MECH_IMPORT_FORCE_FRAME">();
			double bt = 0, bd = 0;
			if (mc2skel::EvaluateClipGpuBones(scene, fc, static_cast<float>(ff), bake.names, bake.rest, &bt, &bd)) {
				bake.forcedClip = fc;
				bake.forcedFrame = ff;
				MECH_SKEL_TRACE("file='%s' FORCE_CLIP='%s' frame=%d (t=%.1f/%.1f) -> posed bake", path, fc, ff, bt, bd);
			} else {
				mc2skel::EvaluateRestGpuBones(scene, bake.names, bake.rest);
				MECH_SKEL_TRACE("file='%s' FORCE_CLIP='%s' NOT FOUND -> rest pose", path, fc);
			}
		} else {
			mc2skel::EvaluateRestGpuBones(scene, bake.names, bake.rest);
		}
		for (size_t i = 0; i < bake.names.size(); ++i) bake.nameIdx[bake.names[i]] = static_cast<int>(i);
		bake.active = !bake.names.empty();
		float chassisHeight = 0.0f;
		bake.atlasStack = PackageDeclaresAtlasStack(path, chassisHeight);
		// 1B-RUNTIME / 1C: opt-in gate enables per-frame animation. With a forced
		// clip it loops that one clip (1B); without, the clip is chosen each frame
		// from the mech's movement (1C). Gate off → static bind/posed bake stands.
		animateImport = mechImportAnimateEnabled() || mechImportGpuEnabled();

		// Qualified import packages use chassis heights and the vertical bind extent.
		// Preserve the legacy scale for simulation sockets; clocks follow visible stride.
		if (bake.active) {
			const float simHeight = mc2::vfs::matchDataActive() ? 50.0f : mc2::gate::get<"MC2_MECH_SKEL_HEIGHT">();
			const float targetH = chassisHeight > 0.0f ? chassisHeight : simHeight;
			float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
			for (unsigned m = 0; m < scene->mNumMeshes; ++m) {
				const aiMesh* me = scene->mMeshes[m];
				if (me->mNumBones == 0 || skelMeshDropped(me->mName.C_Str())) continue;
				auto it = bake.nameIdx.find(me->mBones[0]->mName.C_Str());
				if (it == bake.nameIdx.end()) continue;
				const auto& [boneName, boneIdx] = *it;
				const float* rm = bake.rest[boneIdx].m;
				const aiMatrix4x4& off = me->mBones[0]->mOffsetMatrix;
				for (unsigned v = 0; v < me->mNumVertices; ++v) {
					aiVector3D p = applyRowMajor16(rm, off * me->mVertices[v]);
					float c[3] = {p.x, p.y, p.z};
					for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], c[k]); hi[k] = std::max(hi[k], c[k]); }
				}
			}
			float ext = 0.0f;
			for (int k = 0; k < 3; ++k) ext = (hi[k] - lo[k] > ext) ? (hi[k] - lo[k]) : ext;
			if (ext > 1e-6f) bake.simScale = simHeight / ext;
			if (chassisHeight > 0.0f) ext = hi[1] - lo[1]; // glTF Y-up, not weapon span
			if (ext > 1e-6f) bake.scale = targetH / ext;
			MECH_SKEL_TRACE("file='%s' SKINNED: bones=%zu bindExtent=%.4f scale=%.2f -> targetH=%.1f",
			                path, bake.names.size(), ext, bake.scale, targetH);
		}

		// MECH-BONE-PARITY-GATE-1: dump the engine's REST joint-global bone
		// matrices (the same mc2skel output the bake consumes) as JSON when
		// MC2_MECH_SKEL_BONE_DUMP=<path> is set. Same shape as the harness
		// `gpu-bones --rest` output, so a diff script can prove the engine and the
		// CLI oracle compute identical bones (and, in 1B, identical per-frame).
		if (mc2::gate::isSet<"MC2_MECH_SKEL_BONE_DUMP">()) {
			const std::string dumpPathStr = mc2::gate::str<"MC2_MECH_SKEL_BONE_DUMP">();
			const char* dumpPath = dumpPathStr.c_str();
			if (FILE* bf = fopen(dumpPath, "w")) {
				double sum = 0.0;
				for (const auto& b : bake.rest) for (const auto mElem : b.m) sum += mElem;
				const char* clipLabel = bake.forcedClip.empty() ? "rest" : bake.forcedClip.c_str();
				mc2::fmt::print(bf, "{{\n  \"clip\": \"{}\",\n  \"frame\": {:d},\n  \"boneCount\": {:d},\n  \"checksum\": {:.6f},\n  \"bones\": [\n", mc2::fmt::safe(clipLabel), mc2::fmt::as_i32(bake.forcedFrame), mc2::fmt::as_size(bake.names.size()), sum);
				for (size_t i = 0; i < bake.names.size(); ++i) {
					mc2::fmt::print(bf, "    {{\"index\": {:d}, \"name\": \"{}\", \"m\": [", mc2::fmt::as_size(i), bake.names[i].c_str());
					for (int k = 0; k < 16; ++k) mc2::fmt::print(bf, "{}{:.6f}", mc2::fmt::safe(k ? ", " : ""), bake.rest[i].m[k]);
					mc2::fmt::print(bf, "]}}{}\n", mc2::fmt::safe(i + 1 < bake.names.size() ? "," : ""));
				}
				mc2::fmt::print(bf, "  ]\n}}\n");
				fclose(bf);
				MECH_SKEL_TRACE("bone dump -> %s (boneCount=%zu checksum=%.6f)",
				                dumpPath, bake.names.size(), sum);
			}
		}
	}

	mc2::content::Asset asset;
	asset.ground = autoGround ? 2 : 0;
    asset.parameters = std::to_string(axis) + ":" + ContentFloatKey(s_gltfYoff()) + ":" +
        ContentFloatKey(s_gltfYawDeg()) + ":" + std::to_string(authoredColors) + ":" + std::to_string(bakeNodeTransforms) +
        ":" + bake.forcedClip + ":" + std::to_string(bake.forcedFrame) + ":" + ContentFloatKey(bake.scale);
    if (bakeNodeTransforms) asset.parameters += ":nested-pivots/1:windows/3-pane-cells";
    std::sort(sources->dependencies.begin(), sources->dependencies.end());
    for (const auto& [dependencyPath, digest] : sources->dependencies)
        asset.parameters += ":" + std::to_string(digest);
    // Skinned imports keep their skeleton/clip path; they never populate the
    // static cache namespace that can bypass scene decoding.
    // Self-contained means the main file is the only dependency Assimp opened.
    if (staticGlb && !bake.active && sources->dependencies.size() <= 1) asset.parameters = staticParameters;
    if (!bake.active && mc2::content::loadCached(asset, path))
        return out->BuildContentIR(std::move(asset), path);
    CollectContentSockets(scene->mRootNode, asset);
	if (bake.active) {
		// SKINNED MECH: merge every intact baked part into ONE shape (the proven
		// static-GLB structure). Per-mesh shapes would leave dropped parts as empty
		// NULL-vertex shapes that crash the mech GPU/recipe path.
		asset.nodes.resize(1);
		// Mech skin = texture SLOT 0 (resetPaintScheme binds slot 0). The skinned
		// GLB lists blip atlases at material 0/1, so build a single-slot list with
		// the BASE atlas (the intact body's material) at slot 0; all merged tris
		// reference slot 0. (Weapons/second-atlas mechs are a later slice.)
		// Pick the variant skin (Widow/BHA/SLDF) over the plain Base when a GLB ships
		// both. A skin material name contains the variant token ("widow"/"bha"/"sldf");
		// base is plain "<chassis>_base". First skinned mesh sets a fallback; the scan
		// keeps going and upgrades to a variant if one shows up.
		auto isVariantMat = [](mc2::czstring mn){
			if (!mn) return false;
			std::string s(mn); for (char& c : s) c = static_cast<char>(tolower(c));
			return s.find("widow") != std::string::npos
			    || s.find("bha")   != std::string::npos
			    || s.find("sldf")  != std::string::npos;
		};
		std::string baseTex = "NULLTXM";
		bool gotVariant = false;
		// Otherwise the texture covering the most vertices wins: the first skinned part can
		// be a weapon-atlas sub-primitive (Raven's forearm), which left the body untextured.
		std::map<std::string, unsigned> texVerts;
		for (unsigned m = 0; m < scene->mNumMeshes; ++m) {
			const aiMesh* me = scene->mMeshes[m];
			if (me->mNumVertices == 0 || me->mNumBones == 0 || skelMeshDropped(me->mName.C_Str())) continue;
			const aiMaterial* mat = scene->mMaterials[me->mMaterialIndex];
			aiString matName; mat->Get(AI_MATKEY_NAME, matName);
			auto nm = MaterialTextureName(scene, mat);
			if (!nm) continue;
			if (isVariantMat(matName.C_Str())) { baseTex = *nm; gotVariant = true; break; }
			texVerts[*nm] += me->mNumVertices;
		}
		if (!gotVariant) {
			// std::map order + max_element's first-maximum: lexical first on equal counts.
			unsigned best = 0;
			for (const auto& [texName, count] : texVerts)
				if (count > best) std::tie(best, baseTex) = std::tie(count, texName);
		}
		asset.materials.push_back({baseTex, false});
		MECH_SKEL_TRACE("file='%s' mech skin slot0 tex='%s'", path, baseTex.c_str());
		// 1B-RUNTIME: when animating, capture each part's layout so the merge can be
		// registered for per-frame re-bake (requires a valid forced clip).
		if (animateImport) bake.recParts = &animParts;
		long r = PopulateMergedSkinnedShape(scene, asset, bake);
		if (r != 0) return r;
	} else if (bakeNodeTransforms) {
	// Static override: one TG_TypeShape per (node, mesh) instance with its world transform baked.
	std::vector<std::tuple<unsigned, const aiNode*, aiMatrix4x4>> instances;
	CollectMeshInstances(scene->mRootNode, aiMatrix4x4(), instances);
	asset.nodes.resize(instances.size());
	BuildTextureList(scene, asset);
	for (size_t i = 0; i < instances.size(); ++i) {
		const auto& [meshIdx, node, world] = instances[i];
		if (meshIdx == ~0u) {
			auto& helper = asset.nodes[i];
			helper.name = node->mName.C_Str(); helper.parent = "None"; helper.helper = true;
			helper.center = helper.relativeCenter = toMC2Pos(aiVector3D(world.a4, world.b4, world.c4), axis);
			if (node->mParent && node->mParent->mMetaData && node->mParent->mMetaData->HasKey("mc2_anim_node")) {
				helper.parent = node->mParent->mName.C_Str();
				helper.relativeCenter = toMC2Pos(aiVector3D(node->mTransformation.a4, node->mTransformation.b4, node->mTransformation.c4), axis);
			}
			continue;
		}
		long r = ImportShapeFromMesh(scene, meshIdx, asset.nodes[i], nullptr, nullptr,
		                             authoredColors, node, &world, axis);
		if (r != 0) {
			return r;
		}
	}
	} else if (HasRigHelperNodes(scene->mRootNode)) {
	// RIGGED RIGID MECH (mod-chassis-1): a glTF whose empty nodes carry extras {"mc2_helper": true} is a
	// stock-style node tree. Every mesh node becomes a shape, every flagged empty node a helper (joint pivot,
	// weapon/smoke/foot socket), in parent-first order and named as in the .tgl, so the host's .agl clips bind by name.
	BuildTextureList(scene, asset);
	std::vector<const aiNode*> rig;
	CollectRigNodes(scene->mRootNode, scene->mRootNode, rig);
	for (const aiNode* node : rig) {
		const char* parentName = (node->mParent && node->mParent != scene->mRootNode && node->mParent->mName.length > 0)
			? node->mParent->mName.C_Str() : "None";
		if (node->mNumMeshes == 0) {
			aiVector3D pos, scl; aiQuaternion rot;
			node->mTransformation.Decompose(scl, rot, pos);
			mc2::content::Node& helper = asset.nodes.emplace_back();
			helper.name = node->mName.C_Str(); helper.parent = parentName; helper.helper = true;
			helper.center = helper.relativeCenter = toMC2Pos(pos, axis);
			continue;
		}
		for (unsigned k = 0; k < node->mNumMeshes; ++k) {
			mc2::content::Node& shape = asset.nodes.emplace_back();
			long r = ImportShapeFromMesh(scene, node->mMeshes[k], shape, nullptr, nullptr, authoredColors, node);
			if (r != 0) return r;
		}
	}
	} else {
	// Allocate the multi-shape's listOfTypeShapes[] and per-slot TG_TypeShape
	// instances. One Assimp mesh → one TG_TypeShape (MVP; LODs not embedded).
	asset.nodes.resize(scene->mNumMeshes);

	// Build the multi-shape's TG_Texture[] before populating shapes — the
	// per-shape TG_TinyTexture wiring (CreateListOfTextures) reads from the
	// multi-shape table.
	BuildTextureList(scene, asset);

	// Vertex-tight box: reset to empty extremes, then each ImportShapeFromMesh
	// expands min/max over its vertices; ComputeBoundingBox finalizes below.

	// Populate each shape from its mesh.
	for (unsigned i = 0; i < scene->mNumMeshes; i++) {
		long r = ImportShapeFromMesh(scene, i, asset.nodes[i], nullptr,
		                             bake.active ? &bake : nullptr, authoredColors);
		if (r != 0) {
			return r;
		}
	}
	}  // end else (non-skinned per-mesh path)

	if (bake.active) {
		MECH_SKEL_TRACE("file='%s' bones=%zu imported_parts=%d single_bone=%d "
		                "offset_baked=%d dropped=%d selected_clip=bindpose",
		                path, bake.names.size(), bake.importedParts,
		                bake.partsSingleBone, bake.partsOffsetBaked, bake.droppedParts);
	}

	mc2::content::addLap("convert", static_cast<uint64_t>(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - convertT0).count()));
	if (out->BuildContentIR(std::move(asset), path, &groundDyApplied) != NO_ERR) return -1;
	if (autoGround && !bake.simVertices.empty()) {
		float minY = 1e30f;
		for (const auto& p : bake.simVertices) minY = std::min(minY, p.y);
		bake.simGroundDy = -minY;
	}

	// 1B-RUNTIME: register the merged skinned mech for per-frame re-bake. After
	// auto-ground so the stored offset matches the static pose. Reuses the forced
	// clip as the loop. Keeps its own Assimp scene alive (session lifetime).
	if (animateImport && bake.active && !animParts.empty())
		RegisterImportedAnim(path, out, bake, animParts, groundDyApplied, impOwner, sources->dependencies);

	SPEW(("ASSIMP", "%s: %u meshes, %u materials imported",
	      path, scene->mNumMeshes, scene->mNumMaterials));
	if (mc2_diag::tagRequested("MECH_IMPORT"))
		mc2::fmt::print_err("[MECH_IMPORT] timing '{}': Assimp ReadFile {:.0f} ms, import total {:.0f} ms\n", path, readMs,
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - importT0).count());
	return 0;
}

#endif // ENABLE_ASSIMP_IMPORTER
