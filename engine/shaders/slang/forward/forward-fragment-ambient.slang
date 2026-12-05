// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
    // Shadow catcher: REPLACES the result with the shadow factor, returned raw (no fog, tone
    // mapping or gamma) because it is a multiplicative blend coefficient. Returns before any
    // indirect composition.
    if (vtFeatureEnabled(VT_FEATURE_SHADOW_CATCHER_BIT)) {
        outColor = float4(float3(dShadowCatcher), 1.0);
        return outColor;
    }

    // Ambient diffuse from SH probes, the atlas's ambient rect or the flat ambient; the
    // specular from the atlas whenever it is bound. Never one if/else-if over probes and atlas,
    // or enabling probes drops every reflection. Kept apart for the occlusion split below.
    float3 ambientIrradiance = ambientIrradianceToward(N);
    // The ambient modifier (forward-fragment-ambient-modifier): probe volume ambient and
    // reflection scale.
    float reflectionOcclusion = 1.0;
    ambientIrradiance = forwardModifyAmbient(ambientIrradiance, N, fragWorldPos, reflectionOcclusion);
    // The specular share of the indirect term as it lands in `color`, AO included, so SSR adds
    // only the difference.
    float3 indirectSpecular = float3(0.0);
    // The material's own atlas, or the scene's unless flags bit 18 (useSkybox off) turns it off.
    if (vtFeatureEnabled(VT_FEATURE_PLANAR_REFLECTION_MAP_BIT)) {
        // The planar reflection map replaces the environment's reflections (not the ambient),
        // weighted by the gloss-aware Fresnel and reflectivity, without environment intensity.
        float3 R = vtFeatureEnabled(VT_FEATURE_ANISOTROPY_BIT)
            ? getReflDirAniso(N, V, anisoB, 1.0 - roughness, anisoIntensity)
            : reflect(-V, N);
        float3 Fr = ssrFresnel(NdotV, 1.0 - roughness, F0);
        if (vtFeatureEnabled(VT_FEATURE_IRIDESCENCE_BIT)) {
            Fr = lerp(Fr, iridFresnel, iridIntensity);
        }
        indirectSpecular = samplePlanarReflectionMap(fragWorldPos, R, 1.0 - roughness) * Fr * specularOn *
            material.envBoxMax.w;
        if (vtFeatureEnabled(VT_FEATURE_CLEARCOAT_BIT)) {
            ccReflection = samplePlanarReflectionMap(fragWorldPos, reflect(-V, ccNormalW), ccGlossiness) *
                getFresnelCC(max(dot(ccNormalW, V), 0.0));
        }
    } else if (envAvailable()) {
        float intensity = envIntensity();

        // Specular: reflect (anisotropy bends the normal first), pick a mip, trilinear.
        float3 R = vtFeatureEnabled(VT_FEATURE_ANISOTROPY_BIT)
            ? getReflDirAniso(N, V, anisoB, 1.0 - roughness, anisoIntensity)
            : reflect(-V, N);
        float3 envR = envRotate(envProject(R, fragWorldPos));
        float3 specDir = float3(-envR.x, envR.y, envR.z);
        float2 envUv = dirToEquirect(specDir);
        float level = clamp(roughness * 5.0, 0.0, 5.0);
        float l0 = floor(level);

        // Screen-space mip for the sharp rect; the second derivative pair is taken on
        // frac(u + 0.5) so the azimuthal wrap does not force the blurriest mip along the seam.
        float2 shinyUvFull = envUv * ATLAS_SIZE;
        float2 dxA = ddx(shinyUvFull);
        float2 dyA = ddy(shinyUvFull);
        float2 uvWrapped = float2(frac(envUv.x + 0.5), envUv.y) * ATLAS_SIZE;
        float2 dxB = ddx(uvWrapped);
        float2 dyB = ddy(uvWrapped);
        float maxd = min(max(dot(dxA, dxA), dot(dyA, dyA)),
                         max(dot(dxB, dxB), dot(dyB, dyB)));
        float shinyLevel = clamp(0.5 * log2(max(maxd, 1e-12)) - 1.0, 0.0, 5.0);
        float shinyL0 = floor(shinyLevel);

        // A mirror takes the unconvolved shiny rect, rougher the prefiltered chain.
        float3 envA;
        if (l0 == 0.0) {
            float3 shinyA = envFetch(mapShinyUv(envUv, shinyL0));
            float3 shinyB = envFetch(mapShinyUv(envUv, shinyL0 + 1.0));
            envA = lerp(shinyA, shinyB, shinyLevel - shinyL0);
        } else {
            envA = envFetch(mapRoughnessUv(envUv, l0));
        }
        float3 envB = envFetch(mapRoughnessUv(envUv, l0 + 1.0));
        float3 prefiltered = lerp(envA, envB, level - l0) * intensity;

        // Gloss-aware Fresnel (getFresnel), as SSR uses; Schlick-roughness runs far too hot.
        float3 Fr = ssrFresnel(NdotV, 1.0 - roughness, F0);
        if (vtFeatureEnabled(VT_FEATURE_IRIDESCENCE_BIT)) {
            Fr = lerp(Fr, iridFresnel, iridIntensity);
        }
        indirectSpecular = prefiltered * Fr * specularOn * material.envBoxMax.w;

        if (vtFeatureEnabled(VT_FEATURE_CLEARCOAT_BIT)) {
            // Clearcoat environment reflection at the coat's roughness and fixed-F0 Fresnel.
            // Composed in the tail; indirectSpecular keeps the base's alone for occlusion and SSR.
            float3 ccR = envRotate(envProject(reflect(-V, ccNormalW), fragWorldPos));
            float2 ccEnvUv = dirToEquirect(normalize(float3(-ccR.x, ccR.y, ccR.z)));
            float ccLevel = clamp(1.0 - ccGlossiness, 0.0, 1.0) * 5.0;
            float ccL0 = floor(ccLevel);
            float3 ccEnv;
            if (ccL0 == 0.0) {
                float3 a = envFetch(mapShinyUv(ccEnvUv, 0.0));
                float3 b = envFetch(mapShinyUv(ccEnvUv, 1.0));
                ccEnv = lerp(a, b, ccLevel);
            } else {
                float3 a = envFetch(mapRoughnessUv(ccEnvUv, ccL0));
                float3 b = envFetch(mapRoughnessUv(ccEnvUv, ccL0 + 1.0));
                ccEnv = lerp(a, b, ccLevel - ccL0);
            }
            ccReflection = ccEnv * intensity * getFresnelCC(max(dot(ccNormalW, V), 0.0));
        }
    } else if (vtFeatureEnabled(VT_FEATURE_SKYBOX_REFLECTION_BIT) && (material.flags & (1u << 18)) == 0u) {
        // A skybox and no atlas: reflect the skybox cube itself, not prefiltered by gloss, with
        // its intensity, rotation and X negation. The ambient stays flat.
        float intensity = envIntensity();
        float3 R = vtFeatureEnabled(VT_FEATURE_ANISOTROPY_BIT)
            ? getReflDirAniso(N, V, anisoB, 1.0 - roughness, anisoIntensity)
            : reflect(-V, N);
        float3 skyR = envRotate(envProject(R, fragWorldPos));
        float3 reflected = decodeEnv(skyboxCube.Sample(linearClampSampler, float3(-skyR.x, skyR.y, skyR.z))) * intensity;
        float3 Fr = ssrFresnel(NdotV, 1.0 - roughness, F0);
        if (vtFeatureEnabled(VT_FEATURE_IRIDESCENCE_BIT)) {
            Fr = lerp(Fr, iridFresnel, iridIntensity);
        }
        indirectSpecular = reflected * Fr * specularOn * material.envBoxMax.w;

        if (vtFeatureEnabled(VT_FEATURE_CLEARCOAT_BIT)) {
            float3 ccR = envRotate(envProject(reflect(-V, ccNormalW), fragWorldPos));
            float3 ccSky = decodeEnv(skyboxCube.Sample(linearClampSampler, float3(-ccR.x, ccR.y, ccR.z))) * intensity;
            ccReflection = ccSky * getFresnelCC(max(dot(ccNormalW, V), 0.0));
        }
    }
    // No kD on the irradiance: diffuseAlbedo already carries (1 - metallic). No specular floor
    // without an atlas, or metals light from nothing. The ambient diffuse is scaled by
    // (1 - specularity) when the material renders specular.
    ambientIrradiance *= lerp(float3(1.0), float3(1.0) - F0, specularOn);
    // The ambient tint; the bake accumulator keeps the untinted ambient, a lightmap replaces it.
    float3 indirectDiffuse = ambientIrradiance * material.ambientTint.rgb * diffuseAlbedo;
    // Diffuse transmission: the ambient from behind, scaled as the ambient diffuse; none under a
    // lightmap.
    float3 dtAmbient = float3(0.0);
    if (vtFeatureEnabled(VT_FEATURE_DIFFUSE_TRANSMISSION_BIT) && !vtFeatureEnabled(VT_FEATURE_LIGHTMAP_BIT)) {
        float backOcclusion = 1.0;
        dtAmbient = forwardModifyAmbient(ambientIrradianceToward(-N), -N, fragWorldPos, backOcclusion) *
            lerp(float3(1.0), float3(1.0) - F0, specularOn) * material.ambientTint.rgb;
    }
    bakeDiffuseLight += ambientIrradiance;
    // Sheen IBL: the atlas at the sheen roughness, scaled by the analytical albedo.
    if (vtFeatureEnabled(VT_FEATURE_SHEEN_BIT) && envAvailable()) {
        float3 sheenR = envRotate(envProject(reflect(-V, N), fragWorldPos));
        float2 sheenEnvUv = dirToEquirect(normalize(float3(-sheenR.x, sheenR.y, sheenR.z)));
        float sheenLevel = clamp(sheenRoughness, 0.0, 1.0) * 5.0;
        float sheenL0 = floor(sheenLevel);

        float3 sheenEnvColor;
        if (sheenL0 == 0.0) {
            float3 sa = envFetch(mapShinyUv(sheenEnvUv, 0.0));
            float3 sb = envFetch(mapShinyUv(sheenEnvUv, 1.0));
            sheenEnvColor = lerp(sa, sb, sheenLevel);
        } else {
            float3 sa = envFetch(mapRoughnessUv(sheenEnvUv, sheenL0));
            float3 sb = envFetch(mapRoughnessUv(sheenEnvUv, sheenL0 + 1.0));
            sheenEnvColor = lerp(sa, sb, sheenLevel - sheenL0);
        }
        sheenSpecularIndirect = sheenEnvColor * envIntensity()
            * sheenTint * sheenIBLApprox(max(dot(N, V), 0.001), sheenRoughness);
    }

    // AO on the ambient diffuse; the bake and direct light are occluded only under
    // occludeDirect, in the occlusion block below.
    indirectDiffuse *= ao;
    dtAmbient *= ao;
    if (vtFeatureEnabled(VT_FEATURE_LIGHTMAP_BIT)) {
        // The bake (linear light) REPLACES the ambient diffuse, so nothing is lit twice.
        indirectDiffuse = max(sampleLightMap(fragUV1).rgb, float3(0.0)) * diffuseAlbedo;
    }
    // The ambient modifier's reflection occlusion; a lightmap replaces it with the ambient.
    if (!vtFeatureEnabled(VT_FEATURE_LIGHTMAP_BIT)) {
        indirectSpecular *= reflectionOcclusion;
        ccReflection *= reflectionOcclusion;
        sheenSpecularIndirect *= reflectionOcclusion;
    } else {
        reflectionOcclusion = 1.0;
    }
    color += indirectDiffuse + indirectSpecular;
    if (vtFeatureEnabled(VT_FEATURE_REFLECTION_PROBE_BIT)) {
        // Every reflection source samples the one (bent) reflection direction.
        float3 reflectDir = vtFeatureEnabled(VT_FEATURE_ANISOTROPY_BIT)
            ? getReflDirAniso(N, V, anisoB, 1.0 - roughness, anisoIntensity)
            : reflect(-V, N);
        float3 sampleDir = reflectDir;

        // Box projection: intersect the ray with the probe box, then re-aim from the box CENTRE.
        if (lighting.reflectionProbeParams.x > 0.5) {
            float3 boxMin = lighting.reflectionProbeBoxMin.xyz;
            float3 boxMax = lighting.reflectionProbeBoxMax.xyz;
            float3 safeDir = select(abs(reflectDir) < float3(1e-6),
                select(reflectDir < float3(0.0), float3(-1e-6), float3(1e-6)), reflectDir);
            float3 invDir = 1.0 / safeDir;
            float3 rbmax = (boxMax - fragWorldPos) * invDir;
            float3 rbmin = (boxMin - fragWorldPos) * invDir;
            float3 rbminmax = select(safeDir > float3(0.0), rbmax, rbmin);
            float fa = min(min(rbminmax.x, rbminmax.y), rbminmax.z);
            float3 posOnBox = fragWorldPos + reflectDir * fa;
            sampleDir = normalize(posOnBox - (boxMin + boxMax) * 0.5);
        }

        // The cube convention flips X, as every sky path.
        float3 cubeDir = float3(-sampleDir.x, sampleDir.y, sampleDir.z);
        float gloss = 1.0 - roughness;
        // A probe cube is sampled at the screen-footprint level whatever the gloss (a mirror),
        // and is gamma-encoded, so it is decoded before adding to linear light.
        float3 probeSpecular =
            (lighting.reflectionProbeParams.w > 0.5 ? reflectionProbeCube.Sample(linearClampSampler, cubeDir).rgb
                : srgbToLinear(reflectionProbeCube.Sample(linearClampSampler, cubeDir).rgb)) * lighting.reflectionProbeParams.y;

        float3 probeFresnel = ssrFresnel(NdotV, gloss, F0);
        if (vtFeatureEnabled(VT_FEATURE_IRIDESCENCE_BIT)) {
            probeFresnel = lerp(probeFresnel, iridFresnel, iridIntensity);
        }

        // The probe REPLACES the environment specular already in `color`: add the difference.
        float3 replaced = probeSpecular * probeFresnel * specularOn * material.envBoxMax.w * reflectionOcclusion;
        color += replaced - indirectSpecular;
        indirectSpecular = replaced;
    }
    // SSR: march the reflection ray against the depth grab and blend the colour grab OVER the
    // probe or atlas specular at a hit. Colour at an explicit LOD, depth point-sampled
    // (a silhouette test), each crossing bisected.
    if (vtFeatureEnabled(VT_FEATURE_SSR_BIT) &&
        lighting.cameraNearFar.z > 0.5 && lighting.cameraNearFar.w > 0.5) {
        float ssrNear = lighting.cameraNearFar.x;
        float ssrFar = lighting.cameraNearFar.y;
        float3 ssrR = reflect(-V, N);

        const int SSR_STEPS = 48;
        const int SSR_REFINE = 6;
        float ssrMaxDist = 0.4 * (ssrFar - ssrNear);
        float ssrStep = ssrMaxDist / float(SSR_STEPS);
        float ssrThickness = ssrStep * 1.25;   // view-space tolerance behind the surface

        float2 ssrHitUv = float2(0.0);
        float ssrHit = 0.0;
        float ssrHitT = 0.0;   // distance along the ray to the hit
        float ssrHitW = 1.0;   // the hit's view depth
        if (vtFeatureEnabled(VT_FEATURE_SSR_HIZ_BIT)) {
            // Hi-Z trace: the ray as a straight line in (uv, depth buffer value) through the
            // pyramid's nearest depth (r). A cell the ray stays in front of is skipped at a
            // coarser level; otherwise it descends, and at the finest level the depth map
            // decides with the march's thickness.
            const uint hiZLane = lighting.flagsAndPad[3];
            const float4 clipStart = mul(float4(fragWorldPos, 1.0), lighting.viewProjection);
            float4 clipEnd = mul(float4(fragWorldPos + ssrR * ssrMaxDist, 1.0), lighting.viewProjection);
            const float wTravel = clipEnd.w - clipStart.w;   // view depth gained over ssrMaxDist
            // A ray toward the camera stops short of the eye's plane.
            const float wFloor = 0.5 * ssrNear;
            if (clipEnd.w < wFloor) {
                clipEnd = lerp(clipStart, clipEnd, (clipStart.w - wFloor) / max(clipStart.w - clipEnd.w, 1e-6));
            }
            if (clipStart.w > wFloor) {
                const float3 ndcStart = clipStart.xyz / clipStart.w;
                const float3 ndcEnd = clipEnd.xyz / clipEnd.w;
                const float3 rayStart = float3(ndcStart.xy * float2(0.5, -0.5) + 0.5, ndcStart.z * 0.5 + 0.5);
                const float3 rayDelta = float3(ndcEnd.xy * float2(0.5, -0.5) + 0.5, ndcEnd.z * 0.5 + 0.5) - rayStart;

                const float2 depthSize = float2(vtTextureSize(sceneDepthGrab, 0));
                uint hiZWidth, hiZHeight, hiZLevels;
                VT_BINDLESS_TEXTURE(hiZLane).GetDimensions(0u, hiZWidth, hiZHeight, hiZLevels);
                const int2 hiZSize = int2(int(hiZWidth), int(hiZHeight));
                const int topLevel = int(hiZLevels) - 1;

                // Where the ray leaves the screen, and a start two depth texels out.
                const float2 pixels = abs(rayDelta.xy) * depthSize;
                const float pixelLength = max(max(pixels.x, pixels.y), 1e-4);
                float sEnd = 1.0;
                if (rayDelta.x > 0.0) { sEnd = min(sEnd, (1.0 - rayStart.x) / rayDelta.x); }
                if (rayDelta.x < 0.0) { sEnd = min(sEnd, -rayStart.x / rayDelta.x); }
                if (rayDelta.y > 0.0) { sEnd = min(sEnd, (1.0 - rayStart.y) / rayDelta.y); }
                if (rayDelta.y < 0.0) { sEnd = min(sEnd, -rayStart.y / rayDelta.y); }
                const float sTexel = 1.0 / pixelLength;       // one depth texel along the ray
                float s = 2.0 * sTexel;
                int level = min(1, topLevel);

                const int SSR_HIZ_STEPS = 64;
                for (int i = 0; i < SSR_HIZ_STEPS && s < sEnd && topLevel >= 0; ++i) {
                    const float3 at = rayStart + rayDelta * s;
                    // The pyramid cell holding the point: 2^(level + 1) depth texels wide.
                    const int span = 1 << (level + 1);
                    const int2 levelSize = max(hiZSize >> level, int2(1, 1));
                    const int2 cell = min(int2(at.xy * depthSize) / span, levelSize - 1);
                    const float nearest = VT_BINDLESS_TEXTURE(hiZLane).Load(int3(cell, level)).r;

                    // Where the ray leaves the cell, a quarter texel into the next.
                    const float2 cellLow = float2(cell * span) / depthSize;
                    const float2 cellHigh = float2((cell + 1) * span) / depthSize;
                    float sExit = sEnd;
                    if (rayDelta.x > 0.0) { sExit = min(sExit, (cellHigh.x - rayStart.x) / rayDelta.x); }
                    if (rayDelta.x < 0.0) { sExit = min(sExit, (cellLow.x - rayStart.x) / rayDelta.x); }
                    if (rayDelta.y > 0.0) { sExit = min(sExit, (cellHigh.y - rayStart.y) / rayDelta.y); }
                    if (rayDelta.y < 0.0) { sExit = min(sExit, (cellLow.y - rayStart.y) / rayDelta.y); }
                    sExit = max(sExit, s) + 0.25 * sTexel;

                    const float depthExit = rayStart.z + rayDelta.z * min(sExit, sEnd);
                    if (max(at.z, depthExit) < nearest) {
                        s = sExit;
                        level = min(level + 1, topLevel);
                        continue;
                    }
                    if (level > 0) {
                        --level;
                        continue;
                    }
                    // The finest cell: the depth map decides between where the ray reaches the
                    // cell's nearest depth and where it leaves the cell.
                    const float sReach = rayDelta.z > 0.0 ? clamp((nearest - rayStart.z) / rayDelta.z, s, sExit) : s;
                    const float sLeave = min(sExit, sEnd);
                    for (int k = 0; k < 3 && ssrHit < 0.5; ++k) {
                        const float sTest = lerp(sReach, sLeave, 0.5 * float(k));
                        const float3 test = rayStart + rayDelta * sTest;
                        const float rawDepth = sceneDepthGrab.SampleLevel(nearestClampSampler, test.xy, 0.0).r;
                        const float sceneZ = (ssrNear * ssrFar) / max(ssrFar - rawDepth * (ssrFar - ssrNear), 1e-6);
                        const float rayZ = (ssrNear * ssrFar) / max(ssrFar - test.z * (ssrFar - ssrNear), 1e-6);
                        const float diff = rayZ - sceneZ;   // > 0: behind the surface
                        if (diff > 0.0 && diff < ssrThickness) {
                            ssrHitUv = test.xy;
                            ssrHit = 1.0;
                            ssrHitW = rayZ;
                            // The view depth grows evenly along the ray in the world.
                            ssrHitT = abs(wTravel) > 1e-5
                                ? clamp((rayZ - clipStart.w) / wTravel, 0.0, 1.0) * ssrMaxDist
                                : sTest * ssrMaxDist;
                        }
                    }
                    if (ssrHit > 0.5) {
                        break;
                    }
                    s = sExit;
                }
            }
        } else {
            float tPrev = 0.0;
            for (int i = 1; i <= SSR_STEPS; ++i) {
                float t = ssrStep * float(i);
                float3 samplePos = fragWorldPos + ssrR * t;
                float4 clip = mul(float4(samplePos, 1.0), lighting.viewProjection);
                if (clip.w <= 0.0) break;                     // behind the camera
                // NDC +Y is the top row on both backends (Vulkan's negative-height viewport).
                float2 uv = clip.xy / clip.w * float2(0.5, -0.5) + 0.5;
                if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) break;
                float rawDepth = sceneDepthGrab.SampleLevel(nearestClampSampler, uv, 0.0).r;
                float sceneZ = (ssrNear * ssrFar) / max(ssrFar - rawDepth * (ssrFar - ssrNear), 1e-6);
                float diff = clip.w - sceneZ;                 // >0 = behind the surface
                if (diff > 0.0) {
                    // Bisect to any crossing and judge the thickness there; a rejected
                    // silhouette jump does not end the march.
                    float lo = tPrev, hi = t;
                    float2 hitUv = uv;
                    float hitDiff = diff;
                    float hitT = t, hitW = clip.w;
                    for (int k = 0; k < SSR_REFINE; ++k) {
                        float mid = 0.5 * (lo + hi);
                        float4 c = mul(float4(fragWorldPos + ssrR * mid, 1.0), lighting.viewProjection);
                        float2 u = c.xy / c.w * float2(0.5, -0.5) + 0.5;
                        float rd = sceneDepthGrab.SampleLevel(nearestClampSampler, u, 0.0).r;
                        float d = c.w - (ssrNear * ssrFar) / max(ssrFar - rd * (ssrFar - ssrNear), 1e-6);
                        if (d > 0.0) { hi = mid; hitUv = u; hitDiff = d; hitT = mid; hitW = c.w; } else { lo = mid; }
                    }
                    if (hitDiff < ssrThickness) {
                        ssrHitUv = hitUv;
                        ssrHit = 1.0;
                        ssrHitT = hitT;
                        ssrHitW = hitW;
                        break;
                    }
                }
                tPrev = t;
            }
        }

        if (ssrHit > 0.0) {
            // The grab is gamma-encoded, except under a camera frame (bit 5): decode only then.
            // Roughness cone: half-angle ~ roughness^2; its footprint at the hit in grab pixels
            // picks the mip. Explicit LOD: derivatives are undefined behind the loop.
            float tanCone = roughness * roughness;
            float p11 = length(float3(lighting.viewProjection[0][1], lighting.viewProjection[1][1], lighting.viewProjection[2][1]));
            float focalPx = 0.5 * float(vtTextureSize(sceneColorGrab, 0).y) * p11;
            float footprintPx = tanCone * ssrHitT * focalPx / max(ssrHitW, 1e-3);
            float maxLod = max(float(vtTextureLevels(sceneColorGrab)) - 1.0, 0.0);
            float ssrLod = clamp(log2(max(footprintPx, 1.0)), 0.0, maxLod);
            float3 ssrColor = sceneColorGrab.SampleLevel(linearClampSampler, ssrHitUv, ssrLod).rgb;
            if ((lighting.flagsAndPad[0] & (1u << 5)) == 0u) {
                ssrColor = srgbToLinear(ssrColor);
            }
            // Fade at screen edges.
            float2 eLo = smoothstep(float2(0.0), float2(0.12), ssrHitUv);
            float2 eHi = 1.0 - smoothstep(float2(0.88), float2(1.0), ssrHitUv);
            float edgeFade = eLo.x * eLo.y * eHi.x * eHi.y;
            float gloss = 1.0 - roughness;
            // Very rough surfaces fade where the mip chain cannot stand in for the lobe.
            float roughFade = 1.0 - smoothstep(0.7, 1.0, roughness);
            float3 ssrFres = ssrFresnel(NdotV, gloss, F0);
            float3 replaced = lerp(indirectSpecular, ssrColor * ssrFres * specularOn,
                edgeFade * roughFade);
            color += replaced - indirectSpecular;
            indirectSpecular = replaced;
        }
    }
    // Occlusion, once every specular term is final; `color` holds the totals, so an occluded
    // share is taken out as `x * (f - 1)`.
    if ((material.flags & FLAG_OCCLUDE_DIRECT) != 0u) {
        // occludeDirect: the direct diffuse, and the bake if any.
        float3 occludedDiffuse = directDiffuse;
        if (vtFeatureEnabled(VT_FEATURE_LIGHTMAP_BIT)) {
            occludedDiffuse += indirectDiffuse;
        }
        color += occludedDiffuse * (ao - 1.0);
    }
    if (material.occludeSpecularMode != SPECOCC_NONE) {
        float specOcc = 1.0;
        if (material.occludeSpecularMode == SPECOCC_AO) {
            specOcc = ao;
        } else if (material.occludeSpecularMode == SPECOCC_GLOSSDEPENDENT) {
            // Approximated specular occlusion from AO (tri-Ace, CEDEC 2011).
            float specPow = exp2((1.0 - roughness) * 11.0);
            specOcc = clamp(pow(NdotV + ao, 0.01 * specPow) - 1.0 + ao, 0.0, 1.0);
        }
        specOcc = lerp(1.0, specOcc, clamp(material.occludeSpecularIntensity, 0.0, 1.0));
        color += (directSpecular + indirectSpecular) * (specOcc - 1.0);
        directSpecular *= specOcc;
        indirectSpecular *= specOcc;
        if (vtFeatureEnabled(VT_FEATURE_SHEEN_BIT)) {
            // Sheen is added in the tail, so it is occluded in place.
            sheenSpecularDirect *= specOcc;
            sheenSpecularIndirect *= specOcc;
        }
    }
    // Diffuse transmission takes dtIntensity of the diffuse light; the reflection in `color`
    // gives up its share. Before refraction, which replaces it, and before the tail's layers.
    if (vtFeatureEnabled(VT_FEATURE_DIFFUSE_TRANSMISSION_BIT)) {
        const float directOcclusion = (material.flags & FLAG_OCCLUDE_DIRECT) != 0u ? ao : 1.0;
        const float3 diffuseReflection = directDiffuse * directOcclusion +
            indirectDiffuse * (vtFeatureEnabled(VT_FEATURE_LIGHTMAP_BIT) ? directOcclusion : 1.0);
        const float3 transmitted = dtColor * (dtAmbient + dtDirect * directOcclusion);
        color += dtIntensity * (transmitted - diffuseReflection);
    }
    if (vtFeatureEnabled(VT_FEATURE_TRANSMISSION_BIT)) {
        // The scalar maps, sampled once for both refraction paths.
        float refractionFactor = material.transmissionFactor;
        float refractionThickness = material.thickness;
        if (material.mapChannelParams.w >= 0.0) {
            refractionFactor *= sampleRefractionMap(fragUV0)[int(material.mapChannelParams.w)];
        }
        if (material.mapChannelParams.z >= 0.0) {
            refractionThickness *= sampleThicknessMap(fragUV0)[int(material.mapChannelParams.z)];
        }
        if (vtFeatureEnabled(VT_FEATURE_DYNAMIC_REFRACTION_BIT) &&
            lighting.cameraNearFar.z > 0.5 && refractionFactor > 0.0) {
            // Dynamic refraction: the scene colour grab at the refracted exit point.
            float ior = max(material.refractionIndex, 1.001);
            float thickness = max(refractionThickness, 0.0);

            // Dispersion (KHR_materials_dispersion): eta per channel, R/G/B sampled apart.
            float dispersion = max(material.dispersionParams.x, 0.0);
            float eta = 1.0 / ior;
            float halfSpread = (ior - 1.0) * 0.025 * dispersion;
            int refrSamples = (dispersion > 0.0) ? 3 : 1;

            // Higher IOR and rougher surfaces read blurrier grab mips.
            float grabMips =
                log2(max(float(vtTextureSize(sceneColorGrab, 0).x), 2.0));
            float gloss = 1.0 - roughness;

            float3 refrColor = float3(0.0);
            // Absorption length: the last refraction vector built, carrying the model scale.
            float refractionLength = 0.0;
            for (int ch = 0; ch < refrSamples; ++ch) {
                float etaCh = (refrSamples == 1)
                    ? eta : (eta + halfSpread * float(ch - 1));
                float3 refrDir = refract(-V, N, etaCh);

                // Scaled by thickness and the per-axis model scale; total internal reflection
                // falls back to the surface point.
                float3 modelScale = input.modelScale;
                float3 refractionVector = (dot(refrDir, refrDir) > 0.0)
                    ? normalize(refrDir) * thickness * modelScale : float3(0.0);
                refractionLength = length(refractionVector);

                float4 projected = mul(float4(fragWorldPos + refractionVector, 1.0), lighting.viewProjection);
                float invW = 1.0 / max(projected.w, 1e-6);
                // Same NDC-to-texture mapping as SSR.
                float2 grabUv = clamp(projected.xy * invW * float2(0.5, -0.5) + 0.5,
                    0.001, 0.999);

                float iorCh = 1.0 / etaCh;
                float iorToRoughness = clamp(1.0 - gloss, 0.0, 1.0) *
                    clamp(iorCh * 2.0 - 2.0, 0.0, 1.0);
                float refractionLod = grabMips * iorToRoughness;
                // Decoded unless the grab is a camera frame's linear one.
                float3 sampleColor =
                    sceneColorGrab.SampleLevel(linearClampSampler, grabUv, refractionLod).rgb;
                if ((lighting.flagsAndPad[0] & (1u << 5)) == 0u) {
                    sampleColor = srgbToLinear(sampleColor);
                }
                if (refrSamples == 1) {
                    refrColor = sampleColor;
                } else {
                    refrColor[ch] = sampleColor[ch];
                }
            }

            // Beer's law over the refracted length (0 transmits all), then the albedo ONCE.
            if (material.attenuationParams.w > 0.0) {
                float3 attColor = clamp(material.attenuationParams.rgb, 0.0001, 1.0);
                refrColor *= exp(-(-log(attColor) / material.attenuationParams.w) *
                    refractionLength);
            }

            // Weighted by the gloss-aware Fresnel the reflections use.
            float3 refrFresnel = getFresnel(dot(N, V), gloss, F0);
            if (vtFeatureEnabled(VT_FEATURE_IRIDESCENCE_BIT)) {
                refrFresnel = lerp(refrFresnel, iridFresnel, iridIntensity);
            }
            refrColor *= diffuseAlbedo * (float3(1.0) - refrFresnel);

            // The transmission factor replaces diffuse with refraction; specular stays.
            float3 specPart = directSpecular + indirectSpecular;
            color = lerp(color, refrColor + specPart, clamp(refractionFactor, 0.0, 1.0));
        } else if (!vtFeatureEnabled(VT_FEATURE_PLANAR_REFLECTION_MAP_BIT) && envAvailable() && refractionFactor > 0.0) {
            // Env-atlas refraction: the atlas along the REFRACTED direction.
            float3 refrDir = refract(-V, N, 1.0 / max(material.refractionIndex, 1.001));
            float3 refrColor = (dot(refrDir, refrDir) > 0.0)
                ? sampleEnvAtlas(envProject(normalize(refrDir), fragWorldPos), roughness) * envIntensity()
                : float3(0.0);
            if (material.attenuationParams.w > 0.0) {
                // Beer's law, as the dynamic path.
                refrColor *= pow(max(material.attenuationParams.rgb, float3(1e-4)),
                    float3(max(refractionThickness, 0.0) / material.attenuationParams.w));
            }
            // Reproduced upstream quirk: the albedo TWICE and no Fresnel weight on the cube
            // path (the dynamic path applies it once).
            refrColor *= diffuseAlbedo * diffuseAlbedo;
            float3 specPart = directSpecular + indirectSpecular;
            color = lerp(color, refrColor + specPart,
                clamp(refractionFactor, 0.0, 1.0));
        }
    }

