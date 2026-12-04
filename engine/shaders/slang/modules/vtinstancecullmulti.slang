// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// What the two multi-mesh cull kernels share (MultiMesh: several meshes, one instance buffer,
// one indexed-indirect command per mesh). Bindings in Compute's name order: "args", "drawIds",
// "input", "members", "output", "rejected" at 0-5, the uniform block at 6. Every kernel binds all
// of them.
module vtinstancecullmulti;

import vtinstancerecord;

/// Must match MultiCullParams in instanceCuller.h.
public struct MultiCullParams
{
    public float4 frustumPlanes[6];   // (nx, ny, nz, d) in the instances' space, world distances
    // x: instances, y: members, z: the Compute's dispatchRowThreads
    public uint4 counts;
    // instance space to the Hi-Z depth's clip space
    public float4x4 occlusionMatrix;
    // x: 1 to test occlusion, y: a member radius (instance space) to the planes' units
    public float4 occlusion;
};

/// One mesh: x index count, y first index, z base vertex (as uint), w its first instance in the
/// instance buffer and the output; radius.x its bounding radius about each instance's origin.
public struct CullMember
{
    public uint4 draw;
    public float4 radius;
};

// Five uints per member, the indexed-indirect command; [m * 5 + 1] is the count appended to.
[[vk::binding(0, 0)]] public RWStructuredBuffer<uint> args : register(u0);
[[vk::binding(1, 0)]] public StructuredBuffer<uint> drawIds : register(t1);
[[vk::binding(2, 0)]] public StructuredBuffer<InstanceData> input : register(t2);
[[vk::binding(3, 0)]] public StructuredBuffer<CullMember> members : register(t3);
[[vk::binding(4, 0)]] public RWStructuredBuffer<InstanceData> output : register(u4);
// Per instance: 1 where the first phase of a two-phase cull dropped it for occlusion alone.
[[vk::binding(5, 0)]] public RWStructuredBuffer<uint> rejected : register(u5);
[[vk::binding(6, 0)]] public ConstantBuffer<MultiCullParams> params : register(b6);
