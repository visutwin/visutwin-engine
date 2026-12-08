// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 07.10.2026
//
// The forward program's vertex entries, one per vertex layout: Vulkan's pipeline picks one per
// draw, Metal's comes from the variant. Every entry writes every varying, so one fragment stage
// serves all, and remaps clip z from GL [-1, 1] to [0, 1].

// ---- Vertex-stage resources ----
// The palette of a skinned or batched draw (Metal 6, Vulkan set 4 binding 0) and a morphed
// draw's deltas and weights (Metal 9 / 10, Vulkan set 4 bindings 1 / 2).
[[vk::binding(0, 4)]] StructuredBuffer<float4x4> palette : register(t6, space1);
// The motion program's palette layout for EVERY draw (motionVectorDraw.cpp): entry 0 previous
// clip-from-local, entry 1 the previous morph weights, then (current, previous) matrix pairs.
#if defined(VT_MOTION_PROGRAM)
static const uint kPaletteBase = 2u;
static const uint kPaletteStride = 2u;
#else
static const uint kPaletteBase = 0u;
static const uint kPaletteStride = 1u;
#endif
[[vk::binding(1, 4)]] StructuredBuffer<float4> morphDeltas : register(t9, space1);
struct MorphParams
{
    uint4 counts;          // x active targets (<= 8), y vertices per target
    uint4 indices0;        // target indices into the delta buffer
    uint4 indices1;
    float4 weights0;       // matching blend weights
    float4 weights1;
};
[[vk::binding(2, 4)]] ConstantBuffer<MorphParams> morphParams : register(b10);

// ---- Inputs, by vertex layout (Vulkan location n is Metal attribute n). ----
struct ForwardVertexIn
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv0 : TEXCOORD0;
    [[vk::location(3)]] float4 tangent : TANGENT;
    [[vk::location(4)]] float2 uv1 : TEXCOORD1;
};

struct ForwardColorVertexIn
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv0 : TEXCOORD0;
    [[vk::location(3)]] float4 tangent : TANGENT;
    [[vk::location(4)]] float2 uv1 : TEXCOORD1;
    [[vk::location(5)]] float4 color : COLOR;
};

struct ForwardPointVertexIn
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(5)]] float4 color : COLOR;
};

struct ForwardDynamicBatchVertexIn
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv0 : TEXCOORD0;
    [[vk::location(3)]] float4 tangent : TANGENT;
    [[vk::location(4)]] float2 uv1 : TEXCOORD1;
    [[vk::location(5)]] float paletteIndex : BLENDINDICES1;
};

struct ForwardSkinnedVertexIn
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv0 : TEXCOORD0;
    [[vk::location(3)]] float4 tangent : TANGENT;
    [[vk::location(4)]] float2 uv1 : TEXCOORD1;
    [[vk::location(11)]] float4 blendWeights : BLENDWEIGHT;
    [[vk::location(12)]] float4 blendIndices : BLENDINDICES;
};

// The instance matrix's columns: Metal attributes 6-9 with colour at 10, Vulkan 5-8 with no
// colour (the colour entry is still compiled for both so the entry list is one list).
#if defined(VT_TARGET_METAL)
#define VT_INSTANCE_LOCATION0 6
#define VT_INSTANCE_LOCATION1 7
#define VT_INSTANCE_LOCATION2 8
#define VT_INSTANCE_LOCATION3 9
#define VT_INSTANCE_COLOR_LOCATION 10
#else
#define VT_INSTANCE_LOCATION0 5
#define VT_INSTANCE_LOCATION1 6
#define VT_INSTANCE_LOCATION2 7
#define VT_INSTANCE_LOCATION3 8
#define VT_INSTANCE_COLOR_LOCATION 9
#endif
struct ForwardInstancedVertexIn
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv0 : TEXCOORD0;
    [[vk::location(3)]] float4 tangent : TANGENT;
    [[vk::location(4)]] float2 uv1 : TEXCOORD1;
    [[vk::location(VT_INSTANCE_LOCATION0)]] float4 instance0 : INSTANCE0;
    [[vk::location(VT_INSTANCE_LOCATION1)]] float4 instance1 : INSTANCE1;
    [[vk::location(VT_INSTANCE_LOCATION2)]] float4 instance2 : INSTANCE2;
    [[vk::location(VT_INSTANCE_LOCATION3)]] float4 instance3 : INSTANCE3;
};
struct ForwardInstancedColorVertexIn
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv0 : TEXCOORD0;
    [[vk::location(3)]] float4 tangent : TANGENT;
    [[vk::location(4)]] float2 uv1 : TEXCOORD1;
    [[vk::location(VT_INSTANCE_LOCATION0)]] float4 instance0 : INSTANCE0;
    [[vk::location(VT_INSTANCE_LOCATION1)]] float4 instance1 : INSTANCE1;
    [[vk::location(VT_INSTANCE_LOCATION2)]] float4 instance2 : INSTANCE2;
    [[vk::location(VT_INSTANCE_LOCATION3)]] float4 instance3 : INSTANCE3;
    [[vk::location(VT_INSTANCE_COLOR_LOCATION)]] float4 instanceColor : INSTANCECOLOR;
};

struct ForwardPointVarying
{
    ForwardVertexOut v;
    float pointSize : SV_PointSize;
};

// ---- Shared transforms ----

// Clip position of a world point: the view-projection, then GL [-1, 1] depth to [0, 1].
float4 forwardClip(float4 world)
{
    float4 clip = mul(world, drawViewProjection());
    clip.z = 0.5 * (clip.z + clip.w);
    return clip;
}

float3 forwardModelScale(float4x4 model)
{
    return float3(length(model[0].xyz), length(model[1].xyz), length(model[2].xyz));
}

// Linear vertex colour, decoded from gamma only under vertexColorGamma.
float4 forwardVertexColor(float4 color)
{
    return vtFeatureEnabled(VT_FEATURE_VERTEX_COLOR_GAMMA_BIT)
        ? float4(srgbToLinear(color.rgb), color.a) : color;
}

// The per-mesh dither offset in [0, 64), so overlapping dithered meshes add coverage instead of
// repeating one pattern; 0 when the variant does not dither.
bool forwardDithers()
{
#if defined(VT_SHADOW_PROGRAM)
    return vtFeatureEnabled(VT_FEATURE_SHADOW_DITHER_BIT);
#else
    return vtFeatureEnabled(VT_FEATURE_OPACITY_DITHER_BIT);
#endif
}

// A hash in [0, 64): the PCG output permutation of `h`.
float ditherIdFromHash(uint h)
{
    h = h * 747796405u + 2891336453u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    return 64.0 * float(h >> 8u) / 16777216.0;
}

// A mesh's offset, fixed at its first draw (MeshInstance::ditherId). DEVIATION: upstream hashes
// the translation every frame, so a moving mesh's pattern jumped.
float forwardDitherId()
{
    return forwardDithers() ? drawDitherId() : 0.0;
}

// A batch member's or instance's offset: the mesh's mixed with the member index, which stays
// with it as it moves. DEVIATION: upstream hashes each translation every frame.
float forwardMemberDitherId(uint member)
{
    if (!forwardDithers()) {
        return 0.0;
    }
    return ditherIdFromHash(asuint(drawDitherId()) * 0x9E3779B1u ^ (member + 1u) * 0x85EBCA77u);
}

// Everything after the world position: clip, depth, normal frame, UVs and the defaults.
ForwardVarying forwardFinish(float4 world, float4 clip, float3x3 normalMatrix, float3 normal, float4 tangent,
    float2 uv0, float2 uv1, float4x4 model)
{
    ForwardVarying o;
    o.position = clip;
    o.worldPos = world.xyz;
    o.uv0 = uv0;
    o.uv1 = uv1;
    // clip.w is the view depth under a perspective projection: the cascade pick and fog.
    o.viewDepth = clip.w;
    o.color = float4(1.0, 1.0, 1.0, 1.0);
    o.lodFade = 1.0;
    o.ditherId = forwardDitherId();
#if defined(VT_MOTION_PROGRAM)
    o.motionCurrent = float3(0.0, 0.0, 1.0);
    o.motionPrevious = float3(0.0, 0.0, 1.0);
#endif
#if defined(VT_SHADOW_PROGRAM)
    // A shadow fragment reads only position, world position and UVs; constants here let the
    // compiler drop the normal frame from depth-only passes.
    o.worldNormal = float3(0.0, 0.0, 1.0);
    o.worldTangent = float4(1.0, 0.0, 0.0, 1.0);
    o.modelScale = float3(1.0, 1.0, 1.0);
    o.instanceColor = float4(1.0, 1.0, 1.0, 1.0);
    o.objectUp = float3(0.0, 1.0, 0.0);
#else
    o.worldNormal = normalize(mul(normal, normalMatrix));
    o.worldTangent = float4(normalize(mul(tangent.xyz, normalMatrix)), tangent.w);
    o.objectUp = normalize(mul(float3(0.0, 1.0, 0.0), normalMatrix));
    o.modelScale = forwardModelScale(model);
    o.instanceColor = material.baseColor;
#endif
    return o;
}

// The motion program's two screen positions. `previousLocal` is in the space palette entry 0
// maps to the previous clip: the mesh's, the node's (instanced, skinned) or world (batch).
#if defined(VT_MOTION_PROGRAM)
float3 motionUvw(float4 clip)
{
    return float3(0.5 * (clip.x + clip.w), 0.5 * (clip.w - clip.y), clip.w);
}
#endif
void forwardMotion(inout ForwardVarying o, float4 previousLocal)
{
#if defined(VT_MOTION_PROGRAM)
    o.motionCurrent = motionUvw(o.position);
    o.motionPrevious = motionUvw(mul(previousLocal, palette[0]));
#endif
}

// Morph deltas in bind space, before skinning: up to eight targets, (position, normal) per vertex.
void applyMorph(inout float3 position, inout float3 normal, uint vertexIndex)
{
    for (uint k = 0u; k < morphParams.counts.x; ++k) {
        const uint target = k < 4u ? morphParams.indices0[k] : morphParams.indices1[k - 4u];
        const float weight = k < 4u ? morphParams.weights0[k] : morphParams.weights1[k - 4u];
        const uint base = (target * morphParams.counts.y + vertexIndex) * 2u;
        position += weight * morphDeltas[base].xyz;
        normal += weight * morphDeltas[base + 1u].xyz;
    }
}

// The position under the previous frame's weights of the same targets (palette entry 1).
float3 morphPrevious(float3 position, uint vertexIndex)
{
#if defined(VT_MOTION_PROGRAM)
    for (uint k = 0u; k < morphParams.counts.x; ++k) {
        const uint target = k < 4u ? morphParams.indices0[k] : morphParams.indices1[k - 4u];
        const float weight = k < 4u ? palette[1][0][k] : palette[1][1][k - 4u];
        position += weight * morphDeltas[(target * morphParams.counts.y + vertexIndex) * 2u].xyz;
    }
#endif
    return position;
}

// 4-bone blend of the palette, relative to the node (the model matrix applies on top).
float4x4 skinMatrix(float4 weights, float4 indices)
{
    const uint4 joints = uint4(indices) * kPaletteStride + kPaletteBase;
    return weights.x * palette[joints.x] + weights.y * palette[joints.y]
         + weights.z * palette[joints.z] + weights.w * palette[joints.w];
}

// The same blend of the previous frame's joints (the motion palette's second of each pair).
float4x4 skinMatrixPrevious(float4 weights, float4 indices)
{
    const uint4 joints = uint4(indices) * kPaletteStride + kPaletteBase + 1u;
    return weights.x * palette[joints.x] + weights.y * palette[joints.y]
         + weights.z * palette[joints.z] + weights.w * palette[joints.w];
}

#include "forward/forward-vertex-local.slang"

// The local hook has no previous state, so its current deformation applies to both frames.
float3 forwardLocalPrevious(float3 position, float3 normal, float4 tangent, float2 uv0, float2 uv1)
{
    forwardLocalVertex(position, normal, tangent, uv0, uv1);
    return position;
}

// ---- Entries ----

[shader("vertex")]
ForwardVertexOut forwardVertex(ForwardVertexIn input)
{
    float3 localPos = input.position;
    // Displacement along the local normal; explicit LOD. detailDisplacementParams: y scale, z bias.
    if (vtFeatureEnabled(VT_FEATURE_DISPLACEMENT_BIT)) {
        const float height = sampleDisplacementMapLevel(input.uv0, 0.0).r;
        localPos += input.normal * ((height - material.detailDisplacementParams.z) *
            material.detailDisplacementParams.y);
    }
    float3 normal = input.normal;
    float4 tangent = input.tangent;
    forwardLocalVertex(localPos, normal, tangent, input.uv0, input.uv1);
    const float4x4 model = drawModel();
    const float4 world = mul(float4(localPos, 1.0), model);
    float4 clip = forwardClip(world);
    if (vtFeatureEnabled(VT_FEATURE_LIGHTMAP_BAKE_BIT)) {
        // Lightmap bake: rasterise the UV1 unwrap; world position and normal stay real.
        clip = float4(input.uv1.x * 2.0 - 1.0, 1.0 - input.uv1.y * 2.0, 0.0, 1.0);
    }
    if (vtFeatureEnabled(VT_FEATURE_SCREEN_SPACE_BIT)) {
        // Screen-space UI: the world transform is already clip space.
        clip = float4(world.x, world.y, 0.5, 1.0);
    }
    ForwardVarying o = forwardFinish(world, clip, drawNormalMatrix(), normal, tangent, input.uv0, input.uv1, model);
    forwardMotion(o, float4(localPos, 1.0));
    return forwardVertexOut(o);
}

[shader("vertex")]
ForwardVertexOut forwardSkyVertex(ForwardVertexIn input)
{
    const float4x4 model = drawModel();
    const float4 world = mul(float4(input.position, 1.0), model);
    float4 clip = forwardClip(world);
    // A hair inside the far plane. A sky with SKY_DEPTH keeps its real depth for the depth effects.
    // DEVIATION: upstream keeps that sky on the far plane and writes linear depth to a separate
    // output; here geometry beyond the sky mesh is hidden by it.
    if (!vtFeatureEnabled(VT_FEATURE_SKY_DEPTH_BIT)) {
        clip.z = clip.w - 1.0e-7;
    }
    ForwardVarying o = forwardFinish(world, clip, drawNormalMatrix(), input.normal, input.tangent, input.uv0,
        input.uv1, model);
    // The view ray is the pre-transform position, carried in the normal (world minus camera
    // cancels at globe scale).
    o.worldNormal = input.position;
    return forwardVertexOut(o);
}

[shader("vertex")]
ForwardVertexOut forwardColorVertex(ForwardColorVertexIn input)
{
    float3 position = input.position;
    float3 normal = input.normal;
    float4 tangent = input.tangent;
    forwardLocalVertex(position, normal, tangent, input.uv0, input.uv1);
    const float4x4 model = drawModel();
    const float4 world = mul(float4(position, 1.0), model);
    ForwardVarying o = forwardFinish(world, forwardClip(world), drawNormalMatrix(), normal, tangent,
        input.uv0, input.uv1, model);
    o.color = forwardVertexColor(input.color);
    forwardMotion(o, float4(position, 1.0));
    return forwardVertexOut(o);
}

[shader("vertex")]
ForwardPointVarying forwardPointVertex(ForwardPointVertexIn input)
{
    const float4x4 model = drawModel();
    const float4 world = mul(float4(input.position, 1.0), model);
    const float4 clip = forwardClip(world);
    ForwardVarying v = (ForwardVarying)0;
    v.position = clip;
    v.worldPos = world.xyz;
    v.worldNormal = float3(0.0);   // the fragment stage's unlit sentinel
    v.worldTangent = float4(1.0, 0.0, 0.0, 1.0);
    v.uv0 = float2(0.0);
    v.uv1 = float2(0.0);
    v.viewDepth = clip.w;
    v.color = forwardVertexColor(input.color);
    v.modelScale = forwardModelScale(model);
    v.instanceColor = material.baseColor;
    forwardMotion(v, float4(input.position, 1.0));
    ForwardPointVarying o;
    o.v = forwardVertexOut(v);
    // DEVIATION between the backends, kept: a point is 3 pixels on Metal, 1 on Vulkan.
    __target_switch
    {
    case metal:
        o.pointSize = 3.0;
    default:
        o.pointSize = 1.0;
    }
    return o;
}

[shader("vertex")]
ForwardVertexOut forwardDynamicBatchVertex(ForwardDynamicBatchVertexIn input)
{
    // The world transform from the palette by the vertex's index; the bare 3x3 carries the normal.
    const uint member = uint(input.paletteIndex) * kPaletteStride + kPaletteBase;
    const float4x4 model = palette[member];
    const float4 world = mul(float4(input.position, 1.0), model);
    const float3x3 normalMatrix = float3x3(model[0].xyz, model[1].xyz, model[2].xyz);
    ForwardVarying o = forwardFinish(world, forwardClip(world), normalMatrix, input.normal, input.tangent,
        input.uv0, input.uv1, drawModel());
    // Each member of the batch dithers as its own mesh.
    o.ditherId = forwardMemberDitherId(uint(input.paletteIndex));
#if defined(VT_MOTION_PROGRAM)
    forwardMotion(o, mul(float4(input.position, 1.0), palette[member + 1u]));
#endif
    return forwardVertexOut(o);
}

// `previousPosition`: the bind-space position a frame ago, read by the motion program alone.
ForwardVarying forwardSkinned(float3 position, float3 previousPosition, float3 normal, ForwardSkinnedVertexIn input)
{
    float4 tangent = input.tangent;
#if defined(VT_MOTION_PROGRAM)
    previousPosition = forwardLocalPrevious(previousPosition, normal, tangent, input.uv0, input.uv1);
#endif
    forwardLocalVertex(position, normal, tangent, input.uv0, input.uv1);
    const float4x4 skin = skinMatrix(input.blendWeights, input.blendIndices);
    const float4x4 model = drawModel();
    const float4 world = mul(mul(float4(position, 1.0), skin), model);
    // The skin's bare 3x3 first (uniform bone scale), then the node's normal matrix.
    const float3x3 skin3 = float3x3(skin[0].xyz, skin[1].xyz, skin[2].xyz);
    const float3x3 normalMatrix = drawNormalMatrix();
    ForwardVarying o = forwardFinish(world, forwardClip(world), normalMatrix, mul(normal, skin3),
        float4(mul(tangent.xyz, skin3), tangent.w), input.uv0, input.uv1, model);
#if defined(VT_MOTION_PROGRAM)
    forwardMotion(o, mul(float4(previousPosition, 1.0), skinMatrixPrevious(input.blendWeights, input.blendIndices)));
#endif
    return o;
}

[shader("vertex")]
ForwardVertexOut forwardSkinnedVertex(ForwardSkinnedVertexIn input)
{
    return forwardVertexOut(forwardSkinned(input.position, input.position, input.normal, input));
}

[shader("vertex")]
ForwardVertexOut forwardSkinnedMorphedVertex(ForwardSkinnedVertexIn input, uint vertexIndex : SV_VulkanVertexID)
{
    float3 position = input.position;
    float3 normal = input.normal;
    applyMorph(position, normal, vertexIndex);
    return forwardVertexOut(forwardSkinned(position, morphPrevious(input.position, vertexIndex), normal, input));
}

[shader("vertex")]
ForwardVertexOut forwardMorphedVertex(ForwardVertexIn input, uint vertexIndex : SV_VulkanVertexID)
{
    float3 position = input.position;
    float3 normal = input.normal;
    applyMorph(position, normal, vertexIndex);
    float4 tangent = input.tangent;
#if defined(VT_MOTION_PROGRAM)
    const float3 previous = forwardLocalPrevious(morphPrevious(input.position, vertexIndex), normal, tangent,
        input.uv0, input.uv1);
#else
    const float3 previous = position;
#endif
    forwardLocalVertex(position, normal, tangent, input.uv0, input.uv1);
    const float4x4 model = drawModel();
    const float4 world = mul(float4(position, 1.0), model);
    ForwardVarying o = forwardFinish(world, forwardClip(world), drawNormalMatrix(), normal, tangent,
        input.uv0, input.uv1, model);
    forwardMotion(o, float4(previous, 1.0));
    return forwardVertexOut(o);
}

ForwardVarying forwardInstanced(ForwardVertexIn input, float4x4 instance, uint instanceIndex)
{
    // A GPU cull's compacted record carries its buffer index + 1 in [0].w (0: the instances'
    // own buffer); cleared, the matrix is the instance's again.
    const float tag = instance[0].w;
    instance[0].w = 0.0;
    const uint member = tag > 0.0 ? uint(tag) - 1u : instanceIndex;
    float3 position = input.position;
    float3 normal = input.normal;
    float4 tangent = input.tangent;
    forwardLocalVertex(position, normal, tangent, input.uv0, input.uv1);
    // Each instance is placed in its NODE's space: model * instance.
    const float4x4 model = mul(instance, drawModel());
    const float4 world = mul(float4(position, 1.0), model);
    // DEVIATION: the inverse transpose, where upstream keeps the bare 3x3: an instance scaled
    // unevenly (an ellipsoid from a sphere) is lit by its own shape.
    const float3x3 normalMatrix = cofactorNormalMatrix(model);
    ForwardVarying o = forwardFinish(world, forwardClip(world), normalMatrix, normal, tangent, input.uv0,
        input.uv1, drawModel());
    // Each instance dithers as its own mesh, with an offset that stays with it.
    o.ditherId = forwardMemberDitherId(member);
    // An instance moves with its node: its own matrix is taken as unchanged since the last frame.
    forwardMotion(o, mul(float4(position, 1.0), instance));
    // Per-instance visibility range: a hidden instance collapses outside the clip volume.
    if (vtFeatureEnabled(VT_FEATURE_LOD_FADE_INSTANCED_BIT)) {
        const float3 origin = mul(float4(0.0, 0.0, 0.0, 1.0), model).xyz;
        o.lodFade = lodFadeAtDistance(distance(origin, material.lodViewerParams.xyz));
        if (o.lodFade == 0.0) {
            o.position = float4(2.0, 2.0, 2.0, 1.0);
        }
    }
    return o;
}

ForwardVertexIn forwardVertexOf(ForwardInstancedVertexIn input)
{
    ForwardVertexIn v;
    v.position = input.position;
    v.normal = input.normal;
    v.uv0 = input.uv0;
    v.tangent = input.tangent;
    v.uv1 = input.uv1;
    return v;
}

[shader("vertex")]
ForwardVertexOut forwardInstancedVertex(ForwardInstancedVertexIn input, uint instanceIndex : SV_VulkanInstanceID)
{
    return forwardVertexOut(forwardInstanced(forwardVertexOf(input),
        float4x4(input.instance0, input.instance1, input.instance2, input.instance3), instanceIndex));
}

[shader("vertex")]
ForwardVertexOut forwardInstancedColorVertex(ForwardInstancedColorVertexIn input,
    uint instanceIndex : SV_VulkanInstanceID)
{
    ForwardVertexIn v;
    v.position = input.position;
    v.normal = input.normal;
    v.uv0 = input.uv0;
    v.tangent = input.tangent;
    v.uv1 = input.uv1;
    ForwardVarying o = forwardInstanced(v, float4x4(input.instance0, input.instance1, input.instance2, input.instance3),
        instanceIndex);
    o.instanceColor = input.instanceColor;
    return forwardVertexOut(o);
}
