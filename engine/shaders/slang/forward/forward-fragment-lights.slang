// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
    // VT_FEATURE_NO_LIGHTS: no direct light (ambient, reflections and combine still run).
    // Without VT_FEATURE_MULTI_LIGHT the variant shades one light. Gate every block a variant
    // cannot reach on its FEATURE, not only a runtime value, or its registers cost every draw.
    uint count = vtFeatureEnabled(VT_FEATURE_NO_LIGHTS_BIT) ? 0u
        : min(lighting.lightCount.x, vtFeatureEnabled(VT_FEATURE_MULTI_LIGHT_BIT) ? 8u : 1u);
    for (uint i = 0u; i < count; ++i) {
        Light light = lighting.lights[i];
        uint type = uint(light.directionType.w + 0.5);

        // An area light (LightShape, 0 punctual) keeps its cone, cookie and shadow, takes only
        // the range window as falloff, and is shaded with LTC.
        uint lightShape = vtFeatureEnabled(VT_FEATURE_AREA_LIGHTS_BIT)
            ? uint(light.areaRightHalfWidth.w + 0.5) : 0u;
        float3 L;
        float atten = 1.0;
        // Light cookie, folded into the radiance before any falloff.
        float3 cookieMask = float3(1.0);
        if (type == 0u) {
            L = normalize(-light.directionType.xyz);
            // A shadowed directional light's slot (0 or 1) is in coneParams.w, -1 unshadowed.
            // Pass the slot as a LITERAL, one call per slot: a runtime slot keeps both slots'
            // lookups in every inlined copy.
            if (vtFeatureEnabled(VT_FEATURE_SHADOWS_BIT) && light.coneParams.w >= 0.0) {
                const float3 shadowN = shadowNormalToward(N, L);
                if (int(light.coneParams.w + 0.5) == 0) {
                    atten = sampleDirectionalShadow(0, fragWorldPos, fragViewDepth, shadowN, L);
                } else {
                    atten = sampleDirectionalShadow(1, fragWorldPos, fragViewDepth, shadowN, L);
                }
            }
            // Contact shadows: the camera frame's mask, one light per channel, named by the light.
            if (vtFeatureEnabled(VT_FEATURE_CONTACT_SHADOWS_BIT) && light.areaUpHalfHeight.w > 0.5) {
                const uint contactLane = lighting.flagsAndPad[2];
                const float2 contact = VT_BINDLESS_TEXTURE(contactLane).SampleLevel(VT_BINDLESS_SAMPLER(contactLane),
                    vtFragCoord.xy * lighting.screenInvResolution.xy, 0.0).rg;
                atten *= light.areaUpHalfHeight.w > 1.5 ? contact.g : contact.r;
            }
            // Parallax self-shadowing, for the directional light only.
            if (parallaxShadowActive) {
                float3 lightDirTS = normalize(float3(
                    dot(parallaxTangent, L), dot(parallaxBitangent, L),
                    dot(parallaxNormalGeom, L)));
                atten *= parallaxSelfShadow(parallaxUv, lightDirTS,
                    material.heightMapFactor,
                    clamp(material.heightMapParams.x, 0.0, 1.0),
                    parallaxSurfaceDepth, material.heightMapParams.y);
            }
            // The shadow catcher tracks directional shadows, before the NdotL early-out so back
            // faces still report theirs.
            if (vtFeatureEnabled(VT_FEATURE_SHADOW_CATCHER_BIT)) {
                dShadowCatcher *= atten;
            }
        } else {
            float3 lightPosition = light.positionRange.xyz;
            float3 toLight = lightPosition - fragWorldPos;
            float dist = length(toLight);
            L = (dist > 1e-4) ? toLight / dist : float3(0.0, 1.0, 0.0);
            // Area lights take only the range window; the LTC form factor is their falloff.
            atten = (lightShape != 0u)
                ? ltcFalloffWindow(light.positionRange.w, toLight)
                : distanceAttenuation(dist, light.positionRange.w, light.coneParams.z);

            // A cookie without cookieFalloff replaces the cone falloff.
            bool cookieReplacesConeFalloff = false;
            if (light.cookieFlags.x > 0.5) {
                int cookieSlot = int(light.cookieFlags.y + 0.5);
                uint cookieChannel = uint(light.cookieFlags.z + 0.5);
                bool cookieFalloff = light.cookieFlags.w > 0.5;
                if (type == 2u && vtFeatureEnabled(VT_FEATURE_COOKIE_2D_BIT)) {
                    cookieMask = getCookie2D(cookieSlot, fragWorldPos, cookieChannel, !cookieFalloff);
                    cookieReplacesConeFalloff = !cookieFalloff;
                } else if (type == 1u && vtFeatureEnabled(VT_FEATURE_COOKIE_CUBE_BIT)) {
                    // The cube is sampled light -> fragment, opposite to L.
                    cookieMask = getCookieCube(cookieSlot, -L, cookieChannel);
                }
            }

            if (type == 2u && !cookieReplacesConeFalloff) {
                float cd = dot(normalize(-light.directionType.xyz), L);
                atten *= getSpotEffect(light.coneParams.x, light.coneParams.y, cd);
            }

            // Local shadows: coneParams.w is the slot (-1 none); omni through the cube, spot 2D.
            float shadowIndex = light.coneParams.w;
            if (shadowIndex >= 0.0) {
                int slot = int(shadowIndex + 0.5);
                // A literal slot per call.
                if (type == 1u && vtFeatureEnabled(VT_FEATURE_OMNI_SHADOWS_BIT)) {
                    if (slot == 0) {
                        atten *= sampleOmniShadow(0, fragWorldPos, light.positionRange.xyz);
                    } else {
                        atten *= sampleOmniShadow(1, fragWorldPos, light.positionRange.xyz);
                    }
                } else if (type == 2u && vtFeatureEnabled(VT_FEATURE_LOCAL_SHADOWS_BIT)) {
                    const float lightDistance = distance(light.positionRange.xyz, fragWorldPos);
                    const float3 shadowN = shadowNormalToward(N, L);
                    if (slot == 0) {
                        atten *= sampleSpotShadow(0, fragWorldPos, shadowN, L, lightDistance);
                    } else {
                        atten *= sampleSpotShadow(1, fragWorldPos, shadowN, L, lightDistance);
                    }
                }
            }
        }

        if (lightShape != 0u) {
            // Area light LTC (common-ltc); the world half axes are the light's scaled X and Z.
            if (atten <= 0.00001) {
                continue;
            }
            float3 lightPos = light.positionRange.xyz;
            float3 p0, p1, p2, p3;
            float sphereRadius = ltcAreaLight(lightShape, lightPos, light.areaRightHalfWidth.xyz,
                light.areaUpHalfHeight.xyz, N, lighting.cameraPosExposure.xyz, p0, p1, p2, p3);
            float3 areaRadiance = light.colorIntensity.rgb * cookieMask * light.colorIntensity.w * atten;
            float3 specFres = ltcSpecularFresnel(N, V, roughness, F0);

            // A directional source keeps plain Lambert; a local one integrates its shape.
            float ltcDiffuse = (type == 0u)
                ? max(dot(N, L), 0.0)
                : ltcAreaDiffuse(lightShape, sphereRadius, lightPos, N, V, fragWorldPos, p0, p1, p2, p3);
            float3 areaDiffuse = diffuseAlbedo * areaRadiance * ltcDiffuse * (float3(1.0) - specFres);
            color += areaDiffuse;
            directDiffuse += areaDiffuse;
            if (vtFeatureEnabled(VT_FEATURE_DIFFUSE_TRANSMISSION_BIT)) {
                // The same shape seen from the back of the surface.
                float ltcBack = (type == 0u)
                    ? max(dot(-N, L), 0.0)
                    : ltcAreaDiffuse(lightShape, sphereRadius, lightPos, -N, V, fragWorldPos, p0, p1, p2, p3);
                dtDirect += areaRadiance * ltcBack * (float3(1.0) - specFres);
            }

            float3 areaSpecular = areaRadiance * specFres * specularOn *
                ltcAreaSpecular(lightShape, N, V, fragWorldPos, roughness, p0, p1, p2, p3);
            color += areaSpecular;
            directSpecular += areaSpecular;

            if (vtFeatureEnabled(VT_FEATURE_CLEARCOAT_BIT)) {
                // Coat LTC specular (F0 0.04) at the coat's normal and gloss; the tail applies
                // ccSpecularity.
                ccSpecularLight += areaRadiance *
                    ltcSpecularFresnel(ccNormalW, V, 1.0 - ccGlossiness, float3(0.04)) *
                    ltcAreaSpecular(lightShape, ccNormalW, V, fragWorldPos, 1.0 - ccGlossiness, p0, p1, p2, p3);
            }
            continue;
        }

        // Back-face light for diffuse transmission, before the early-out skips the light.
        if (vtFeatureEnabled(VT_FEATURE_DIFFUSE_TRANSMISSION_BIT) && atten > 0.0) {
            float3 backScale = (vtFeatureEnabled(VT_FEATURE_AREA_LIGHTS_BIT) && specularOn > 0.0)
                ? float3(1.0) - F0 : float3(1.0);
            dtDirect += light.colorIntensity.rgb * cookieMask * light.colorIntensity.w * atten * backScale *
                lightDiffuseTerm(-N, V, L, roughness, vtFeatureEnabled(VT_FEATURE_OREN_NAYAR_BIT));
        }

        float NdotL = max(dot(N, L), 0.0);
        if (NdotL <= 0.0 || atten <= 0.0) {
            continue;
        }

        float3 H = normalize(L + V);
        float NdotH = max(dot(N, H), 0.0);
        float VdotH = max(dot(V, H), 0.0);

        // Blinn-Phong, or GGX under VT_FEATURE_GGX_SPECULAR; carries D * Vis (common-brdf).
        float D = directSpecularLobe(NdotH, NdotV, NdotL, 1.0 - roughness,
            vtFeatureEnabled(VT_FEATURE_GGX_SPECULAR_BIT));
        float Vis = 1.0;
        if (vtFeatureEnabled(VT_FEATURE_ANISOTROPY_BIT)) {
            // Anisotropic GGX (common-brdf): D carries the whole D * Vis product.
            D = getLightSpecularAnisoGGX(N, V, H, L, anisoT, anisoB, anisoAlpha);
            Vis = 1.0;
        }
        // Directional lights take the gloss-aware Fresnel, punctual lights bare specularity.
        float3 F = (type == 0u) ? getFresnel(VdotH, 1.0 - roughness, F0) : F0;
        if (vtFeatureEnabled(VT_FEATURE_IRIDESCENCE_BIT)) {
            F = lerp(F, iridFresnel, iridIntensity);
        }

        float3 specular = D * Vis * F;

        float3 radiance = light.colorIntensity.rgb * cookieMask * light.colorIntensity.w * atten;
        // Oren-Nayar rough diffuse (fast qualitative form).
        float diffuseTerm = 1.0;
        if (vtFeatureEnabled(VT_FEATURE_OREN_NAYAR_BIT)) {
            float sigma2 = roughness * roughness;
            float onA = 1.0 - 0.5 * sigma2 / (sigma2 + 0.33);
            float onB = 0.45 * sigma2 / (sigma2 + 0.09);
            float sTerm = dot(L, V) - NdotL * NdotV;
            float tTerm = sTerm <= 0.0 ? 1.0 : max(max(NdotL, NdotV), 1e-4);
            diffuseTerm = onA + onB * sTerm / tTerm;
        }
        // Direct diffuse is albedo * radiance * NdotL: no 1/PI and no kD (diffuseAlbedo already
        // carries 1 - metallic). With area lights in the variant a punctual light's diffuse is
        // scaled by (1 - specularity).
        float3 punctualDiffuseScale = (vtFeatureEnabled(VT_FEATURE_AREA_LIGHTS_BIT) && specularOn > 0.0)
            ? float3(1.0) - F0 : float3(1.0);
        color += (diffuseAlbedo * diffuseTerm * punctualDiffuseScale + specular * specularOn) * radiance * NdotL;
        directDiffuse += diffuseAlbedo * diffuseTerm * punctualDiffuseScale * radiance * NdotL;
        bakeDiffuseLight += diffuseTerm * radiance * NdotL;
        bakeDirectLight += diffuseTerm * radiance * NdotL;
        directSpecular += specular * specularOn * radiance * NdotL;
        if (vtFeatureEnabled(VT_FEATURE_CLEARCOAT_BIT)) {
            // Clearcoat: the lobe at the COAT normal and gloss, F0 0.04, weighted by the surface's
            // NdotL; the tail applies ccSpecularity.
            float ccNdotH = max(dot(ccNormalW, H), 0.0);
            float ccLobe = directSpecularLobe(ccNdotH, max(dot(ccNormalW, V), 0.0),
                max(dot(ccNormalW, L), 0.0), ccGlossiness, vtFeatureEnabled(VT_FEATURE_GGX_SPECULAR_BIT));
            ccSpecularLight += radiance * NdotL * ccLobe * getFresnelCC(max(dot(V, H), 0.0));
        }
        if (vtFeatureEnabled(VT_FEATURE_SHEEN_BIT)) {
            // Charlie + Ashikhmin sheen (common-sheen), kept apart so the tail can take its
            // energy out of the base.
            sheenSpecularDirect += radiance * NdotL * sheenTint
                * sheenDistribution(NdotH, sheenRoughness)
                * sheenVisibility(NdotV, NdotL);
        }
    }

