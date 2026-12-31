// The scanned cliff's own colour fragment shader. Included by terrain_cliff.frag.slang (after terrain_tier1_baked.frag.slang's resources) with MC2_CLIFF_SHADER.
// It draws only the pixels that are fully rock (headland weight 1); the join strip and the ground behind it stay with the ground shader
// (the same source compiled with MC2_CLIFF_STRIP), so a rock pixel never runs the ground material code. Same G-buffer outputs as the ground shader.
// Left out against the ground shader, all of them inert on steep rock: the shoreline wet/foam band (slope guard 20 deg), the reef tint (below the
// waterline, where the weight is 0), the ray-traced prop shadows (the sun visibility is baked into the chart), the sand grain and the surf film.
[shader("fragment")]
void main(float4 fragPos : SV_Position) {
    if (dvHidden(DV_TERRAIN)) discard;
    // The same mirror rules as the ground shader (1083).
    if (kPlanarReflection != 0 && mc2ToRender(uT.cameraPosMC2.xyz).z >= uT.shorelineWaterElev) {
        float3 n = cross(ddx(v_worldPos), ddy(v_worldPos));
        if (dot(n * sign(n.z), mc2ToRender(uT.cameraPosMC2.xyz) - v_worldPos) < 0.0) discard;
    }
    if (kPlanarReflection != 0 && v_worldPos.z < uT.shorelineWaterElev) discard;
    if (v_cliffShare >= 0.0) discard;   // ground patches are not drawn here

    HeadlandRock rock = headlandRock(v_worldPos, v_cliffShare, scanNormal, scanMaterial, mv_smoothTerrainNormal(v_worldPos.xy).z
#if defined(HEADLAND_FAR_M)
                                     , fragPos.xy
#endif
                                     );
    if (rock.weight < .999) discard;   // the join strip: the ground shader's

    float staticS = 1.0, dynS = 1.0;
    if (!rock.prelit) {
        if (TS_enableShadows != 0) staticS = terrainStaticShadow(v_worldPos);
        if (!(kPlanarReflection != 0 && kReflectCutMovers != 0)) dynS = terrainDynamicShadow(v_worldPos, rock.macro);
    }
    const float3 lightDir = uEnv.sunDirLive.xyz;
    float3 albedo = headlandLit(rock, lightDir, staticS, dynS);
    float3 lit = shadeGround(albedo, rock.normal, 1.0, 1.0, 0.0, v_worldPos, rock.macro, false, 0.0);
    float3 dvRgb;
    if (dvUnlit(rock.albedo, rock.normal, dvRgb)) lit = dvRgb;
    fragColor = float4(lit, 1.0);
    GBuffer1 = float4(rock.normal * 0.5 + 0.5, (248.0 + 7.0 * min(staticS, dynS)) / 255.0);
}
