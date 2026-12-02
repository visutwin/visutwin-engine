// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// Gaussian splats: one instance per splat in sorted order, a quad from the vertex id around the
// projected centre, sized by the 2D covariance. The colour is GAMMA space and owes the target
// an output stage (gsplatPrepareOutput). Bindings: splats (10 words) Metal 7 / set 6 binding 0,
// order 8 / 1, SH coefficients 12 / 2, parameters 11 / 3.
//
// SHADOW variants draw every splat as an opaque caster (no order): below the alpha clip a
// fragment is discarded, otherwise it writes the centre's depth or EVSM moments. `outputParams`
// is then (alpha clip, VSM mode, far clip, unused): mode 1 depth, mode 2 distance over far.
// @variant color: VT_GSPLAT_COLOR=1
// @variant shadow: VT_GSPLAT_SHADOW=1
// @variant shadow-vsm: VT_GSPLAT_SHADOW=1 VT_GSPLAT_SHADOW_VSM=1
import vtshadowevsm;
import vtsrgb;
#include "bindings.slang"

// The forward pass's tone mapping operators, without its lighting-block dispatch.
#define VT_TONEMAP_OPERATORS_ONLY
#include "forward/common-tonemap.slang"

struct GSplatParams
{
    float4x4 modelView;
    float4x4 projection;    // GL-style clip (z in [-w,w]); remapped below
    float4 viewport;        // width, height, 1/width, 1/height
    uint splatCount;
    uint shBands;           // 0 = SH0 only; 1-4 = view-dependent SH color
    uint cameraOrtho;       // 1: SH along the camera forward
    uint padding;
    float4 fogColor;        // linear rgb
    float4 fogParams;       // start, end, density, type (0 = none, 1 linear, 2 exp, 3 exp2)
    float4 outputParams;    // exposure, tone mapping mode, linear HDR target, unused
};

[[vk::binding(0, 6)]] StructuredBuffer<uint> splats : register(t7);
[[vk::binding(1, 6)]] StructuredBuffer<uint> drawOrder : register(t8);
[[vk::binding(2, 6)]] StructuredBuffer<float> shCoefficients : register(t12);
[[vk::binding(3, 6)]] ConstantBuffer<GSplatParams> params : register(b11);

struct GSplatVaryings
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 color : COLOR0;
};

// The output stage for a gamma colour: linear on a camera frame's HDR target, otherwise tone
// mapped and encoded as the forward tail does. `depth` is the view depth (fog).
float3 gsplatPrepareOutput(float3 gammaColor, float depth)
{
    const bool linearTarget = params.outputParams.z > 0.5;
    const uint fogType = uint(params.fogParams.w + 0.5);
    const bool fog = fogType != 0u;
    // TONEMAP_NONE (6) skips tone mapping; a linear target leaves it to compose.
    const bool tonemap = !linearTarget && params.outputParams.y < 5.5;

    float3 color = gammaColor;
    if (tonemap || linearTarget || fog) {
        color = srgbToLinear(color);
    }
    if (fog) {
        const float density = max(params.fogParams.z, 0.0);
        float fogFactor;
        if (fogType == 1u) {
            const float fogEnd = max(params.fogParams.y, params.fogParams.x + 1e-3);
            fogFactor = (fogEnd - depth) / (fogEnd - params.fogParams.x);
        } else if (fogType == 2u) {
            fogFactor = exp(-depth * density);
        } else {
            const float d = depth * density;
            fogFactor = exp(-d * d);
        }
        color = lerp(params.fogColor.xyz, color, saturate(fogFactor));
    }
    if (tonemap) {
        color = toneMapExposed(color, max(params.outputParams.x, 0.0), int(params.outputParams.y + 0.5));
    }
    if (tonemap || (!linearTarget && fog)) {
        color = linearToSrgb(color);
    }
    return color;
}

// Low-pass filter on the 2D covariance, in (half pixel)^2 units (focal = viewport x projection
// scale): the trained 0.3 px^2 is 1.2 here.
static const float GSPLAT_LOWPASS = 1.2;

// The size cull's smaller filter (0.075 px^2); with the full one it would stop firing on distant
// content.
static const float GSPLAT_CULL_LOWPASS = 0.3;

// True when a covariance [a b; b c] is drawn smaller than `size` pixels: lambda1 < size^2 / 8,
// tested without square roots via the characteristic polynomial.
bool gsplatFootprintSmallerThan(float a, float b, float c, float size)
{
    const float t = size * size * 0.125;
    return t > 0.5 * (a + c) && (t - a) * (t - c) > b * b;
}

float3 loadFloat3(uint base)
{
    return float3(asfloat(splats[base]), asfloat(splats[base + 1u]), asfloat(splats[base + 2u]));
}

float4 unpackColor(uint c)
{
    return float4(float(c & 255u), float((c >> 8) & 255u), float((c >> 16) & 255u), float((c >> 24) & 255u)) / 255.0;
}

float3 shCoefficient(uint base, uint coefficient)
{
    const uint offset = base + coefficient * 3u;
    return float3(shCoefficients[offset], shCoefficients[offset + 1u], shCoefficients[offset + 2u]);
}

// View-dependent colour of bands 1-4, added in gamma space; rgb of coefficient k at base + 3k.
float3 evaluateSH(uint base, uint bands, float3 d)
{
    const float x = d.x, y = d.y, z = d.z;
    float3 result = 0.4886025119029199 * (-shCoefficient(base, 0) * y + shCoefficient(base, 1) * z
        - shCoefficient(base, 2) * x);
    if (bands > 1u) {
        const float xx = x * x, yy = y * y, zz = z * z;
        result += shCoefficient(base, 3) * (1.0925484305920792 * x * y)
            + shCoefficient(base, 4) * (-1.0925484305920792 * y * z)
            + shCoefficient(base, 5) * (0.31539156525252005 * (2.0 * zz - xx - yy))
            + shCoefficient(base, 6) * (-1.0925484305920792 * x * z)
            + shCoefficient(base, 7) * (0.5462742152960396 * (xx - yy));
    }
    if (bands > 2u) {
        const float xx = x * x, yy = y * y, zz = z * z;
        result += shCoefficient(base, 8) * (-0.5900435899266435 * y * (3.0 * xx - yy))
            + shCoefficient(base, 9) * (2.890611442640554 * x * y * z)
            + shCoefficient(base, 10) * (-0.4570457994644658 * y * (4.0 * zz - xx - yy))
            + shCoefficient(base, 11) * (0.3731763325901154 * z * (2.0 * zz - 3.0 * xx - 3.0 * yy))
            + shCoefficient(base, 12) * (-0.4570457994644658 * x * (4.0 * zz - xx - yy))
            + shCoefficient(base, 13) * (1.445305721320277 * z * (xx - yy))
            + shCoefficient(base, 14) * (-0.5900435899266435 * x * (xx - 3.0 * yy));
    }
    if (bands > 3u) {
        // The direction is unit length, so the basis's r^2 factors are dropped.
        const float xx = x * x, yy = y * y, zz = z * z;
        const float xy = x * y, yz = y * z, xz = x * z;
        result += shCoefficient(base, 15) * (2.5033429417967046 * xy * (xx - yy))
            + shCoefficient(base, 16) * (-1.7701307697799304 * yz * (3.0 * xx - yy))
            + shCoefficient(base, 17) * (0.9461746957575601 * xy * (7.0 * zz - 1.0))
            + shCoefficient(base, 18) * (-0.6690465435572892 * yz * (7.0 * zz - 3.0))
            + shCoefficient(base, 19) * (0.10578554691520431 * (zz * (35.0 * zz - 30.0) + 3.0))
            + shCoefficient(base, 20) * (-0.6690465435572892 * xz * (7.0 * zz - 3.0))
            + shCoefficient(base, 21) * (0.47308734787878004 * (xx - yy) * (7.0 * zz - 1.0))
            + shCoefficient(base, 22) * (-1.7701307697799304 * xz * (xx - 3.0 * yy))
            + shCoefficient(base, 23) * (0.6258357354491761 * (xx * (xx - 3.0 * yy) - yy * (3.0 * xx - yy)));
    }
    return result;
}

[shader("vertex")]
GSplatVaryings gsplatVS(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID)
{
    GSplatVaryings o;
    o.position = float4(0.0, 0.0, 2.0, 1.0);  // clipped
    o.uv = float2(0.0);
    o.color = float4(0.0);

#if defined(VT_GSPLAT_SHADOW)
    const uint splatIndex = iid;
#else
    const uint splatIndex = drawOrder[iid];
#endif
    if (splatIndex >= params.splatCount) {
        return o;
    }
    const uint base = splatIndex * 10u;
#if defined(VT_GSPLAT_SHADOW)
    // A splat no fragment of which can reach the alpha clip casts nothing.
    if (unpackColor(splats[base + 3u]).a <= params.outputParams.x) {
        return o;
    }
#endif
    const float3 center = loadFloat3(base);
    const float3 covA = loadFloat3(base + 4u);   // Sigma00, Sigma01, Sigma02
    const float3 covB = loadFloat3(base + 7u);   // Sigma11, Sigma12, Sigma22

    const float4 view = mul(float4(center, 1.0), params.modelView);
    float4 clip = mul(view, params.projection);
    if (clip.w <= 0.0) {
        return o;
    }

    // The 3D covariance in splat model space.
    const float3x3 covariance = float3x3(float3(covA.x, covA.y, covA.z),
                                         float3(covA.y, covB.x, covB.y),
                                         float3(covA.z, covB.y, covB.z));

    // Perspective Jacobian at the centre, focal PER AXIS (one focal squashes splats when pixel
    // and projection aspect differ) and signed (the footprint is added in clip space). Under
    // ortho it is the same expression at view position (0, 0, 1).
    const float2 focal = params.viewport.xy * float2(params.projection[0][0], params.projection[1][1]);
    const float3 v = params.cameraOrtho != 0u ? float3(0.0, 0.0, 1.0) : view.xyz;
    const float2 j1 = focal / v.z;
    const float2 j2 = -j1 / v.z * v.xy;
    const float3x3 jacobian = float3x3(float3(j1.x, 0.0, j2.x),
                                       float3(0.0, j1.y, j2.y),
                                       float3(0.0, 0.0, 0.0));

    // T = W * J and cov = T^T * Sigma * T, written for the row-major reading.
    const float3x3 w = transpose((float3x3)params.modelView);
    const float3x3 t = mul(jacobian, w);
    const float3x3 cov = mul(t, mul(covariance, transpose(t)));

    // Cull sub-pixel gaussians before the eigen decomposition, with the smaller cull filter.
    if (gsplatFootprintSmallerThan(cov[0][0] + GSPLAT_CULL_LOWPASS, cov[0][1],
                                   cov[1][1] + GSPLAT_CULL_LOWPASS, 0.5)) {
        return o;
    }

    // The 2D covariance's eigen decomposition, dilated by the screen-space low-pass filter.
    const float diagonal1 = cov[0][0] + GSPLAT_LOWPASS;
    const float offDiagonal = cov[0][1];
    const float diagonal2 = cov[1][1] + GSPLAT_LOWPASS;
    const float mid = 0.5 * (diagonal1 + diagonal2);
    const float radius = length(float2((diagonal1 - diagonal2) * 0.5, offDiagonal));
    const float lambda1 = mid + radius;
    const float lambda2 = max(mid - radius, 0.1);

    // Limit the kernel to the viewport: the Jacobian grows without bound near the camera, and the
    // z clamp below keeps such splats instead of clipping them. Keep the two together.
    const float vmin = min(1024.0, min(params.viewport.x, params.viewport.y));
    const float l1 = 2.0 * min(sqrt(2.0 * lambda1), vmin);
    const float l2 = 2.0 * min(sqrt(2.0 * lambda2), vmin);

    // Cull against the frustum x/y planes.
    const float2 c = clip.w * params.viewport.zw;
    if (any(abs(clip.xy) - float2(max(l1, l2)) * c > clip.ww)) {
        return o;
    }

    // The major axis from the better-conditioned row of (cov - lambda1 I); the other is rounding
    // noise near x alignment. The epsilon keeps a circular footprint off NaN.
    const float2 axisA = float2(offDiagonal, lambda1 - diagonal1);
    const float2 axisB = float2(lambda1 - diagonal2, offDiagonal);
    const float2 axis = normalize((dot(axisA, axisA) >= dot(axisB, axisB) ? axisA : axisB) + float2(1e-8, 0.0));
    const float2 cornerUV[4] = { float2(-1.0, -1.0), float2(1.0, -1.0), float2(-1.0, 1.0), float2(1.0, 1.0) };
    const float2 uv = cornerUV[vid];
    clip.xy += (uv.x * l1 * axis + uv.y * l2 * float2(axis.y, -axis.x)) * c;

    // GL z to [0, 1], clamped to [0, w]: the quad shares its centre's depth, so an unclamped
    // centre crossing the near plane clips the whole splat away.
    clip.z = clamp(0.5 * (clip.z + clip.w), 0.0, clip.w);

    const float4 color = unpackColor(splats[base + 3u]);
#if defined(VT_GSPLAT_SHADOW)
    // A caster needs the alpha and the centre's depth; the alpha clip rides along because Metal
    // binds the parameter block to the vertex stage alone.
    float shadowDepth = clip.z / clip.w;
    if (params.outputParams.y > 1.5) {
        shadowDepth = min(length(view.xyz) / max(params.outputParams.z, 1e-6), 0.99999);
    }
    o.position = clip;
    o.uv = uv;
    o.color = float4(shadowDepth, params.outputParams.x, 0.0, color.a);
    return o;
#else
    float3 displayColor = color.rgb;
    if (params.shBands > 0u) {
        // An orthographic camera's rays run along its forward, not from its position.
        const float3 viewDir = params.cameraOrtho != 0u ? float3(0.0, 0.0, -1.0) : view.xyz;
        const float3 direction = normalize(mul(viewDir, transpose((float3x3)params.modelView)));
        // A splat's row is 45 floats for bands 1-3 and 72 for band 4 (shFloatsPerSplat).
        const uint shStride = params.shBands > 3u ? 72u : 45u;
        displayColor += evaluateSH(splatIndex * shStride, params.shBands, direction);
    }

    o.position = clip;
    o.uv = uv;
    // Fogged at -view.z, not clip.w (1 for every splat under ortho).
    o.color = float4(gsplatPrepareOutput(max(displayColor, float3(0.0)), -view.z), color.a);
    return o;
#endif
}

// A depth-only shadow pass has no colour attachment, so its fragment stage writes nothing.
#if defined(VT_GSPLAT_SHADOW) && !defined(VT_GSPLAT_SHADOW_VSM)
#define GSPLAT_FRAGMENT_RESULT void
#define GSPLAT_FRAGMENT_TARGET
#else
#define GSPLAT_FRAGMENT_RESULT float4
#define GSPLAT_FRAGMENT_TARGET : SV_Target0
#endif

[shader("fragment")]
GSPLAT_FRAGMENT_RESULT gsplatFS(GSplatVaryings input) GSPLAT_FRAGMENT_TARGET
{
    const float q = dot(input.uv, input.uv);
    if (q > 1.0) {
        discard;
    }
    // A normalized exponential falloff: 1 at the centre, 0 at the edge.
    const float e4 = 0.018315638889;
    const float alpha = ((exp(-4.0 * q) - e4) / (1.0 - e4)) * input.color.a;
#if defined(VT_GSPLAT_SHADOW)
    if (alpha < input.color.g) {
        discard;
    }
#if defined(VT_GSPLAT_SHADOW_VSM)
    // EVSM_16F moments, as the mesh casters write them (shadowVsmFragment).
    const float VSM_EXPONENT = kVsmExponent16F;
    const float warped = exp(VSM_EXPONENT * (2.0 * input.color.r - 1.0));
    return float4(warped, warped * warped, 1.0, 1.0);
#endif
#else
    return float4(input.color.rgb * alpha, alpha);
#endif
}
