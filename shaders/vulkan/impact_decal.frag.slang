// Impact box decal fragment: reconstructs the surface under the pixel from the shared scene depth, keeps it when it lies in
// the decal box, belongs to a surface class the decal affects and faces the shot, then
//   mode 0 (multiply): scene *= decal albedo ratio x char tint x relight ratio of the perturbed normal (the deformation)
//   mode 1 (additive): scene += cooling emissive glow (hot decals only)
// The multiply edits the material response before the later frame composition (screen shadow, fog, tone mapping) and needs
// no knowledge of how the surface was lit: a darker albedo scales diffuse light linearly.
// Slang port of impact_decal.frag -- interface preserved exactly (set 0
// bindings 0/1/2/3/4/5, location 0 flat uint in / vec4 out, 4-byte push
// constant) -- see SLANG-CONVERT batch 04.
#include "include/impact_decal_common.slang"

[[vk::binding(0, 0)]] Sampler2D<float4> sceneDepth;
[[vk::binding(1, 0)]] Sampler2D<float4> sceneNormal;       // .a = surface class
[[vk::binding(2, 0)]] Sampler2DArray<float4> surfaceAtlas; // r albedo*0.5, g emissive, b char, a coverage
[[vk::binding(3, 0)]] Sampler2DArray<float4> normalAtlas;  // rg tangent normal, b height, a roughness

struct ImpactPC { uint mode; };

[[vk::push_constant]]
ImpactPC pc;

float3 surfaceAt(int2 p)
{
    p = clamp(p, int2(0), int2(F.screen.xy) - 1);
    float depth = sceneDepth.Load(int3(p, 0)).r;
    float2 ndc = (float2(p) + 0.5) * F.screen.zw * 2.0 - 1.0;
    float4 w = mul(transpose(F.invViewProj), float4(ndc, depth, 1.0));
    return w.xyz / w.w;
}

[shader("fragment")]
float4 main([[vk::location(0)]] nointerpolation uint vInstance, float4 fragCoord : SV_Position) : SV_Target0
{
    ImpactDecal D = decals[vInstance];
    int2 ip = int2(fragCoord.xy);
    float depth = sceneDepth.Load(int3(ip, 0)).r;
    float3 P = surfaceAt(ip);

    // Decal-local coordinates, [-1, 1]^3 inside the box.
    float3 rel = P - D.v[0].xyz;
    float3 l = float3(dot(rel, D.v[4].xyz), dot(rel, D.v[5].xyz), dot(rel, D.v[6].xyz));

    // Surface class from the scene normal target's alpha: terrain 1.0, props 0.1875..0.25, units/shapes 0.
    float classA = sceneNormal.Load(int3(ip, 0)).a;
    uint classBit = classA > 0.75 ? 1u : (classA > 0.1 ? 2u : 4u);
    uint affect = uint(D.v[6].w + 0.5);

    // Geometric normal from the depth neighbours (the side with the smaller step avoids silhouettes).
    float3 px1 = surfaceAt(ip + int2(1, 0));
    float3 px0 = surfaceAt(ip - int2(1, 0));
    float3 py1 = surfaceAt(ip + int2(0, 1));
    float3 py0 = surfaceAt(ip - int2(0, 1));
    // On the picture's border one neighbour is the pixel itself (surfaceAt clamps): take the other one, a zero step gives no normal.
    int2 last = int2(F.screen.xy) - 1;
    bool fwdX = ip.x == 0 || (ip.x < last.x && dot(px1 - P, px1 - P) < dot(P - px0, P - px0));
    bool fwdY = ip.y == 0 || (ip.y < last.y && dot(py1 - P, py1 - P) < dot(P - py0, P - py0));
    float3 ddx = fwdX ? px1 - P : P - px0;
    float3 ddy = fwdY ? py1 - P : P - py0;
    float3 N = normalize(cross(ddx, ddy));
    if (dot(N, F.eye.xyz - P * F.eye.w) < 0.0) N = -N;

    // Response layer: terrain pixels take the ground tile, everything else the tile of what was hit.
    float layer = classBit == 1u ? D.v[5].w : D.v[4].w;
    float2 uv = l.xy * 0.5 + 0.5;
    float4 S = surfaceAtlas.Sample(float3(uv, layer));
    float4 T = normalAtlas.Sample(float3(uv, layer));

    float3 zAxis = normalize(D.v[3].xyz);
    float facing = dot(N, -zAxis);
    bool inside = all(abs(l) < float3(1.0));
    float cov = S.a * D.v[0].w * smoothstep(0.05, 0.35, facing) * (1.0 - smoothstep(0.65, 1.0, abs(l.z)));
    if (!inside || (affect & classBit) == 0u || depth <= 0.0001 || cov < 0.004) discard;

    if (pc.mode == 1u) {
        float heat = D.v[1].w;
        float3 glowCol = lerp(float3(1.0, 0.12, 0.02), D.v[7].rgb, heat);   // full-heat colour -> dull red as it cools
        return float4(glowCol * (D.v[7].w * pow(heat, 1.3) * S.g * cov), 0.0);
    }

    // Deformation: tilt the geometric normal by the atlas tangent normal in the decal's own frame, and relight the
    // sun term by the ratio of the tilted to the untilted response (ambient share in lightDir.w).
    float3 Tt = D.v[1].xyz - N * dot(N, D.v[1].xyz);
    Tt = dot(Tt, Tt) > 1e-8 ? normalize(Tt) : normalize(cross(N, float3(0.0, 1.0, 0.0)) + float3(1e-4));
    float3 Bt = cross(N, Tt);
    if (dot(Bt, D.v[2].xyz) < 0.0) Bt = -Bt;
    float2 nt = (T.rg * 2.0 - 1.0) * D.v[2].w;
    float3 Np = normalize(N * sqrt(max(0.05, 1.0 - min(dot(nt, nt), 0.95))) + Tt * nt.x + Bt * nt.y);
    float3 L = normalize(F.lightDir.xyz);
    float amb = F.lightDir.w;
    float lit0 = amb + (1.0 - amb) * max(dot(N, L), 0.0);
    float lit1 = amb + (1.0 - amb) * max(dot(Np, L), 0.0);
    float relight = clamp(lit1 / max(lit0, 0.05), 0.35, 1.9);

    float3 charTint = lerp(float3(1.0), float3(0.92, 0.84, 0.76), S.b);
    float3 response = (S.r * 2.0) * charTint * relight;
    return float4(lerp(float3(1.0), response, clamp(cov, 0.0, 1.0)), 1.0);
}
