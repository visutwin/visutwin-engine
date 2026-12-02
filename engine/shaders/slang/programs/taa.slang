// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// The TAA resolve. Inputs: 0 source, 1 history, 2 depth (3 motion). The pixel is reprojected
// through the POINT-sampled depth (a blended edge depth fetches history from neither surface),
// the history fetched Catmull-Rom or bilinear, clamped to the 3x3 neighbourhood and mixed 5%
// (100% off-frame), rising toward 50% with the reprojection distance. The mix is taken under a
// reversible tone mapping of the EXPOSED colours, so bright partial coverage does not dominate,
// and in PREMULTIPLIED space, un-premultiplied by the CURRENT alpha.
//
// DEVIATION: upstream linearizes and delinearizes the depth around the reprojection, an identity
// on the raw depth. The depth holds (ndcZ_gl + 1) / 2; v runs down, so ndcY = 1 - 2v.
//
// `upscale`: the history is at the OUTPUT resolution. The current colour at a history pixel is
// rebuilt from the 3x3 jittered texels around it (Gaussian in history pixels), the history
// clamped to their range, and the nearest sample's weight sets the current share (10% at most).
//
// `-motion`: where the motion-vector map marks a moved surface the history is found by its
// motion; elsewhere (alpha 0) by the depth, exactly as the other variants.
//
// @variant resolve:
// @variant upscale: TAA_UPSCALE=1
// @variant resolve-motion: TAA_MOTION=1
// @variant upscale-motion: TAA_UPSCALE=1 TAA_MOTION=1
import vtquad;
import vttonemapreversible;
#include "bindings.slang"

struct TaaUniforms
{
    float4x4 viewProjectionPrevious;
    float4x4 viewProjectionInverse;
    float4 jitters;        // xy = current-frame NDC jitter, zw = previous frame's
    float4 texSizeFlags;   // xy = texture size, z = highQuality, w = historyValid
    float4 cameraParams;
    float4 blendParams;    // x = the exposure the scene is displayed with, yz = the size of the
                           // history read (the output size when upscaling)
};

// The current-frame share while the camera moves a pixel's surface, and the motion (history
// pixels) at which it is reached; a still camera accumulates at the base weight.
static const float kTaaMotionBlend = 0.5;
static const float kTaaMotionPixels = 32.0;
VT_DECLARE_QUAD_UNIFORMS(TaaUniforms, u)
VT_DECLARE_QUAD_INPUT0(sourceTexture)
VT_DECLARE_QUAD_INPUT1(historyTexture)
VT_DECLARE_QUAD_DEPTH_INPUT2(depthTexture)
#if defined(TAA_MOTION)
VT_DECLARE_QUAD_POINT_INPUT3(motionTexture)
#endif

float2 reproject(float2 uv, float depth)
{
    depth = depth * 2.0 - 1.0;
    float4 ndc = float4(uv.x * 2.0 - 1.0, 1.0 - 2.0 * uv.y, depth, 1.0);
    ndc.xy -= u.jitters.xy;

    float4 worldPosition = mul(ndc, u.viewProjectionInverse);
    worldPosition /= worldPosition.w;

    // The previous frame's jitter is removed too: the history holds the image without it.
    const float4 screenPrevious = mul(worldPosition, u.viewProjectionPrevious);
    const float2 prevNdc = screenPrevious.xy / screenPrevious.w + u.jitters.zw;
    return float2(prevNdc.x * 0.5 + 0.5, 0.5 - prevNdc.y * 0.5);
}

#if defined(TAA_MOTION)
// The motion of the nearest surface among the pixel and its four diagonals (an edge pixel must
// follow a moving object). xy = uv - historyUv, a = whether anything moved there.
float4 nearestMotion(float2 uv, float2 texSize)
{
    static const float2 kTaps[5] = {float2(0.0, 0.0), float2(-1.0, -1.0), float2(1.0, -1.0),
        float2(-1.0, 1.0), float2(1.0, 1.0)};
    float nearestDepth = 2.0;
    float2 nearestUv = uv;
    for (int i = 0; i < 5; ++i) {
        const float2 tapUv = uv + kTaps[i] / texSize;
        const float tapDepth = depthTexture.SampleLevel(tapUv, 0.0);
        if (tapDepth < nearestDepth) {
            nearestDepth = tapDepth;
            nearestUv = tapUv;
        }
    }
    return motionTexture.SampleLevel(nearestUv, 0.0);
}
#endif

float4 sampleCatmullRom(float2 uv, float2 texSize)
{
    const float2 samplePos = uv * texSize;
    const float2 texPos1 = floor(samplePos - 0.5) + 0.5;
    const float2 f = samplePos - texPos1;

    const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    const float2 w3 = f * f * (-0.5 + 0.5 * f);

    const float2 w12 = w1 + w2;
    const float2 offset12 = w2 / (w1 + w2);

    const float2 texPos0 = (texPos1 - 1.0) / texSize;
    const float2 texPos3 = (texPos1 + 2.0) / texSize;
    const float2 texPos12 = (texPos1 + offset12) / texSize;

    float4 result = float4(0.0, 0.0, 0.0, 0.0);
    result += historyTexture.SampleLevel(float2(texPos0.x, texPos0.y), 0.0) * w0.x * w0.y;
    result += historyTexture.SampleLevel(float2(texPos12.x, texPos0.y), 0.0) * w12.x * w0.y;
    result += historyTexture.SampleLevel(float2(texPos3.x, texPos0.y), 0.0) * w3.x * w0.y;

    result += historyTexture.SampleLevel(float2(texPos0.x, texPos12.y), 0.0) * w0.x * w12.y;
    result += historyTexture.SampleLevel(float2(texPos12.x, texPos12.y), 0.0) * w12.x * w12.y;
    result += historyTexture.SampleLevel(float2(texPos3.x, texPos12.y), 0.0) * w3.x * w12.y;

    result += historyTexture.SampleLevel(float2(texPos0.x, texPos3.y), 0.0) * w0.x * w3.y;
    result += historyTexture.SampleLevel(float2(texPos12.x, texPos3.y), 0.0) * w12.x * w3.y;
    result += historyTexture.SampleLevel(float2(texPos3.x, texPos3.y), 0.0) * w3.x * w3.y;
    return result;
}

float3 colorClampPremul(float2 uv, float3 historyPremul, float2 texSize)
{
    float3 minPremul = float3(9999.0, 9999.0, 9999.0);
    float3 maxPremul = float3(-9999.0, -9999.0, -9999.0);
    for (float x = -1.0; x <= 1.0; x += 1.0) {
        for (float y = -1.0; y <= 1.0; y += 1.0) {
            const float4 s = sourceTexture.Sample(uv + float2(x, y) / texSize);
            const float3 premul = s.rgb * s.a;
            minPremul = min(minPremul, premul);
            maxPremul = max(maxPremul, premul);
        }
    }
    return clamp(historyPremul, minPremul, maxPremul);
}

#if defined(TAA_UPSCALE)
struct UpscaleSample
{
    float4 color;
    float weight;
    float3 minPremul;
    float3 maxPremul;
};

UpscaleSample upscaleCurrent(float2 uv, float2 texSize, float2 historySize)
{
    // This pixel and the jitter in current texels; v runs down, so the jitter's y is negated.
    const float2 position = uv * texSize;
    const float2 jitter = float2(u.jitters.x, -u.jitters.y) * 0.5 * texSize;

    // The texel whose sample is nearest to this pixel, and history pixels per current texel.
    const float2 nearest = floor(position - jitter);
    const float scale = historySize.x / texSize.x;

    UpscaleSample result;
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float sumWeight = 0.0;
    float4 nearestColor = float4(0.0, 0.0, 0.0, 0.0);
    result.weight = 0.0;
    result.minPremul = float3(9999.0, 9999.0, 9999.0);
    result.maxPremul = float3(-9999.0, -9999.0, -9999.0);
    for (int ix = -1; ix <= 1; ++ix) {
        for (int iy = -1; iy <= 1; ++iy) {
            const float2 texel = nearest + float2(float(ix), float(iy));
            const float4 s = sourceTexture.SampleLevel((texel + 0.5) / texSize, 0.0);
            const float3 premul = s.rgb * s.a;
            result.minPremul = min(result.minPremul, premul);
            result.maxPremul = max(result.maxPremul, premul);
            if (ix == 0 && iy == 0) {
                nearestColor = s;
            }
            // The distance of its sample to this pixel, in history pixels.
            const float2 d = (texel + 0.5 + jitter - position) * scale;
            const float w = exp(-2.29 * dot(d, d));
            sum += s * w;
            sumWeight += w;
            result.weight = max(result.weight, w);
        }
    }
    result.color = sumWeight > 1e-4 ? sum / max(sumWeight, 1e-6) : nearestColor;
    return result;
}
#endif

[shader("vertex")]
QuadVarying taaVertex(QuadVertexIn input)
{
    return quadPassThrough(input);
}

[shader("fragment")]
float4 taaFragment(QuadVarying input) : SV_Target0
{
    const float2 texSize = u.texSizeFlags.xy;
#if defined(TAA_UPSCALE)
    const float2 historySize = u.blendParams.yz;
#else
    const float2 historySize = texSize;   // the history is the render's size
#endif
    const float2 uv = clamp(input.uv, float2(0.0, 0.0), float2(1.0, 1.0));

#if defined(TAA_UPSCALE)
    const UpscaleSample upscaled = upscaleCurrent(uv, texSize, historySize);
    const float4 srcColor = upscaled.color;
#else
    const float4 srcColor = sourceTexture.Sample(uv);
#endif
    if (u.texSizeFlags.w < 0.5) {   // no valid history yet
        return srcColor;
    }

    const float depth = depthTexture.Sample(uv);
#if defined(TAA_MOTION)
    const float4 surfaceMotion = nearestMotion(uv, texSize);
    const float2 historyUv = surfaceMotion.a > 0.5 ? uv - surfaceMotion.xy : reproject(uv, depth);
#else
    const float2 historyUv = reproject(uv, depth);
#endif

    const float4 historyColor = (u.texSizeFlags.z > 0.5)
        ? sampleCatmullRom(historyUv, historySize)
        : historyTexture.Sample(historyUv);

    const float3 historyPremul = historyColor.rgb * historyColor.a;
    const float3 srcPremul = srcColor.rgb * srcColor.a;
#if defined(TAA_UPSCALE)
    // Clamped to the texels' range; the nearer their sample, the more current frame is taken.
    const float3 historyPremulClamped = clamp(historyPremul, upscaled.minPremul, upscaled.maxPremul);
    const float baseBlend = 0.1 * upscaled.weight;
#else
    const float3 historyPremulClamped = colorClampPremul(uv, historyPremul, texSize);
    const float baseBlend = 0.05;
#endif

    // The further the reprojection, the blurrier the history and the likelier it is wrong.
    const float motion = length((uv - historyUv) * historySize);
    const float blend = lerp(baseBlend, max(baseBlend, kTaaMotionBlend),
                             clamp(motion / kTaaMotionPixels, 0.0, 1.0));
    const float mixFactor = (historyUv.x < 0.0 || historyUv.x > 1.0 ||
                             historyUv.y < 0.0 || historyUv.y > 1.0) ? 1.0 : blend;

    const float e = max(u.blendParams.x, 1e-6);
    const float3 mixedPremul = reversibleTonemapInverse(
        lerp(reversibleTonemap(historyPremulClamped * e), reversibleTonemap(srcPremul * e), mixFactor)) / e;
    const float a = srcColor.a;
    // Below one UNORM8 alpha step un-premultiplying is ill-defined; use the current RGB.
    const float3 rgbStraight = (a > 1.0 / 255.0) ? (mixedPremul / a) : srcColor.rgb;
    return float4(rgbStraight, a);
}
