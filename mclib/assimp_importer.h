// assimp_importer.h — Track D Assimp-backed FBX/GLB mech importer.
//
// Public surface for the import path. When ENABLE_ASSIMP_IMPORTER is OFF the
// header still compiles (decls are gated) so call sites can include without
// `#ifdef`s; in that mode `LoadFromFile` falls through to the legacy ASE path.
//
// Spec: docs/superpowers/specs/2026-04-27-assimp-mech-importer-design.md
// Plan: docs/superpowers/plans/2026-04-27-assimp-mech-importer.md
//
// Architectural invariant: import terminates at the existing TG_TypeMultiShape
// runtime structures. Rendering is downstream and unchanged. No Assimp types
// are exposed in TG_* class headers.
#pragma once
#include "mc2_czstring.h"

#ifdef ENABLE_ASSIMP_IMPORTER

class TG_TypeMultiShape;

// Import geometry from a GLB or FBX file into an already-constructed
// TG_TypeMultiShape. Returns NO_ERR on success, -1 on failure.
//
// `path` is the full path to the source file (with extension). The TG_TypeMultiShape
// must be freshly constructed (init() called); the importer populates numTG_TypeShapes,
// listOfTypeShapes, listOfTextures, numTextures, and bounding box.
//
// Coordinate transform: source -> MC2 axis flip (mc2.x = -src.x, mc2.y = src.z,
// mc2.z = src.y) applied to positions and normals per Section 6 of spec.
// V-flip (v_mc2 = 1.0 - v_src) applied to UV coordinates.
//
// MVP scope (geometry-only): no animation, no LOD swap, no shadow mesh,
// no shared-gesture aliasing. Texture handles initialised to sentinel values
// (0xffffffff) and resolved later by the engine's legacy texture manager — the
// importer must NOT cache live gosTextureHandle values (memory:
// mc2_texture_handle_is_live.md).
// autoGround: when true (default), apply MC2_GLTF_GROUND base-snapping (for trees /
// pivot-centered authored meshes). Pass false for stock-derived staticprop overrides
// (cooked from .tgl) — they already carry the stock pivot; grounding would shift them.
// authoredColors preserves stock lighting tags carried by COLOR_0 in reviewed
// prop packages. False retains the existing white-seed behavior for all imports.
// bakeNodeTransforms (static-prop / building overrides): every (node, mesh) instance
// becomes one shape with the node's WORLD transform baked into positions/normals, so
// hierarchy, node TRS and mesh instancing survive. Off for mechs, whose node
// translations are animation pivots.
long ImportGeometryFromFile(mc2::czstring path, TG_TypeMultiShape* out, bool autoGround = true,
                            bool authoredColors = false, bool bakeNodeTransforms = false,
                            bool positiveYUp = false);

#include <string_view>
#include "pose_carry.h"

namespace mc2mechanim {
// The pose of one imported mech as really drawn, read after BOTH drawing paths (the loop and the solved clip). The viewer, the
// FOOT_DRIFT audit and the all-mech check read only this. Built only while an observer is set or the audit asks; the pointers
// are valid during the callback.
struct DrawnPose {
    const void* actor = nullptr;   // the drawn instance
    std::string_view clip;         // the clip that dominates the picture
    float phase = 0;               // its loop position, 0..1
    float clipSeconds = 0;         // its length at rate 1
    bool loop = false;             // true: the drawn loop (no world anchor); false: the solved clip with its anchors
    float scale = 1;               // clip units to world units
    float rootHeight = 0;          // world lift of the whole body (world units)
    int jointCount = 0;
    const float* joints = nullptr; // jointCount row-major 4x4 globals, clip space (Y up, +Z fore)
    int soleCount[2] = {0, 0};
    const float* sole[2] = {nullptr, nullptr};   // per foot, soleCount xyz triplets in world units: x, HEIGHT above ground (root lift in), z fore
    float groundSpeed = 0;         // the body's ground speed this tick (world units/s)
    // The finished pose as joints to the parent over the whole node tree, torso twist taken out again. Only while an observer is set.
    // The drawn matrices are the truth: the joints are composed again and, when that misses a drawn bone by more than 0.01 in
    // degrees, units or scale (a shear t, r, s cannot hold), carryable is false.
    const mc2carry::Pose* finished = nullptr;
    float poseLift = 0;            // the body's lift from the feet (world units)
    float slopeLift = 0;           // the fallen body's lift from the slope (world units)
    float time = 0;                // presentation time: elapsed simulation seconds, picture interpolation in
    bool carryable = false;
    float missDegrees = 0, missUnits = 0, missScale = 0;   // the largest miss of the composed joints against the drawn bones
};
using PoseObserver = void (*)(void* context, const DrawnPose&);
// One observer for the process (nullptr removes it). Costs nothing when none is set.
void SetPoseObserver(PoseObserver observer, void* context);
// Observed poses that were not carryable so far (process total).
unsigned UncarryablePoseCount();
}

#endif // ENABLE_ASSIMP_IMPORTER
