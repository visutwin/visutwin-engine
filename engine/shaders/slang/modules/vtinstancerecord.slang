// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// The 80-byte instance record every instance-cull kernel reads and compacts.
module vtinstancerecord;

/// The model matrix as four COLUMNS (translation is columns[3]). In a compacted output,
/// columns[0].w holds the input index + 1, so the vertex stage keeps each instance's dither
/// offset through the compaction (forwardInstanced). Exact to 2^24 instances.
public struct InstanceData
{
    public float4 columns[4];
    public float4 diffuseColor;
};
