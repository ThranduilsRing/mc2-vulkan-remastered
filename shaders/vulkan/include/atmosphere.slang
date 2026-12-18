// Hillaire 2020 atmosphere model. See THIRD_PARTY_NOTICES.txt.
// Native Slang port of atmosphere.glsl -- see SLANG-CONVERT batch 06. The view matrix
// carries `row_major` so its SPIR-V storage is ColMajor, byte-identical to the GLSL mat4
// upload; the GLSL `M * v` use becomes mul(transpose(M), v) (docs/shaders-slang.md).
// Only atmosphere_luts.comp writes the LUTs; fragment readers get the readonly
// StructuredBuffer (NonWritable), which VUID-RuntimeSpirv-NonWritable-06340 needs without
// fragmentStoresAndAtomics. MC2_ATMO_LUT_WRITE selects the writable twin, as in GLSL.
#ifndef MC2_ATMOSPHERE_SLANG
#define MC2_ATMOSPHERE_SLANG

struct AtmosphereView {
    row_major float4x4 invViewProj;
};
[[vk::binding(1, 0)]]
ConstantBuffer<AtmosphereView> atmosphereView;

struct AtmosphereParams {
    float4 sun;       // world-space direction toward sun, aerosol density multiplier
    float4 sunlight;  // authored directional RGB, water/sea level in world units
    float4 ambient;   // authored ambient RGB, clock seconds
    float4 cloud;     // xy wind, noise scale, octave count (0 disables the deck)
    float2 threshold;
    int quality;
    int stage;
    float fade;       // 1 by day .. 0 at night: weight of the aerial perspective composite
    float skyDeck;    // LIGHTING-04.3: brightness of the moving cloud deck drawn over the HDRI sky; 0 = off (the shipped look)
};

[[vk::push_constant]]
AtmosphereParams atmo;

#ifdef MC2_ATMO_LUT_WRITE
[[vk::binding(2, 0)]]
RWStructuredBuffer<float4> lut;
#else
[[vk::binding(2, 0)]]
StructuredBuffer<float4> lut;
#endif

static const int2 transSize = int2(96, 24);
static const int2 multiSize = int2(24, 12);
static const int2 skySize = int2(128, 72);
static const int2 froxelSize = int2(32, 18);
static const int froxelSlices = 16;
static const int transOffset = 0;
static const int multiOffset = transSize.x * transSize.y;
static const int skyOffset = multiOffset + multiSize.x * multiSize.y;
static const int froxelOffset = skyOffset + skySize.x * skySize.y;

static const float pi = 3.14159265;
static const float kmPerWorldUnit = 0.002;
static const float aerialRange = 48.0;
static const float planetRadius = 6360.0;
static const float atmosphereRadius = 6460.0;

float4 sampleLut(int offset, int2 size, float2 uv)
{
    float2 p = clamp(uv * float2(size) - 0.5, float2(0.0), float2(size - 1));
    int2 a = int2(p), b = min(a + 1, size - 1);
    float2 f = frac(p);
    return lerp(lerp(lut[offset + a.y * size.x + a.x], lut[offset + a.y * size.x + b.x], f.x),
                lerp(lut[offset + b.y * size.x + a.x], lut[offset + b.y * size.x + b.x], f.x), f.y);
}

float3 unprojectAtmosphere(float2 uv, float z)
{
    float4 world = mul(transpose(atmosphereView.invViewProj), float4(uv * 2.0 - 1.0, z, 1.0));
    return world.xyz / world.w;
}

float3 viewRay(float2 uv, float3 origin)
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

float3 sunTransmittance(float r, float mu)
{
    if (groundDistance(r, mu) < 1e5) return float3(0.0);
    // Hillaire's distance-to-top mapping allocates samples near the tangent.
    float rho = sqrt(max(0.0, (r - planetRadius) * (r + planetRadius)));
    float h = sqrt(atmosphereRadius * atmosphereRadius - planetRadius * planetRadius);
    float d = topDistance(r, mu), dMin = atmosphereRadius - r;
    return sampleLut(transOffset, transSize, float2((d - dMin) / (h + rho - dMin), rho / h)).rgb;
}

#endif
