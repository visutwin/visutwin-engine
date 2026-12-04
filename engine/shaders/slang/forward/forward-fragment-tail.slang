// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//

    // Layers stack inside out: sheen on the base, the coat over both (its Fresnel dims the
    // sheen); the planar reflection after them.

    // The sheen takes energy from the base; 0.157 is the Charlie BRDF's average albedo.
    if (vtFeatureEnabled(VT_FEATURE_SHEEN_BIT)) {
        float sheenScaling = 1.0 -
            max(sheenTint.r, max(sheenTint.g, sheenTint.b)) * 0.157;
        color = color * sheenScaling + sheenSpecularDirect + sheenSpecularIndirect;
    }

    if (vtFeatureEnabled(VT_FEATURE_CLEARCOAT_BIT)) {
        // Energy-conserving clearcoat:
        //   f = base * (1 - Fc * ccSpecularity) + (ccSpecularLight + ccReflection) * ccSpecularity
        float ccNdotV = max(dot(ccNormalW, V), 0.0);
        float ccScaling = 1.0 - getFresnelCC(ccNdotV) * ccSpecularity;
        color = color * ccScaling + (ccSpecularLight + ccReflection) * ccSpecularity;
    }

    // Emission after the layers, so a coat or sheen does not dim it.
    color += emissive;

    // opacityFadesSpecular off: the specular's luminance (decoded as upstream) is added to the
    // opacity; alphaFade then fades the whole surface.
    if (vtFeatureEnabled(VT_FEATURE_OPACITY_KEEPS_SPECULAR_BIT)) {
        const float3 luminance = float3(0.2126, 0.7152, 0.0722);
        float specLum = dot(directSpecular + indirectSpecular, luminance);
        if (vtFeatureEnabled(VT_FEATURE_CLEARCOAT_BIT)) {
            specLum += dot((ccSpecularLight + ccReflection) * ccSpecularity, luminance);
        }
        albedo.a = clamp(albedo.a + srgbToLinear(specLum), 0.0, 1.0);
    }
    albedo.a *= material.ambientTint.w;

    // ── Blurred planar reflection ──
    // DEVIATION: upstream replaces the material with a script's ShaderMaterial; here it is a
    // feature that replaces the colour. Binding 15 holds the mirrored scene, binding 16 each
    // pixel's distance from the plane, which widens the blur and fades it. Reproduced quirk: the
    // display-encoded map is gamma-encoded again without tone mapping, so white stays white.
    if (vtFeatureEnabled(VT_FEATURE_PLANAR_REFLECTION_BIT) &&
        lighting.reflectionDepthParams.z > 0.5) {
        // Screen-space UV; both are top-left origin on both backends. The Y flip mirrors the image.
        float2 reflUV = vtFragCoord.xy * lighting.screenInvResolution.xy;
        reflUV.y = 1.0 - reflUV.y;

        float reflIntensityParam = lighting.reflectionParams.x;
        float blurAmount         = lighting.reflectionParams.y;
        float fadeStrength       = lighting.reflectionParams.z;
        float angleFade          = lighting.reflectionParams.w;
        float3  fadeColor          = lighting.reflectionFadeColor.xyz;

        // An unbound image can sample white, so the depth map's presence comes from the flag.
        bool hasDepthMap = lighting.reflectionDepthParams.w > 0.5;
        float distFromPlane = hasDepthMap
            ? planarReflectionDepth.SampleLevel(linearClampSampler, reflUV, 0.0).r : 0.0;

        // 32-tap Poisson disk; spread and mip grow with the distance from the plane.
        const int NUM_TAPS = 32;
        const float2 poissonTaps[NUM_TAPS] = float2[NUM_TAPS](
            float2(-0.220147, 0.976896), float2(-0.735514, 0.693436),
            float2(-0.200476, 0.310353), float2( 0.180822, 0.454146),
            float2( 0.292754, 0.937414), float2( 0.564255, 0.207879),
            float2( 0.178031, 0.024583), float2( 0.613912,-0.205936),
            float2(-0.385540,-0.070092), float2( 0.962838, 0.378319),
            float2(-0.886362, 0.032122), float2(-0.466531,-0.741458),
            float2( 0.006773,-0.574796), float2(-0.739828,-0.410584),
            float2( 0.590785,-0.697557), float2(-0.081436,-0.963262),
            float2( 1.000000,-0.100160), float2( 0.622430, 0.680868),
            float2(-0.545396, 0.538133), float2( 0.330651,-0.468300),
            float2(-0.168019,-0.623054), float2( 0.427100, 0.698100),
            float2(-0.827445,-0.304350), float2( 0.765140, 0.556640),
            float2(-0.403340, 0.198600), float2( 0.114050,-0.891450),
            float2(-0.956940, 0.258450), float2( 0.310545,-0.142367),
            float2(-0.143134, 0.619453), float2( 0.870890,-0.227634),
            float2(-0.627623, 0.019867), float2( 0.487623, 0.012367)
        );
        float reflTexWidth = float(vtTextureSize(planarReflection, 0).x);
        float area = distFromPlane * 80.0 * blurAmount / reflTexWidth;
        float mipLevel = min(distFromPlane * 2.0 * blurAmount, 4.0);
        float3 reflColor = float3(0.0);
        for (int i = 0; i < NUM_TAPS; ++i) {
            reflColor += planarReflection.SampleLevel(linearClampSampler,
                reflUV + poissonTaps[i] * area, mipLevel).rgb;
        }
        reflColor /= float(NUM_TAPS);

        // Intensity fades toward the fade colour.
        reflColor = lerp(fadeColor, reflColor, reflIntensityParam);

        // Fade toward the fade colour by distance from the plane and by looking straight down.
        float distanceFade = 1.0 - exp(-distFromPlane * fadeStrength * 3.0);
        float NdotVAbs = abs(dot(normalize(fragWorldNormal), V));
        float fresnelFade = pow(NdotVAbs, angleFade);
        reflColor = lerp(reflColor, fadeColor, max(distanceFade, fresnelFade));

        bool reflLinearTarget = (lighting.flagsAndPad[0] & (1u << 5)) != 0u;
        outColor = float4(reflLinearTarget ? reflColor : linearToSrgb(reflColor), 1.0);
        return outColor;
    }

    // Debug surface quantities replace the result; DEBUGPASS_LIGHTING is handled above. Colours
    // (albedo, emission) are gamma encoded, the rest raw. Under a camera frame compose still tone
    // maps and encodes these.
    if (vtFeatureEnabled(VT_FEATURE_DEBUG_PASS_BIT)) {
        uint debugPass = lighting.flagsAndPad[1];
        if (debugPass != VT_DEBUGPASS_NONE && debugPass != VT_DEBUGPASS_LIGHTING) {
            if (debugPass == VT_DEBUGPASS_ALBEDO) {
                outColor = float4(linearToSrgb(albedo.rgb), 1.0);
                return outColor;
            } else if (debugPass == VT_DEBUGPASS_WORLDNORMAL) {
                outColor = float4(N * 0.5 + 0.5, 1.0);
                return outColor;
            } else if (debugPass == VT_DEBUGPASS_OPACITY) {
                outColor = float4(float3(albedo.a), 1.0);
                return outColor;
            } else if (debugPass == VT_DEBUGPASS_SPECULARITY) {
                outColor = float4(F0, 1.0);
                return outColor;
            } else if (debugPass == VT_DEBUGPASS_GLOSS) {
                outColor = float4(float3(1.0 - roughness), 1.0);
                return outColor;
            } else if (debugPass == VT_DEBUGPASS_METALNESS) {
                outColor = float4(float3(metallic), 1.0);
                return outColor;
            } else if (debugPass == VT_DEBUGPASS_AO) {
                outColor = float4(float3(ao), 1.0);
                return outColor;
            } else if (debugPass == VT_DEBUGPASS_EMISSION) {
                outColor = float4(linearToSrgb(emissive), 1.0);
                return outColor;
            } else if (debugPass == VT_DEBUGPASS_UV0) {
                outColor = float4(fragUV0, 0.0, 1.0);
                return outColor;
            }
        }
    }

    // The lit colour as an override chunk may replace it, before fog and tone mapping.
    color = forwardUserLitColor(color, albedo.rgb, N, fragWorldPos);

    // Fog by fogStartEndType.z (0 off): LINEAR, EXP or EXP2.
    // DEVIATION: depth is the linear view depth (clip.w, fragViewDepth), not upstream's
    // fragCoord.z / w, so the falloff is metric; not the radial distance, which fogs the frame's
    // edges harder.
    uint fogType = vtFeatureEnabled(VT_FEATURE_FOG_BIT)
        ? uint(lighting.fogStartEndType.z + 0.5) : 0u;
    if (vtFeatureEnabled(VT_FEATURE_SKY_HAZE_BIT)) {
        // A dynamic sky's haze replaces the fog: RADIAL distance and height
        // (dynamicSkyHazeAmount). Only the haze camera's variant carries it.
        DynamicSkyAtmosphere atmo;
        atmo.sunDir = lighting.hazeSunDir;
        atmo.betaR = lighting.hazeBetaR;
        atmo.betaM = lighting.hazeBetaM;
        atmo.night = lighting.hazeNight;
        atmo.nightParams = lighting.hazeNightParams;
        const float3 cameraPos = lighting.cameraPosExposure.xyz;
        const float amount = dynamicSkyHazeAmount(lighting.hazeParams, cameraPos, fragWorldPos);
        const float f = forwardUserFogFactor(clamp(1.0 - amount, 0.0, 1.0), fragWorldPos);
        color = lerp(dynamicSkyHazeColor(atmo, lighting.hazeRotation, fragWorldPos - cameraPos), color, f);
        fogType = 0u;
    }
    if (fogType != 0u) {
        float depth = fragViewDepth;
        float density = max(lighting.fogColorDensity.w, 0.0);
        float f;
        if (fogType == 1u) {
            float fogStart = lighting.fogStartEndType.x;
            float fogEnd = max(lighting.fogStartEndType.y, fogStart + 1e-3);
            f = (fogEnd - depth) / (fogEnd - fogStart);
        } else if (fogType == 2u) {
            f = exp(-depth * density);
        } else {
            float d = depth * density;
            f = exp(-d * d);
        }
        f = forwardUserFogFactor(clamp(f, 0.0, 1.0), fragWorldPos);
        color = lerp(lighting.fogColorDensity.rgb, color, f);
    }
    // The Hillaire atmosphere's air between the camera and the surface, after any fog.
    if (vtFeatureEnabled(VT_FEATURE_AERIAL_PERSPECTIVE_BIT)) {
        color = applyAerialPerspective(color, fragWorldPos);
    }

    vtOutputNormal = N;
    vtOutputGloss = 1.0 - roughness;

    if (vtFeatureEnabled(VT_FEATURE_LIGHTMAP_BAKE_BIT)) {
        // Bake output: linear light only, no exposure or tone mapping. Accumulating passes add
        // only their own light; the first wrote the ambient.
        float3 baked = vtFeatureEnabled(VT_FEATURE_LIGHTMAP_BAKE_ACCUM_BIT)
            ? bakeDirectLight : bakeDiffuseLight;
        outColor = float4(max(baked, float3(0.0)), 1.0);
        return outColor;
    }

        // Under a camera frame (bit 5) output linear HDR for compose.
    if ((lighting.flagsAndPad[0] & (1u << 5)) != 0u) {
        outColor = float4(forwardUserFragmentEnd(max(color, float3(0.0)), fragWorldPos, N), albedo.a);
        return outColor;
    }

    // Exposure and tone mapping, then the gamma encode (the swapchain is UNORM).
    color = applyToneMap(color);   // exposure + tonemap
    color = linearToSrgb(color);

    outColor = float4(forwardUserFragmentEnd(color, fragWorldPos, N), albedo.a);
    return outColor;
}
