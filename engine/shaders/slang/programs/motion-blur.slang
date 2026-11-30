// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.11.2026
//
// Motion blur (MotionBlurEffect), five passes over the resolved scene:
//
//   velocity   how far each pixel's surface moved on screen while the shutter was open, as a
//              HALF spread in scene pixels (the blur reaches that far either side), with the
//              pixel's linear depth beside it. A surface the motion-vector map marks (alpha 1:
//              it moved or deformed) takes the map's value; every other one moved only as the
//              camera did, which the depth and the two frames' view-projections give.
//   tile-rows  the longest velocity along each row of a tile of `tile size` scene pixels;
//   tile       the longest of a tile's rows, so of the tile. Two passes of `tile size` taps:
//              one pass of that many squared runs them one after another in the few
//              fragments a tile target has, forty times slower;
//   neighbour  the longest among a tile and the eight around it: the velocity anything that
//              can blur over a pixel of the tile has;
//   gather     the scene sampled along the neighbourhood's velocity. A tap counts where it
//              blurs over the pixel (it is in front and its own velocity reaches the pixel),
//              where the pixel blurs over it (the pixel is in front and reaches the tap), or
//              where both move alike; so a moving object smears over a still background and
//              a still object in front of a moving background keeps its edge. A pixel whose
//              neighbourhood moves less than half a pixel is the scene's, unchanged.
//
// The reconstruction is the one of McGuire, Hennessy, Bukowski and Osman, "A Reconstruction
// Filter for Plausible Motion Blur" (I3D 2012).
//
// @variant velocity: MOTION_BLUR_PASS=0
// @variant tile-rows: MOTION_BLUR_PASS=1
// @variant tile: MOTION_BLUR_PASS=2
// @variant neighbour: MOTION_BLUR_PASS=3
// @variant gather: MOTION_BLUR_PASS=4
import vtquad;
#include "bindings.slang"

struct MotionBlurUniforms
{
    float4x4 previousClipFromClip;   // this frame's clip space to the previous frame's, both jitters out
    float4 sceneSize;      // the resolved scene: width, height, 1 / width, 1 / height
    float4 tileParams;     // x = tile size in scene pixels, y = velocity taps per tile axis,
                           // zw = the tile textures' size
    float4 cameraParams;   // near, far, 1 if orthographic, half the shutter (of the frame's motion)
    float4 params;         // x = gather taps, y = 1 with a motion-vector map, z = 1 when nothing
                           // moved (the gather copies), w = 1 to show the velocities
};
VT_DECLARE_QUAD_UNIFORMS(MotionBlurUniforms, u)

[shader("vertex")]
QuadVarying motionBlurVertex(QuadVertexIn input)
{
    return quadPassThrough(input);
}

#if MOTION_BLUR_PASS == 0

VT_DECLARE_QUAD_DEPTH_INPUT0(depthTexture)
VT_DECLARE_QUAD_POINT_INPUT1(motionTexture)

float4 motionBlurPass(float2 uv)
{
    const float depth = depthTexture.SampleLevel(uv, 0.0);

    // uv - previous uv, v down.
    float2 motion = float2(0.0, 0.0);
    float4 mover = float4(0.0, 0.0, 0.0, 0.0);
    if (u.params.y > 0.5) {
        mover = motionTexture.SampleLevel(uv, 0.0);
    }
    if (mover.a > 0.5) {
        motion = mover.xy;
    } else {
        const float4 clip = float4(uv.x * 2.0 - 1.0, 1.0 - 2.0 * uv.y, depth * 2.0 - 1.0, 1.0);
        const float4 previous = mul(clip, u.previousClipFromClip);
        if (previous.w > 1e-6) {
            motion = (clip.xy - previous.xy / previous.w) * float2(0.5, -0.5);
        }
    }

    float2 velocity = motion * u.sceneSize.xy * u.cameraParams.w;
    const float speed = length(velocity);
    const float longest = u.tileParams.x;
    if (speed > longest) {
        velocity *= longest / speed;
    }
    const float linearDepth = quadLinearDepth(depth, u.cameraParams.x, u.cameraParams.y, u.cameraParams.z > 0.5);
    // A half float holds no more.
    return float4(velocity, min(linearDepth, 60000.0), 1.0);
}

#elif MOTION_BLUR_PASS == 1

VT_DECLARE_QUAD_POINT_INPUT0(velocityTexture)

// The longest velocity along one row of a tile: the target is one tile wide per texel and as
// high as the velocities.
float4 motionBlurPass(float2 uv)
{
    const float tile = floor(uv.x * u.tileParams.z);
    const int taps = int(u.tileParams.y);
    const float step = u.tileParams.x / u.tileParams.y;
    float2 longest = float2(0.0, 0.0);
    float longestSquared = 0.0;
    for (int x = 0; x < taps; ++x) {
        // The last tiles reach past the scene: their taps repeat its edge.
        const float tapU = min((tile * u.tileParams.x + (float(x) + 0.5) * step) * u.sceneSize.z,
            1.0 - 0.5 * u.sceneSize.z);
        const float2 velocity = velocityTexture.SampleLevel(float2(tapU, uv.y), 0.0).xy;
        const float squared = dot(velocity, velocity);
        if (squared > longestSquared) {
            longestSquared = squared;
            longest = velocity;
        }
    }
    return float4(longest, 0.0, 1.0);
}

#elif MOTION_BLUR_PASS == 2

VT_DECLARE_QUAD_POINT_INPUT0(rowTexture)

// The longest of a tile's rows.
float4 motionBlurPass(float2 uv)
{
    const float tile = floor(uv.y * u.tileParams.w);
    const int taps = int(u.tileParams.y);
    const float step = u.tileParams.x / u.tileParams.y;
    float2 longest = float2(0.0, 0.0);
    float longestSquared = 0.0;
    for (int y = 0; y < taps; ++y) {
        const float tapV = min((tile * u.tileParams.x + (float(y) + 0.5) * step) * u.sceneSize.w,
            1.0 - 0.5 * u.sceneSize.w);
        const float2 velocity = rowTexture.SampleLevel(float2(uv.x, tapV), 0.0).xy;
        const float squared = dot(velocity, velocity);
        if (squared > longestSquared) {
            longestSquared = squared;
            longest = velocity;
        }
    }
    return float4(longest, 0.0, 1.0);
}

#elif MOTION_BLUR_PASS == 3

VT_DECLARE_QUAD_POINT_INPUT0(tileTexture)

float4 motionBlurPass(float2 uv)
{
    float2 longest = float2(0.0, 0.0);
    float longestSquared = -1.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const float2 velocity = tileTexture.SampleLevel(uv + float2(float(x), float(y)) / u.tileParams.zw, 0.0).xy;
            const float squared = dot(velocity, velocity);
            if (squared > longestSquared) {
                longestSquared = squared;
                longest = velocity;
            }
        }
    }
    return float4(longest, 0.0, 1.0);
}

#else

VT_DECLARE_QUAD_INPUT0(sceneTexture)
VT_DECLARE_QUAD_POINT_INPUT1(velocityTexture)
VT_DECLARE_QUAD_POINT_INPUT2(neighbourTexture)

// 1 where `other` is nearer than `self`, falling to 0 as it goes behind by a hundredth of
// the depth.
float nearerThan(float self, float other)
{
    const float extent = 0.01 * min(self, other) + 1e-4;
    return saturate(1.0 - (other - self) / extent);
}

// How much of a blur of half length `speed` reaches `distance` pixels away: thinning linearly
// (cone), or whole up to its end (cylinder).
float cone(float distance, float speed)
{
    return saturate(1.0 - distance / speed);
}

float cylinder(float distance, float speed)
{
    return 1.0 - smoothstep(0.95 * speed, 1.05 * speed, distance);
}

float interleavedGradientNoise(float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

float4 motionBlurPass(float2 uv)
{
    const float4 color = sceneTexture.SampleLevel(uv, 0.0);
    if (u.params.z > 0.5) {
        return color;
    }

    const float2 pixel = uv * u.sceneSize.xy;
    const float noise = interleavedGradientNoise(floor(pixel));
    // The tile is looked up a little off the pixel, differently per pixel, so that the tile
    // borders do not show as steps in the blur.
    const float2 tilePixel = pixel + (float2(noise, frac(noise * 7.0 + 0.37)) - 0.5) * (0.5 * u.tileParams.x);
    const float2 reach = neighbourTexture.SampleLevel(tilePixel / (u.tileParams.zw * u.tileParams.x), 0.0).xy;
    const float reachLength = length(reach);

    const float4 center = velocityTexture.SampleLevel(uv, 0.0);
    if (u.params.w > 0.5) {
        return float4(0.5 + 0.5 * center.xy / u.tileParams.x, reachLength / u.tileParams.x, color.a);
    }
    if (reachLength < 0.5) {
        return color;
    }

    const float centerSpeed = max(length(center.xy), 0.5);
    const float2 direction = reach / reachLength;
    const int taps = int(u.params.x);

    float weight = 1.0 / centerSpeed;
    float4 sum = color * weight;
    for (int i = 0; i < taps; ++i) {
        const float t = lerp(-1.0, 1.0, (float(i) + noise) / float(taps));
        // Taken at the centre of the pixel the tap falls in: between two pixels a tap would
        // mix them, and the taps nearest the centre would soften a surface that stands still
        // beside a moving one.
        const float2 tapPixel = floor(pixel + direction * (t * reachLength)) + 0.5;
        const float distance = length(tapPixel - (floor(pixel) + 0.5));
        const float2 tapUv = tapPixel * u.sceneSize.zw;
        const float4 tap = velocityTexture.SampleLevel(tapUv, 0.0);
        const float tapSpeed = max(length(tap.xy), 0.5);

        const float tapInFront = nearerThan(center.z, tap.z);
        const float centerInFront = nearerThan(tap.z, center.z);
        const float tapWeight = tapInFront * cone(distance, tapSpeed) + centerInFront * cone(distance, centerSpeed) +
            cylinder(distance, tapSpeed) * cylinder(distance, centerSpeed) * 2.0;

        sum += sceneTexture.SampleLevel(tapUv, 0.0) * tapWeight;
        weight += tapWeight;
    }
    return sum / weight;
}

#endif

[shader("fragment")]
float4 motionBlurFragment(QuadVarying input) : SV_Target0
{
    return motionBlurPass(input.uv);
}
