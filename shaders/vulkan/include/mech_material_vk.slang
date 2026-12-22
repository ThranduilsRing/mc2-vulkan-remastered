// Keep the bindless lookup at each original sample, inside its material branch.
#include "../../include/surface_material.slang"

float4 sampleMechMaterial(uint index, float2 uv) {
#ifdef MECH_PREVIEW
    return MC2_TEX_SAMPLE_LOD0(index, MC2_SAMP_MECH_MATERIAL, uv);
#else
    return MC2_TEX_SAMPLE(index, MC2_SAMP_MECH_MATERIAL, uv);
#endif
}

SurfaceMaterial mechSurface(float3 texRgb, float3 geometricNormal, uint importedBits, bool alphaTest,
                            float2 uv, float3 tangentGL, float tangentW,
                            float4 shadeC) {
    SurfaceMaterial s;
    s.baseColor = surfaceDecodeSrgb(texRgb);
    s.normal = geometricNormal;
    s.roughness = 1.0;
    s.metallic = 0.0;
    s.ao = 1.0;
    s.emission = float3(0.0);
    s.alphaMode = alphaTest ? SURF_ALPHA_MASK : SURF_ALPHA_OPAQUE;
    s.materialClass = SURF_CLASS_LEGACY_PRELIT;
    if ((importedBits & 8u) != 0u) {
        float3 orm = sampleMechMaterial(uRun.albedoAo >> 16, uv).rgb;
        s.ao = orm.r;
        s.roughness = clamp(orm.g, 0.04, 1.0);
        s.metallic = orm.b;
        s.materialClass = SURF_CLASS_PAINTED_METAL;
    }
    else if ((importedBits & 2u) != 0u)
        s.ao = msh_aoFactor(sampleMechMaterial(uRun.albedoAo >> 16, uv).r, shadeC.x);
    if ((importedBits & 4u) != 0u && dot(tangentGL, tangentGL) > 1e-8)
        s.normal = msh_normalMapped(geometricNormal, tangentGL, tangentW, sampleMechMaterial(uRun.normal, uv).xyz, (importedBits & 8u) != 0u ? 1.0 : shadeC.y);
    return s;
}
