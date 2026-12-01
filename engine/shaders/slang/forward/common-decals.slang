// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
// Projected decals of the cluster grid (DecalComponent, WorldClusters::ClusterDecalData): the
// entries with a NEGATIVE range. Applied to the surface's albedo and normal before it is lit,
// in the order of the cell (the order the CPU gave them, the later on top). An entry packs:
// positionRange.xyz the box's centre, directionSpot.xyz its unit +Y (toward the projector) and w
// the edge fade, colorIntensity the linear colour and the opacity, params the image's and the
// normal map's bindless lanes (as bits), the normal strength and the angle fade, shadowMatrix
// world to the unit box, areaHalfWidth.xyz the box's unit +X (the image's u).
//
// The image is read with explicit gradients taken before the cell loop: inside it, behind the
// data-dependent continues, implicit derivatives are undefined.
void applyClusterDecals(float3 worldPos, float3 geometricNormal, inout float3 albedo, inout float3 N)
{
    const float3 dPdx = ddx(worldPos);
    const float3 dPdy = ddy(worldPos);
    int3 cell = int3(floor((worldPos - lighting.clusterBoundsMin.xyz) * lighting.clusterCellsCountByBoundsSize.xyz));
    int3 dims = int3(lighting.clusterParams.xyz);
    if (!all(cell >= int3(0)) || !all(cell < dims)) {
        return;
    }
    uint maxPerCell = lighting.clusterParams.w;
    uint base = (uint(cell.y) * uint(dims.x) * uint(dims.z) + uint(cell.z) * uint(dims.x) + uint(cell.x)) * maxPerCell;
    for (uint slot = 0u; slot < maxPerCell; ++slot) {
        uint index1 = uint(clusterCells[base + slot]);
        if (index1 == 0u) break;
        ClusterLight cl = clusterLights[index1 - 1u];
        if (cl.positionRange.w >= 0.0) continue;   // a light

        const float3 local = mul(float4(worldPos, 1.0), cl.shadowMatrix).xyz;
        if (any(abs(local) > float3(0.5))) continue;

        // Surfaces turned away from the projector fade out by 90 degrees and never take it from
        // behind; the box's top and bottom faces fade over the edge fade.
        const float3 up = cl.directionSpot.xyz;
        const float facing = dot(geometricNormal, up);
        if (facing <= 0.0) continue;
        const float angleFade = cl.params.w;
        float weight = angleFade > 0.0 ? saturate(facing / angleFade) : 1.0;
        const float edgeFade = cl.directionSpot.w;
        if (edgeFade > 0.0) {
            weight *= saturate((0.5 - abs(local.y)) / edgeFade);
        }

        // u along the box's +X, v = 0 (the image's top row) at its -Z.
        const float2 uv = local.xz + 0.5;
        const float2 uvDx = mul(float4(dPdx, 0.0), cl.shadowMatrix).xz;
        const float2 uvDy = mul(float4(dPdy, 0.0), cl.shadowMatrix).xz;
        const uint imageLane = asuint(cl.params.x);
        const float4 image = VT_BINDLESS_TEXTURE(imageLane).SampleGrad(VT_BINDLESS_SAMPLER(imageLane), uv, uvDx, uvDy);
        const float coverage = image.a * cl.colorIntensity.a * weight;
        if (coverage <= 0.0) continue;
        albedo = lerp(albedo, srgbToLinear(image.rgb) * cl.colorIntensity.rgb, coverage);

        const uint normalLane = asuint(cl.params.y);
        if (normalLane != 0u && cl.params.z > 0.0) {
            const float3 tn = VT_BINDLESS_TEXTURE(normalLane)
                .SampleGrad(VT_BINDLESS_SAMPLER(normalLane), uv, uvDx, uvDy).xyz * 2.0 - 1.0;
            // The decal's frame laid onto the surface: its u axis projected into the surface's
            // plane, and the bitangent toward the image's top row (-Z of the box = cross(+Y, +X)).
            const float3 T = cl.areaHalfWidth.xyz - N * dot(cl.areaHalfWidth.xyz, N);
            if (dot(T, T) > 1e-8) {
                const float3 Ts = normalize(T);
                const float3 Bs = cross(N, Ts);
                const float3 bent = normalize(Ts * tn.x + Bs * tn.y + N * tn.z);
                N = normalize(lerp(N, bent, cl.params.z * coverage));
            }
        }
    }
}
