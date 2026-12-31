// V3 uses the G/B pair for eight two-bit directional samples. R stores
// square-root front/back sky and a two-bit diffuse bounce estimate.
float canopyPhase(GpuStaticPropInstance inst) {
    float3 sun = mul(oneSunAuthFromLive(), uEnv.sunDirLive.xyz);
    float2 local = mul(renderToMc2(sun), (float3x3)inst.modelMatrix).xz;
    float2 refDir = float2(-0.444052, 0.658078);
    return 8.0 + atan2(refDir.x * local.y - refDir.y * local.x,
                       dot(refDir, local) + 1e-8) * (4.0 / 3.14159265);
}
float4 canopyLight(uint word, float phase) {
    uint shift = (uint(phase) & 7u) * 2u;
    float a = float((word >> shift) & 3u);
    float b = float((word >> ((shift + 2u) & 15u)) & 3u);
    float front = float((word >> 21) & 7u) / 7.0;
    float back = float((word >> 18) & 7u) / 7.0;
    uint bounce = (word >> 16) & 3u;
    float fill = bounce < 2u ? (bounce == 0u ? 0.002 : 0.007) : (bounce == 2u ? 0.015 : 0.031);
    return float4(front*front, 1.0+fill, back*back, lerp(a,b,frac(phase))/3.0);
}

float3 propSunTerm(GpuStaticPropInstance inst, out float3 color) {
    const float3 kSunColor = float3(0.95, 0.93, 0.86);
    // Light contract (mclib/prop_light_contract.h): the sun colour is Camera::getLight*(I) from the
    // frame S/A/F and the actor's terrain light I carried in inst.actorTint; no light-row read.
    uint lightWord = inst.actorTint;
    bool sunOff = (lightWord & 0x10000u) != 0u;
    float propI = ((lightWord & 0x20000u) != 0u) ? 1.0 : float(lightWord & 0xffffu) / 65535.0;
    float3 contractC = (propI > 0.0)
        ? min(max(floor(round(uEnv.sunLive.rgb * 255.0) * propI + round(uEnv.ambLive.rgb * 255.0)), float3(uFrame.lightFloor)), float3(255.0))
        : max(round(uEnv.ambLive.rgb * 255.0), float3(uFrame.lightFloor));
    bool sunFound = (uFrame.lightingReady != 0) && !sunOff;
    // The live pitch is in propI (terrain light at the live sun) and in ndl above; pitchUndo (encoded, like the seed's x R) puts it back at the authored elevation.
    float3 sunColorFed = sunFound ? contractC / 255.0 * uEnv.pitchUndo.rgb : float3(0.0);
    float3 sunTerm = (uFrame.lightingReady != 0) ? sunColorFed : kSunColor;
    color = sunFound ? sunColorFed : float3(0.0);
    return sunTerm;
}
