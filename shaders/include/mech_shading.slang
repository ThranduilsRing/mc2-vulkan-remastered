#ifndef __MECH_SHADING_SLANG__
#define __MECH_SHADING_SLANG__
// Native Slang twin of mech_shading.hglsl (kept for the GL mech FS) --
// SLANG-CONVERT batch 09. Pure functions only; vec3 -> float3, mix -> lerp
// (same argument order), and GLSL mat3(T, B, N) (column fill) becomes
// mul(transpose(float3x3(T, B, N)), nt): the HLSL constructor fills rows, so
// transposing yields the GLSL matrix and the same OpMatrixTimesVector
// per-component sums.

// GAMMA-1: imported BT skins are sRGB-authored; decode by a tunable exponent
// then lift. Caller applies only for imported mechs (renderFlags bit 3).
float3 msh_importedAlbedo(float3 rgb, float gamma, float albedoScale)
{
    rgb = pow(rgb, float3(gamma));
    rgb *= albedoScale;
    return rgb;
}

// AO-1: multiplier for the lit color. strength 0 = no-op, 1 = full AO.
float msh_aoFactor(float ao, float strength)
{
    return lerp(1.0, ao, strength);
}

// NORMALS-1: perturb the geometric normal N (normalized) by a tangent-space
// normal-map sample (raw texel .xyz in [0,1]). T = world tangent (non-degenerate;
// caller checks). Bitangent = cross(N,T), handedness w (+1 normal, -1 mirrored UV island).
float3 msh_normalMapped(float3 N, float3 tangent, float w, float3 texel, float strength)
{
    float3 Tp = tangent - N * dot(N, tangent);
    if (dot(Tp, Tp) < 1e-12) return N;                // tangent parallel to N: no defined frame, keep the geometric normal
    float3 T  = Tp * rsqrt(dot(Tp, Tp));
    float3 B  = cross(N, T) * w;
    float3 nt = texel * 2.0 - 1.0;                    // BC7 XYZ
    float3 Nmap = normalize(mul(transpose(float3x3(T, B, N)), nt));
    return normalize(lerp(N, Nmap, strength));
}

// MECH-AMBIENT-1: hemisphere fill keyed on the world normal's up component
// (GL world y = up), albedo-tinted. strength 0 = exact no-op.
float3 msh_hemiAmbient(float3 albedo, float3 Nw, float strength)
{
    float upAmt = 0.5 + 0.5 * Nw.y;                       // 0 = down, 1 = up
    float3  hemi  = lerp(float3(0.20, 0.18, 0.16),             // ground (warm/dark)
                      float3(0.55, 0.60, 0.70), upAmt);     // sky (cool)
    return albedo * hemi * strength;
}

// MECH-SPECULAR-V1: dark-pixel glass/cockpit classification (no hue test).
bool msh_isGlass(float3 albedo, float lumaThresh, float maxChanThresh)
{
    float luma    = dot(albedo, float3(0.299, 0.587, 0.114));
    float maxChan = max(max(albedo.r, albedo.g), albedo.b);
    return (luma < lumaThresh) && (maxChan < maxChanThresh);
}

// MECH-SPECULAR-V1: additive white Blinn highlight (scalar, added to rgb).
// N, V GL world space; negSunDir = light_dir.xyz Stuff->GL swapped (the NEGATED
// surface->sun direction, lighting.hglsl convention). roughness -> Blinn power
// via shininess = 2/a^2 - 2, clamped [1,2048]. NdotL gate = no backface spec.
float msh_blinnSpecular(float3 N, float3 V, float3 negSunDir, bool isGlass,
                        float metalRoughness, float glassRoughness, float strength)
{
    float rough     = isGlass ? glassRoughness : metalRoughness;
    float specMul   = isGlass ? 1.6 : 1.0;  // glass cockpit slightly hotter (modest)
    float3  L = normalize(-negSunDir);        // surface->sun
    float3  LV = L + V;
    if (dot(LV, LV) < 1e-12) return 0.0;      // V = -L: half vector undefined, no highlight
    float3  H = LV * rsqrt(dot(LV, LV));
    float NdotL     = max(dot(N, L), 0.0);
    float NdotH     = max(dot(N, H), 0.0);
    float a         = max(rough, 0.04);
    float shininess = clamp(2.0 / (a * a) - 2.0, 1.0, 2048.0);
    float spec = pow(NdotH, shininess) * NdotL;
    return spec * strength * specMul;
}

#endif // __MECH_SHADING_SLANG__
