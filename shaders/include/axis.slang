// Z-up MC2 world frame <-> Y-up frame: (x, y, z) -> (-x, z, y).
//
// Native Slang twin of axis.hglsl (kept for the remaining GLSL consumers) -- SLANG-CONVERT batch 05.
// Semantically identical to shaders/vulkan/terrain/axis.slang (verified body-for-body).
//
// NAMING TRAP (it produced 8c498015c, which read the mech normal's .y as up): the shader sources call the Y-up
// frame (x = -east, y = up, z = north) "Stuff" (bone matrices, prop/mech shapeToWorld, IblShCoeffs) and the Z-up
// frame (x = east, y = north, z = elevation) "MC2 world" (what worldToClipGL consumes). The position and the
// normal of mc2ToRender(stuffVec) are therefore in the Z-up MC2 world frame: UP IS .z THERE.
// Pinned by tests/unit/test_mech_up_axis.cpp.
//
// WHY one conversion for both directions: the permutation is an involution. Applying it
// twice gives (-(-x), y, z) = (x, y, z), so the spelling that takes a vector of one frame
// to the other is also the one that brings it back. mc2ToRender / renderToMc2 carry the same body and exist
// so that a call site says which way it is going.
//
// The C++ twin is RenderCore/axis_convert.h and the matrix form is
// mc2xform::makeAxisSwapMC2toGL() (mclib/xform_conventions.cpp); a doctest holds all three
// to the same answer on the basis vectors. Do not re-type the triple at a call site:
// tools/axis_swizzle_ratchet.py counts hand-written copies and lets the count only fall.

float3 mc2ToRender(float3 v) { return float3(-v.x, v.z, v.y); }
float3 renderToMc2(float3 v) { return mc2ToRender(v); }
