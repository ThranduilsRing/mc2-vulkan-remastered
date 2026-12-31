// TERRAIN-STONES (MC2_TERRAIN_STONES): the small stones, their shadows and contacts on the ground. Instances and mesh are read through buffer
// device addresses; firstInstance is the draw's first stone, firstVertex the mesh.
#include "include/terrain_frame_ubo_vk_set0.slang"   // the matrix declared as the ground vertex shader reads it
#include "include/environment_ubo_vk.slang"

struct StoneHead { uint64_t instances; uint64_t verts; uint64_t atlas; float focal; float foot; float own; float pad; };
struct StonePC { StoneHead* head; };
[[vk::push_constant]] StonePC uS;

// How far the two fans reach past the stone's outline; terrain_stones.frag fades between the outline and there.
static const float kStoneContactRim = 1.22, kStoneShadowRim = 1.10;

struct Varyings {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 wp;
    [[vk::location(1)]] float3 normal;
    [[vk::location(2)]] float4 local;        // xy: texture coordinate, z: height above the ground in wu, w: unused
    [[vk::location(3)]] nointerpolation float4 info;   // contact pass, seed, size, fade
    [[vk::location(4)]] nointerpolation float2 up;     // the ground normal xy
    [[vk::location(5)]] nointerpolation uint2 atlas;
    [[vk::location(6)]] nointerpolation float own;    // the set's share of its atlas's own colour
};

[shader("vertex")]
Varyings main(uint vertex : SV_VulkanVertexID, uint instance : SV_VulkanInstanceID) {
    Varyings o = {};
    const StoneHead h = *uS.head;
    float4* in = (float4*)h.instances + 2 * instance;
    const float4 a = in[0], b = in[1];
    float4* mv = (float4*)h.verts + 2 * vertex;
    const float4 p = mv[0], n = mv[1];
    const float size = a.w;
    const uint packed = asuint(b.w);
    const float buried = float(packed >> 8) / 1000.0 * size;   // how far the ground line lies above the mesh origin
    const float3 cam = float3(-uT.cameraPosMC2.x, uT.cameraPosMC2.z, uT.cameraPosMC2.y);
    const float px = size * h.focal / max(distance(cam, a.xyz), 1.0);
    const float2 gn = b.yz;
    const float3 up = float3(gn, sqrt(max(1.0 - dot(gn, gn), 0.04)));
    const float seed = frac(a.x * 0.1234 + a.y * 0.0871);
    float3 wp;
    float fade, above = 0.0;
    float3 t, s, u = up;
    if (h.foot > 0.5) {
        // On the ground beside the stone: its outline a little widened (the contact), or drawn out away from the sun (its shadow).
        const float3 sun = normalize(uEnv.sunDirLive.xyz);
        const float2 away = -sun.xy / max(length(sun.xy), 1e-3);
        const float2 turn = float2(cos(b.x), sin(b.x));
        float2 d = (turn * p.x + float2(-turn.y, turn.x) * p.y) * size;
        if (n.w > 0.5) {
            const float cast = max(p.z * size - buried, 0.0) * min(length(sun.xy) / max(sun.z, 0.05), 2.5);
            const float side = p.w > 0.0 ? smoothstep(-0.25, 0.45, dot(d, away) / max(length(d), 1e-3)) : 0.5;   // 0 towards the sun, 1 at the far end
            d = d * lerp(1.0, 0.62, side * p.w) * kStoneShadowRim + away * cast * side;
        } else d *= kStoneContactRim;
        wp = float3(a.xy + d, a.z + buried - dot(d, up.xy) / up.z + 0.12);
        fade = saturate((px - 2.0) / 3.0);
        t = float3(1.0, 0.0, 0.0); s = float3(0.0, 1.0, 0.0);
    } else {
        const float gone = size < 0.95 ? 2.0 : 1.5;   // pixels: gravel goes a little earlier
        fade = saturate((px - gone) / (gone * 0.6));   // shrinks in, no popping
        // Each stone lies tilted its own way.
        u = normalize(up + float3(frac(seed * 17.31) - 0.5, frac(seed * 29.77) - 0.5, 0.0) * 0.55);
        t = normalize(float3(cos(b.x), sin(b.x), 0.0) - u * dot(float3(cos(b.x), sin(b.x), 0.0), u));
        s = cross(u, t);
        const float3 l = p.xyz * size * fade;
        wp = a.xyz + t * l.x + s * l.y + u * l.z;
        above = (wp.z - a.z) - buried + dot(wp.xy - a.xy, up.xy) / up.z;
    }
    o.position = mul(transpose(uT.worldToClipGL), float4(wp, 1.0));
    o.wp = wp;
    o.normal = t * n.x + s * n.y + u * n.z;
    o.local = float4(p.w, n.w, above, 0.0);
    o.info = float4(h.foot > 0.5 ? -1.0 : px, seed, size, fade);   // x: size on screen in pixels, below 0 the contact pass
    o.up = gn;
    o.own = h.own;
    o.atlas = uint2(uint(h.atlas), uint(h.atlas >> 32));
    return o;
}
