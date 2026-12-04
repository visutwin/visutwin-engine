// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// What the instance-cull kernels share: the bindings in Compute's name order ("args", "input",
// "output", "rejected" at 0-3, the uniform block at 4; every kernel binds all four buffers) and
// the 20-byte indexed-indirect arguments both APIs share. The record is vtinstancerecord's.
module vtinstancecull;

import vtinstancerecord;

public struct CullParams
{
    public float4 frustumPlanes[6];   // (nx, ny, nz, d); dot(n, p) + d >= 0 is inside
    public float boundingSphereRadius;
    public uint instanceCount;
    public uint indexCount;
    public uint indexStart;
    public int baseVertex;
    public uint baseInstance;
    public uint dispatchRowThreads;   // the cull's Compute::dispatchRowThreads
    public float pad1;
    // `occlusion`: instance space to the Hi-Z depth's clip space.
    public float4x4 occlusionMatrix;
    // x: 1 to test occlusion, y: the bounding sphere radius in the instances' space
    public float4 occlusion;
};

// The draw arguments as five uints: [1] is the instance count the cull appends to.
[[vk::binding(0, 0)]] public RWStructuredBuffer<uint> args : register(u0);
[[vk::binding(1, 0)]] public StructuredBuffer<InstanceData> input : register(t1);
[[vk::binding(2, 0)]] public RWStructuredBuffer<InstanceData> output : register(u2);
// Per instance: 1 where the first phase of a two-phase cull dropped it for occlusion alone.
[[vk::binding(3, 0)]] public RWStructuredBuffer<uint> rejected : register(u3);
[[vk::binding(4, 0)]] public ConstantBuffer<CullParams> params : register(b4);
