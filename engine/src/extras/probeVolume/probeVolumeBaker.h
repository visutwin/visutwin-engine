// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.11.2026
//
// Bakes a ProbeVolume over several frames, on the engine's update. captureGeometry renders each
// probe's six faces into an atlas as albedo, normal, distance and emission
// (Camera::probeVolumeGeometryPass), giving validity, offsets and visibility, kept for the
// lighting. bakeLighting lights that geometry (ProbeSource::GBuffer, a frame a bounce) or renders
// the lit scene (ProbeSource::Scene), each bounce seeing the previous one's probes, and projects
// the faces onto spherical harmonics. Needs a float-renderable device (isSupported).
//
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "core/eventHandler.h"
#include "core/shape/boundingBox.h"
#include "platform/graphics/constants.h"
#include "scene/constants.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class Engine;
    class Entity;
    class GraphicsDevice;
    class Layer;
    class LightComponent;
    class Mesh;
    class MeshInstance;
    class ProbeVolume;
    class RenderTarget;
    class StandardMaterial;
    class Texture;

    /// Where a bake's lighting comes from (ProbeVolumeBakeOptions::source).
    enum class ProbeSource
    {
        /// The captured geometry, lit by the engine's lighting without rendering the scene.
        GBuffer,
        /// The lit scene rendered from each probe: slower, and includes view-dependent reflections.
        Scene,
    };

    struct ProbeVolumeBakerOptions
    {
        /// Texels along a side of a probe's face.
        uint32_t faceSize = 8;
        std::vector<int> layers = {LAYERID_WORLD, LAYERID_SKYBOX};
        bool emissive = false;
        uint32_t probesPerFrame = 32;
        float nearClip = 0.05f;
        float farClip = 1000.0f;
    };

    struct ProbeVolumeGeometryResult
    {
        uint32_t probeCount = 0;
        /// Inside geometry.
        uint32_t invalidProbes = 0;
        /// Made valid by capturing at an offset position.
        uint32_t movedProbes = 0;
    };

    struct ProbeVolumeCaptureOptions
    {
        /// Invalid probes see more back faces than the threshold, a fraction of the sphere.
        bool validity = true;
        float validityThreshold = 0.25f;
        /// Captures invalid probes moved out of the geometry through the closest back face, by up
        /// to 0.45 of a cell.
        bool virtualOffset = true;
        /// Octahedral maps of visibilitySize texels a side.
        bool visibility = true;
        uint32_t visibilitySize = 16;
        std::function<void(float)> onProgress;
        std::function<void(const ProbeVolumeGeometryResult&)> onComplete;
    };

    struct ProbeVolumeBakeResult
    {
        uint32_t dilatedProbes = 0;
    };

    struct ProbeVolumeBakeOptions
    {
        ProbeSource source = ProbeSource::GBuffer;
        /// Indirect bounces after the direct lighting.
        uint32_t bounces = 1;
        bool dilation = true;
        /// The directional shadow bounds while baking: unset, the volume's box grown by its blend
        /// distance; an empty bounds keeps the shadows fitted per camera.
        std::optional<std::optional<BoundingBox>> shadowBounds;
        /// The volume's lighting to set; lightingCount adds one.
        uint32_t index = 0;
        std::function<void(float)> onProgress;
        std::function<void(const ProbeVolumeBakeResult&)> onComplete;
    };

    class ProbeVolumeBaker
    {
    public:
        ProbeVolumeBaker(Engine* engine, ProbeVolume* volume, const ProbeVolumeBakerOptions& options = {});
        ~ProbeVolumeBaker();

        ProbeVolumeBaker(const ProbeVolumeBaker&) = delete;
        ProbeVolumeBaker& operator=(const ProbeVolumeBaker&) = delete;

        /// Renders to half float or float textures, and draws something (not the null device).
        static bool isSupported(const GraphicsDevice* device);

        ProbeVolume* volume() const { return _volume; }
        uint32_t faceSize() const { return _faceSize; }
        const std::vector<int>& layers() const { return _layers; }
        bool emissive() const { return _emissive; }
        /// Applies from the next capture or bake.
        uint32_t probesPerFrame() const { return _probesPerFrame; }
        void setProbesPerFrame(uint32_t value) { _probesPerFrame = value; }

        bool baking() const { return _baking; }
        bool hasGeometry() const { return _geometryTarget != nullptr && !_positions.empty(); }

        /// Sets the volume's validity, offsets and visibility. False, starting nothing, on a
        /// device that cannot bake or during a bake.
        bool captureGeometry(const ProbeVolumeCaptureOptions& options = {});
        /// Captures the geometry first if needed; sets the volume's data. False, starting
        /// nothing, on a device that cannot bake or during a bake.
        bool bakeLighting(const ProbeVolumeBakeOptions& options = {});

        /// A light fitted to a bake's shadow bounds, with its own bounds to restore.
        struct ShadowLight
        {
            LightComponent* light = nullptr;
            std::optional<BoundingBox> bounds;
        };
        /// Fits the captured layers' shadow-casting directional lights to `bounds` (one shadow map
        /// for every camera); empty bounds fit none.
        std::vector<ShadowLight> setShadowBounds(const std::vector<int>& layers,
            const std::optional<BoundingBox>& bounds) const;

        /// Fills invalid probes from valid neighbours by inverse-square distance, four passes so
        /// enclosed probes fill from those filled before. Returns the probes filled.
        static uint32_t dilate(std::vector<float>& data, const std::vector<uint8_t>& validity,
            const std::array<uint32_t, 3>& resolution);

    private:
        struct CaptureRig
        {
            Entity* entity = nullptr;
            std::vector<CameraComponent*> cameras;
        };
        struct CaptureSetup
        {
            RenderTarget* target = nullptr;
            bool geometry = false;
            std::vector<int> layers;
        };
        struct Atlas
        {
            uint32_t faceSize = 0;
            uint32_t probesPerRow = 0;
            uint32_t width = 0;
            uint32_t height = 0;
        };
        struct Formats
        {
            PixelFormat cubemap = PixelFormat::PIXELFORMAT_RGBA16F;
            PixelFormat target = PixelFormat::PIXELFORMAT_RGBA32F;
        };
        // Wait: run again on the next update; Done: go on to the next step in the same update.
        enum class StepResult
        {
            Wait,
            Done,
        };
        using Step = std::function<StepResult()>;

        static std::optional<Formats> formatsFor(const GraphicsDevice* device);
        bool begin();
        void onUpdate();
        void finish();

        void queueCapture(const ProbeVolumeCaptureOptions& options);
        void queueBake(const ProbeVolumeBakeOptions& options);

        void createAtlases();
        void destroyGeometry();
        void createRigs();
        Step captureTiles(RenderTarget* target, std::vector<uint32_t> probes, std::vector<float> positions,
            const CaptureSetup& setup, std::function<void(float)> onProgress);
        void clearTiles(RenderTarget* target, const std::vector<std::array<uint32_t, 4>>& rects, bool geometry) const;
        std::array<uint32_t, 4> tileRect(uint32_t probe) const;
        std::vector<float> project(int mode, uint32_t texelsPerProbe, uint32_t probesPerRow, float visibilitySize = 0.0f,
            float maxDistance = 0.0f);
        std::vector<float> captureVisibility(uint32_t size);
        void updatePositionsTexture();

        Step captureSky();
        void createLighting();
        void destroyLighting();

        Engine* _engine = nullptr;
        GraphicsDevice* _device = nullptr;
        ProbeVolume* _volume = nullptr;
        uint32_t _faceSize = 8;
        std::vector<int> _layers;
        bool _emissive = false;
        uint32_t _probesPerFrame = 32;
        float _nearClip = 0.05f;
        float _farClip = 1000.0f;

        bool _baking = false;
        Formats _formats;
        Atlas _atlas;
        std::deque<Step> _steps;
        EventHandlePtr _updateHandle;

        std::vector<std::shared_ptr<Texture>> _geometryBuffers;
        std::shared_ptr<RenderTarget> _geometryTarget;
        std::shared_ptr<Texture> _radianceBuffer;
        std::shared_ptr<RenderTarget> _radianceTarget;
        std::shared_ptr<Texture> _skyAtlas;
        std::shared_ptr<RenderTarget> _skyTarget;
        std::vector<float> _positions;
        std::shared_ptr<Texture> _positionsTexture;
        std::vector<uint8_t> _probeValid;
        std::vector<CaptureRig> _rigs;

        // While a bake from the captured geometry runs.
        std::shared_ptr<Layer> _lightingLayer;
        std::shared_ptr<Mesh> _lightingMesh;
        std::shared_ptr<StandardMaterial> _lightingMaterial;
        std::unique_ptr<MeshInstance> _lightingMeshInstance;
        Entity* _lightingCamera = nullptr;
        std::vector<std::pair<LightComponent*, std::vector<int>>> _lightingLights;
        std::vector<ShadowLight> _shadowLights;
    };
}
