// Impact box decal fragment: reconstructs the surface under the pixel from the shared scene depth, keeps it when it lies in
// the decal box, belongs to a surface class the decal affects and faces the shot, then
//   mode 0 (multiply): scene *= decal albedo ratio x char tint x relight ratio of the perturbed normal (the deformation)
//   mode 1 (additive): scene += cooling emissive glow (hot decals only)
// The multiply edits the material response before the later frame composition (screen shadow, fog, tone mapping) and needs
// no knowledge of how the surface was lit: a darker albedo scales diffuse light linearly.
#version 450

#extension GL_GOOGLE_include_directive : require
#include "include/impact_decal_common.glsl"
#define PREC highp
#define TERRAIN_RESOURCE_SET 1
#define TERRAIN_OBJECT_RECEIVER 1
#include "include/terrain_frame_vk.glsl"
layout(set = 0, binding = 0) uniform sampler2D sceneDepth;
layout(set = 0, binding = 1) uniform sampler2D sceneNormal;       // .a = surface class
layout(set = 0, binding = 2) uniform sampler2DArray surfaceAtlas; // r albedo*0.5, g emissive, b char, a coverage
layout(set = 0, binding = 3) uniform sampler2DArray normalAtlas;  // rg tangent normal, b height, a roughness
layout(push_constant) uniform ImpactPC { uint mode; } pc;

layout(location = 0) flat in uint vInstance;
layout(location = 0) out vec4 oColor;

vec3 surfaceAt(ivec2 p) {
    p = clamp(p, ivec2(0), ivec2(F.screen.xy) - 1);
    float depth = texelFetch(sceneDepth, p, 0).r;
    vec2 ndc = (vec2(p) + 0.5) * F.screen.zw * 2.0 - 1.0;
    vec4 w = F.invViewProj * vec4(ndc, depth, 1.0);
    return w.xyz / w.w;
}

vec3 craterPool(vec3 P, vec3 N, vec3 macroN) {
    float contact = 0.;
    return tlp_terrainPoolLight(P, uT.numPoolLights, uT.lightGridDim,
        vec2(uT.lightGridMinX, uT.lightGridMinY), vec2(uT.lightGridInvCellX, uT.lightGridInvCellY),
        uT.lightPoolSoft, uT.lightPoolMoverDim, uT.lightPoolMoverScale, uT.lightPoolMoverMax,
        uT.lightPoolCompress, 0., contact, N, macroN, false, 0.);
}

void main() {
    ImpactDecal D = decals.d[vInstance];
    ivec2 ip = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(sceneDepth, ip, 0).r;
    vec3 P = surfaceAt(ip);

    // Decal-local coordinates, [-1, 1]^3 inside the box.
    vec3 rel = P - D.v[0].xyz;
    vec3 l = vec3(dot(rel, D.v[4].xyz), dot(rel, D.v[5].xyz), dot(rel, D.v[6].xyz));

    // Surface class from the scene normal target's alpha: terrain 1.0, props 0.1875..0.25, units/shapes 0.
    float classA = texelFetch(sceneNormal, ip, 0).a;
    uint classBit = classA > 0.75 ? 1u : (classA > 0.1 ? 2u : 4u);
    uint affect = uint(D.v[6].w + 0.5);
    float kind = floor(D.v[3].w), age = fract(D.v[3].w) * 10.;
    // A single soft smoke puff above the impact, projected analytically; no ray march.
    float smoke = 0.;
    if (kind > 0. && age < F.look.w && pc.mode == 0u) {
        vec3 view = normalize(F.eye.xyz - P * F.eye.w);
        vec3 centre = D.v[0].xyz + vec3(0, 0, 3. + age * 6.);
        float along = dot(centre - P, view);
        vec3 puff = P + view * max(0., along) - centre;
        float radius = length(D.v[2].xyz) * (.28 + age * .12);
        smoke = F.look.z * max(0., 1. - dot(puff, puff) / (radius * radius)) *
            smoothstep(0., .15, age) * (1. - smoothstep(F.look.w * .5, F.look.w, age));
    }
    bool inside = all(lessThan(abs(l), vec3(1.0)));
    if (!inside || (affect & classBit) == 0u || depth <= .0001) {
        if (smoke > .001) { oColor = vec4(vec3(1. - smoke), 1); return; }
        discard;
    }

    // Geometric normal from the depth neighbours (the side with the smaller step avoids silhouettes).
    vec3 px1 = surfaceAt(ip + ivec2(1, 0));
    vec3 px0 = surfaceAt(ip - ivec2(1, 0));
    vec3 py1 = surfaceAt(ip + ivec2(0, 1));
    vec3 py0 = surfaceAt(ip - ivec2(0, 1));
    vec3 ddx = dot(px1 - P, px1 - P) < dot(P - px0, P - px0) ? px1 - P : P - px0;
    vec3 ddy = dot(py1 - P, py1 - P) < dot(P - py0, P - py0) ? py1 - P : P - py0;
    vec3 N = normalize(cross(ddx, ddy));
    if (dot(N, F.eye.xyz - P * F.eye.w) < 0.0) N = -N;

    // Response layer: terrain pixels take the ground tile, everything else the tile of what was hit.
    float layer = classBit == 1u ? D.v[5].w : D.v[4].w;
    vec2 uv = l.xy * 0.5 + 0.5;
    vec2 gx = dFdx(uv), gy = dFdy(uv);
    vec3 V = normalize(F.eye.xyz - P * F.eye.w);
    float vz = max(dot(N, V), .001);
    float relief = smoothstep(.12, .3, vz) *
        (1. - smoothstep(.015, .06, max(length(gx), length(gy))));
    if (kind > 0. && classBit == 1u && relief > .001) {
        // Signed height: start above the rim, walk down to the bowl. Explicit gradients
        // and interpolation of the crossing keep the result stable between camera steps.
        float halfSize = min(length(D.v[1].xyz), length(D.v[2].xyz));
        vec2 slope = vec2(dot(V, D.v[4].xyz), dot(V, D.v[5].xyz)) *
            (halfSize * .2 * relief / vz);
        int steps = int(mix(16., 8., vz));
        float dh = 1.02 / float(steps), h = .22;
        vec2 p = uv + slope * h;
        float gap = h - (textureGrad(normalAtlas, vec3(p, layer), gx, gy).b * 2. - 1.);
        for (int i = 0; i < steps; ++i) {
            vec2 prev = p;
            float oldGap = gap;
            h -= dh;
            p = uv + slope * h;
            gap = h - (textureGrad(normalAtlas, vec3(p, layer), gx, gy).b * 2. - 1.);
            if (gap <= 0.) {
                uv = mix(prev, p, oldGap / max(oldGap - gap, .00001));
                break;
            }
        }
    }
    vec4 S = textureGrad(surfaceAtlas, vec3(uv, layer), gx, gy);
    vec4 T = textureGrad(normalAtlas, vec3(uv, layer), gx, gy);
    if (kind > 0.) {
        S.r = mix(.5, S.r, F.look.y);
        S.b *= F.look.y;
        T.rg = mix(vec2(128. / 255.), T.rg, F.look.x * relief);
    }

    vec3 zAxis = normalize(D.v[3].xyz);
    float facing = dot(N, -zAxis);
    float cov = S.a * D.v[0].w * smoothstep(0.05, 0.35, facing) * (1.0 - smoothstep(0.65, 1.0, abs(l.z)));
    if (cov < .004) {
        if (smoke > .001) { oColor = vec4(vec3(1. - smoke), 1); return; }
        discard;
    }

    if (pc.mode == 1u) {
        float heat = D.v[1].w;
        vec3 glowCol = mix(vec3(1.0, 0.12, 0.02), D.v[7].rgb, heat);   // full-heat colour -> dull red as it cools
        oColor = vec4(glowCol * (D.v[7].w * pow(heat, 1.3) * S.g * cov), 0.0);
        return;
    }

    // Deformation: tilt the geometric normal by the atlas tangent normal in the decal's own frame, and relight the
    // sun term by the ratio of the tilted to the untilted response (ambient share in lightDir.w).
    vec3 Tt = D.v[1].xyz - N * dot(N, D.v[1].xyz);
    Tt = dot(Tt, Tt) > 1e-8 ? normalize(Tt) : normalize(cross(N, vec3(0.0, 1.0, 0.0)) + vec3(1e-4));
    vec3 Bt = cross(N, Tt);
    if (dot(Bt, D.v[2].xyz) < 0.0) Bt = -Bt;
    vec2 nt = kind > 0. ? (T.rg - vec2(128. / 255.)) * 2. :
        (T.rg * 2.0 - 1.0) * D.v[2].w;
    vec3 Np = normalize(N * sqrt(max(0.05, 1.0 - min(dot(nt, nt), 0.95))) + Tt * nt.x + Bt * nt.y);
    vec3 L = normalize(F.lightDir.xyz);
    float amb = kind > 0. ? .25 : F.lightDir.w;
    float lit0 = amb + (1.0 - amb) * max(dot(N, L), 0.0);
    float lit1 = amb + (1.0 - amb) * max(dot(Np, L), 0.0);
    if (kind > 0. && uT.numPoolLights > 0) {
        vec3 pool0 = craterPool(P, N, N), pool1 = craterPool(P, Np, N);
        lit0 += dot(pool0, vec3(.2126, .7152, .0722));
        lit1 += dot(pool1, vec3(.2126, .7152, .0722));
    }
    float relight = clamp(lit1 / max(lit0, 0.05), 0.35, kind > 0. ? 1.6 : 1.9);

    vec3 charTint = mix(vec3(1.0), vec3(0.92, 0.84, 0.76), S.b);
    vec3 response = (S.r * 2.0) * charTint * relight;
    if (kind > 0.) response = min(response, vec3(1.)); // RGBA8 neutral albedo rounds up to 128, never brighten the box.
    oColor = vec4(mix(vec3(1.0), response, clamp(cov, 0.0, 1.0)) * (1. - smoke), 1.0);
}
