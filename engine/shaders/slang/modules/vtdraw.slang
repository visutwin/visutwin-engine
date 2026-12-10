// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// The per-draw transforms of a mesh draw for a program with its own shader. Metal binds the
// scene block at buffer 1 and the model block at 2, for both stages; Vulkan pushes both as one
// 128-byte block, also to both stages.
module vtdraw;

struct SceneData
{
    float4x4 projViewMatrix;
};

struct ModelData
{
    float4x4 modelMatrix;
    float4x4 normalMatrix;
};

struct DrawPushConstants
{
    float4x4 viewProjection;
    float4x4 model;
};

// Metal only: read inside a Metal __target_switch case; the Vulkan bindings only quiet Slang.
[[vk::binding(61, 1)]] ConstantBuffer<SceneData> vtScene : register(b1);
[[vk::binding(62, 1)]] ConstantBuffer<ModelData> vtModel : register(b2);
[[vk::push_constant]] ConstantBuffer<DrawPushConstants> vtPush;

public float4x4 drawViewProjection()
{
    __target_switch
    {
    case metal:
        return vtScene.projViewMatrix;
    default:
        return vtPush.viewProjection;
    }
}

float4x4 drawModelPacked()
{
    __target_switch
    {
    case metal:
        return vtModel.modelMatrix;
    default:
        return vtPush.model;
    }
}

/// The draw's model matrix, with [0].w (the dither offset) cleared back to the affine 0.
public float4x4 drawModel()
{
    float4x4 model = drawModelPacked();
    model[0].w = 0.0;
    return model;
}

/// The mesh's dither offset in [0, 64) (MeshInstance::ditherId), 0 when the draw does not dither.
public float drawDitherId()
{
    return drawModelPacked()[0].w;
}

/// The signed inverse-transpose normal matrix: uploaded on Metal (Matrix4::normalMatrix), built
/// per vertex on Vulkan (no push-constant room); equal by construction.
public float3x3 drawNormalMatrix()
{
    __target_switch
    {
    case metal:
        return float3x3(vtModel.normalMatrix[0].xyz, vtModel.normalMatrix[1].xyz, vtModel.normalMatrix[2].xyz);
    default:
        return cofactorNormalMatrix(vtPush.model);
    }
}

/// The cofactor matrix of `model`'s 3x3, divided by the determinant's SIGN only (the shader
/// normalises). A singular 3x3 gets the identity, as Matrix4::normalMatrix.
public float3x3 cofactorNormalMatrix(float4x4 model)
{
    const float3 c0 = model[0].xyz;
    const float3 c1 = model[1].xyz;
    const float3 c2 = model[2].xyz;
    const float3 cof0 = cross(c1, c2);
    const float det = dot(c0, cof0);
    if (det == 0.0) {
        return float3x3(1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0);
    }
    const float detSign = det < 0.0 ? -1.0 : 1.0;
    return detSign * float3x3(cof0, cross(c2, c0), cross(c0, c1));
}
