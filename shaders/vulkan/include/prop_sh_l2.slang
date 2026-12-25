float3 evalShL2(float3 n, float3 sh[9]) {
    const float kSH_c1 = 0.429043;
    const float kSH_c2 = 0.511664;
    const float kSH_c3 = 0.743125;
    const float kSH_c4 = 0.886227;
    const float kSH_c5 = 0.247708;
    return
          kSH_c1 * sh[8] * (n.x * n.x - n.z * n.z)
        + kSH_c3 * sh[6] * (n.y * n.y)
        + kSH_c4 * sh[0]
        - kSH_c5 * sh[6]
        + 2.0 * kSH_c1 * sh[4] * (n.x * n.y)
        + 2.0 * kSH_c1 * sh[5] * (n.y * n.z)
        + 2.0 * kSH_c1 * sh[7] * (n.x * n.z)
        + 2.0 * kSH_c2 * sh[3] * n.x
        + 2.0 * kSH_c2 * sh[1] * n.y
        + 2.0 * kSH_c2 * sh[2] * n.z;
}

// FOLIAGE-LIGHT lab: the mission probe is a day-sky HDRI projection and holds the sun disc (a delta near probe direction (0.944, 0.33, 0)): the sun is then counted
// once here, unshadowed, and once more by the sun term. E = the sun's radiance per channel, read from the two L2 terms only a point source fills (xy, x2-z2);
// the night probe has no L2 terms, so E is 0 there.
static const float3 kProbeSunDir = float3(0.944, 0.33, 0.0);
float3 shProbeSunE(float3 sh[9]) {
    float3 d = kProbeSunDir;
    float3 e = sh[8] / (0.546274 * (d.x * d.x - d.z * d.z)) * 0.5 + sh[4] / (1.092548 * d.x * d.y) * 0.5;
    return max(e, float3(0.0));
}
void shRemoveProbeSun(inout float3 sh[9]) {
    float3 d = kProbeSunDir, e = shProbeSunE(sh);
    sh[0] -= 0.282095 * e;
    sh[1] -= 0.488603 * d.y * e;
    sh[2] -= 0.488603 * d.z * e;
    sh[3] -= 0.488603 * d.x * e;
    sh[4] -= 1.092548 * d.x * d.y * e;
    sh[5] -= 1.092548 * d.y * d.z * e;
    sh[6] -= 0.315392 * (3.0 * d.y * d.y - 1.0) * e;
    sh[7] -= 1.092548 * d.x * d.z * e;
    sh[8] -= 0.546274 * (d.x * d.x - d.z * d.z) * e;
}
// Sun-term gain that gives back what the removal took from a flat, open, sunlit surface: (E * d.y) / (sun luminance * sin(sun elevation)).
float shProbeSunGain(float3 sh[9], float3 sunColor, float sunUp) {
    float3 e = shProbeSunE(sh);
    float lumE = dot(e, float3(0.299, 0.587, 0.114)), lumS = dot(sunColor, float3(0.299, 0.587, 0.114));
    return 1.0 + lumE * kProbeSunDir.y / max(lumS * max(sunUp, 0.1), 1e-3);
}
