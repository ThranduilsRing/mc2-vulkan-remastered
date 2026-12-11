// Hillaire 2020 atmosphere model. See THIRD_PARTY_NOTICES.txt.
layout(set = 0, binding = 1, std140) uniform AtmosphereView {
    mat4 invViewProj;
};
layout(push_constant) uniform AtmosphereParams {
    vec4 sun;       // world-space direction toward sun, aerosol density multiplier
    vec4 sunlight;  // authored directional RGB, water/sea level in world units
    vec4 ambient;   // authored ambient RGB, clock seconds
    vec4 cloud;     // xy wind, noise scale, octave count (0 disables the deck)
    vec2 threshold;
    int quality;
    int stage;
    float fade;     // 1 by day .. 0 at night: weight of the aerial perspective composite
} atmo;

const ivec2 transSize = ivec2(96, 24);
const ivec2 multiSize = ivec2(24, 12);
const ivec2 skySize = ivec2(128, 72);
const ivec2 froxelSize = ivec2(32, 18);
const int froxelSlices = 16;
const int transOffset = 0;
const int multiOffset = transSize.x * transSize.y;
const int skyOffset = multiOffset + multiSize.x * multiSize.y;
const int froxelOffset = skyOffset + skySize.x * skySize.y;
// Only atmosphere_luts.comp writes the LUTs; fragment readers get readonly (NonWritable), which VUID-RuntimeSpirv-NonWritable-06340 needs without fragmentStoresAndAtomics.
#ifdef MC2_ATMO_LUT_WRITE
layout(set = 0, binding = 2, std430) buffer AtmosphereLuts { vec4 lut[]; };
#else
layout(set = 0, binding = 2, std430) readonly buffer AtmosphereLuts { vec4 lut[]; };
#endif

const float pi = 3.14159265;
const float kmPerWorldUnit = 0.002;
const float aerialRange = 48.0;
const float planetRadius = 6360.0;
const float atmosphereRadius = 6460.0;

vec4 sampleLut(int offset, ivec2 size, vec2 uv)
{
    vec2 p = clamp(uv * vec2(size) - 0.5, vec2(0), vec2(size - 1));
    ivec2 a = ivec2(p), b = min(a + 1, size - 1);
    vec2 f = fract(p);
    return mix(mix(lut[offset + a.y * size.x + a.x], lut[offset + a.y * size.x + b.x], f.x),
               mix(lut[offset + b.y * size.x + a.x], lut[offset + b.y * size.x + b.x], f.x), f.y);
}

vec3 unprojectAtmosphere(vec2 uv, float z)
{
    vec4 world = invViewProj * vec4(uv * 2.0 - 1.0, z, 1.0);
    return world.xyz / world.w;
}

vec3 viewRay(vec2 uv, vec3 origin)
{
    return normalize(unprojectAtmosphere(uv, 0.00001) - origin);
}

float topDistance(float r, float mu)
{
    return -r * mu + sqrt(max(0.0, r * r * (mu * mu - 1.0) + atmosphereRadius * atmosphereRadius));
}

float groundDistance(float r, float mu)
{
    float discriminant = planetRadius * planetRadius - r * r * (1.0 - mu * mu);
    return mu < 0.0 && discriminant >= 0.0 ? -r * mu - sqrt(discriminant) : 1e6;
}

vec3 sunTransmittance(float r, float mu)
{
    if (groundDistance(r, mu) < 1e5) return vec3(0);
    // Hillaire's distance-to-top mapping allocates samples near the tangent.
    float rho = sqrt(max(0.0, (r - planetRadius) * (r + planetRadius)));
    float h = sqrt(atmosphereRadius * atmosphereRadius - planetRadius * planetRadius);
    float d = topDistance(r, mu), dMin = atmosphereRadius - r;
    return sampleLut(transOffset, transSize, vec2((d - dMin) / (h + rho - dMin), rho / h)).rgb;
}
