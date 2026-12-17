// SHADERIZE-05 (MC2_HUD_VS_XFORM, default off): textured HUD vertex shader over the raw gos_VERTEX
// stream (stride 32). Same outputs as hud_tex.vert.slang (pairs with the unchanged hud_tex.frag:
// locations 0..3, NoPerspective on 2/3, push bytes 0..23 identical); the flush transform is the
// `precise` sequence documented in hud_xf_color.vert.slang / GameOS/gameos/hud_vs_xform.h.
// Today's CPU packer swizzles (x, y, rhw-or-1, z) into location 0; here location 0 is the raw
// (x, y, z, rhw) and useRhw selects rhw (kHudTriBatch) or 1.0 (quads, text).

struct HudXfPush
{
    float2 extent;
    uint texW;
    uint texH;
    uint textMode;
    uint foreground;
    uint flags;
    float s;
    float2 anchor;
    float2 canvasF;
    float2 canvasL;
    float2 post;
    float inkY;
    uint useRhw;
};

[[vk::push_constant]]
HudXfPush pc;

struct VSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float4 vColor;
    [[vk::location(1)]] float2 vUv;
    [[vk::location(2)]] noperspective float2 vSceneUv;
    [[vk::location(3)]] noperspective float vSceneDepth;
};

float4 unpackArgb(uint c)
{
    float a = float((c >> 24) & 0xffu) / 255.0;
    float r = float((c >> 16) & 0xffu) / 255.0;
    float g = float((c >>  8) & 0xffu) / 255.0;
    float b = float( c        & 0xffu) / 255.0;
    return float4(r, g, b, a);
}

// slangc drops `precise` (no NoContraction in its SPIR-V; same finding as hzb_cull.comp.slang), so the
// multiply-add of each step is emitted by hand with NoContraction on both ops: a driver may not fuse
// them into an FMA, and the result matches the CPU's separately rounded a*b then +c bit for bit.
float mulAddExact(float a, float b, float c)
{
    return spirv_asm {
        %product : $$float = OpFMul $a $b;
        OpDecorate %product NoContraction;
        %total : $$float = OpFAdd %product $c;
        OpDecorate %total NoContraction;
        result : $$float = OpCopyObject %total;
    };
}

float2 hudXform(float2 p)
{
    float x = p.x, y = p.y;
    if ((pc.flags & 1u) != 0u) { x = mulAddExact(x - pc.anchor.x, pc.s, pc.anchor.x); y = mulAddExact(y - pc.anchor.y, pc.s, pc.anchor.y); }
    if ((pc.flags & 2u) != 0u) { x = mulAddExact(x, pc.canvasF.x, pc.canvasL.x); y = mulAddExact(y, pc.canvasF.y, pc.canvasL.y); }
    if ((pc.flags & 4u) != 0u) { x = x + pc.post.x; y = y + pc.post.y; }
    if ((pc.flags & 8u) != 0u) { y = y + pc.inkY; }
    return float2(x, y);
}

[shader("vertex")]
VSOut main([[vk::location(0)]] float4 inPos, [[vk::location(1)]] uint inArgb,
           [[vk::location(2)]] float2 inUv)
{
    VSOut output;
    float2 p = hudXform(inPos.xy);
    float rhw = (pc.useRhw != 0u) ? inPos.w : 1.0;
    float2 ndc = float2((p.x / pc.extent.x) * 2.0 - 1.0,
                        1.0 - (p.y / pc.extent.y) * 2.0);
    output.position = float4(ndc, 0.0, 1.0) / max(rhw, 0.000001);
    output.vSceneUv = ndc * 0.5 + 0.5;
    output.vSceneDepth = inPos.z;
    output.vColor = unpackArgb(inArgb);
    output.vUv = inUv;
    return output;
}
