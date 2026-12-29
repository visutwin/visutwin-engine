// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// The lit, unlit or sky colour of a fragment; the entries in forward-fragment-entries write it
// out with whatever else their targets take (forward-fragment-output).
float4 forwardShade(ForwardVarying input, bool isFrontFace)
{
    // The inputs under the names every chunk reads them by.
    float4 outColor = float4(0.0, 0.0, 0.0, 0.0);
    vtFragCoord = input.position;
    // A mirroring transform turns the winding over, as Renderer::applyNodeScaleFlip has it for culling.
    vtFrontFacing = isFrontFace;
    if (vtFeatureEnabled(VT_FEATURE_DOUBLE_SIDED_BIT) && determinant(float3x3(drawModel())) < 0.0) {
        vtFrontFacing = !isFrontFace;
    }
    float3 fragWorldPos = input.worldPos;
    float3 fragWorldNormal = input.worldNormal;
    float2 fragUV0 = input.uv0;
    float2 fragUV1 = input.uv1;
    float4 fragWorldTangent = input.worldTangent;
    float fragViewDepth = input.viewDepth;
    float4 fragColor = input.color;
    // A probe volume bake's lighting quad: the surface its radiance-atlas texel saw.
    ProbeBakeSurface probeBake = {};
    if (vtFeatureEnabled(VT_FEATURE_PROBE_LIGHTING_BIT)) {
        probeBake = probeBakeSurface(input.position.xy);
        fragWorldPos = probeBake.position;
        fragWorldNormal = probeBake.normal;
        fragViewDepth = probeBake.distance;
    }
    // Clipped geometry is absent from every pass, so clip before the alpha test and pick.
    applyClipPlanes(fragWorldPos);
    applyLodFade(input.position.xy, input.lodFade);
    // Skybox. The sky vertex stage carries the pre-transform position in the normal varying,
    // which is the view ray (world position minus camera cancels at globe scale).
    if (vtFeatureEnabled(VT_FEATURE_SKYBOX_BIT)) {
        // Dome projection: view from the dome centre so the lower hemisphere reads as ground.
        uint skyFlags = uint(lighting.skyParams2.w + 0.5);
        float3 dir = ((skyFlags & 2u) != 0u)
            ? normalize(fragWorldPos - lighting.skyParams2.xyz)
            : normalize(fragWorldNormal);
        float3 sky;
        if (vtFeatureEnabled(VT_FEATURE_ATMOSPHERE_LUT_BIT)) {
            // The Hillaire atmosphere's tables replace the cubemap and atlas sky.
            sky = hillaireSky(dir);
        } else if (vtFeatureEnabled(VT_FEATURE_ATMOSPHERE_BIT)) {
            // Nishita scattering replaces the cubemap and atlas sky.
            sky = nishitaScatter(dir);
        } else if ((skyFlags & 1u) != 0u) {
            // Negated X matches the atlas lookup handedness.
            float intensity = max(lighting.envParams.x, 0.0);
            float3 cubeDir = cubeMapRotate(dir);
            sky = decodeEnv(skyboxCube.Sample(linearClampSampler, float3(-cubeDir.x, cubeDir.y, cubeDir.z))) * intensity;
        } else if (vtFeatureEnabled(VT_FEATURE_ENV_ATLAS_BIT) &&
                   lighting.envParams.y > 0.5) {
            // Negate X as every other env-atlas lookup does, or the sky renders mirrored.
            float intensity = max(lighting.envParams.x, 0.0);
            float3 rotatedDir = cubeMapRotate(dir);
            float3 atlasDir = float3(-rotatedDir.x, rotatedDir.y, rotatedDir.z);
            sky = decodeEnv(envAtlas.Sample(mapRoughnessUv(dirToEquirect(atlasDir),
                                    max(lighting.envParams.w, 0.0)))) * intensity;
        } else {
            sky = material.baseColor.rgb;
        }
        // Under a camera frame (bit 5) leave linear HDR for compose, or it encodes twice.
        if ((lighting.flagsAndPad[0] & (1u << 5)) != 0u) {
            outColor = float4(max(sky, float3(0.0)), 1.0);
            return outColor;
        }
        sky = applyToneMap(sky);                         // exposure + tonemap
        outColor = float4(linearToSrgb(sky), 1.0); // display-gamma encode
        return outColor;
    }

    // Each map uses its own UV set and transform.
    float2 uvBase = applyUvTransform(
        ((material.flags & FLAG_BASE_UV1) != 0u) ? fragUV1 : fragUV0,
        material.baseColorTransform0, material.baseColorTransform1);
    float2 uvNormal = applyUvTransform(
        ((material.flags & FLAG_NORMAL_UV1) != 0u) ? fragUV1 : fragUV0,
        material.normalTransform0, material.normalTransform1);
    float2 uvMetalRough = applyUvTransform(
        ((material.flags & FLAG_METALROUGH_UV1) != 0u) ? fragUV1 : fragUV0,
        material.metalRoughTransform0, material.metalRoughTransform1);
    float2 uvGloss = applyUvTransform(fragUV0, material.glossTransform0, material.glossTransform1);
    float2 uvOcclusion = applyUvTransform(
        ((material.flags & FLAG_OCCLUSION_UV1) != 0u) ? fragUV1 : fragUV0,
        material.occlusionTransform0, material.occlusionTransform1);
    float2 uvEmissive = applyUvTransform(
        ((material.flags & FLAG_EMISSIVE_UV1) != 0u) ? fragUV1 : fragUV0,
        material.emissiveTransform0, material.emissiveTransform1);

    // Parallax offsets every material UV before sampling. Gated on the flag bit too: an unbound
    // image reads white. The parallax state below feeds the directional light's self-shadowing.
    float3 parallaxTangent = float3(1.0, 0.0, 0.0);
    float3 parallaxBitangent = float3(0.0, 0.0, 1.0);
    float3 parallaxNormalGeom = float3(0.0, 1.0, 0.0);
    float2 parallaxUv = float2(0.0);
    float parallaxSurfaceDepth = 0.0;
    bool parallaxShadowActive = false;

    if (vtFeatureEnabled(VT_FEATURE_PARALLAX_BIT) &&
        (material.flags & FLAG_HAS_HEIGHTMAP) != 0u &&
        material.heightMapFactor > 0.0) {
        float3 nGeom = normalize(fragWorldNormal);
        float3 vPar = normalize(lighting.cameraPosExposure.xyz - fragWorldPos);
        float3 tPar = fragWorldTangent.xyz;
        if (dot(tPar, tPar) >= 1e-6) {
            tPar = normalize(tPar);
            // Bitangent from the unflipped normal; a back face flips only the normal column.
            float3 bPar = normalize(cross(nGeom, tPar)) * fragWorldTangent.w;
            if (vtFeatureEnabled(VT_FEATURE_DOUBLE_SIDED_BIT) && !vtFrontFacing) {
                nGeom = -nGeom;
            }
            float3 viewDirTS = normalize(
                float3(dot(tPar, vPar), dot(bPar, vPar), dot(nGeom, vPar)));
            float heightBase = clamp(material.heightMapParams.x, 0.0, 1.0);
            float2 uvDelta = parallaxUvOffset(uvBase, viewDirTS, material.heightMapFactor, heightBase,
                material.heightMapParams.z, material.heightMapParams.w > 0.5);
            float2 pomUv = uvBase + uvDelta;
            uvBase       += uvDelta;
            uvNormal     += uvDelta;
            uvMetalRough += uvDelta;
            uvGloss      += uvDelta;
            uvOcclusion  += uvDelta;
            uvEmissive   += uvDelta;

            parallaxTangent = tPar;
            parallaxBitangent = bPar;
            parallaxNormalGeom = nGeom;
            parallaxUv = pomUv;
            parallaxSurfaceDepth = parallaxSampleDepth(pomUv, heightBase);
            parallaxShadowActive = material.heightMapParams.y > 0.0;
        }
    }

    // Under MSDF the base slot holds a distance field, read by the unlit path below.
    float4 baseSample = (vtFeatureEnabled(VT_FEATURE_BASE_COLOR_MAP_BIT) && !vtFeatureEnabled(VT_FEATURE_MSDF_BIT))
        ? sampleBaseColorMap(uvBase) : float4(1.0);
    // fragColor is 1 except in the vertex-colour variants. Flag bit 28 takes it OFF the diffuse
    // (so a zero flags word keeps it), bit 23 routes it to emissive; alpha always modulates opacity.
    bool diffuseVertexColorOff = (material.flags & (1u << 28)) != 0u;
    float4 vertexTint = diffuseVertexColorOff ? float4(1.0, 1.0, 1.0, fragColor.a) : fragColor;
    // Colours are authored in gamma space: decode the factor AND the sample. An instance colour
    // (80-byte stride) replaces the material's base colour.
    const float4 baseFactor = vtFeatureEnabled(VT_FEATURE_INSTANCING_COLOR_BIT) ? input.instanceColor : material.baseColor;
    // A map in a float format stores linear colours already (a render target a pass drew).
    const float3 baseSampleLinear = vtFeatureEnabled(VT_FEATURE_BASE_COLOR_MAP_LINEAR_BIT)
        ? baseSample.rgb : srgbToLinear(baseSample.rgb);
    float3 baseLinear = srgbToLinear(baseFactor.rgb) * baseSampleLinear;
    float4 albedo = float4(baseLinear * vertexTint.rgb,
        baseFactor.a * baseSample.a * vertexTint.a);
    if (vtFeatureEnabled(VT_FEATURE_PROBE_LIGHTING_BIT)) {
        albedo = float4(probeBake.albedo, 1.0);
    }

    // Opacity map (flags bit 19): one channel on the base colour's UV set, its own transform.
    if (vtFeatureEnabled(VT_FEATURE_OPACITY_MAP_BIT) && (material.flags & (1u << 19)) != 0u) {
        float2 uvOpacity = ((material.flags & (1u << 4)) != 0u) ? fragUV1 : fragUV0;
        uvOpacity = applyUvTransform(uvOpacity, material.opacityTransform0, material.opacityTransform1);
        albedo.a *= sampleOpacityMap(uvOpacity)[int(material.opacityTransform0.w)];
    }

    // DEBUGPASS_LIGHTING: neutral albedo; unlike other debug modes it keeps the lit path, fog
    // and tone mapping.
    if (vtFeatureEnabled(VT_FEATURE_DEBUG_PASS_BIT) &&
        lighting.flagsAndPad[1] == VT_DEBUGPASS_LIGHTING) {
        albedo.rgb = float3(0.5);
    }

    if (vtFeatureEnabled(VT_FEATURE_ALPHA_TEST_BIT) &&
        albedo.a < material.alphaCutoff) {
        discard;
    }

    // Opacity dither: partial opacity becomes a discard pattern. The matrix is a runtime value
    // (flags bits 25-27); the pattern follows the TAA jitter.
    if (vtFeatureEnabled(VT_FEATURE_OPACITY_DITHER_BIT)) {
        // alphaDither (>= 0) drives the dither density alone; negative means opacity drives both.
        float ditherStrength = material.dispersionParams.y;
        bool hasAlphaDither = ditherStrength >= 0.0;
        float ditherAlpha = hasAlphaDither ? ditherStrength : albedo.a;

        if (ditherDiscards((material.flags >> 25) & 0x7u, vtFragCoord.xy, ditherAlpha,
                lighting.ditherJitter.xy, input.ditherId)) {
            discard;
        }

        // An opaque dithering material writes alpha 1; a blended one keeps its opacity, which
        // still drives the blend.
        if (!vtFeatureEnabled(VT_FEATURE_TRANSPARENT_PASS_BIT)) {
            albedo.a = 1.0;
        }
    }

    // Picker id pass: the picker packs the instance id into the base colour's rgb.
    if (vtFeatureEnabled(VT_FEATURE_PICK_BIT)) {
        outColor = float4(material.baseColor.rgb, 1.0);
        return outColor;
    }

    // Unlit path; the point vertex variant writes a zero normal as its sentinel.
    if (vtFeatureEnabled(VT_FEATURE_UNLIT_BIT) ||
        dot(fragWorldNormal, fragWorldNormal) < 1e-6) {
        // Unlit drops the lights but keeps the emissive lane.
        float3 unlitEmissive = material.emissiveColor.rgb;
        if (vtFeatureEnabled(VT_FEATURE_EMISSIVE_MAP_BIT)) {
            // Decoded as the lit path does.
            const float3 emissiveSample = sampleEmissiveMap(uvEmissive).rgb;
            unlitEmissive *= vtFeatureEnabled(VT_FEATURE_EMISSIVE_MAP_LINEAR_BIT) ? emissiveSample
                                                                                 : srgbToLinear(emissiveSample);
        }
        if ((material.flags & (1u << 23)) != 0u) {
            unlitEmissive *= clamp(fragColor.rgb, 0.0, 1.0);
        }
        // Under a camera frame (bit 5) compose owes exposure, tone mapping and gamma.
        bool linearHdrTarget = (lighting.flagsAndPad[0] & (1u << 5)) != 0u;
        if (vtFeatureEnabled(VT_FEATURE_MSDF_BIT)) {
            // MSDF: fill, outline and shadow composited premultiplied in linear. Only the fill
            // is tone mapped.
            float3 unlitColor = max(albedo.rgb + unlitEmissive, float3(0.0));
            float3 fill = linearHdrTarget ? unlitColor : applyToneMap(unlitColor);
            float4 color = float4(fill * albedo.a, albedo.a);
            float2 uvShadow = uvBase - material.msdfOutlineShadow.yz;
            float3 tsample = sampleBaseColorMap(uvBase).rgb;
            float3 ssample = sampleBaseColorMap(uvShadow).rgb;
            float sigDist = max(min(tsample.r, tsample.g), min(max(tsample.r, tsample.g), tsample.b));
            float sigDistShdw = max(min(ssample.r, ssample.g), min(max(ssample.r, ssample.g), ssample.b));
            float edge = 0.5 - 0.5 * material.msdfParams.y;
            // The page size comes in the block: textureSize() on a combined sampler does
            // not survive MoltenVK's translation.
            float2 unitRange = float2(material.msdfParams.x) / max(material.msdfParams.zw, float2(1.0));
            float screenPxRange = max(0.5 * dot(unitRange, 1.0 / max(fwidth(uvBase), float2(1e-6))), 2.5);
            float thickness = material.msdfOutlineShadow.x;
            float inside = clamp(screenPxRange * (sigDist - edge) + 0.5, 0.0, 1.0);
            float outline = clamp(screenPxRange * (sigDist + thickness - edge) + 0.5, 0.0, 1.0);
            float shadow = clamp(screenPxRange * (sigDistShdw + thickness - edge) + 0.5, 0.0, 1.0);
            float4 oc = material.msdfOutlineColor;
            float4 sc = material.msdfShadowColor;
            float4 tcolor = (outline > inside) ? outline * float4(oc.a * oc.rgb, oc.a) : float4(0.0);
            tcolor = lerp(tcolor, color, inside);
            float4 scolor = (shadow > outline) ? shadow * float4(sc.a * sc.rgb, sc.a) : tcolor;
            tcolor = lerp(scolor, tcolor, outline);
            float3 straight = tcolor.rgb / max(tcolor.a, 0.0001);
            outColor = float4(linearHdrTarget ? straight : linearToSrgb(straight), tcolor.a);
            return outColor;
        }
        if (linearHdrTarget) {
            outColor = float4(max(albedo.rgb + unlitEmissive, float3(0.0)), albedo.a);
            return outColor;
        }
        float3 unlit = applyToneMap(albedo.rgb + unlitEmissive);   // exposure + tonemap
        outColor = float4(linearToSrgb(unlit), albedo.a);
        return outColor;
    }

    // Metallic-roughness (glTF packs roughness in G, metallic in B).
    float metallic = material.metallicFactor;
    float roughness = material.roughnessFactor;
    if (vtFeatureEnabled(VT_FEATURE_METAL_ROUGHNESS_MAP_BIT)) {
        float4 mr = sampleMetalRoughMap(uvMetalRough);
        roughness *= mr.g;
        metallic *= mr.b;
    }
    // KHR_materials_pbrSpecularGlossiness: the spec-gloss map reuses the metal-rough slot
    // (flags bit 21): rgb specular colour (sRGB), a glossiness.
    float3 specGlossColor = float3(0.0);
    if (vtFeatureEnabled(VT_FEATURE_SPEC_GLOSS_BIT)) {
        specGlossColor = clamp(material.specGlossParams.rgb, 0.0, 1.0);
        float glossiness = clamp(material.specGlossParams.w, 0.0, 1.0);
        if ((material.flags & (1u << 21)) != 0u) {
            float4 sg = sampleMetalRoughMap(uvMetalRough);
            specGlossColor *= srgbToLinear(sg.rgb);
            glossiness *= sg.a;
        }
        metallic = 0.0;
        roughness = 1.0 - glossiness;
    }
    roughness = clamp(roughness, 0.04, 1.0);
    // Gloss map: a channel scales the gloss factor, inverted under glossInvert; replaces roughness.
    if (vtFeatureEnabled(VT_FEATURE_GLOSS_MAP_BIT) && material.mapChannelParams.y >= 0.0) {
        float4 glossSample = sampleGlossMap(uvGloss);
        float glossValue = material.mapChannelParams.x * glossSample[int(material.mapChannelParams.y)];
        if (material.glossMapParams.x > 0.5) {
            glossValue = 1.0 - glossValue;
        }
        roughness = clamp(1.0 - glossValue, 0.04, 1.0);
    }
    // Anisotropic GGX frame (common-brdf). The material rotation turns the tangent toward the
    // bitangent; the CPU folds a negative strength in as rotation + 90. An anisotropy map turns
    // its own direction (rg in [-1, 1]) by that rotation and scales the strength by b.
    float anisoIntensity = 0.0;
    float2 anisoAlpha = float2(1.0);
    float3 anisoT = float3(1.0, 0.0, 0.0);
    float3 anisoB = float3(0.0, 0.0, 1.0);
    if (vtFeatureEnabled(VT_FEATURE_ANISOTROPY_BIT)) {
        float2 anisoDirection = material.anisotropyParams.xy;
        anisoIntensity = material.anisotropy;
        if (vtFeatureEnabled(VT_FEATURE_ANISOTROPY_MAP_BIT)) {
            const float2 uvAniso = material.anisotropyParams.z > 0.5 ? fragUV1 : fragUV0;
            const float3 anisoSample = sampleAnisotropyMap(uvAniso).rgb;
            anisoIntensity *= anisoSample.b;
            const float2 fromMap = anisoSample.rg * 2.0 - 1.0;
            if (dot(fromMap, fromMap) > 1e-8) {
                // The map's direction is not unit length.
                anisoDirection = normalize(float2(anisoDirection.x * fromMap.x - anisoDirection.y * fromMap.y,
                    anisoDirection.y * fromMap.x + anisoDirection.x * fromMap.y));
            }
        }
        anisoIntensity = clamp(anisoIntensity, 0.0, 1.0);
        anisoAlpha = getAnisotropicAlpha(1.0 - roughness, anisoIntensity);
        float3 NgUnflipped = normalize(fragWorldNormal);
        float3 Ng = NgUnflipped;
        if (vtFeatureEnabled(VT_FEATURE_DOUBLE_SIDED_BIT) && !vtFrontFacing) {
            Ng = -Ng;
        }
        float3 Tv = fragWorldTangent.xyz;
        // Reproduced upstream frame choice: without a normal, clearcoat-normal or height map,
        // and without mesh tangents (anisotropyParams.w), the frame is object-space:
        // B = N x objectUp, T = N x B. A UV tangent turns the anisotropy by 90 degrees.
        const bool tangentFrame = vtFeatureEnabled(VT_FEATURE_NORMAL_MAP_BIT) ||
            vtFeatureEnabled(VT_FEATURE_PARALLAX_BIT) || (material.flags & (1u << 16)) != 0u ||
            vtFeatureEnabled(VT_FEATURE_ANISOTROPY_MAP_BIT) || material.anisotropyParams.w > 0.5;
        if (!tangentFrame) {
            float3 up = normalize(input.objectUp);
            float3 Bo = cross(Ng, up);
            if (dot(Bo, Bo) < 1e-12) {
                // N is parallel to objectUp: take the major axis's partner.
                const float major = max(max(Ng.x, Ng.y), Ng.z);
                Bo = cross(Ng, Ng.x == major ? float3(0.0, 1.0, 0.0)
                    : (Ng.y == major ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)));
            }
            Bo = normalize(Bo);
            const float3 To = normalize(cross(Ng, Bo));
            anisoT = anisoDirection.x * To + anisoDirection.y * Bo;
        } else if (dot(Tv, Tv) >= 1e-6) {
            Tv = normalize(Tv);
            float3 Bv = normalize(cross(NgUnflipped, Tv)) * fragWorldTangent.w;
            anisoT = anisoDirection.x * Tv + anisoDirection.y * Bv;
        } else {
            // No tangent stream: take any tangent.
            float3 up = abs(Ng.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
            anisoT = normalize(cross(up, Ng));
        }
        anisoB = normalize(cross(Ng, anisoT));
    }
    metallic = clamp(metallic, 0.0, 1.0);

    // Ambient occlusion.
    float ao = 1.0;
    if (vtFeatureEnabled(VT_FEATURE_OCCLUSION_MAP_BIT)) {
        float occ = sampleOcclusionMap(uvOcclusion).r;
        ao = lerp(1.0, occ, material.occlusionStrength);
    }
    if (vtFeatureEnabled(VT_FEATURE_SSAO_BIT)) {
        // Lighting-mode SSAO multiplies the baked map and is occluded through the same split.
        ao *= ssao.Sample(linearClampSampler, vtFragCoord.xy * lighting.screenInvResolution.xy).r;
    }

    // Geometric normal, flipped for back faces under two-sided lighting. Tangent frames take
    // their bitangent from the UNFLIPPED normal, or every map's v slope mirrors on back faces.
    float3 geometricNormal = normalize(fragWorldNormal);
    float3 N = geometricNormal;
    if (vtFeatureEnabled(VT_FEATURE_DOUBLE_SIDED_BIT) && !vtFrontFacing) {
        N = -N;
    }
    // The face's own normal, before any normal map: the clearcoat's base.
    const float3 faceNormal = N;

    // Tangent-space normal mapping (shadowParams2.w enables it); the detail map shares the TBN.
    bool haveNormalMap = vtFeatureEnabled(VT_FEATURE_NORMAL_MAP_BIT) &&
        lighting.shadowParams2.w > 0.5;
    bool haveDetailNormal = vtFeatureEnabled(VT_FEATURE_DETAIL_NORMALS_BIT) &&
        lighting.shadowParams2.w > 0.5;
    if (haveNormalMap || haveDetailNormal) {
        float3 tn = float3(0.0, 0.0, 1.0);
        if (haveNormalMap) {
            const float4 nmap = sampleNormalMap(uvNormal);
            if (vtFeatureEnabled(VT_FEATURE_NORMAL_MAP_PACKED_BIT)) {
                // Packed: x in alpha, y in green, z rebuilt for a unit normal.
                tn.xy = nmap.ag * 2.0 - 1.0;
                tn.z = sqrt(1.0 - saturate(dot(tn.xy, tn.xy)));
            } else {
                tn = nmap.xyz * 2.0 - 1.0;
            }
            // normalScale blends TOWARD FLAT; scaling xy instead steepens the slope.
            tn = lerp(float3(0.0, 0.0, 1.0), tn, material.normalScale);
        }
        if (haveDetailNormal) {
            // Detail normal: blended toward flat by detailNormalScale, then combined with a
            // reoriented blend (adding xy would ignore the base's slope).
            float2 uvDetail = applyUvTransform(fragUV0,
                material.detailNormalTransform0, material.detailNormalTransform1);
            float3 detailSample = sampleDetailNormalMap(uvDetail).xyz * 2.0 - 1.0;
            detailSample = lerp(float3(0.0, 0.0, 1.0), detailSample,
                material.detailDisplacementParams.x);
            float3 n1 = tn + float3(0.0, 0.0, 1.0);
            float3 n2 = detailSample * float3(-1.0, -1.0, 1.0);
            tn = n1 * (dot(n1, n2) / n1.z) - n2;
        }
        // A non-triangle glTF primitive may have a zero tangent stream; normalize() of zero is
        // NaN, so keep the geometric normal (there is no derivative TBN fallback).
        float3 T = fragWorldTangent.xyz;
        if (dot(T, T) >= 1e-6) {
            T = normalize(T);
            // Bitangent from the geometric normal times tangent.w; no Gram-Schmidt, which would
            // move the shading normal.
            float3 B = normalize(cross(geometricNormal, T)) * fragWorldTangent.w;
            N = normalize(mul(tn, float3x3(T, B, N)));
        }
    }

    // Projected decals (common-decals): over the base colour and mapped normal, before anything
    // reads them.
    if (vtFeatureEnabled(VT_FEATURE_CLUSTER_DECALS_BIT)) {
        float3 decalAlbedo = albedo.rgb;
        applyClusterDecals(fragWorldPos, faceNormal, decalAlbedo, N);
        albedo.rgb = decalAlbedo;
    }

    // Probe volume capture (common-probe-bake): albedo and hit flag, then back face flag,
    // distance, octahedral normal and emission.
    if (vtFeatureEnabled(VT_FEATURE_PROBE_GBUFFER_BIT)) {
        const float3 toProbe = lighting.cameraPosExposure.xyz - fragWorldPos;
        // The surfaces seen from behind are inside the geometry.
        const float backFace = dot(fragWorldNormal, toProbe) < 0.0 ? 1.0 : 0.0;
        float3 emission = material.emissiveColor.rgb;
        if (vtFeatureEnabled(VT_FEATURE_EMISSIVE_MAP_BIT)) {
            const float3 emissiveSample = sampleEmissiveMap(uvEmissive).rgb;
            emission *= vtFeatureEnabled(VT_FEATURE_EMISSIVE_MAP_LINEAR_BIT) ? emissiveSample : srgbToLinear(emissiveSample);
        }
        if ((material.flags & (1u << 23)) != 0u) {
            emission *= clamp(fragColor.rgb, 0.0, 1.0);
        }
        vtProbeGBuffer1 = float4(backFace, length(toProbe), probeOctahedralEncode(N));
        vtProbeGBuffer2 = float4(emission, 1.0);
        outColor = float4(albedo.rgb * (1.0 - metallic), 1.0);
        return outColor;
    }

    // Planar reflection depth pass: writes the distance from the plane, which scales the blur,
    // and skips all lighting.
    if (vtFeatureEnabled(VT_FEATURE_PLANAR_REFLECTION_DEPTH_PASS_BIT)) {
        float distFromPlane = abs(fragWorldPos.y + lighting.reflectionDepthParams.x) /
            lighting.reflectionDepthParams.y;
        outColor = float4(float3(distFromPlane), 1.0);
        return outColor;
    }

    float3 V = normalize(lighting.cameraPosExposure.xyz - fragWorldPos);
    float NdotV = max(dot(N, V), 1e-4);
    if (vtFeatureEnabled(VT_FEATURE_PROBE_LIGHTING_BIT)) {
        // Seen from the probe, not from the camera drawing the quad.
        V = probeBake.viewDir;
        NdotV = max(dot(N, V), 1e-4);
    }

    // The metalness workflow's non-metal F0 comes from the CPU (0.04 for the defaults).
    float3 dielectricF0 = vtFeatureEnabled(VT_FEATURE_SPEC_GLOSS_BIT)
        ? specGlossColor : material.metalnessSpecular.rgb;
    // KHR_materials_specular maps: colour rgb (sRGB) and factor alpha scale the non-metal F0,
    // each on its UV set (metalnessSpecular.w bits).
    if (vtFeatureEnabled(VT_FEATURE_SPECULAR_COLOR_MAP_BIT)) {
        const uint uvBits = uint(material.metalnessSpecular.w + 0.5);
        const float2 uvSpec = (uvBits & 1u) != 0u ? fragUV1 : fragUV0;
        dielectricF0 *= srgbToLinear(sampleSpecularColorMap(uvSpec).rgb);
    }
    if (vtFeatureEnabled(VT_FEATURE_SPECULARITY_FACTOR_MAP_BIT)) {
        const uint uvBits = uint(material.metalnessSpecular.w + 0.5);
        const float2 uvFactor = (uvBits & 2u) != 0u ? fragUV1 : fragUV0;
        dielectricF0 *= sampleSpecularityFactorMap(uvFactor).a;
    }
    float3 F0 = lerp(dielectricF0, albedo.rgb, metallic);
    // VT_FEATURE_NO_SPECULAR: a black F0 still reflects at grazing angles, so every specular
    // term is multiplied by this (a constant that folds away).
    float specularOn = vtFeatureEnabled(VT_FEATURE_NO_SPECULAR_BIT) ? 0.0 : 1.0;

    // Clearcoat: a dielectric coat (F0 0.04); its specular is composed energy-conservingly in
    // the tail, never added straight into the colour.
    float ccSpecularity = 0.0;
    float ccGlossiness = 1.0;
    float3 ccNormalW = faceNormal;
    if (vtFeatureEnabled(VT_FEATURE_CLEARCOAT_BIT)) {
        ccSpecularity = material.clearCoatFactor;
        ccGlossiness = 1.0 - clamp(material.clearCoatRoughness, 0.0, 1.0);
        // Coat intensity and gloss maps read GREEN at the base-colour UV, gated on their flag bit,
        // never the binding (an unbound slot reads differently per backend).
        if ((material.flags & (1u << 14)) != 0u) {
            ccSpecularity *= sampleClearCoatMap(uvBase)[int(material.clearCoatMapChannels.x)];
        }
        // The gloss map multiplies the authored factor; an inverted gloss flips after the multiply.
        if ((material.flags & (1u << 15)) != 0u) {
            ccGlossiness = material.glossMapParams.z * sampleClearCoatGlossMap(uvBase)[int(material.clearCoatMapChannels.y)];
            if (material.glossMapParams.y > 0.5) {
                ccGlossiness = 1.0 - ccGlossiness;
            }
        }
        ccGlossiness += 0.0000001; // prevent divide-by-zero
        // Coat normal: the face normal, not the base normal map, unless a coat normal map
        // (blended toward flat by clearCoatBumpiness) overrides it.
        if ((material.flags & (1u << 16)) != 0u) {
            float3 ccSample = sampleClearCoatNormalMap(uvNormal).xyz * 2.0 - 1.0;
            ccSample = normalize(lerp(float3(0.0, 0.0, 1.0), ccSample, material.clearCoatBumpiness));
            float3 ccT = fragWorldTangent.xyz;
            if (dot(ccT, ccT) >= 1e-6) {
                ccT = normalize(ccT);
                float3 ccB = normalize(cross(geometricNormal, ccT)) * fragWorldTangent.w;
                ccNormalW = normalize(mul(ccSample, float3x3(ccT, ccB, faceNormal)));
            }
        }
    }
    // Direct light on the coat uses its own gloss and normal.
    float3 ccSpecularLight = float3(0.0);
    float3 ccReflection = float3(0.0);

    // Thin-film iridescence, blended into each Fresnel by intensity. iridescenceParams:
    // intensity, IOR, thickness min and max (nm).
    float iridIntensity = 0.0;
    float3 iridFresnel = F0;
    if (vtFeatureEnabled(VT_FEATURE_IRIDESCENCE_BIT)) {
        float iridIntensityFactor = material.iridescenceParams.x;
        if (vtFeatureEnabled(VT_FEATURE_IRIDESCENCE_MAP_BIT)) {
            const float2 uvIrid = material.iridescenceMapParams.x > 0.5 ? fragUV1 : fragUV0;
            iridIntensityFactor *= sampleIridescenceMap(uvIrid).r;
        }
        iridIntensity = clamp(iridIntensityFactor, 0.0, 1.0);
            // Thickness: the maximum, or the thickness map's g between minimum and maximum.
        float iridThickness = material.iridescenceParams.w;
        if (vtFeatureEnabled(VT_FEATURE_IRIDESCENCE_THICKNESS_MAP_BIT)) {
            const float2 uvThickness = material.iridescenceMapParams.y > 0.5 ? fragUV1 : fragUV0;
            iridThickness = lerp(material.iridescenceParams.z, material.iridescenceParams.w,
                sampleIridescenceThicknessMap(uvThickness).g);
        }
        iridFresnel = getIridescence(max(dot(N, V), 0.001), F0, iridThickness,
            max(material.iridescenceParams.y, 1.001));
    }

    // Sheen (Charlie + Ashikhmin): colour authored in gamma space, alpha the roughness.
    float3 sheenTint = srgbToLinear(material.sheenColor.rgb);
    float sheenRoughness = max(material.sheenColor.w, 0.04);
    float3 sheenSpecularDirect = float3(0.0);
    float3 sheenSpecularIndirect = float3(0.0);
    float3 diffuseAlbedo = albedo.rgb * (1.0 - metallic);

    // Diffuse transmission: dtIntensity of the diffuse light passes through, tinted by dtColor.
    // The light loops gather back-face light into dtDirect; the ambient chunk composes it.
    float dtIntensity = 0.0;
    float3 dtColor = float3(0.0);
    float3 dtDirect = float3(0.0);
    if (vtFeatureEnabled(VT_FEATURE_DIFFUSE_TRANSMISSION_BIT)) {
        dtIntensity = material.diffuseTransmission.w;
        if (vtFeatureEnabled(VT_FEATURE_DIFFUSE_TRANSMISSION_MAP_BIT)) {
            const float2 uvDt = material.diffuseTransmissionMapParams.x > 0.5 ? fragUV1 : fragUV0;
            dtIntensity *= sampleDiffuseTransmissionMap(uvDt)[
                int(material.diffuseTransmissionMapParams.y + 0.5)];
        }
        dtColor = material.diffuseTransmission.rgb;
        if (vtFeatureEnabled(VT_FEATURE_DIFFUSE_TRANSMISSION_COLOR_MAP_BIT)) {
            const float2 uvDtColor = material.diffuseTransmissionMapParams.z > 0.5 ? fragUV1 : fragUV0;
            dtColor *= srgbToLinear(sampleDiffuseTransmissionColorMap(uvDtColor).rgb);
        }
        if (vtFeatureEnabled(VT_FEATURE_DEBUG_PASS_BIT) &&
            lighting.flagsAndPad[1] == VT_DEBUGPASS_LIGHTING) {
            dtColor = float3(0.5);
        }
        // A dielectric lobe: metalness scales it as it does the albedo.
        dtColor *= 1.0 - metallic;
    }

    // Lightmap bake: diffuse light without albedo (the runtime multiplies by it).
    float3 bakeDiffuseLight = float3(0.0);
    // Direct-only half of the same accumulator, for the accumulating bake passes.
    float3 bakeDirectLight = float3(0.0);

    float3 color = float3(0.0);
    // Refraction replaces the diffuse but keeps specular, tracked separately.
    float3 directSpecular = float3(0.0);
    // Direct diffuse share, so occludeDirect can occlude it afterwards.
    float3 directDiffuse = float3(0.0);

    // Shadow catcher: product of directional shadow factors (1 lit, 0 shadowed).
    float dShadowCatcher = 1.0;

