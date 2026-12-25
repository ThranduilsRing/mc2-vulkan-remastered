// TREE-TT-3: tetrahedral canopy proxy casters (plan TREE-BVH-TETRA-1219 section 3). Included by rt_sun_shadow.slang after the sunParams block.
// A tree type's coarse hull is a NON-OPAQUE triangle geometry in its own TLAS instance (mask 0x40, custom index = the type's table slot).
// Every back-facing hull candidate is a place the ray LEAVES the canopy; from there the ray is walked backwards through the tets by face
// adjacency (the exit-face test of Maria et al. 2017: three Plucker side products of the ray against the face edges, fixed operation count),
// summing sigma * chord until the walk leaves the hull or reaches the ray start. A ray that starts inside the canopy (a tree receiver) therefore
// needs no point location. T = exp(-sum); at T < 0.02 the query ends. The walk is capped at kTetStepCap steps; the cap leaves T as it is (a light
// leak, never a hang).
//
// Data (sunTetData, binding 17, uint words): per table slot 4 words {vertWord, tetWord, hullTetWord, tetCount}, then per type verts (3 floats),
// tets (9 words: 4 vertex ids, 4 neighbour ids across the face opposite vertex f, sigma bits; every tet has positive volume) and hullTet (the tet
// behind each hull triangle). The host (vk_rt_scene.cpp) writes it from tools/tree_foliage_cook.py's .tetproxy.bin.
static const int kTetStepCap = 64;
static const uint kTetMask = 0x40u;
static const int3 kTetFace[4] = { int3(1, 2, 3), int3(0, 3, 2), int3(0, 1, 3), int3(0, 2, 1) };   // outward-wound triangle opposite vertex f

// sunTetData (StructuredBuffer<uint>, binding 17 of the sun set, vk_rt_descriptors.h kSunShadowBindings) is declared by the includer next to the other sun bindings.
uint tetWord(uint index) { return sunTetData[index]; }
float3 tetVert(uint vertWord, uint v) {
    uint at = vertWord + v * 3u;
    return float3(asfloat(tetWord(at)), asfloat(tetWord(at + 1u)), asfloat(tetWord(at + 2u)));
}
float side(float3 a, float3 b, float3 o, float3 d) { return dot(d, cross(a - o, b - o)); }

// Optical depth (model units) of the reversed ray o + s d from inside tet `start`, up to model-space distance `maxS`.
float tetWalkDepth(uint vertWord, uint tetWord0, uint start, float3 o, float3 d, float maxS) {
    float tau = 0.0, sPrev = 0.0;
    uint t = start;
    for (int step = 0; step < kTetStepCap; ++step) {
        uint at = tetWord0 + t * 9u;
        uint4 vid = uint4(tetWord(at), tetWord(at + 1u), tetWord(at + 2u), tetWord(at + 3u));
        float3 p[4] = { tetVert(vertWord, vid.x), tetVert(vertWord, vid.y), tetVert(vertWord, vid.z), tetVert(vertWord, vid.w) };
        int face = -1;
        [unroll] for (int f = 0; f < 4; ++f) {
            int3 q = kTetFace[f];
            if (face < 0 && side(p[q.x], p[q.y], o, d) >= 0.0 && side(p[q.y], p[q.z], o, d) >= 0.0 && side(p[q.z], p[q.x], o, d) >= 0.0) face = f;
        }
        if (face < 0) return tau;   // the ray start is not inside this tet (grazing): stop, no occlusion added
        int3 q = kTetFace[face];
        float3 n = cross(p[q.y] - p[q.x], p[q.z] - p[q.x]);
        float den = dot(n, d);
        float sExit = den > 1e-12 ? dot(n, p[q.x] - o) / den : maxS;
        sExit = min(max(sExit, sPrev), maxS);
        tau += asfloat(tetWord(at + 8u)) * (sExit - sPrev);
        sPrev = sExit;
        int next = asint(tetWord(at + 4u + uint(face)));
        if (next < 0 || sExit >= maxS) return tau;   // left the hull, or reached the ray start
        t = uint(next);
    }
    return tau;   // step cap: T unchanged beyond it
}

// FOLIAGE-LAB S, stand-in B (sunTreesPresent bit 2): the species' proxy is ~70 alpha-masked quads. Slot words {vertWord, maskWord, res, cards}; the quad
// k holds triangles 2k (corners 0,1,2) and 2k+1 (corners 0,2,3) with uv (0,0) (1,0) (1,1) (0,1); one alpha byte per texel, four to a word.
float rtTreeCardTransmittance(float3 origin, float3 dir, float rayEnd) {
    RayDesc ray = { origin, 0.5, dir, rayEnd };
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(sunPropTlas, RAY_FLAG_NONE, kTetMask, ray);
    while (query.Proceed()) {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        uint slot = query.CandidateInstanceID() * 4u;
        uint maskWord = tetWord(slot + 1u), res = tetWord(slot + 2u);
        uint prim = query.CandidatePrimitiveIndex();
        float2 b = query.CandidateTriangleBarycentrics();
        float2 uv = (prim & 1u) == 0u ? float2(b.x + b.y, b.y) : float2(b.x, b.x + b.y);   // tri 0: v1=(1,0) v2=(1,1); tri 1: v1=(1,1) v2=(0,1)
        uint ix = min(uint(uv.x * float(res)), res - 1u), iy = min(uint(uv.y * float(res)), res - 1u);
        uint texel = (prim >> 1u) * res * res + iy * res + ix;
        if (((tetWord(maskWord + (texel >> 2u)) >> ((texel & 3u) * 8u)) & 255u) != 0u) query.CommitNonOpaqueTriangleHit();
    }
    return query.CommittedStatus() != COMMITTED_NOTHING ? 0.0 : 1.0;
}

// Transmittance of the sun ray through every proxy canopy on it: 1 clear, 0 blocked.
float rtTreeTetTransmittance(float3 origin, float3 dir, float rayEnd) {
    if ((sunParams.sunTreesPresent & 2u) == 0u) return 1.0;   // bit 1 of sunTreesPresent: the proxy casters are published
    if ((sunParams.sunTreesPresent & 4u) != 0u) return rtTreeCardTransmittance(origin, dir, rayEnd);
    RayDesc ray = { origin, 0.5, dir, rayEnd };
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(sunPropTlas, RAY_FLAG_NONE, kTetMask, ray);
    float transmittance = 1.0;
    while (query.Proceed()) {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE || query.CandidateTriangleFrontFace()) continue;   // entries are walked from their exit
        uint slot = query.CandidateInstanceID() * 4u;
        uint vertWord = tetWord(slot), tetWord0 = tetWord(slot + 1u), hullWord = tetWord(slot + 2u);
        uint start = tetWord(hullWord + query.CandidatePrimitiveIndex());
        float3x4 w2o = query.CandidateWorldToObject3x4();
        float tExit = query.CandidateTriangleRayT();
        float3 dObj = mul((float3x3)w2o, dir);
        float3 pExit = mul(w2o, float4(origin + dir * tExit, 1.0));
        float scale = length(dObj);
        // Back off the hull face by a hair so the start point is inside its tet; sigma is per model unit, s counts model units.
        float eps = 1e-3 * scale;
        float3 d = -dObj / scale;
        float maxS = max(0.0, (tExit - ray.TMin) * scale);
        float tau = tetWalkDepth(vertWord, tetWord0, start, pExit + d * eps, d, max(0.0, maxS - eps));
        transmittance *= exp(-tau);
        if (transmittance < 0.02) query.CommitNonOpaqueTriangleHit();
    }
    return query.CommittedStatus() != COMMITTED_NOTHING ? 0.0 : transmittance;
}
