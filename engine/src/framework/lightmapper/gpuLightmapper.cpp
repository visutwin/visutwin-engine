// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 16.08.2026
//
#include "gpuLightmapper.h"

#include "framework/components/componentRegistry.h"

#include <algorithm>
#include <optional>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>

#include "lightmapBounce.h"
#include "lightmapFilters.h"
#include "lightmapSeams.h"
#include "lightmapUnwrap.h"
#include "core/math/halfFloat.h"
#include "scene/shader-lib/slangShaders.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "framework/components/componentSystem.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/light/lightComponent.h"
#include "platform/graphics/blendState.h"
#include "platform/graphics/depthState.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/lightRadiance.h"
#include "platform/graphics/renderPass.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/shader.h"
#include "platform/graphics/texture.h"
#include "scene/camera.h"
#include "scene/composition/layerComposition.h"
#include "scene/constants.h"
#include "scene/graphNode.h"
#include "scene/graphics/quadRender.h"
#include "scene/layer.h"
#include "scene/materials/standardMaterial.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "scene/scene.h"

namespace visutwin::canvas
{
    namespace
    {
        constexpr float GOLDEN_ANGLE = 2.399963229728653f;

        void circlePointDeterministic(float& x, float& y, const int index, const int numPoints)
        {
            const float theta = static_cast<float>(index) * GOLDEN_ANGLE;
            const float r = std::sqrt(static_cast<float>(index) / static_cast<float>(std::max(numPoints, 1)));
            x = r * std::cos(theta);
            y = r * std::sin(theta);
        }

        int nextPowerOfTwo(int value)
        {
            int result = 1;
            while (result < value) {
                result <<= 1;
            }
            return result;
        }

        /// From the mesh's world bounds, capped at the device's texture limit `maxSize`.
        int lightmapSizeFor(MeshInstance* meshInstance, const GpuLightmapper::Options& options,
            const int maxSize)
        {
            if (options.lightmapSizeMultiplier <= 0.0f || !meshInstance) {
                return std::clamp(options.lightmapSize, 8, maxSize);
            }
            const BoundingBox aabb = meshInstance->aabb();
            const Vector3 half = aabb.halfExtents();
            const float totalArea = std::sqrt(
                half.getY() * half.getZ() + half.getX() * half.getZ() + half.getX() * half.getY());
            return std::clamp(nextPowerOfTwo(static_cast<int>(totalArea * options.lightmapSizeMultiplier)),
                8, std::clamp(options.lightmapMaxResolution, 8, maxSize));
        }

        // HDR: the bake stores LINEAR light, which the sun alone takes past 1, and the accumulating
        // passes need the headroom.
        std::shared_ptr<Texture> createLightmapTexture(GraphicsDevice* device, const int size,
            const char* name)
        {
            TextureOptions texOptions;
            texOptions.width = static_cast<uint32_t>(size);
            texOptions.height = static_cast<uint32_t>(size);
            texOptions.format = PixelFormat::PIXELFORMAT_RGBA16F;
            texOptions.mipmaps = false;
            texOptions.name = name;
            texOptions.profilerHint = TexHint::TEXHINT_LIGHTMAP;
            return std::make_shared<Texture>(device, texOptions);
        }

        std::shared_ptr<RenderTarget> createLightmapTarget(GraphicsDevice& device, Texture* texture,
            const bool depth)
        {
            RenderTargetOptions rtOptions;
            rtOptions.graphicsDevice = &device;
            rtOptions.colorBuffer = texture;
            rtOptions.depth = depth;
            rtOptions.samples = 1;
            rtOptions.name = "gpuLightmapTarget";
            return device.createRenderTarget(rtOptions);
        }

        // A quad pass over one lightmap-sized target, outside the frame graph; the non-owning device
        // lives for one draw in an offline scope.
        struct LightmapFilterPass final : RenderPass
        {
            LightmapFilterPass(GraphicsDevice* device, const char* name)
                : RenderPass(std::shared_ptr<GraphicsDevice>(device, [](GraphicsDevice*) {}))
            {
                _name = name;
            }
        };

        enum class FilterKind { Dilate, Denoise, AmbientOcclusion, Copy };

        std::shared_ptr<Shader> filterShader(GraphicsDevice* device, const FilterKind kind)
        {
            // One variant of programs/lightmap-filter.slang per pass.
            const char* variant = "copy";
            switch (kind) {
            case FilterKind::Dilate:
                variant = "dilate";
                break;
            case FilterKind::Denoise:
                variant = "denoise";
                break;
            case FilterKind::AmbientOcclusion:
                variant = "ambient-ao";
                break;
            case FilterKind::Copy:
                break;
            }
            return getOrCreateSlangShader(device, "lightmap-filter", variant);
        }

        /// One full-target quad. Outside the frame graph, so it sets every state the pipeline reads.
        void drawFilter(GraphicsDevice* device, const std::shared_ptr<Shader>& shader,
            const std::shared_ptr<RenderTarget>& target, std::initializer_list<Texture*> sources,
            const lightmap_filters::LightmapFilterUniforms& uniforms, const char* name)
        {
            if (!shader || !target) {
                return;
            }
            QuadRender quad(shader);
            size_t slot = 0;
            for (auto* source : sources) {
                quad.setTexture(slot++, source);
            }
            quad.setUniforms(uniforms);

            LightmapFilterPass pass(device, name);
            pass.init(target);
            device->startRenderPass(&pass);
            device->setBlendState(BlendState::noBlend());
            device->setDepthState(DepthState::noDepth());
            device->setCullMode(CullMode::CULLFACE_NONE);
            device->setStencilState();
            quad.render();
            device->endRenderPass(&pass);
        }
    }


    GpuLightmapper::GpuLightmapper(Engine* engine) : _engine(engine)
    {
    }

    GpuLightmapper::~GpuLightmapper()
    {
        destroyBakeNodes();
    }

    void GpuLightmapper::bake(const std::vector<MeshInstance*>& targets, const Options& options)
    {
        if (!_engine || targets.empty()) {
            return;
        }
        destroyBakeNodes();

        _options = options;
        _options.ambientBakeNumSamples = std::clamp(_options.ambientBakeNumSamples, 1, 255);
        _options.ambientBakeSpherePart = std::clamp(_options.ambientBakeSpherePart, 0.001f, 1.0f);
        _options.lightmapFilterRange = std::max(_options.lightmapFilterRange, 0.001f);
        _targets = targets;
        _lightmaps.clear();
        _originalMasks.clear();

        for (size_t i = 0; i < _targets.size(); ++i) {
            prepareTarget(i);
        }
        widenLightsForBake();
        prepareDirectionalSamples();
        if (_options.ambientBake) {
            setupAmbientLight();
        }

        // The ambient bakes first, from black, so its occlusion curve shapes the ambient alone.
        startPhase(_options.ambientBake ? Phase::AmbientLight : Phase::Direct, 0);

        _pending = true;
        spdlog::info("GpuLightmapper: baking {} mesh(es) in UV space", _targets.size());
    }

    void GpuLightmapper::prepareTarget(const size_t index)
    {
        auto* meshInstance = _targets[index];
        if (!meshInstance || !meshInstance->mesh()) {
            _lightmaps.push_back(nullptr);   // keeps lightmaps() aligned with the targets
            return;
        }

        const auto& device = _engine->graphicsDevice();
        const int size = lightmapSizeFor(meshInstance, _options, device->maxTextureSize());
        auto texture = createLightmapTexture(device.get(), size, "gpuLightmap");
        auto renderTarget = createLightmapTarget(*device, texture.get(), true);

        // Visibility accumulates apart from the lightmap, so the curve applies to it alone.
        if (_options.ambientBake) {
            auto occlusion = createLightmapTexture(device.get(), size, "gpuLightmapOcclusion");
            _occlusionRT.push_back(createLightmapTarget(*device, occlusion.get(), true));
            _occlusionTextures.push_back(std::move(occlusion));
        }

        // One mesh per private layer, so its unwrap owns the whole target.
        auto layer = std::make_shared<Layer>("LightmapBake" + std::to_string(index),
            _options.baseLayerId + static_cast<int>(index));
        layer->addMeshInstances({meshInstance});
        _engine->scene()->layers()->pushOpaque(layer);

        // The mesh is lit through MASK_AFFECT_LIGHTMAPPED during the bake (widenLightsForBake) and
        // keeps it after, so the bake lights do not light it twice. The original is kept for a failed bake.
        _originalMasks.push_back(meshInstance->mask());
        meshInstance->setMask(MASK_AFFECT_LIGHTMAPPED);

        _cameras.emplace_back(createBakeCamera(*layer, renderTarget));
        _lightmaps.push_back(std::move(texture));
        _targetsRT.push_back(std::move(renderTarget));
        _layers.push_back(std::move(layer));
    }

    Entity* GpuLightmapper::createBakeCamera(const Layer& layer, const std::shared_ptr<RenderTarget>& renderTarget)
    {
        auto* cameraEntity = new Entity();
        cameraEntity->setName("LightmapBakeCamera");
        cameraEntity->setEngine(_engine);
        _engine->root()->addChild(cameraEntity);

        auto* cameraComponent = static_cast<CameraComponent*>(
            cameraEntity->addComponent<CameraComponent>());
        cameraComponent->setLayers({layer.id()});

        Camera* camera = cameraComponent->camera();
        camera->setRenderTarget(renderTarget);
        camera->setLightmapBakePass(true);
        camera->setDeferUnreadyDraws(false);
        // Alpha 0 marks a texel the unwrap never covers (lightmap-filter.slang).
        camera->setClearColor(Color(0.0f, 0.0f, 0.0f, 0.0f));
        // The UV-space vertex stage ignores this transform; it only gives the directional shadows a
        // sensible frustum to fit.
        camera->setFarClip(std::max(_options.bakeCameraDistance * 4.0f, 100.0f));
        cameraEntity->setLocalPosition(
            _options.bakeCameraTarget + Vector3(1.0f, 1.0f, 1.0f).normalized() *
                _options.bakeCameraDistance);
        cameraEntity->lookAt(_options.bakeCameraTarget);
        return cameraEntity;
    }

    std::vector<int> GpuLightmapper::bakeLayerIds() const
    {
        std::vector<int> layerIds;
        layerIds.reserve(_layers.size());
        for (const auto& layer : _layers) {
            if (layer) {
                layerIds.push_back(layer->id());
            }
        }
        return layerIds;
    }

    void GpuLightmapper::widenLightsForBake()
    {
        // Lights are filtered per layer, so each must reach the private layers; restored afterwards.
        const std::vector<int> bakeLayers = bakeLayerIds();
        // Every instance, inactive too: a light disabled during the bake still gets its list back.
        for (auto* lightComponent : instancesOf<LightComponent>(_engine ? &_engine->components() : nullptr)) {
            if (!lightComponent) {
                continue;
            }
            const bool bakes = (lightComponent->mask() & MASK_BAKE) != 0u;
            _lightLayerBackup.emplace_back(lightComponent, lightComponent->layers());
            _lightEnabledBackup.push_back({lightComponent, lightComponent->enabled(), bakes});
            std::vector<int> layerIds = lightComponent->layers();
            layerIds.insert(layerIds.end(), bakeLayers.begin(), bakeLayers.end());
            lightComponent->setLayers(layerIds);

            // Bake lights go on MASK_AFFECT_LIGHTMAPPED, the bake meshes' mask, so they reach them and
            // cast (Light::castShadows excludes MASK_BAKE alone). Restored afterwards.
            _lightMaskBackup.emplace_back(lightComponent, lightComponent->mask());
            // The bake fits its directional shadows to the bake cameras, not to bounds.
            if (lightComponent->shadowBounds()) {
                _lightShadowBoundsBackup.emplace_back(lightComponent, lightComponent->shadowBounds());
                lightComponent->setShadowBounds(std::nullopt);
            }
            if (bakes) {
                lightComponent->setMask(MASK_AFFECT_LIGHTMAPPED);
            }
        }
    }

    void GpuLightmapper::prepareDirectionalSamples()
    {
        // With soft shadows the directionals sit out the direct frame and bake as N copies.
        _directionalLights.clear();
        _dirSampleCount = 0;
        if (!(_options.directionalBakeNumSamples > 1 && _options.directionalBakeArea > 0.0f)) {
            return;
        }
        for (const auto& backup : _lightEnabledBackup) {
            auto* lightComponent = backup.light;
            if (!lightComponent || !backup.bakes || !lightComponent->active() ||
                lightComponent->type() != LightType::LIGHTTYPE_DIRECTIONAL) {
                continue;
            }
            auto* node = lightComponent->entity();
            _directionalLights.emplace_back(lightComponent,
                node ? node->localRotation() : Quaternion(),
                lightComponent->intensity(), lightComponent->luminance());
        }
        if (!_directionalLights.empty()) {
            _dirSampleCount = _options.directionalBakeNumSamples;
        }
    }

    void GpuLightmapper::setupAmbientLight()
    {
        // DEVIATION: the ambient bake light's shadow bias is 0.05, not 0.2, which as a polygon offset
        // here pushes small casters out of their own shadows.
        _ambientLightEntity.reset(new Entity());
        _ambientLightEntity->setName("AmbientLight");
        _ambientLightEntity->setEngine(_engine);
        _engine->root()->addChild(_ambientLightEntity.get());

        _ambientLight = static_cast<LightComponent*>(
            _ambientLightEntity->addComponent<LightComponent>());
        _ambientLight->setType(LightType::LIGHTTYPE_DIRECTIONAL);
        _ambientLight->setColor(Color(1.0f, 1.0f, 1.0f, 1.0f));
        _ambientLight->setCastShadows(true);
        _ambientLight->setShadowType(ShadowType::SHADOW_PCF3_32F);
        _ambientLight->setShadowResolution(2048);
        _ambientLight->setShadowBias(0.05f);
        _ambientLight->setShadowNormalBias(0.05f);
        _ambientLight->setNumCascades(1);
        _ambientLight->setShadowDistance(_options.bakeCameraDistance * 4.0f);
        _ambientLight->setMask(MASK_AFFECT_LIGHTMAPPED);
        _ambientLight->setLayers(bakeLayerIds());
        _ambientLight->setEnabled(false);   // enabled for the occlusion frames only
    }

    template <typename Predicate>
    void GpuLightmapper::enableSceneLights(Predicate keep)
    {
        for (const auto& backup : _lightEnabledBackup) {
            if (backup.light) {
                backup.light->setEnabled(backup.enabled && backup.bakes && keep(*backup.light));
            }
        }
    }

    void GpuLightmapper::restoreSceneLights()
    {
        for (const auto& backup : _lightEnabledBackup) {
            if (backup.light) {
                backup.light->setEnabled(backup.enabled);
            }
        }
    }

    void GpuLightmapper::configureCameras(const bool occlusionTargets, const bool clear,
        const bool accumulate)
    {
        for (size_t i = 0; i < _cameras.size(); ++i) {
            Entity* cameraEntity = _cameras[i].get();
            auto* cameraComponent = cameraEntity ? cameraEntity->findComponent<CameraComponent>() : nullptr;
            Camera* camera = cameraComponent ? cameraComponent->camera() : nullptr;
            if (!camera) {
                continue;
            }
            const auto& target = (occlusionTargets && i < _occlusionRT.size()) ? _occlusionRT[i] : _targetsRT[i];
            camera->setRenderTarget(target);
            camera->setClearColorBuffer(clear);
            // Additive accumulation (VT_FEATURE_LIGHTMAP_BAKE_ACCUM drops the ambient).
            camera->setLightmapBakeAccumulate(accumulate);
        }
        if (const auto& layers = _engine->scene()->layers()) {
            layers->markDirty();
        }
    }

    void GpuLightmapper::startPhase(const Phase phase, const int sample)
    {
        _phase = phase;
        _sample = sample;
        if (_ambientLight) {
            _ambientLight->setEnabled(phase == Phase::AmbientOcclusion);
        }
        const bool softDirectional = _dirSampleCount > 0;

        switch (phase) {
        case Phase::AmbientLight:
            // No lights: the frame writes the ambient irradiance, the term the occlusion multiplies.
            enableSceneLights([](const LightComponent&) { return false; });
            configureCameras(false, true, false);
            break;
        case Phase::AmbientOcclusion:
            enableSceneLights([](const LightComponent&) { return false; });
            prepareAmbientSample(sample);
            configureCameras(true, sample == 0, true);
            break;
        case Phase::Direct:
            // The soft directional lights come in their own frames.
            enableSceneLights([softDirectional](const LightComponent& light) {
                return !(softDirectional && light.type() == LightType::LIGHTTYPE_DIRECTIONAL);
            });
            // Without the ambient bake this first frame writes the ambient with the lights; with it,
            // it adds the lights.
            configureCameras(false, !_options.ambientBake, _options.ambientBake);
            break;
        case Phase::DirectionalSample:
            enableSceneLights([](const LightComponent& light) {
                return light.type() == LightType::LIGHTTYPE_DIRECTIONAL;
            });
            prepareDirectionalSample(sample);
            configureCameras(false, false, true);
            break;
        case Phase::Done:
            break;
        }
    }

    bool GpuLightmapper::update()
    {
        if (!_pending) {
            return false;
        }

        switch (_phase) {
        case Phase::AmbientLight:
            startPhase(Phase::AmbientOcclusion, 0);
            return false;
        case Phase::AmbientOcclusion:
            if (_sample + 1 < _options.ambientBakeNumSamples) {
                startPhase(Phase::AmbientOcclusion, _sample + 1);
                return false;
            }
            applyAmbientOcclusion();
            startPhase(Phase::Direct, 0);
            return false;
        case Phase::Direct:
            if (_dirSampleCount > 0) {
                startPhase(Phase::DirectionalSample, 0);
                return false;
            }
            break;
        case Phase::DirectionalSample:
            if (_sample + 1 < _dirSampleCount) {
                startPhase(Phase::DirectionalSample, _sample + 1);
                return false;
            }
            break;
        case Phase::Done:
            break;
        }
        _phase = Phase::Done;

        postprocessLightmaps();

        for (size_t i = 0; i < _targets.size(); ++i) {
            auto* meshInstance = _targets[i];
            if (!meshInstance || i >= _lightmaps.size() || !_lightmaps[i]) {
                continue;
            }
            meshInstance->setMask(MASK_AFFECT_LIGHTMAPPED);
            // The lightmap belongs to the mesh instance, never a (shared) material.
            meshInstance->setLightMap(_lightmaps[i]);
        }

        destroyBakeNodes();
        _pending = false;
        spdlog::info("GpuLightmapper: bake complete, {} lightmap(s) applied", _lightmaps.size());
        return true;
    }

    void GpuLightmapper::setLightmapsEnabled(const bool enabled)
    {
        for (size_t i = 0; i < _targets.size() && i < _lightmaps.size(); ++i) {
            if (auto* meshInstance = _targets[i]) {
                meshInstance->setLightMap(enabled ? _lightmaps[i] : nullptr);
            }
        }
    }

    void GpuLightmapper::prepareDirectionalSample(const int index)
    {
        for (auto& [lightComponent, rotation, intensity, luminance] : _directionalLights) {
            if (!lightComponent) {
                continue;
            }
            auto* node = lightComponent->entity();
            if (!node) {
                continue;
            }
            // Sample 0 keeps the authored direction; the rest turn by a disc point within half the area.
            node->setLocalRotation(rotation);
            if (index > 0) {
                float dx = 0.0f, dy = 0.0f;
                circlePointDeterministic(dx, dy, index, _dirSampleCount);
                const float half = _options.directionalBakeArea * 0.5f;
                node->rotateLocal(dx * half, 0.0f, dy * half);
            }
            // bakeCopyIntensity: the split that bakes intensity >= 1 at I^1.2. A directional's luminance
            // splits the same way.
            lightComponent->setIntensity(bakeCopyIntensity(intensity, _dirSampleCount));
            lightComponent->setLuminance(bakeCopyIntensity(luminance, _dirSampleCount));
        }
    }

    void GpuLightmapper::prepareAmbientSample(const int index)
    {
        if (!_ambientLight || !_ambientLightEntity) {
            return;
        }
        // Aimed back along a sphere-part point: lookAt aims -Z, a light emits along -Y, hence the
        // extra 90 degrees.
        const int numSamples = _options.ambientBakeNumSamples;
        const Vector3 point = lightmap_filters::spherePointDeterministic(index, numSamples,
            _options.ambientBakeSpherePart);
        _ambientLightEntity->setLocalPosition(0.0f, 0.0f, 0.0f);
        _ambientLightEntity->lookAt(point * -1.0f);
        _ambientLightEntity->rotateLocal(90.0f, 0.0f, 0.0f);
        _ambientLight->setIntensity(lightmap_filters::ambientVirtualLightIntensity(numSamples,
            _options.ambientBakeSpherePart));
    }

    const std::shared_ptr<RenderTarget>& GpuLightmapper::tempTarget(const int size)
    {
        auto& entry = _tempTargets[size];
        if (!entry.second) {
            GraphicsDevice* device = _engine->graphicsDevice().get();
            entry.first = createLightmapTexture(device, size, "gpuLightmapTemp");
            entry.first->upload();
            entry.second = createLightmapTarget(*device, entry.first.get(), false);
        }
        return entry.second;
    }

    void GpuLightmapper::applyAmbientOcclusion()
    {
        GraphicsDevice* device = _engine->graphicsDevice().get();
        const auto aoShader = filterShader(device, FilterKind::AmbientOcclusion);
        const auto copyShader = filterShader(device, FilterKind::Copy);
        if (!aoShader || !copyShader) {
            spdlog::error("GpuLightmapper: no ambient-occlusion shader for this device");
            return;
        }

        lightmap_filters::LightmapFilterUniforms uniforms;
        uniforms.occlusionContrast = _options.ambientBakeOcclusionContrast;
        uniforms.occlusionBrightness = _options.ambientBakeOcclusionBrightness;

        // Targets first: building one inside the offline scope queues its transition behind its use.
        for (const auto& rt : _targetsRT) {
            if (rt && rt->colorBuffer()) {
                tempTarget(static_cast<int>(rt->colorBuffer()->width()));
            }
        }

        device->beginOfflineWork();
        for (size_t i = 0; i < _targetsRT.size() && i < _occlusionTextures.size(); ++i) {
            const auto& lightmapRT = _targetsRT[i];
            Texture* lightmap = lightmapRT ? lightmapRT->colorBuffer() : nullptr;
            if (!lightmap || !_occlusionTextures[i]) {
                continue;
            }
            const auto& temp = tempTarget(static_cast<int>(lightmap->width()));
            drawFilter(device, aoShader, temp, {_occlusionTextures[i].get(), lightmap},
                uniforms, "LightmapAmbientOcclusion");
            drawFilter(device, copyShader, lightmapRT, {temp->colorBuffer()}, uniforms,
                "LightmapAmbientCopy");
        }
        device->endOfflineWork();

        // Safe to free: the backends keep a texture alive while work in flight uses it.
        _occlusionRT.clear();
        _occlusionTextures.clear();
    }

    void GpuLightmapper::postprocessLightmaps()
    {
        GraphicsDevice* device = _engine->graphicsDevice().get();
        const auto dilateShader = filterShader(device, FilterKind::Dilate);
        const bool filter = _options.lightmapFilterEnabled;
        const auto denoiseShader = filter ? filterShader(device, FilterKind::Denoise) : nullptr;
        const bool onCpu = _options.seamStitch || _options.gutterFill || _options.bounces > 0;
        const auto copyShader = onCpu && filter ? filterShader(device, FilterKind::Copy) : nullptr;
        if (!dilateShader || (filter && !denoiseShader) || (onCpu && filter && !copyShader)) {
            spdlog::error("GpuLightmapper: no lightmap filter shaders for this device");
            return;
        }

        lightmap_filters::LightmapFilterUniforms uniforms;
        if (filter) {
            lightmap_filters::prepareDenoise(uniforms, _options.lightmapFilterRange,
                _options.lightmapFilterSmoothness);
        }

        for (const auto& rt : _targetsRT) {
            if (rt && rt->colorBuffer()) {
                tempTarget(static_cast<int>(rt->colorBuffer()->width()));
            }
        }

        // Denoise (filter on) or dilate into the temp, then dilate back: one or two dilates. `dilate`
        // off leaves the gutters empty for the CPU fill.
        const auto runFilters = [&](const std::shared_ptr<RenderTarget>& lightmapRT, const bool dilate) {
            Texture* lightmap = lightmapRT ? lightmapRT->colorBuffer() : nullptr;
            if (!lightmap || (!dilate && !filter)) {
                return;
            }
            const auto& temp = tempTarget(static_cast<int>(lightmap->width()));
            lightmap_filters::prepare(uniforms, static_cast<int>(lightmap->width()),
                static_cast<int>(lightmap->height()));
            drawFilter(device, filter ? denoiseShader : dilateShader, temp, {lightmap}, uniforms,
                filter ? "LightmapDenoise" : "LightmapDilate");
            drawFilter(device, dilate ? dilateShader : copyShader, lightmapRT, {temp->colorBuffer()}, uniforms,
                dilate ? "LightmapDilate" : "LightmapCopy");
        };
        device->beginOfflineWork();
        for (const auto& lightmapRT : _targetsRT) {
            runFilters(lightmapRT, !onCpu);
        }
        device->endOfflineWork();
        if (!onCpu) {
            return;
        }

        // A lightmap that cannot be read back falls back to the dilate, and adds no bounce light.
        std::vector<LightmapImage> images(_lightmaps.size());
        std::vector<Texture*> unread;
        for (size_t i = 0; i < _lightmaps.size(); ++i) {
            if (_lightmaps[i] && !readLightmap(i, images[i])) {
                unread.push_back(_lightmaps[i].get());
            }
        }
        if (_options.bounces > 0) {
            addBounces(images);
        }
        for (size_t i = 0; i < _lightmaps.size(); ++i) {
            if (images[i].valid()) {
                finishOnCpu(i, images[i]);
            }
        }
        if (unread.empty()) {
            return;
        }
        spdlog::warn("GpuLightmapper: {} lightmap(s) could not be read back; dilated instead", unread.size());
        device->beginOfflineWork();
        for (const auto& lightmapRT : _targetsRT) {
            Texture* lightmap = lightmapRT ? lightmapRT->colorBuffer() : nullptr;
            if (!lightmap || std::find(unread.begin(), unread.end(), lightmap) == unread.end()) {
                continue;
            }
            // Already denoised above: two dilates.
            const auto& temp = tempTarget(static_cast<int>(lightmap->width()));
            lightmap_filters::prepare(uniforms, static_cast<int>(lightmap->width()),
                static_cast<int>(lightmap->height()));
            drawFilter(device, dilateShader, temp, {lightmap}, uniforms, "LightmapDilate");
            drawFilter(device, dilateShader, lightmapRT, {temp->colorBuffer()}, uniforms, "LightmapDilate");
        }
        device->endOfflineWork();
    }

    bool GpuLightmapper::readLightmap(const size_t index, LightmapImage& image) const
    {
        Texture* lightmap = _lightmaps[index].get();
        const int width = static_cast<int>(lightmap->width());
        const int height = static_cast<int>(lightmap->height());
        std::vector<uint8_t> bytes;
        const size_t texels = static_cast<size_t>(width) * height;
        if (!lightmap->read(bytes) || bytes.size() != texels * 4 * sizeof(uint16_t)) {
            return false;
        }
        image.width = width;
        image.height = height;
        image.rgba.resize(texels * 4);
        for (size_t i = 0; i < texels * 4; ++i) {
            uint16_t half = 0;
            std::memcpy(&half, bytes.data() + i * sizeof(uint16_t), sizeof(uint16_t));
            image.rgba[i] = halfToFloat(half);
        }
        return true;
    }

    namespace
    {
        // An 8-bit map's pixels, from the CPU copy or read back from the GPU.
        std::shared_ptr<const LightmapAlbedoMap> albedoMapOf(Texture* map)
        {
            if (!map || map->format() != PixelFormat::PIXELFORMAT_RGBA8) {
                return nullptr;
            }
            const int width = static_cast<int>(map->width());
            const int height = static_cast<int>(map->height());
            const size_t size = static_cast<size_t>(width) * height * 4;
            std::vector<uint8_t> bytes;
            if (map->hasLevels() && map->getLevel(0) && map->getLevelDataSize(0) >= size) {
                const auto* pixels = static_cast<const uint8_t*>(map->getLevel(0));
                bytes.assign(pixels, pixels + size);
            } else if (!map->read(bytes) || bytes.size() < size) {
                return nullptr;
            }
            auto albedo = std::make_shared<LightmapAlbedoMap>(makeLightmapAlbedoMap(width, height, bytes, map->srgb()));
            return albedo->valid() ? albedo : nullptr;
        }

        // The diffuse colour less the metalness; the diffuse map multiplies it per point.
        std::array<float, 3> diffuseFactor(const Material* material)
        {
            const auto* standard = dynamic_cast<const StandardMaterial*>(material);
            if (!standard) {
                return {0.5f, 0.5f, 0.5f};
            }
            const Color& colour = standard->diffuse();
            std::array<float, 3> albedo{gammaToLinear(colour.r), gammaToLinear(colour.g), gammaToLinear(colour.b)};
            const float dielectric = standard->useMetalness() ? 1.0f - std::clamp(standard->metalness(), 0.0f, 1.0f) : 1.0f;
            for (float& channel : albedo) {
                channel = std::clamp(channel * dielectric, 0.0f, 1.0f);
            }
            return albedo;
        }
    }

    void GpuLightmapper::addBounces(std::vector<LightmapImage>& images) const
    {
        std::vector<LightmapBounceSurface> surfaces;
        std::map<Texture*, std::shared_ptr<const LightmapAlbedoMap>> maps;
        int mapped = 0;
        for (size_t i = 0; i < images.size() && i < _targets.size(); ++i) {
            const MeshInstance* target = _targets[i];
            std::vector<PackedVertex> vertices;
            std::vector<uint32_t> indices;
            if (!images[i].valid() || !target || !target->mesh() || !target->node() ||
                !readPackedTriangles(*target->mesh(), vertices, indices)) {
                continue;
            }
            const Matrix4& world = target->node()->worldTransform();
            const Matrix4 normalMatrix = world.inverse().transpose();
            LightmapBounceSurface surface;
            surface.positions.reserve(vertices.size());
            surface.normals.reserve(vertices.size());
            surface.uv1.reserve(vertices.size());
            for (const PackedVertex& v : vertices) {
                surface.positions.push_back(world.transformPoint(Vector3(v.px, v.py, v.pz)));
                surface.normals.push_back(Vector3(v.nx, v.ny, v.nz).transformNormal(normalMatrix));
                surface.uv1.push_back({v.u1, v.v1});
            }
            // A mirroring transform turns the winding over.
            const Vector3 origin = world.transformPoint(Vector3(0.0f, 0.0f, 0.0f));
            const Vector3 x = world.transformPoint(Vector3(1.0f, 0.0f, 0.0f)) - origin;
            const Vector3 y = world.transformPoint(Vector3(0.0f, 1.0f, 0.0f)) - origin;
            const Vector3 z = world.transformPoint(Vector3(0.0f, 0.0f, 1.0f)) - origin;
            if (x.cross(y).dot(z) < 0.0f) {
                for (size_t f = 0; f + 2 < indices.size(); f += 3) {
                    std::swap(indices[f + 1], indices[f + 2]);
                }
            }
            surface.albedo = diffuseFactor(target->material());
            if (const auto* standard = dynamic_cast<const StandardMaterial*>(target->material());
                standard && standard->diffuseMap()) {
                Texture* map = standard->diffuseMap();
                auto cached = maps.find(map);
                if (cached == maps.end()) {
                    cached = maps.emplace(map, albedoMapOf(map)).first;
                }
                if (cached->second) {
                    // The shader's UV set and transform for the base colour (Material::packTextureTransform).
                    float row0[4], row1[4];
                    Material::packTextureTransform({standard->diffuseMapTiling(), standard->diffuseMapOffset(),
                        standard->diffuseMapRotation()}, row0, row1);
                    const bool uv1 = standard->baseColorUvSet() == 1;
                    surface.albedoMap = cached->second;
                    surface.albedoUv.reserve(vertices.size());
                    for (const PackedVertex& v : vertices) {
                        const float u = uv1 ? v.u1 : v.u;
                        const float w = uv1 ? v.v1 : v.v;
                        surface.albedoUv.push_back({row0[0] * u + row0[1] * w + row0[2], row1[0] * u + row1[1] * w + row1[2]});
                    }
                    ++mapped;
                }
            }
            surface.indices = std::move(indices);
            surface.lightmap = &images[i];
            surfaces.push_back(std::move(surface));
        }
        LightmapBounceOptions options;
        options.bounces = _options.bounces;
        options.samples = std::max(1, _options.bounceSamples);
        const LightmapBounceStats stats = addLightmapBounces(surfaces, options);
        spdlog::info("GpuLightmapper: {} bounce(s) over {} surface(s), {} with an albedo map: {} texels, {} rays",
            options.bounces, surfaces.size(), mapped, stats.texels, stats.rays);
    }

    void GpuLightmapper::finishOnCpu(const size_t index, LightmapImage& image)
    {
        const int width = image.width;
        const int height = image.height;
        const size_t texels = static_cast<size_t>(width) * height;
        std::vector<uint8_t> bytes(texels * 4 * sizeof(uint16_t));

        int stitched = 0;
        size_t seamCount = 0;
        const MeshInstance* target = index < _targets.size() ? _targets[index] : nullptr;
        std::vector<PackedVertex> vertices;
        std::vector<uint32_t> indices;
        if (_options.seamStitch && target && target->mesh() && readPackedTriangles(*target->mesh(), vertices, indices)) {
            const std::vector<LightmapSeam> seams = findLightmapSeams(vertices, indices);
            seamCount = seams.size();
            stitched = stitchLightmapSeams(image, seams);
        }
        fillLightmapGutters(image);
        spdlog::info("GpuLightmapper: lightmap {} ({}x{}): {} seam(s), {} texel(s) stitched, gutters filled",
            index, width, height, seamCount, stitched);

        for (size_t i = 0; i < texels * 4; ++i) {
            // Coverage as 1 or 0: the bake's alpha is a count of accumulated frames.
            const float value = i % 4 == 3 ? (image.rgba[i] > 0.0f ? 1.0f : 0.0f) : image.rgba[i];
            const uint16_t half = floatToHalf(value);
            std::memcpy(bytes.data() + i * sizeof(uint16_t), &half, sizeof(uint16_t));
        }
        auto finished = createLightmapTexture(_engine->graphicsDevice().get(), width, "gpuLightmap");
        finished->setLevelData(0, bytes.data(), bytes.size());
        finished->upload();
        _lightmaps[index] = std::move(finished);
    }

    void GpuLightmapper::destroyBakeNodes()
    {
        for (auto& [lightComponent, rotation, intensity, luminance] : _directionalLights) {
            if (!lightComponent) {
                continue;
            }
            lightComponent->setIntensity(intensity);
            lightComponent->setLuminance(luminance);
            if (auto* node = lightComponent->entity()) {
                node->setLocalRotation(rotation);
            }
        }
        _directionalLights.clear();
        _dirSampleCount = 0;

        restoreSceneLights();
        _lightEnabledBackup.clear();

        _ambientLightEntity.reset();
        _ambientLight = nullptr;

        for (auto& [lightComponent, layerIds] : _lightLayerBackup) {
            if (lightComponent) {
                lightComponent->setLayers(layerIds);
            }
        }
        _lightLayerBackup.clear();

        for (auto& [lightComponent, mask] : _lightMaskBackup) {
            if (lightComponent) {
                lightComponent->setMask(mask);
            }
        }
        _lightMaskBackup.clear();

        for (auto& [lightComponent, bounds] : _lightShadowBoundsBackup) {
            if (lightComponent) {
                lightComponent->setShadowBounds(bounds);
            }
        }
        _lightShadowBoundsBackup.clear();

        _cameras.clear();   // frees each camera; a node deleted in the scene detaches itself

        if (_engine) {
            if (const auto& layers = _engine->scene()->layers()) {
                for (const auto& layer : _layers) {
                    if (layer) {
                        layer->setEnabled(false);
                    }
                }
                layers->markDirty();
            }
        }
        _layers.clear();
        _targetsRT.clear();
        _occlusionRT.clear();
        _occlusionTextures.clear();
        _tempTargets.clear();
        _phase = Phase::Done;
    }
}
