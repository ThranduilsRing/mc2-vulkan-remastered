// The finished snow cover of the ground (MC2_SNOW_LOOK), for every pass that wants to agree with the terrain.
// The including shader declares the ground's own `uT` (TerrainFrameUBO) and `u_materialWeights` (binding 15 of the
// ground's set) before this file; nothing else is needed. The cover is made on the CPU at mission load (channel .z).
#ifndef MC2_SNOW_COVER_SLANG
#define MC2_SNOW_COVER_SLANG

// 0..1. 0 with the switch off and on maps without painted snow (the .z channel then holds an older class weight).
float groundSnowCover(float2 worldXY) {
    if ((uT.groundRockLook & 256) == 0) return 0.0;
    const float2 uv = float2(worldXY.x - uT.atlasTopLeftX, uT.atlasTopLeftY - worldXY.y) * uT.atlasOneOverWorldUnits;
    return u_materialWeights.SampleLevel(uv, 0.0).z;
}

// The one wind of a snow map (C++ twin: mc2terrain::snowWindTo): away from the sun, turned by +35 degrees. The wind blows
// toward it, so the lee side and the shaded side mostly agree. sunXY = horizontal part of the direction to the sun.
float2 snowWindTo(float2 sunXY) {
    const float len = length(sunXY);
    if (len < 0.0001) return float2(0.8, -0.6);
    const float2 away = -sunXY / len;
    return float2(0.819152 * away.x - 0.573576 * away.y, 0.573576 * away.x + 0.819152 * away.y);
}
#endif
