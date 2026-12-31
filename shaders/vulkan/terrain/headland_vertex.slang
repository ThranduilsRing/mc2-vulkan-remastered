// The headland wall's vertex -> fragment material: xy = chart UV (x carries 2 x the photo code, flat over a triangle
// because owner borders split the vertices), zw = the photo UV. See scanned_cliff.h for the pigment word.
float4 headlandVertexMaterial(uint chartUV, uint word, float3 wp) {
    float2 chart = float2(chartUV & 65535, chartUV >> 16) / 65535.0;
    uint code = word >> 28;
    float2 photo = float2(word & 16383, (word >> 14) & 16383) * (4.0 / 16383.0);
    // The tiling photo, 4 m (20 units) per repeat.
    if (code == 6) photo = float2(wp.y, -wp.z) / 20.0;
    if (code == 7) photo = float2(wp.x, -wp.z) / 20.0;
    if (code == 8) photo = float2(wp.x, -wp.y) / 20.0;
    return float4(chart.x + 2.0 * code, chart.y, photo);
}
