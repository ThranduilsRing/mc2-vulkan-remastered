// Static-prop compatibility lighting: one environment ambient, directional light
// and local pools. Specular requires a valid authored ORM sidecar.
#include "prop_night_vk.slang"
// Linear ambient-key ratio (sun keys); the prop light floors are ambient shares and follow it. 1 without keys, or before the block is filled.
float envAmbientKey() { return uEnv.hemiSky.w > 0.0 ? uEnv.hemiSky.w : 1.0; }
float3 propAddWindowEmission(float3 encodedColor, float3 emission) {
    return propEncodeColor(propDecodeColor(encodedColor) + emission);
}
// Reuse the legacy path's pool walk when blending authored coverage.
float3 propAuthoredColor(SurfaceMaterial s, bool alphaTest, bool authoredOrm, float3 poolLight, float kernelVar) {
    if ((vMaterialFlags & 2u) != 0u)
        return propEncodeColor(s.emission) + vHighlight.rgb * vHighlight.a;   // window emission already carries the albedo
    // Night response shared by every static (fences, pads, buildings): only the pale albedos roll off, so pale cutout fences
    // stop standing out against near-black buildings under the same dim light while the rest keep their contrast.
    s.baseColor *= 1.0 - 0.4 * uEnv.nightState.z * smoothstep(0.3, 0.9, dot(s.baseColor, float3(0.299, 0.587, 0.114)));
    float3 nStuff = renderToMc2(s.normal);
    float3 L = normalize(mul(oneSunAuthFromLive(), uEnv.sunDirLive.xyz));   // authored sun direction (one-sun rule)
    float raw = dot(s.normal, L);
    bool twoSided = (vMaterialFlags & 4u) != 0u;
    float ndl = twoSided ? abs(raw) : max(raw, 0.0);
    float wrap = twoSided ? 1.0 : lerp(1.0 - 0.45 * propNightDirectShare(), 1.0, 0.5 + 0.5 * raw);
    // R2: the mission environment SH is the only ambient. ObjectLights ambient and the fixed
    // prop hemispheres no longer stack on top of it.
    float3 sh[9];
    for (int k=0; k<9; ++k) sh[k] = uEnv.shDiffuse[k].xyz;
    float sunGain = 1.0;   // FOLIAGE-LIGHT lab bit 64: the probe holds the sun disc; take it out and give it to the shadowed sun term
    if ((int(uFrame.sway.z + 0.5) & 64) != 0 && uFrame.iblShStrength > 0.0) { sunGain = shProbeSunGain(sh, propDecodeColor(vMaterialSun), L.z); shRemoveProbeSun(sh); }
    float3 ibl = uFrame.iblShStrength > 0.0 ? evalShL2(normalize(nStuff), sh)*uFrame.iblShStrength : float3(0);
    float3 bounceIrr = float3(0.0);   // ground bounce: constant olive ground lit by the sky and (day) the sun, onto down- and side-facing surfaces
    if (((int(uFrame.sway.z + 0.5) & 16) != 0 || (DV_ENABLED && dvMode() == 9)) && uFrame.iblShStrength > 0.0) {
        float3 gIrr = max(evalShL2(float3(0.0, 1.0, 0.0), sh), float3(0.0)) * uFrame.iblShStrength
                    + propDecodeColor(vMaterialSun) * max(L.z, 0.0) * 0.5 * (1.0 - uEnv.nightState.z);
        bounceIrr = float3(0.22, 0.21, 0.11) * gIrr * (0.5 - 0.5 * s.normal.z) * 0.5;
    }
    // AO affects ambient fill only; emission, direct sun and local pools survive.
    // SH is irradiance; legacy sun/seed/highlight inputs are authored sRGB.
    // Sum in linear light and apply Lambert once, never decode the sum.
    // The material path replaces the legacy response, including its resolved
    // vertex-light seed. Ordinary seeds are baked fill; only window nodes emit.
    float3 lit = propDecodeColor(vMaterialSeed) * wrap
        + (max(ibl,float3(0))*s.ao + propDecodeColor(vMaterialSun)*(sunGain*propNightSunWeight(ndl, s.normal))) / 3.14159265
        + propDecodeColor(vHighlight.rgb);
    if ((int(uFrame.sway.z + 0.5) & 16) != 0) lit += bounceIrr / 3.14159265;   // lab bit 16: buildings and other props get the ground bounce too
    if (DV_ENABLED && dvMode() >= 7) {   // scene debug views 7..12: the light parts of this prop-material fragment (the screen-space sun shadow comes later)
        gDvSun = propDecodeColor(vMaterialSun) * (sunGain * propNightSunWeight(ndl, s.normal)) / 3.14159265;
        gDvSky = max(ibl, float3(0.0)) * s.ao / 3.14159265;
        gDvBounce = bounceIrr / 3.14159265;
        gDvStored = float3(1.0); gDvLive = float3(1.0); gDvOcc = float3(s.ao);
        gDvLightKnown = true;
    }
    // A solid remake may replace stock alpha cards. Preserve their light floor
    // independently of coverage, without creating a redundant fringe draw.
    bool stockAlphaLighting = uPropMaterials[uPacket.materialId].metadata.w != 0u;
    // At night the cutout floor (fences, walls: they glowed fully lit) and every other static prop share one dim floor, so
    // buildings read as shapes and fences stop glowing: one lighting model for all statics.
    float nightFloor = 0.06 * envAmbientKey();
    float dayFloor = (alphaTest || stockAlphaLighting) ? 0.21404114 * envAmbientKey() : 0.0;   // legacy 0.5 encoded floor
    lit = max(lit, float3(lerp(dayFloor, nightFloor, uEnv.nightState.z)));
    // OWNERFB-1218-LIGHT: the authored path replaces vArgb, so the prop ambient lift (MC2_LIGHT_LIFT) is applied here too, in encoded space like the legacy path.
    lit = propDecodeColor(propAmbientLift(propEncodeColor(lit)));
    float3 color = s.baseColor * lit * (1.0 - 0.65*s.metallic);
    float3 V = uFrame.cameraWorldPos.xyz - vWorldPos;
    if (authoredOrm && dot(V,V) > 1e-8 && dot(vSunColor,vSunColor) > 0.0) {
        V = normalize(V);
        float3 H = L + V;
        if (dot(H,H) > 1e-8) {
            H = normalize(H);
            float nh = max(dot(s.normal,H),0.0), nv = max(dot(s.normal,V),0.0);
            float a2 = min(pow(s.roughness,4.0) + min(2.0*kernelVar,0.18), 1.0);   // specular AA: Kaplanyan-Hoffman roughness floor, saturated
            float d = nh*nh*(a2-1.0)+1.0;
            float D = a2 / max(3.14159265*d*d,1e-5);
            float k = (s.roughness+1.0)*(s.roughness+1.0)/8.0;
            float G = nv/(nv*(1.0-k)+k) * ndl/(ndl*(1.0-k)+k);
            float3 F0 = lerp(float3(0.04),s.baseColor,s.metallic);
            float3 F = F0 + (1.0-F0)*pow(1.0-clamp(dot(V,H),0.0,1.0),5.0);
            color += propDecodeColor(vSunColor)*D*G*F*ndl/max(4.0*nv*ndl,1e-4);
        }
    }
    return propEncodeColor(color) + vHighlight.rgb*vHighlight.a + propEncodeColor(s.baseColor) * poolLight;
}
