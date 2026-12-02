// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// ── Parallax mapping ──
//
// `heightBase` is the height-map value at the geometry's level (1: pure depth, 0.5 pivots on
// mid-grey). The height unit is a TENTH of a uv tile.

// Explicit-LOD form, for the self-shadow march inside the light loop.
float parallaxSampleDepth(float2 uv, float heightBase) {
    return heightBase - sampleHeightMapLevel(uv, 0.0).r;
}

// How far the occlusion march may slide across the texture, in multiples of the field's depth;
// bounds the swimming at grazing angles.
static const float kParallaxMaxSlope = 5.0;
// Texels of the mip being read that one step aims to cover.
static const float kParallaxTexelsPerStep = 2.0;
// The march fades out between these two lengths, in texels of the mip being read.
static const float kParallaxFadeMin = 1.0;
static const float kParallaxFadeMax = 3.0;
// Halvings of the bracketing step that place the hit.
static const int kParallaxRefineSteps = 5;

// The UV offset the height map applies to every map. `viewDirT`'s y points along DECREASING v,
// so it is negated. OCCLUSION marches the view ray (at most `samples` taps, refined by halving,
// faded out as the march nears a texel); otherwise one tap with offset limiting.
float2 parallaxUvOffset(float2 uv, float3 viewDirT, float heightFactor, float heightBase,
    float samples, bool occlusion) {
    const float parallaxScale = heightFactor * 0.1;
    const float2 viewDirUv = float2(viewDirT.x, -viewDirT.y);

    if (!occlusion) {
        const float height = (sampleHeightMap(uv).r - heightBase) * parallaxScale;
        return height * viewDirUv;
    }

    // The uv span of the whole depth range, away from the camera, limited at grazing angles.
    const float2 march = -parallaxScale * viewDirUv / max(viewDirT.z, 0.0001);
    const float marchLength = length(march);
    const float maxMarchLength = parallaxScale * kParallaxMaxSlope;
    const float2 uvSpan = marchLength > maxMarchLength ? march * (maxMarchLength / marchLength) : march;

    // The geometry plane's depth; the ray entered the volume's top behind the fragment.
    const float geomDepth = 1.0 - heightBase;
    const float2 entryUv = uv - uvSpan * geomDepth;

    // An explicit mip for every tap (non-uniform control flow); it also sets the steps and fade.
    const float2 heightMapSize = float2(sizeHeightMap(0));
    const float2 uvTexels = uv * heightMapSize;
    const float2 texelsDx = ddx(uvTexels);
    const float2 texelsDy = ddy(uvTexels);
    const float lod = max(0.0, 0.5 * log2(max(dot(texelsDx, texelsDx), dot(texelsDy, texelsDy))));
    const float marchTexels = length(uvSpan * heightMapSize) / exp2(lod);
    const float fade = clamp((marchTexels - kParallaxFadeMin) / (kParallaxFadeMax - kParallaxFadeMin), 0.0, 1.0);
    if (fade <= 0.0) {
        return float2(0.0);
    }

    // Steps are not rounded: a jumping step size bands with a visible seam.
    const float steps = clamp(marchTexels / kParallaxTexelsPerStep, 1.0, max(samples, 1.0));
    const float stepSize = 1.0 / steps;

    // Linear search from the entry point for the first step below the height field.
    float rayDepth = 0.0;
    float surfaceDepth = 1.0 - sampleHeightMapLevel(entryUv, lod).r;
    float prevRayDepth = rayDepth;
    for (float i = 0.0; i < steps; i += 1.0) {
        if (rayDepth >= surfaceDepth) {
            break;
        }
        prevRayDepth = rayDepth;
        rayDepth += stepSize;
        surfaceDepth = 1.0 - sampleHeightMapLevel(entryUv + uvSpan * rayDepth, lod).r;
    }

    // Refine by halving with fresh taps; interpolating terraces a floor seen from low down.
    float hitDepth = rayDepth;
    if (rayDepth >= surfaceDepth) {
        float interval = (rayDepth - prevRayDepth) * 0.5;
        hitDepth = rayDepth - interval;
        for (int r = 0; r < kParallaxRefineSteps; ++r) {
            interval *= 0.5;
            const float refineDepth = 1.0 - sampleHeightMapLevel(entryUv + uvSpan * hitDepth, lod).r;
            hitDepth += hitDepth >= refineDepth ? -interval : interval;
        }
    }

    // From the geometry plane to the hit, pulled onto the plane by the fade.
    return uvSpan * ((clamp(hitDepth, 0.0, 1.0) - geomDepth) * fade);
}

// Self-shadowing: march toward the light, returning a 0..1 visibility. Explicit LOD: callers
// sit behind fragment-varying control flow.
float parallaxSelfShadow(float2 uv, float3 lightDirTS, float heightScale,
                         float heightBase, float surfaceDepth, float strength) {
    if (strength <= 0.0 || lightDirTS.z <= 0.0) {
        return 1.0;
    }

    const int numSteps = 16;
    float layerDepth = surfaceDepth / float(numSteps);
    // Same unit as the view march; y negated for the uv direction.
    float2 deltaUV =
        float2(lightDirTS.x, -lightDirTS.y) * (heightScale * 0.1) / (lightDirTS.z + 1e-5) / float(numSteps);

    float occlusion = 0.0;
    float2 curUV = uv;
    float curLayerDepth = surfaceDepth;

    for (int i = 0; i < numSteps; ++i) {
        curUV += deltaUV;
        curLayerDepth -= layerDepth;
        float h = parallaxSampleDepth(curUV, heightBase);
        if (h < curLayerDepth) {
            float blocked = (curLayerDepth - h) * (1.0 - float(i) / float(numSteps));
            occlusion = max(occlusion, blocked);
        }
    }

    // `occlusion` is already a fraction: scaling by the step count saturates it to black.
    return clamp(1.0 - occlusion * strength * 2.0, 0.0, 1.0);
}

// ── Shadow-map filtering: bilinear comparisons and the PCF kernels built on them ──
//
// Vulkan does by hand what Metal's linear comparison sampler does (no comparison sampler fits
// MoltenVK's limit): gather the four texels at their shared CORNER, so rounding cannot pick
// another 2x2 block, and blend the comparisons by the fraction computed here. Every tap has an
// explicit LOD: implicit derivatives across a cascade pick span half the atlas.

// The corner shared by the 2x2 texels a bilinear tap at `uv` reads, and the tap's
// bilinear fraction `f` within them, for a map of `size` texels.
float2 shadowTapCorner(float2 uv, float2 size, out float2 f) {
    float2 t = uv * size - 0.5;
    float2 base = floor(t);
    f = t - base;
    return (base + 1.0) / size;
}

// The bilinear comparison of four gathered depths: lit (1) where receiver <= depth.
// textureGather order: x (i0, j1), y (i1, j1), z (i1, j0), w (i0, j0).
float shadowTapResult(float4 depths, float2 f, float receiver) {
    float4 lit = step(float4(receiver), depths);
    return lerp(lerp(lit.w, lit.z, f.x), lerp(lit.x, lit.y, f.x), f.y);
}

// One bilinear comparison on a combined-sampler map, and on the clustered atlas (a
// separate image, read through the nearest sampler).
float shadowTap(LocalShadowMap tex, float2 uv, float2 size, float receiver) {
#if defined(VT_TARGET_METAL)
    return shadowCompare(tex, uv, receiver);
#else
    float2 f;
    float2 corner = shadowTapCorner(uv, size, f);
    return shadowTapResult(tex.GatherRed(corner), f, receiver);
#endif
}
float shadowTapAtlas(float2 uv, float2 size, float receiver) {
#if defined(VT_TARGET_METAL)
    return shadowCompare(clusterShadowAtlas, uv, receiver);
#else
    float2 f;
    float2 corner = shadowTapCorner(uv, size, f);
    return shadowTapResult(clusterShadowAtlas.GatherRed(nearestClampSampler, corner), f, receiver);
#endif
}

// Upstream's 3x3 PCF from four bilinear taps; the weights sum to 1.
void pcf3x3Taps(float2 uv, float2 size, out float2 taps[4], out float weights[4]) {
    float2 texelUv = uv * size;
    float2 inv = 1.0 / size;
    float2 baseFull = floor(texelUv + 0.5);
    float2 st = texelUv + 0.5 - baseFull;
    float2 base = (baseFull - 0.5) * inv;
    float2 w0 = 3.0 - 2.0 * st;
    float2 w1 = 1.0 + 2.0 * st;
    float2 p0 = ((2.0 - st) / w0 - 1.0) * inv + base;
    float2 p1 = (st / w1 + 1.0) * inv + base;
    taps[0] = float2(p0.x, p0.y); weights[0] = w0.x * w0.y / 16.0;
    taps[1] = float2(p1.x, p0.y); weights[1] = w1.x * w0.y / 16.0;
    taps[2] = float2(p0.x, p1.y); weights[2] = w0.x * w1.y / 16.0;
    taps[3] = float2(p1.x, p1.y); weights[3] = w1.x * w1.y / 16.0;
}

// Upstream's 5x5 PCF from nine bilinear taps.
void pcf5x5Taps(float2 uv, float2 size, out float2 taps[9], out float weights[9]) {
    float2 texelUv = uv * size;
    float2 inv = 1.0 / size;
    float2 baseFull = floor(texelUv + 0.5);
    float2 st = texelUv + 0.5 - baseFull;
    float2 base = (baseFull - 0.5) * inv;
    float2 w[3] = float2[3](4.0 - 3.0 * st, float2(7.0), 1.0 + 3.0 * st);
    float2 p[3] = float2[3](((3.0 - 2.0 * st) / w[0] - 2.0) * inv + base,
                        ((3.0 + st) / w[1]) * inv + base,
                        (st / w[2] + 2.0) * inv + base);
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) {
            taps[y * 3 + x] = float2(p[x].x, p[y].y);
            weights[y * 3 + x] = w[x].x * w[y].y / 144.0;
        }
    }
}

// 3x3 PCF over a local light's map; `receiver` is the biased depth, lit when no nearer.
float pcf3x3(LocalShadowMap tex, float2 uv, float receiver) {
    float2 size = float2(vtTextureSize(tex, 0));
    float2 taps[4];
    float weights[4];
    pcf3x3Taps(uv, size, taps, weights);
    float sum = 0.0;
    for (int i = 0; i < 4; ++i) {
        sum += weights[i] * shadowTap(tex, taps[i], size, receiver);
    }
    return sum;
}

// The same over the clustered shadow atlas.
float pcf3x3Atlas(float2 uv, float receiver) {
    float2 size = float2(vtTextureSize(clusterShadowAtlas, 0).xy);
    float2 taps[4];
    float weights[4];
    pcf3x3Taps(uv, size, taps, weights);
    float sum = 0.0;
    for (int i = 0; i < 4; ++i) {
        sum += weights[i] * shadowTapAtlas(taps[i], size, receiver);
    }
    return sum;
}

// Cubemap face coordinates with the V term NEGATED (faces stored top-down): the dominant axis
// picks the face in LightCamera::pointLightRotations order, `tileOffset` its cell in the slot's
// 3x3 grid. Mirrored in LightTextureAtlas::cubemapFaceCoordinates.
float2 getCubemapFaceCoordinates(float3 dir, out float2 tileOffset) {
    float3 vAbs = abs(dir);
    float ma;
    float2 uv;
    if (vAbs.z >= vAbs.x && vAbs.z >= vAbs.y) {          // +Z / -Z
        ma = 0.5 / vAbs.z;
        uv = float2(dir.z < 0.0 ? -dir.x : dir.x, dir.y);
        tileOffset = float2(2.0, dir.z < 0.0 ? 1.0 : 0.0);
    } else if (vAbs.y >= vAbs.x) {                        // +Y / -Y
        ma = 0.5 / vAbs.y;
        uv = float2(dir.x, dir.y < 0.0 ? dir.z : -dir.z);
        tileOffset = float2(1.0, dir.y < 0.0 ? 1.0 : 0.0);
    } else {                                              // +X / -X
        ma = 0.5 / vAbs.x;
        uv = float2(dir.x < 0.0 ? dir.z : -dir.z, dir.y);
        tileOffset = float2(0.0, dir.x < 0.0 ? 1.0 : 0.0);
    }
    return uv * ma + 0.5;
}

// Atlas UV of `dir` in an omni slot `rect` = (x, y, size, edge pixels); the face was rendered
// wider than 90 degrees, so the UV is inset to keep a filter kernel inside the tile.
float2 getCubemapAtlasCoordinates(float4 rect, float3 dir) {
    float2 tileOffset;
    float2 uv = getCubemapFaceCoordinates(dir, tileOffset);
    float resolution = float(vtTextureSize(clusterShadowAtlas, 0).x);
    float faceSize = rect.z / 3.0;
    float tileSize = resolution * faceSize;
    float offset = rect.w / max(tileSize, 1.0);
    uv = uv * (1.0 - 2.0 * offset) + offset;
    return uv * faceSize + tileOffset * faceSize + rect.xy;
}

// Clustered omni visibility: the dominant-axis distance, pulled in by the shadow bias as a
// fraction of the RANGE, compared with the face's perspective depth. `depthParams` = (near,
// far, bias, unused).
float getShadowOmniClusteredPCF3(float4 rect, float4 depthParams, float3 lightToFrag) {
    float2 uv = getCubemapAtlasCoordinates(rect, lightToFrag);
    float3 absDir = abs(lightToFrag);
    float d = max(absDir.x, max(absDir.y, absDir.z));
    float dBiased = d * max(1.0 - depthParams.z * depthParams.y / max(length(lightToFrag), 1e-6), 0.0);
    float denom = (depthParams.y - depthParams.x) * dBiased;
    float compareValue = depthParams.y * (dBiased - depthParams.x) / max(denom, 1e-6);
    return pcf3x3Atlas(uv, compareValue);
}

