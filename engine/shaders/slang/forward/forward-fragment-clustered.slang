// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
    if (vtFeatureEnabled(VT_FEATURE_LIGHT_CLUSTERING_BIT)) {
        int3 cell = int3(floor((fragWorldPos -
            lighting.clusterBoundsMin.xyz) *
            lighting.clusterCellsCountByBoundsSize.xyz));
        int3 dims = int3(lighting.clusterParams.xyz);
        if (all((cell >= int3(0))) &&
            all((cell < dims))) {
            uint maxPerCell = lighting.clusterParams.w;
            uint base = (uint(cell.y) * uint(dims.x) * uint(dims.z) +
                uint(cell.z) * uint(dims.x) + uint(cell.x)) * maxPerCell;
            for (uint slot = 0u; slot < maxPerCell; ++slot) {
                uint index1 = uint(clusterCells[base + slot]);
                if (index1 == 0u) break;
                ClusterLight cl = clusterLights[index1 - 1u];
                // The light's mask bits (areaHalfHeight.w: 1 dynamic, 2 lightmapped) against the
                // bit this draw accepts.
                if ((uint(cl.areaHalfHeight.w + 0.5) & lighting.clusterParams2.y) == 0u) continue;
                float3 delta = cl.positionRange.xyz - fragWorldPos;
                float distance = length(delta);
                float3 L = delta / max(distance, 1e-5);
                // A shaped light (areaHalfWidth.w, 0 punctual) takes only the range window.
                uint clShape = vtFeatureEnabled(VT_FEATURE_AREA_LIGHTS_BIT)
                    ? uint(cl.areaHalfWidth.w + 0.5) : 0u;
                float atten = (clShape != 0u)
                    ? ltcFalloffWindow(cl.positionRange.w, delta)
                    : distanceAttenuation(distance, cl.positionRange.w, cl.params.z);
                if (cl.params.y > 0.5) {
                    float cone = dot(normalize(-cl.directionSpot.xyz), L);
                    atten *= getSpotEffect(cl.params.x, cl.directionSpot.w, cone);
                }
                if (atten < 1e-5) continue;
                // A punctual light behind the surface adds nothing, so skip its shadow and BRDF;
                // diffuse transmission keeps it.
                if (clShape == 0u && dot(N, L) <= 0.0 &&
                    !vtFeatureEnabled(VT_FEATURE_DIFFUSE_TRANSMISSION_BIT)) continue;

                // Clustered shadow from the light's atlas rect. shadowData = {castShadows,
                // normalBias, intensity, 1 spot / 2 omni}. A spot takes NO shader depth bias (its
                // depth is too crushed; the atlas pass biases), an omni the relative bias.
                if (cl.shadowData.x > 0.5) {
                    if (cl.shadowData.w > 1.5) {
                        // Omni receiver offset: Ng * normalBias * (1 - NdotL) * distance.
                        float3 Ng = normalize(fragWorldNormal);
                        if (dot(Ng, N) < 0.0) Ng = -Ng;
                        Ng = shadowNormalToward(Ng, L);
                        float grazing = clamp(1.0 - dot(Ng, L), 0.0, 1.0);
                        float3 shadowPosW = fragWorldPos + Ng * (cl.shadowData.y * grazing * distance);
                        float vis = getShadowOmniClusteredPCF3(cl.shadowMatrix[0], cl.shadowMatrix[1],
                            shadowPosW - cl.positionRange.xyz);
                        atten *= lerp(1.0, vis, clamp(cl.shadowData.z, 0.0, 1.0));
                    } else {
                        // A spot keeps the flat normalBias.
                        float3 shadowPosW = fragWorldPos + shadowNormalToward(N, L) * cl.shadowData.y;
                        float4 sc = mul(float4(shadowPosW, 1.0), cl.shadowMatrix);
                        if (sc.w > 0.0) {
                            float3 scoord = sc.xyz / sc.w;
                            if (all((scoord >= float3(0.0))) &&
                                all((scoord <= float3(1.0)))) {
                                float vis = pcf3x3Atlas(scoord.xy, scoord.z);
                                atten *= lerp(1.0, vis, clamp(cl.shadowData.z, 0.0, 1.0));
                            }
                        }
                    }
                }

                // Clustered cookie: params.w is 0 for none, else (CookieChannel + 1) * 2 +
                // intensity; read in the cookie atlas. Only in the cookie variants.
                float3 cookieMask = float3(1.0);
                if ((vtFeatureEnabled(VT_FEATURE_COOKIE_2D_BIT) || vtFeatureEnabled(VT_FEATURE_COOKIE_CUBE_BIT)) &&
                    cl.params.w > 0.0) {
                    float channelCode = floor(cl.params.w * 0.5);
                    uint cookieChannel = uint(channelCode - 1.0);
                    float cookieIntensity = cl.params.w - channelCode * 2.0;
                    float2 cookieUv;
                    if (cl.shadowData.w > 1.5) {
                        cookieUv = getCubemapAtlasCoordinates(cl.shadowMatrix[0],
                            fragWorldPos - cl.positionRange.xyz);
                    } else {
                        float4 projected = mul(float4(fragWorldPos, 1.0), cl.shadowMatrix);
                        cookieUv = projected.xy / max(projected.w, 1e-6);
                    }
                    float4 texel = clusterCookieAtlas.SampleLevel(linearClampSampler, cookieUv, 0.0);
                    float3 channelValue = texel.rgb;
                    if (cookieChannel == 1u) channelValue = float3(texel.r);
                    else if (cookieChannel == 2u) channelValue = float3(texel.g);
                    else if (cookieChannel == 3u) channelValue = float3(texel.b);
                    else if (cookieChannel == 4u) channelValue = float3(texel.a);
                    cookieMask = lerp(float3(1.0), channelValue, cookieIntensity);
                }

                if (clShape != 0u) {
                    // Area light LTC. Only enabled shapes are packed, so the shape features fold
                    // the helpers to the enabled shapes' code.
                    const bool rectOn = vtFeatureEnabled(VT_FEATURE_CLUSTER_AREA_RECT_BIT);
                    const bool diskOn = vtFeatureEnabled(VT_FEATURE_CLUSTER_AREA_DISK_BIT);
                    const bool sphereOn = vtFeatureEnabled(VT_FEATURE_CLUSTER_AREA_SPHERE_BIT);
                    clShape = (rectOn && !diskOn && !sphereOn) ? 1u
                        : (!rectOn && diskOn && !sphereOn) ? 2u
                        : (!rectOn && !diskOn && sphereOn) ? 3u : clShape;
                    float3 p0, p1, p2, p3;
                    float sphereRadius = ltcAreaLight(clShape, cl.positionRange.xyz, cl.areaHalfWidth.xyz,
                        cl.areaHalfHeight.xyz, N, lighting.cameraPosExposure.xyz, p0, p1, p2, p3);
                    float3 areaRadiance = cl.colorIntensity.rgb * cl.colorIntensity.w * atten * cookieMask;
                    float3 specFres = ltcSpecularFresnel(N, V, roughness, F0);
                    float3 areaDiffuse = diffuseAlbedo * areaRadiance * (float3(1.0) - specFres) *
                        ltcAreaDiffuse(clShape, sphereRadius, cl.positionRange.xyz, N, V, fragWorldPos,
                            p0, p1, p2, p3);
                    float3 areaSpecular = areaRadiance * specFres * specularOn *
                        ltcAreaSpecular(clShape, N, V, fragWorldPos, roughness, p0, p1, p2, p3);
                    color += areaDiffuse + areaSpecular;
                    directDiffuse += areaDiffuse;
                    directSpecular += areaSpecular;
                    if (vtFeatureEnabled(VT_FEATURE_DIFFUSE_TRANSMISSION_BIT)) {
                        dtDirect += areaRadiance * (float3(1.0) - specFres) *
                            ltcAreaDiffuse(clShape, sphereRadius, cl.positionRange.xyz, -N, V, fragWorldPos,
                                p0, p1, p2, p3);
                    }
                    if (vtFeatureEnabled(VT_FEATURE_CLEARCOAT_BIT)) {
                        ccSpecularLight += areaRadiance *
                            ltcSpecularFresnel(ccNormalW, V, 1.0 - ccGlossiness, float3(0.04)) *
                            ltcAreaSpecular(clShape, ccNormalW, V, fragWorldPos, 1.0 - ccGlossiness,
                                p0, p1, p2, p3);
                    }
                    continue;
                }

                float3 radiance = cl.colorIntensity.rgb *
                    cl.colorIntensity.w * atten * cookieMask;
                // With area lights in the variant a punctual diffuse is scaled by (1 - specularity).
                float3 clDiffuseScale = (vtFeatureEnabled(VT_FEATURE_AREA_LIGHTS_BIT) && specularOn > 0.0)
                    ? float3(1.0) - F0 : float3(1.0);
                // Back-face light, scaled as the diffuse reflection.
                if (vtFeatureEnabled(VT_FEATURE_DIFFUSE_TRANSMISSION_BIT)) {
                    dtDirect += radiance * clDiffuseScale *
                        lightDiffuseTerm(-N, V, L, roughness, vtFeatureEnabled(VT_FEATURE_OREN_NAYAR_BIT));
                    if (dot(N, L) <= 0.0) continue;
                }

                float nl = max(dot(N, L), 0.0);
                float3 H = normalize(L + V);
                float nh = max(dot(N, H), 0.0);
                float vh = max(dot(V, H), 0.0);
                // Same BRDF as the main loop; punctual lights take bare specularity.
                float D = directSpecularLobe(nh, NdotV, nl, 1.0 - roughness,
                    vtFeatureEnabled(VT_FEATURE_GGX_SPECULAR_BIT));
                float Vis = 1.0;
                if (vtFeatureEnabled(VT_FEATURE_ANISOTROPY_BIT)) {
                    // Anisotropic GGX (common-brdf): D carries the whole D * Vis product.
                    D = getLightSpecularAnisoGGX(N, V, H, L, anisoT, anisoB, anisoAlpha);
                    Vis = 1.0;
                }
                float3 F = F0;
                if (vtFeatureEnabled(VT_FEATURE_IRIDESCENCE_BIT)) {
                    F = lerp(F, iridFresnel, iridIntensity);
                }
                // Every local light goes through this loop: keep each term the main loop has.
                float diffuseTerm = 1.0;
                if (vtFeatureEnabled(VT_FEATURE_OREN_NAYAR_BIT)) {
                    float sigma2 = roughness * roughness;
                    float onA = 1.0 - 0.5 * sigma2 / (sigma2 + 0.33);
                    float onB = 0.45 * sigma2 / (sigma2 + 0.09);
                    float sTerm = dot(L, V) - nl * NdotV;
                    float tTerm = sTerm <= 0.0 ? 1.0 : max(max(nl, NdotV), 1e-4);
                    diffuseTerm = onA + onB * sTerm / tTerm;
                }
                // No 1/PI, no kD; the visibility carries 1/(4 NdotL NdotV).
                float3 clusteredSpecular = D * Vis * F * specularOn;
                color += (diffuseAlbedo * diffuseTerm * clDiffuseScale + clusteredSpecular) * radiance * nl;
                directSpecular += clusteredSpecular * radiance * nl;
                directDiffuse += diffuseAlbedo * diffuseTerm * clDiffuseScale * radiance * nl;
                bakeDiffuseLight += diffuseTerm * radiance * nl;
                bakeDirectLight += diffuseTerm * radiance * nl;
                if (vtFeatureEnabled(VT_FEATURE_CLEARCOAT_BIT)) {
                    // The coat lobe at the coat normal and gloss, weighted by the surface's NdotL.
                    if (nl > 0.0) {
                        float ccNdotH = max(dot(ccNormalW, H), 0.0);
                        float ccLobe = directSpecularLobe(ccNdotH, max(dot(ccNormalW, V), 0.0),
                            max(dot(ccNormalW, L), 0.0), ccGlossiness,
                            vtFeatureEnabled(VT_FEATURE_GGX_SPECULAR_BIT));
                        ccSpecularLight += radiance * nl * ccLobe * getFresnelCC(max(dot(V, H), 0.0));
                    }
                }
                if (vtFeatureEnabled(VT_FEATURE_SHEEN_BIT)) {
                    sheenSpecularDirect += radiance * nl * sheenTint
                        * sheenDistribution(nh, sheenRoughness)
                        * sheenVisibility(NdotV, nl);
                }
            }
        }
    }

