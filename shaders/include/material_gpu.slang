// Native counterpart of material_gpu.hglsl. Keep the 32-byte MaterialGpu layout.
static const uint kMatTexAbsent = 0xFFFFFFFFu;

// MaterialFlags bit positions — mirror of RenderCore::MaterialFlags.
static const uint kMatFlagAlphaTest         = 1u << 0;
static const uint kMatFlagNormalMap         = 1u << 1;
static const uint kMatFlagMetallicRoughness = 1u << 2;
static const uint kMatFlagEmissive          = 1u << 3;
static const uint kMatFlagDoubleSided       = 1u << 4;
static const uint kMatFlagWindow            = 1u << 5;
static const uint kMatFlagPerTexture        = 1u << 6;
static const uint kMatFlagTeamMask          = 1u << 7;

// std430 struct — 32 bytes, stride 32.
// Field order and byte offsets MUST match RenderCore::MaterialGpu exactly.
struct MaterialGpu {
    uint  albedoTex;             //  0  — KIND-SEMANTIC: array layer (static props) / texHandle slot (mechs, compare-only)
    uint  normalTex;             //  4
    uint  metallicRoughnessTex;  //  8
    uint  emissiveTex;           // 12
    uint  flags;                 // 16
    float baseColorFactor;       // 20
    float metallicFactor;        // 24
    float roughnessFactor;       // 28
};  // size = 32 bytes in std430
