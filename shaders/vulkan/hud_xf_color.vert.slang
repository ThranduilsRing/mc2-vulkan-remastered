// SHADERIZE-05 (MC2_HUD_VS_XFORM, default off): HUD flat-color vertex shader that reads the raw
// gos_VERTEX stream (stride 32: x,y,z,rhw, argb, frgb, u,v) and applies the per-call flush
// transform itself, so the CPU writes each vertex once (into the frame ring) and never edits it.
// The transform sequence and its rounding are the CPU reference in GameOS/gameos/hud_vs_xform.h
// (hudXformX/Y): every multiply-add is emitted with SPIR-V NoContraction because the CPU side is built
// with /fp:precise and no FMA contraction -- fusing a*b+c here would move HUD edges by an ULP.
// Push block: same first 24 bytes as hud_tex (extent, texW, texH, textMode, foreground) so both
// stages share one C++ struct (HudXfPush in engine_present_vk.cpp); the transform follows.

struct HudXfPush
{
    float2 extent;
    uint texW;
    uint texH;
    uint textMode;
    uint foreground;
    uint flags;      // HudVsXform::kScale 1, kCanvas 2, kPost 4, kInk 8
    float s;
    float2 anchor;
    float2 canvasF;
    float2 canvasL;
    float2 post;
    float inkY;
    uint useRhw;     // textured only; 0 = rhw forced to 1 (kHudQuadBatch / text)
};

[[vk::push_constant]]
HudXfPush pc;

struct VSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float4 vColor;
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
VSOut main([[vk::location(0)]] float2 inPos, [[vk::location(1)]] uint inArgb)
{
    VSOut output;
    float2 p = hudXform(inPos);
    float2 ndc = float2((p.x / pc.extent.x) * 2.0 - 1.0,
                        1.0 - (p.y / pc.extent.y) * 2.0);
    output.position = float4(ndc, 0.0, 1.0);
    output.vColor = unpackArgb(inArgb);
    return output;
}
