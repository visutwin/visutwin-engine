// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.10.2026
//
// The mesh instance's and the camera's clipping planes, both in the instance's copy of the
// material block: world-space (normal, distance); clipParams holds each set's plane count and 1
// for intersection clipping. Only a variant with a set has a discard.

// Whether the world position is behind the plane, on the side opposite to its normal.
bool isBehindClipPlane(float4 plane, float3 worldPos)
{
    return dot(plane.xyz, worldPos) + plane.w < 0.0;
}

// Discards when either set clips: behind any plane, or under intersection clipping behind all.
void applyClipPlanes(float3 worldPos)
{
    if (vtFeatureEnabled(VT_FEATURE_CLIP_PLANES_MESH_BIT)) {
        const int count = min(int(material.clipParams.x), 8);
        bool behindAny = false;
        bool behindAll = count > 0;
        for (int i = 0; i < count; i++) {
            const bool behind = isBehindClipPlane(material.clipPlanes[i], worldPos);
            behindAny = behindAny || behind;
            behindAll = behindAll && behind;
        }
        if (material.clipParams.y > 0.5 ? behindAll : behindAny) {
            discard;
        }
    }
    if (vtFeatureEnabled(VT_FEATURE_CLIP_PLANES_CAMERA_BIT)) {
        const int count = min(int(material.clipParams.z), 8);
        bool behindAny = false;
        bool behindAll = count > 0;
        for (int i = 0; i < count; i++) {
            const bool behind = isBehindClipPlane(material.cameraClipPlanes[i], worldPos);
            behindAny = behindAny || behind;
            behindAll = behindAll && behind;
        }
        if (material.clipParams.w > 0.5 ? behindAll : behindAny) {
            discard;
        }
    }
}

// The visibility range's dithered crossfade: fade f keeps noise below f (fading out), -f keeps
// noise at or above 1 - f (fading in), so two levels split every pixel. The opacity dither's
// blue noise, read LINEARLY, offset by the TAA dither jitter (lodFadeParams.yz) both levels share.
float lodFadeNoise(float2 screenPos)
{
    const float2 uv = frac(screenPos / 32.0 + material.lodFadeParams.yz);
    const uint2 texel = min(uint2(uv * 32.0), uint2(31u));
    const uint index = texel.y * 32u + texel.x;
    return float((kBlueNoise32[index >> 2u] >> ((index & 3u) * 8u)) & 0xFFu) / 255.0;
}

// The shader twin of VisibilityRange::fadeAt over lodRangeParams; change both.
float lodFadeAtDistance(float distance)
{
    const float4 r = material.lodRangeParams;
    if (distance >= r.w) {
        return 0.0;
    }
    if (distance >= r.z) {
        return (r.w - distance) / (r.w - r.z);
    }
    if (distance < r.x) {
        return 0.0;
    }
    if (distance < r.y) {
        const float f = (distance - r.x) / (r.y - r.x);
        return f > 0.0 ? -f : 0.0;
    }
    return 1.0;
}

void applyLodFadeValue(float2 screenPos, float fade)
{
    if (fade >= 1.0) {
        return;
    }
    const float noise = lodFadeNoise(screenPos);
    if (fade == 0.0 || (fade > 0.0 ? noise >= fade : noise < 1.0 + fade)) {
        discard;
    }
}

// `instanceFade`: the instanced vertex stage's per-instance fade (VT_FEATURE_LOD_FADE_INSTANCED);
// the whole draw's comes from the block under VT_FEATURE_LOD_FADE. Neither: no discard.
void applyLodFade(float2 screenPos, float instanceFade)
{
    if (vtFeatureEnabled(VT_FEATURE_LOD_FADE_BIT)) {
        applyLodFadeValue(screenPos, material.lodFadeParams.x);
    }
    if (vtFeatureEnabled(VT_FEATURE_LOD_FADE_INSTANCED_BIT)) {
        applyLodFadeValue(screenPos, instanceFade);
    }
}
