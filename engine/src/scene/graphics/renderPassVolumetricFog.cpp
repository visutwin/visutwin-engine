// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.07.2026
//
#include "renderPassVolumetricFog.h"

#include "framework/components/componentRegistry.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>

#include "scene/graphics/colorTarget.h"
#include "scene/shader-lib/slangShaders.h"
#include "core/math/color.h"
#include "framework/components/light/lightComponent.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/lightRadiance.h"
#include "scene/camera.h"
#include "scene/graphNode.h"
#include "scene/light.h"
#include "scene/renderer/shadowMap.h"
#include "scene/scene.h"
#include "scene/graphics/volumetricFogShaders.h"
#include "scene/graphics/quadRender.h"
#include "scene/lighting/lightTextureAtlas.h"
#include "scene/renderer/forwardRenderer.h"
#include "scene/renderer/lightCamera.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/shader.h"
#include "platform/graphics/texture.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    namespace
    {
        struct VolumetricFogPassParams
        {
            Texture* depthTexture = nullptr;

            // Camera basis for a world-space ray per pixel.
            Matrix4 invView = Matrix4::identity();
            float cameraPosition[3] = {0.0f, 0.0f, 0.0f};
            float cameraForward[3] = {0.0f, 0.0f, -1.0f};
            // tan(fovY/2) * aspect and tan(fovY/2): NDC to the near plane.
            float projScaleX = 1.0f;
            float projScaleY = 1.0f;

            float cameraNear = 0.1f;
            float cameraFar = 1000.0f;

            float tint[3] = {1.0f, 1.0f, 1.0f};
            float lightColor[3] = {0.0f, 0.0f, 0.0f};    // already scaled by intensity and exposure
            float lightDirection[3] = {0.0f, 1.0f, 0.0f};  // world direction TOWARDS the light
            float ambient[3] = {0.0f, 0.0f, 0.0f};

            float density = 0.01f;
            float heightBase = 0.0f;
            float heightFalloff = 0.05f;
            float maxDistance = 300.0f;

            float anisotropy = 0.6f;
            float stepCount = 24.0f;
            float noiseOffset = 0.0f;      // cycles per frame so TAA can converge the dither
            float shadowIntensity = 1.0f;
            float extinction = 1.0f;

            // Directional shadow cascades; a null shadowTexture marches unshadowed.
            Texture* shadowTexture = nullptr;
            std::array<Matrix4, 4> shadowMatrixPalette = {};
            float shadowCascadeDistances[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            float shadowCascadeCount = 1.0f;
            float shadowBias = 0.0f;
            float shadowDistance = 0.0f;
            // EVSM moments (a VSM light), tested with the forward pass's Chebyshev bound and this bias.
            bool vsmShadows = false;
            float vsmBias = 0.0f;
        };

        // Depth-aware upsample blended as `scene * transmittance + inscatter`.
        struct VolumetricFogCombineParams
        {
            Texture* depthTexture = nullptr;
            Texture* fogTexture = nullptr;
            float fogTextureWidth = 1.0f;
            float fogTextureHeight = 1.0f;
            float cameraNear = 0.1f;
            float cameraFar = 1000.0f;
        };

        // The first enabled, shadow-casting directional light.
        LightComponent* findDirectionalLight(ComponentRegistry* registry)
        {
            for (auto* component : instancesOf<LightComponent>(registry)) {
                if (!component || !component->active() || !component->entity()) {
                    continue;
                }
                if (component->type() == LightType::LIGHTTYPE_DIRECTIONAL) {
                    return component;
                }
            }
            return nullptr;
        }
    }

    RenderPassVolumetricFog::RenderPassVolumetricFog(const std::shared_ptr<GraphicsDevice>& device,
        Texture* sourceTexture, CameraComponent* cameraComponent)
        : RenderPassShaderQuad(device), _sourceTexture(sourceTexture), _cameraComponent(cameraComponent)
    {
        // rgb in-scattered light (HDR), a transmittance; linear so the combine can sample between texels.
        auto [texture, target] = createColorTarget(device.get(), "VolumetricFogTexture",
            PixelFormat::PIXELFORMAT_RGBA16F, 1, 1, "VolumetricFogTarget");
        _fogTexture = std::move(texture);
        _fogRenderTarget = std::move(target);

        setScale(_scale);

        // The march writes every pixel: the clear matters only before the first draw.
        const Color clearBlack(0.0f, 0.0f, 0.0f, 1.0f);
        setClearColor(&clearBlack);
    }

    RenderPassVolumetricFog::~RenderPassVolumetricFog() = default;

    void RenderPassVolumetricFog::setSettings(const VolumetricFogSettings& settings)
    {
        _settings = settings;
        if (_scale != settings.scale) {
            setScale(settings.scale);
        }
    }

    void RenderPassVolumetricFog::setScale(const float value)
    {
        _scale = std::clamp(value, 0.05f, 1.0f);
        auto options = std::make_shared<RenderPassOptions>();
        options->resizeSource = std::shared_ptr<Texture>(_sourceTexture, [](Texture*) {});
        options->scaleX = _scale;
        options->scaleY = _scale;
        setOptions(options);
        init(_fogRenderTarget, options);
    }

    void RenderPassVolumetricFog::execute()
    {
        const auto gd = device();
        if (!gd || !_cameraComponent || !_cameraComponent->camera()) {
            return;
        }

        Texture* depthTexture = gd->sceneDepthMap();
        // A precompile binds nothing, so it builds the pipeline without the map.
        if (!depthTexture && !gd->precompilePass()) {
            return;
        }

        auto* camera = _cameraComponent->camera();
        auto* cameraNode = camera->node();
        if (!cameraNode) {
            return;
        }

        VolumetricFogPassParams params;
        params.depthTexture = depthTexture;

        // The camera's world transform is the inverse view.
        const Matrix4 cameraWorld = cameraNode->worldTransform();
        params.invView = cameraWorld;

        const Vector3 cameraPosition(cameraWorld.getColumn(3));
        cameraPosition.store(params.cameraPosition);

        Vector3 forward = Vector3(cameraWorld.getColumn(2)) * -1.0f;
        if (forward.lengthSquared() > 1e-8f) {
            forward = forward.normalized();
        } else {
            forward = Vector3(0.0f, 0.0f, -1.0f);
        }
        forward.store(params.cameraForward);

        // NDC to near-plane scale.
        const float fovRad = camera->fov() * (std::numbers::pi_v<float> / 180.0f);
        const float aspect = camera->aspectRatio();
        if (camera->horizontalFov()) {
            params.projScaleX = std::tan(fovRad * 0.5f);
            params.projScaleY = params.projScaleX / std::max(aspect, 1e-4f);
        } else {
            params.projScaleY = std::tan(fovRad * 0.5f);
            params.projScaleX = params.projScaleY * aspect;
        }

        params.cameraNear = camera->nearClip();
        params.cameraFar = camera->farClip();

        params.density = std::max(_settings.density, 0.0f);
        params.heightBase = _settings.heightBase;
        params.heightFalloff = std::max(_settings.heightFalloff, 0.0f);
        params.maxDistance = std::max(_settings.maxDistance, 1e-3f);
        params.anisotropy = std::clamp(_settings.anisotropy, -0.95f, 0.95f);
        params.stepCount = static_cast<float>(std::max(_settings.steps, 1));
        params.shadowIntensity = std::clamp(_settings.shadowIntensity, 0.0f, 1.0f);
        params.extinction = std::max(_settings.extinction, 0.0f);

        for (int i = 0; i < 3; ++i) {
            params.tint[i] = _settings.tint[i];
        }

        // Scaled by the scene exposure, as the forward pass scales its lights.
        const float exposure = _scene ? _scene->exposureFor(_cameraComponent ? _cameraComponent->camera() : nullptr) : 1.0f;

        auto* lightComponent = findDirectionalLight(_scene ? _scene->componentRegistry() : nullptr);
        if (lightComponent) {
            // The light's linear colour / intensity split (lightRadiance); the authored colour is gamma.
            const LightRadiance radiance = lightRadiance(lightComponent->color(),
                lightComponent->renderIntensity(_scene && _scene->physicalUnits()));
            const float scale = _settings.intensity * radiance.intensity * exposure;
            params.lightColor[0] = radiance.linearColor[0] * scale;
            params.lightColor[1] = radiance.linearColor[1] * scale;
            params.lightColor[2] = radiance.linearColor[2] * scale;

            // The phase function wants the direction towards the light (the forward pass's L = -lightDir).
            Vector3 towardsLight = lightComponent->direction() * -1.0f;
            if (towardsLight.lengthSquared() > 1e-8f) {
                towardsLight = towardsLight.normalized();
            } else {
                towardsLight = Vector3(0.0f, 1.0f, 0.0f);
            }
            towardsLight.store(params.lightDirection);

            // Only when the light rendered a shadow map this frame.
            Light* sceneLight = lightComponent->light();
            if (_settings.shadowIntensity > 0.0f && sceneLight && sceneLight->shadowMap() &&
                lightComponent->castShadows()) {
                params.shadowTexture = sceneLight->shadowMap()->shadowTexture();

                // The fit this camera samples (its own for a realtime shadow). Each palette matrix already
                // includes the atlas viewport remap and the [0,1] depth mapping.
                Camera* fogCamera = _cameraComponent ? _cameraComponent->camera() : nullptr;
                const auto& palette = sceneLight->shadowMatrixPalette(fogCamera);
                for (int cascade = 0; cascade < 4; ++cascade) {
                    // 16 column-major floats per cascade: Matrix4's own layout.
                    params.shadowMatrixPalette[cascade] = Matrix4::load(&palette[cascade * 16]);
                }
                const auto& distances = sceneLight->shadowCascadeDistances(fogCamera);
                for (int i = 0; i < 4; ++i) {
                    params.shadowCascadeDistances[i] = distances[i];
                }
                params.shadowCascadeCount = static_cast<float>(std::max(sceneLight->shadowCascadeCount(), 1));
                // Not shadowBias() (the world-space normal bias): the depth compare uses the forward PCF
                // path's constant, which the fog must match or every sample tests lit.
                params.shadowBias = 0.0001f;
                // Shadow bounds cover any distance (their split distances are 1e30 too).
                params.shadowDistance = sceneLight->shadowBounds() ? 1e30f : sceneLight->shadowDistance();
                // The forward pass's directional VSM bias: over the first cascade's fitted range.
                if (sceneLight->shadowType() == SHADOW_VSM_16F) {
                    params.vsmShadows = true;
                    const LightRenderData* renderData =
                        sceneLight->getRenderData(sceneLight->directionalFitCamera(fogCamera), 0);
                    const float farClip = renderData && renderData->shadowCamera ? renderData->shadowCamera->farClip() : 0.0f;
                    params.vsmBias = sceneLight->vsmBias() / (std::max(farClip, 1e-4f) / 7.0f);
                }
            }
        }

        for (int i = 0; i < 3; ++i) {
            params.ambient[i] = _settings.ambientColor[i] * _settings.ambientIntensity * exposure;
        }

        // Cycle the dither so TAA resolves it to smooth fog.
        params.noiseOffset = static_cast<float>(_frameIndex % 8) * (1.0f / 8.0f);
        ++_frameIndex;

        volumetric_fog::FogUniforms uniforms{};
        params.invView.store(uniforms.invView);
        for (int i = 0; i < 4; ++i) {
            params.shadowMatrixPalette[i].store(uniforms.shadowMatrixPalette[i]);
        }
        for (int i = 0; i < 3; ++i) {
            uniforms.cameraPosition[i] = params.cameraPosition[i];
            uniforms.cameraForward[i] = params.cameraForward[i];
            uniforms.tint[i] = params.tint[i];
            uniforms.lightColor[i] = params.lightColor[i];
            uniforms.lightDirection[i] = params.lightDirection[i];
            uniforms.ambient[i] = params.ambient[i];
        }
        uniforms.lightDirection[3] = params.vsmBias;
        uniforms.projScale[0] = params.projScaleX;
        uniforms.projScale[1] = params.projScaleY;
        uniforms.fogParams[0] = params.density;
        uniforms.fogParams[1] = params.heightBase;
        uniforms.fogParams[2] = params.heightFalloff;
        uniforms.fogParams[3] = params.maxDistance;
        uniforms.scatterParams[0] = params.anisotropy;
        uniforms.scatterParams[1] = params.stepCount;
        uniforms.scatterParams[2] = params.noiseOffset;
        uniforms.scatterParams[3] = params.shadowIntensity;
        for (int i = 0; i < 4; ++i) {
            uniforms.shadowCascadeDistances[i] = params.shadowCascadeDistances[i];
        }
        uniforms.shadowParams[0] = params.shadowCascadeCount;
        uniforms.shadowParams[1] = params.shadowBias;
        uniforms.shadowParams[2] = params.shadowTexture ? 1.0f : 0.0f;
        uniforms.shadowParams[3] = params.shadowDistance;
        uniforms.cameraParams[0] = params.cameraNear;
        uniforms.cameraParams[1] = params.cameraFar;
        uniforms.cameraParams[2] = params.extinction;
        uniforms.cameraParams[3] = params.shadowTexture ? static_cast<float>(params.shadowTexture->width()) : 1.0f;

        // Follows the light's shadow type, which may change at run time.
        const bool vsmVariant = params.shadowTexture && params.vsmShadows;
        if (!shader() || vsmVariant != _marchVsmVariant) {
            setShader(getOrCreateSlangShader(gd.get(), "fog-march", vsmVariant ? "vsm" : "depth"));
            _marchVsmVariant = vsmVariant;
        }
        if (!shader()) {
            return;
        }
        // The shadow slot always carries a resource (unbound is invalid on both backends): the depth,
        // the same 2D depth format.
        setQuadTextureBinding(0, depthTexture);
        setQuadTextureBinding(1, params.shadowTexture ? params.shadowTexture : depthTexture);
        setQuadUniforms(uniforms);
        RenderPassShaderQuad::execute();

        if (_settings.localOmniLights || _settings.localSpotLights) {
            renderLocalLights(depthTexture, cameraWorld, params.projScaleX, params.projScaleY, exposure,
                params.noiseOffset);
        }
    }

    void RenderPassVolumetricFog::renderLocalLights(Texture* depthTexture, const Matrix4& cameraWorld,
        const float projScaleX, const float projScaleY, const float exposure, const float noiseOffset)
    {
        // Local lights come from the clustered lighting's atlases; without it they are ignored.
        const auto gd = device();
        Engine* engine = _cameraComponent->entity() ? _cameraComponent->entity()->engine() : nullptr;
        if (!_scene || !_scene->clusteredLightingEnabled() || !engine || !engine->renderer()) {
            return;
        }
        LightTextureAtlas* atlas = engine->renderer()->lightTextureAtlas();
        Texture* shadowAtlas = atlas ? atlas->shadowAtlasTexture() : nullptr;
        Texture* cookieAtlas = atlas ? atlas->cookieAtlasTexture() : nullptr;

        if (!_localShader) {
            _localShader = getOrCreateSlangShader(gd.get(), "fog-local");
            if (!_localShader) {
                return;
            }
            _localQuad = std::make_shared<QuadRender>(_localShader);
        }

        // Additive in-scattering, keeping the march's transmittance (ONE/ONE colour, ZERO/ONE alpha).
        static const auto additive = [] {
            auto blend = std::make_shared<BlendState>();
            blend->setEnabled(true);
            blend->setColorOp(BLENDEQUATION_ADD);
            blend->setColorSrcFactor(BLENDMODE_ONE);
            blend->setColorDstFactor(BLENDMODE_ONE);
            blend->setAlphaOp(BLENDEQUATION_ADD);
            blend->setAlphaSrcFactor(BLENDMODE_ZERO);
            blend->setAlphaDstFactor(BLENDMODE_ONE);
            return blend;
        }();
        gd->setBlendState(additive);

        auto* camera = _cameraComponent->camera();
        const Matrix4 view = cameraWorld.inverse();
        const Matrix4& projection = camera->projectionMatrix();
        const float width = static_cast<float>(_fogTexture->width());
        const float height = static_cast<float>(_fogTexture->height());
        const Vector4 fullViewport(0.0f, 0.0f, width, height);
        const bool physicalUnits = _scene->physicalUnits();
        const bool shadowsEnabled = _scene->lighting().shadowsEnabled && shadowAtlas;
        const bool cookiesEnabled = _scene->lighting().cookiesEnabled && cookieAtlas;

        volumetric_fog::FogLocalUniforms u{};
        cameraWorld.store(u.invView);
        Vector3(cameraWorld.getColumn(3)).store(u.cameraPosition);
        (Vector3(cameraWorld.getColumn(2)) * -1.0f).normalized().store(u.cameraForward);
        u.projScale[0] = projScaleX;
        u.projScale[1] = projScaleY;
        u.projScale[2] = camera->nearClip();
        u.projScale[3] = camera->farClip();
        for (int i = 0; i < 3; ++i) {
            u.tint[i] = _settings.tint[i];
        }
        u.fogParams[0] = std::max(_settings.density, 0.0f);
        u.fogParams[1] = _settings.heightBase;
        u.fogParams[2] = std::max(_settings.heightFalloff, 0.0f);
        u.fogParams[3] = std::max(_settings.maxDistance, 1e-3f);
        u.marchParams[0] = std::clamp(_settings.anisotropy, 0.0f, 0.95f);
        u.marchParams[1] = static_cast<float>(std::clamp(_settings.localSteps, 2, 64));
        u.marchParams[2] = noiseOffset;
        u.marchParams[3] = std::max(_settings.extinction, 0.0f);

        for (auto* component : instancesOf<LightComponent>(_scene ? _scene->componentRegistry() : nullptr)) {
            if (!component || !component->active() || component->volumetricScattering() <= 0.0f) {
                continue;
            }
            const bool isSpot = component->type() == LightType::LIGHTTYPE_SPOT;
            const bool isOmni = component->type() == LightType::LIGHTTYPE_OMNI;
            if (!(isSpot ? _settings.localSpotLights : isOmni && _settings.localOmniLights)) {
                continue;
            }
            // A precompile builds the one pipeline every light draws with, from the first light taking part.
            if (gd->precompilePass()) {
                _localQuad->setUniforms(u);
                _localQuad->render(&fullViewport, nullptr);
                return;
            }
            Light* light = component->light();
            if (!light || !light->visibleThisFrame()) {
                continue;
            }

            // Screen bounds: the view-space box of the light's bounding sphere, projected; a volume crossing
            // the near plane takes the whole screen.
            const BoundingSphere sphere = light->boundingSphere();
            const Vector3 centreView = view.transformPoint(sphere.center());
            const float radius = sphere.radius();
            float minX = -1.0f, minY = -1.0f, maxX = 1.0f, maxY = 1.0f;
            if (-centreView.getZ() - radius > camera->nearClip()) {
                minX = minY = std::numeric_limits<float>::infinity();
                maxX = maxY = -std::numeric_limits<float>::infinity();
                for (int i = 0; i < 8; ++i) {
                    const Vector4 corner(centreView.getX() + ((i & 1) ? radius : -radius),
                        centreView.getY() + ((i & 2) ? radius : -radius),
                        centreView.getZ() + ((i & 4) ? radius : -radius), 1.0f);
                    const Vector4 projected = projection * corner;
                    const float x = projected.getX() / projected.getW();
                    const float y = projected.getY() / projected.getW();
                    minX = std::min(minX, x);
                    minY = std::min(minY, y);
                    maxX = std::max(maxX, x);
                    maxY = std::max(maxY, y);
                }
                minX = std::max(minX, -1.0f);
                minY = std::max(minY, -1.0f);
                maxX = std::min(maxX, 1.0f);
                maxY = std::min(maxY, 1.0f);
                if (!(minX < maxX && minY < maxY)) {
                    continue;
                }
            }
            // NDC (+y up) to a pixel scissor in the top-down target.
            const float x0 = std::floor((minX * 0.5f + 0.5f) * width);
            const float x1 = std::ceil((maxX * 0.5f + 0.5f) * width);
            const float y0 = std::floor((0.5f - maxY * 0.5f) * height);
            const float y1 = std::ceil((0.5f - minY * 0.5f) * height);
            const Vector4 scissor(x0, y0, std::max(x1 - x0, 1.0f), std::max(y1 - y0, 1.0f));

            sphere.center().store(u.lightSphere);
            u.lightSphere[3] = radius;
            const Vector3 position = component->position();
            position.store(u.lightPosRange);
            u.lightPosRange[3] = std::max(component->range(), 1e-4f);

            // Linear colour at the surfaces' intensity (lightRadiance) and the scene exposure.
            const LightRadiance radiance = lightRadiance(component->color(), component->renderIntensity(physicalUnits));
            const float scale = _settings.localIntensity * exposure * component->volumetricScattering() *
                radiance.intensity;
            u.lightColor[0] = radiance.linearColor[0] * scale;
            u.lightColor[1] = radiance.linearColor[1] * scale;
            u.lightColor[2] = radiance.linearColor[2] * scale;

            const Vector3 axis = isSpot ? component->direction().normalized() : Vector3(0.0f);
            axis.store(u.lightDir);
            u.lightDir[3] = isSpot ? 1.0f : 0.0f;
            u.lightAtten[0] = component->falloffMode() == LightFalloff::LIGHTFALLOFF_LINEAR ? 1.0f : 0.0f;

            // Sampled only by a light given an atlas slot this frame, as the cluster loop does.
            const bool hasSlot = light->atlasViewportAllocated();
            const bool useShadow = shadowsEnabled && hasSlot && component->castShadows() &&
                light->shadowIntensity() > 0.0f;
            const bool useCookie = cookiesEnabled && hasSlot && light->cookie() &&
                light->cookie()->isCubemap() == isOmni && light->cookieIntensity() > 0.0f;
            const float outerCos = std::cos(std::max(component->outerConeAngle(), 0.0f) * DEG_TO_RAD);
            u.lightSpot[0] = std::max(std::cos(std::max(component->innerConeAngle(), 0.0f) * DEG_TO_RAD), outerCos);
            u.lightSpot[1] = outerCos;
            u.lightSpot[2] = useShadow ? light->shadowIntensity() : 0.0f;
            u.lightSpot[3] = useCookie ? light->cookieIntensity() : 0.0f;
            u.lightAtten[1] = static_cast<float>(light->cookieChannel());
            u.lightAtten[2] = shadowAtlas ? static_cast<float>(shadowAtlas->width()) : 1.0f;

            Matrix4 projectionMatrix = Matrix4::identity();
            if (isSpot && useShadow) {
                projectionMatrix = light->shadowViewProjection();
            } else if (isSpot && useCookie) {
                const LightRenderData* rd = light->getRenderData(nullptr, 0);
                projectionMatrix = LightCamera::evalSpotCookieMatrix(*light,
                    rd ? rd->shadowViewport : light->atlasViewport());
            }
            projectionMatrix.store(u.lightProjMatrix);
            const Vector4& viewport = light->atlasViewport();
            u.lightAtlas[0] = viewport.getX();
            u.lightAtlas[1] = viewport.getY();
            u.lightAtlas[2] = viewport.getZ();
            u.lightAtlas[3] = static_cast<float>(LightTextureAtlas::kShadowEdgePixels);
            u.omniDepth[0] = light->localShadowNearClip();
            u.omniDepth[1] = std::max(light->range(), 0.1f);
            u.omniDepth[2] = -light->shadowBias();

            _localQuad->setTexture(0, depthTexture);
            _localQuad->setTexture(1, shadowAtlas ? shadowAtlas : depthTexture);
            _localQuad->setTexture(2, cookieAtlas ? cookieAtlas : _fogTexture.get());
            _localQuad->setUniforms(u);
            _localQuad->render(&fullViewport, &scissor);
        }
    }

    // -----------------------------------------------------------------------------------------

    RenderPassVolumetricFogCombine::RenderPassVolumetricFogCombine(
        const std::shared_ptr<GraphicsDevice>& device, CameraComponent* cameraComponent,
        Texture* fogTexture)
        : RenderPassShaderQuad(device), _cameraComponent(cameraComponent), _fogTexture(fogTexture)
    {
        // Samples the scene depth that is also this target's attachment: bound read-only (AGENTS.md,
        // setDepthReadOnly), which the depth ops cannot express.
        setDepthReadOnly(true);
    }

    void RenderPassVolumetricFogCombine::execute()
    {
        const auto gd = device();
        if (!gd || !_fogTexture || !_cameraComponent || !_cameraComponent->camera()) {
            return;
        }

        Texture* depthTexture = gd->sceneDepthMap();
        // A precompile binds nothing, so it builds the pipeline without the map.
        if (!depthTexture && !gd->precompilePass()) {
            return;
        }

        const auto* camera = _cameraComponent->camera();

        VolumetricFogCombineParams params;
        params.depthTexture = depthTexture;
        params.fogTexture = _fogTexture;
        params.fogTextureWidth = static_cast<float>(std::max<uint32_t>(_fogTexture->width(), 1u));
        params.fogTextureHeight = static_cast<float>(std::max<uint32_t>(_fogTexture->height(), 1u));
        params.cameraNear = camera->nearClip();
        params.cameraFar = camera->farClip();

        volumetric_fog::FogCombineUniforms uniforms{};
        uniforms.textureSize[0] = params.fogTextureWidth;
        uniforms.textureSize[1] = params.fogTextureHeight;
        uniforms.textureSize[2] = 1.0f / params.fogTextureWidth;
        uniforms.textureSize[3] = 1.0f / params.fogTextureHeight;
        uniforms.cameraParams[0] = params.cameraNear;
        uniforms.cameraParams[1] = params.cameraFar;

        if (!shader()) {
            setShader(getOrCreateSlangShader(gd.get(), "fog-combine"));
            // scene * transmittance + inscatter
            auto blend = std::make_shared<BlendState>();
            blend->setEnabled(true);
            blend->setColorOp(BLENDEQUATION_ADD);
            blend->setColorSrcFactor(BLENDMODE_ONE);
            blend->setColorDstFactor(BLENDMODE_SRC_ALPHA);
            blend->setAlphaOp(BLENDEQUATION_ADD);
            blend->setAlphaSrcFactor(BLENDMODE_ZERO);
            blend->setAlphaDstFactor(BLENDMODE_ONE);
            setBlendState(blend);
        }
        if (!shader()) {
            return;
        }
        setQuadTextureBinding(0, depthTexture);
        setQuadTextureBinding(1, _fogTexture);
        setQuadUniforms(uniforms);
        RenderPassShaderQuad::execute();
    }
}
