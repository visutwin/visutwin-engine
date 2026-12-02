// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 14.07.2026
//
// Port of upstream shaders/shader-toon: a ShaderMaterial with a toon shader (N.L quantised into
// 6 bands) on every mesh instance of the statue.
//
#include <memory>
#include <string>
#include <vector>

#include "exampleApp.h"
#include "framework/assets/asset.h"
#include "scene/constants.h"
#include "scene/materials/shaderMaterial.h"

using namespace visutwin::canvas;

// Declares the vertex inputs and per-draw buffers the forward pass binds (SceneData @1,
// ModelData @2), with its own block at @3 in place of MaterialData.
static const char* kToonShaderSource = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct VertexData {
    float3 position [[attribute(0)]];
    float3 normal   [[attribute(1)]];
    float2 uv0      [[attribute(2)]];
    float4 tangent  [[attribute(3)]];
    float2 uv1      [[attribute(4)]];
};

struct SceneData { float4x4 projViewMatrix; };

struct ModelData {
    float4x4 modelMatrix;
    float4x4 normalMatrix;
};

// Replaces MaterialData at buffer(3), carrying the uLightPos parameter.
struct ToonData { float4 lightPos; };

struct Varyings {
    float4 position [[position]];
    float  vertOutTexCoord;
    float2 texCoord;
};

vertex Varyings vertexShader(VertexData v [[stage_in]],
                             constant SceneData &scene [[buffer(1)]],
                             constant ModelData &model [[buffer(2)]],
                             constant ToonData  &toon  [[buffer(3)]])
{
    Varyings out;
    float4 world = model.modelMatrix * float4(v.position, 1.0);
    float3 worldNormal = normalize((model.normalMatrix * float4(v.normal, 0.0)).xyz);

    // Vector to the light source.
    float3 lightDir = normalize(toon.lightPos.xyz - world.xyz);

    // Dot product gives us diffuse intensity, used as the 1D colour ramp
    // coordinate in the fragment shader.
    out.vertOutTexCoord = max(0.0, dot(worldNormal, lightDir));
    out.texCoord = v.uv0;

    float4 clip = scene.projViewMatrix * world;
    clip.z = 0.5 * (clip.z + clip.w);   // GL [-1,1] -> Metal [0,1]
    out.position = clip;
    return out;
}

// The exact sRGB encode.
float3 linearToSrgb(float3 c)
{
    c = max(c, float3(0.0));
    return select(1.055 * pow(c, float3(1.0 / 2.4)) - 0.055, c * 12.92, c <= float3(0.0031308));
}

fragment float4 fragmentShader(Varyings in [[stage_in]])
{
    float v = in.vertOutTexCoord;
    v = float(int(v * 6.0)) / 6.0;
    float3 linearColor = float3(0.218, 0.190, 0.156) * v;
    // gammaCorrectOutput: nothing else in the pipeline encodes a custom shader's output.
    return float4(linearToSrgb(linearColor), 1.0);
}
)MSL";

// The same toon shader in GLSL, for Vulkan. Backend-forced differences: transforms come in the
// 128-byte push constant (no normal matrix, so mat3(model), exact only under uniform scale); the
// custom block is set 0 / binding 0; and the clip.z remap is MANDATORY, or the shader wins depth
// tests against every standard material.
static const char* kToonShaderSourceGlsl = R"GLSL(
#version 450

layout(push_constant) uniform PushConstants {
    mat4 viewProjection;
    mat4 model;
} pc;

layout(set = 0, binding = 0) uniform ToonData {
    vec4 uLightPos;
} toon;

#ifdef VT_VERTEX_SHADER
layout(location = 0) in vec3 vertexPosition;
layout(location = 1) in vec3 vertexNormal;
layout(location = 0) out float vertOutTexCoord;
void main() {
    vec4 world = pc.model * vec4(vertexPosition, 1.0);
    vec3 worldNormal = normalize(mat3(pc.model) * vertexNormal);
    vec3 lightDir = normalize(toon.uLightPos.xyz - world.xyz);
    vertOutTexCoord = max(0.0, dot(worldNormal, lightDir));
    vec4 clip = pc.viewProjection * world;
    clip.z = 0.5 * (clip.z + clip.w);   // GL [-1,1] -> Vulkan [0,1], as the engine's vertex stages do
    gl_Position = clip;
}
#endif

#ifdef VT_FRAGMENT_SHADER
layout(location = 0) in float vertOutTexCoord;
layout(location = 0) out vec4 fragColor;
// The exact sRGB encode.
vec3 linearToSrgb(vec3 c) {
    c = max(c, vec3(0.0));
    return mix(1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, c * 12.92, lessThanEqual(c, vec3(0.0031308)));
}
void main() {
    float v = vertOutTexCoord;
    v = float(int(v * 6.0)) / 6.0;
    vec3 linearColor = vec3(0.218, 0.190, 0.156) * v;
    fragColor = vec4(linearToSrgb(linearColor), 1.0);
}
#endif
)GLSL";

// A ShaderMaterial with one custom uniform: customUniformData() supplies the whole block in place
// of MaterialData, as there is no named-parameter path for user shaders.
class ToonMaterial final : public ShaderMaterial
{
public:
    using ShaderMaterial::ShaderMaterial;

    void setLightPosition(const Vector3& position)
    {
        _data.lightPos[0] = position.getX();
        _data.lightPos[1] = position.getY();
        _data.lightPos[2] = position.getZ();
        _data.lightPos[3] = 1.0f;
    }

    const void* customUniformData(size_t& outSize) const override
    {
        outSize = sizeof(_data);
        return &_data;
    }

private:
    struct alignas(16) ToonData
    {
        float lightPos[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    } _data;
};

class CustomShaderExample final: public ExampleApp
{
public:
    CustomShaderExample(): ExampleApp({}) {}

protected:
    bool create() override
    {
        scene()->setAmbientLight(0.2f, 0.2f, 0.2f);

        // Camera. Translated without rotating, so it looks straight down -Z.
        const Vector3 cameraPosition(0.0f, 7.0f, 24.0f);
        auto* camera = createCamera(cameraPosition);
        if (auto* cameraComponent = camera->findComponent<CameraComponent>()) {
            cameraComponent->camera()->setClearColor(Color(0.4f, 0.45f, 0.5f, 1.0f));
        }

        // Only supplies the light position the toon shader lights with.
        const Vector3 lightPosition(0.0f, 1.0f, 0.0f);
        auto* light = new Entity();
        light->setEngine(engine());
        if (auto* lc = static_cast<LightComponent*>(light->addComponent<LightComponent>())) {
            lc->setType(LightType::LIGHTTYPE_OMNI);
            lc->setColor(Color(1.0f, 1.0f, 1.0f));
            lc->setRange(10.0f);
        }
        light->setLocalPosition(lightPosition);
        root()->addChild(light);

        // Custom toon material — bypasses the PBR pipeline entirely.
        _toonMaterial = std::make_shared<ToonMaterial>(
            device(), "toon", "vertexShader", "fragmentShader",
            ShaderSourceSet{.msl = kToonShaderSource, .glsl = kToonShaderSourceGlsl});

        // DEVIATION: upstream compares a world-space normal with a light direction from a
        // view-space position; with its unrotated camera that is a world-space light at
        // lightPosition + cameraPosition, which is what this port passes.
        _toonMaterial->setLightPosition(lightPosition + cameraPosition);

        _statueAsset = std::make_unique<Asset>(
            "statue", AssetType::CONTAINER, assetPath("models/statue.glb"));
        ContainerResource* statueContainer = _statueAsset->resourceAs<ContainerResource>();
        if (!statueContainer) {
            spdlog::error("Failed to load models/statue.glb");
            return false;
        }
        _statue = statueContainer->instantiateRenderEntity();
        root()->addChild(_statue);

        // Set the new material on every mesh in the model.
        int meshInstanceCount = 0;
        for (auto* render : _statue->findComponents<RenderComponent>()) {
            for (auto* meshInstance : render->meshInstances()) {
                meshInstance->setMaterial(_toonMaterial.get());
                ++meshInstanceCount;
            }
        }

        spdlog::info("*** Custom Shader (Toon) Example ***");
        spdlog::info("ShaderMaterial toon shader applied to {} mesh instances. Esc quits.",
                     meshInstanceCount);

        return true;
    }

    void update(const float dt) override
    {
        // Rotate the statue.
        _angle += 60.0f * dt;
        _statue->setLocalEulerAngles(0.0f, _angle, 0.0f);
    }

    void destroy() override
    {
        spdlog::info("*** Custom Shader (Toon) Example Finished ***");
    }

private:
    std::unique_ptr<Asset> _statueAsset;
    std::shared_ptr<ToonMaterial> _toonMaterial;
    Entity* _statue = nullptr;
    float _angle = 0.0f;
};

VISUTWIN_EXAMPLE_MAIN(CustomShaderExample)
