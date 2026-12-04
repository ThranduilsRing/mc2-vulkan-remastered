// The canopy parameters are in model space. Sway is applied in render world space.
vec3 swayTreeVertex(vec3 worldPos, float localY, vec3 canopy, float seconds) {
    float height = clamp(0.5 + sign(canopy.z) * (localY - canopy.x) / (2.0 * abs(canopy.z)), 0.0, 1.0);
    float phase = seconds * 1.3 + dot(worldPos.xy, vec2(0.017,0.023));
    worldPos.xy += vec2(1.0,0.6) * sin(phase) * height * height * min(canopy.y * 0.025,1.5);
    return worldPos;
}
