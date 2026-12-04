// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2025
//
#pragma once

#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <vector>

#include "cameraView.h"
#include "clipPlanes.h"
#include "constants.h"
#include "core/math/matrix4.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/math/vector4.h"
#include "platform/graphics/constants.h"
#include "core/shape/boundingSphere.h"
#include "graphics/renderPassColorGrab.h"
#include "graphics/renderPassDepthGrab.h"
#include "graphics/hiZPyramid.h"
#include "platform/graphics/renderPass.h"
#include "platform/graphics/sceneMapHandles.h"

namespace visutwin::canvas
{
    enum class ProjectionType
    {
        // Cuboid frustum.
        Orthographic,
        // Pyramidal frustum.
        Perspective
    };

    struct FogParams;
    class GraphNode;

    /**
     * @brief Perspective or orthographic camera with projection matrix, jitter (TAA), and render target binding.
     * @ingroup group_scene_renderer
     */
    class Camera
    {
    public:
        ~Camera();

        float fov() const { return _fov; }
        // Guarded: mirroring cameras re-assign an unchanged fov every frame.
        void setFov(const float value)
        {
            if (_fov != value) {
                _fov = value;
                _projMatDirty = true;
            }
        }

        ProjectionType projection() const { return _projection; }
        void setProjection(ProjectionType value);

        float aspectRatio() const { return _aspectRatio; }
        void setAspectRatio(float value);
        AspectRatioMode aspectRatioMode() const { return _aspectRatioMode; }

        void setAspectRatioMode(AspectRatioMode value);

        float nearClip() const { return _nearClip; }
        void setNearClip(const float value) { _nearClip = value; _projMatDirty = true; }

        /// Physical camera (f-stops, seconds, ISO); read only under Scene::physicalUnits, where it
        /// replaces the scene exposure.
        float aperture() const { return _aperture; }
        void setAperture(const float value) { _aperture = value; }
        float shutter() const { return _shutter; }
        void setShutter(const float value) { _shutter = value; }
        float sensitivity() const { return _sensitivity; }
        void setSensitivity(const float value) { _sensitivity = value; }

        /// 1 / (1.2 * 2^EV100), EV100 = log2(N^2 / t * 100 / S).
        float physicalExposure() const
        {
            const float ev100 = std::log2((_aperture * _aperture) / _shutter * 100.0f / _sensitivity);
            return 1.0f / (std::pow(2.0f, ev100) * 1.2f);
        }

        float farClip() const { return _farClip; }
        void setFarClip(const float value) { _farClip = value; _projMatDirty = true; }

        float orthoHeight() const { return _orthoHeight; }
        void setOrthoHeight(const float value) { _orthoHeight = value; _projMatDirty = true; }

        /**
         * Off-center ("shift lens") projection offset in half-frustum units: (0, 1) moves the
         * window up by half the frustum height. Applies to both projections.
         */
        const Vector2& projectionOffset() const { return _projectionOffset; }
        void setProjectionOffset(const Vector2& value) { _projectionOffset = value; _projMatDirty = true; }

        /**
         * Adjusts the built projection matrix in place (a planar reflection's oblique near plane).
         * While set, the matrix is rebuilt on every request. The skybox projection is untouched.
         */
        using CalculateProjection = std::function<void(Matrix4& projection)>;
        void setCalculateProjection(CalculateProjection value)
        {
            _calculateProjection = std::move(value);
            _projMatDirty = true;
        }
        const CalculateProjection& calculateProjection() const { return _calculateProjection; }

        /// The fov is the width's angle rather than the height's.
        bool horizontalFov() const { return _horizontalFov; }
        void setHorizontalFov(const bool value)
        {
            if (_horizontalFov != value) {
                _horizontalFov = value;
                _projMatDirty = true;
            }
        }

        /**
         * The world point under canvas point (x, y), y down. Perspective: `z` is the distance
         * along the ray; orthographic: `z` picks the depth between the clip planes.
         */
        Vector3 screenToWorld(float x, float y, float z, float cw, float ch);

        /**
         * The canvas point (y down) a world point projects to; z is clip-space z. A point behind
         * the camera still returns a (mirrored) position: test the view depth to reject it.
         */
        Vector3 worldToScreen(const Vector3& worldCoord, float cw, float ch);

        const Matrix4& projectionMatrix()
        {
            evaluateProjectionMatrix();
            return _projMat;
        }
        const Matrix4& projectionMatrixSkybox()
        {
            evaluateProjectionMatrix();
            return _projMatSkybox;
        }

        float jitter() const { return _jitter; }
        void setJitter(const float value) { _jitter = value; }

        /**
         * The TAA sub-pixel offset in frame `renderVersion`, to ADD to projection elements (2, 0)
         * and (2, 1). Every pass rasterising the camera's view takes it from here, so they agree.
         */
        std::array<float, 2> jitterOffset(int renderVersion, int viewportWidth, int viewportHeight) const;

        /// The view-projection the shaders were last given (jitter included), and the one before.
        const Matrix4& viewProjectionCurrent() const { return _viewProjCurrent; }
        const Matrix4& viewProjectionPrevious() const { return _viewProjPrevious; }

        /// Trace SSR through this frame's Hi-Z pyramid, when there is one.
        [[nodiscard]] bool ssrHiZ() const { return _ssrHiZ; }
        void setSsrHiZ(const bool value) { _ssrHiZ = value; }

        /// The directional lights whose contact shadows the camera's frame renders, one per mask
        /// channel. Only compared, never read through.
        void setContactShadowLights(const std::array<const class Light*, 2>& lights) { _contactShadowLights = lights; }
        [[nodiscard]] bool hasContactShadowLights() const
        {
            return _contactShadowLights[0] != nullptr || _contactShadowLights[1] != nullptr;
        }
        /// The mask channel holding `light`'s contact shadow for this camera, -1 for none.
        [[nodiscard]] int contactShadowChannel(const class Light* light) const
        {
            if (light) {
                for (int i = 0; i < 2; ++i) {
                    if (_contactShadowLights[i] == light) {
                        return i;
                    }
                }
            }
            return -1;
        }
        const Matrix4& viewProjectionInverse() const { return _viewProjInverse; }
        const std::array<float, 4>& jitters() const { return _jitters; }
        void storeShaderMatrices(const Matrix4& viewProjection, float jitterX, float jitterY, int renderVersion);

        const std::vector<std::shared_ptr<RenderPass>>& renderPasses() const { return _renderPasses; };
        /// Passes that replace the camera's own rendering, scheduled after its directional
        /// shadows. A forward pass among them takes this camera's component.
        void setRenderPasses(const std::vector<std::shared_ptr<RenderPass>>& passes) { _renderPasses = passes; }

        /// Passes run after everything this camera renders in the frame and before the next
        /// camera. A disabled pass is skipped.
        std::vector<std::shared_ptr<RenderPass>>& afterPasses() { return _afterPasses; }
        const std::vector<std::shared_ptr<RenderPass>>& afterPasses() const { return _afterPasses; }

        /**
         * The views (XR eyes, depth slices) rendered in place of the camera's own projection,
         * transform, rect and target; culling uses their union. An empty list still counts as
         * multi-view and renders nothing.
         */
        void setViews(std::vector<CameraView> views)
        {
            _views = std::move(views);
            _multiView = true;
        }
        void clearViews()
        {
            _views.clear();
            _multiView = false;
        }
        [[nodiscard]] bool multiView() const { return _multiView; }
        [[nodiscard]] const std::vector<CameraView>& views() const { return _views; }

        const std::shared_ptr<RenderTarget>& renderTarget() const { return _renderTarget; }
        void setRenderTarget(const std::shared_ptr<RenderTarget>& value) { _renderTarget = value;}

        const Color& clearColor() const { return _clearColor; }
        void setClearColor(const Color& value) { _clearColor = value; }

        /// Clear colour of attachment 1-3, falling back to clearColor().
        const Color& clearColor(const int attachment) const
        {
            return attachment >= 1 && attachment <= 3 && _attachmentClearColors[attachment - 1]
                ? *_attachmentClearColors[attachment - 1] : _clearColor;
        }
        void setClearColor(const int attachment, const Color& value)
        {
            if (attachment == 0) {
                _clearColor = value;
            } else if (attachment >= 1 && attachment <= 3) {
                _attachmentClearColors[attachment - 1] = value;
            }
        }

        // TONEMAP_INHERIT keeps Scene::toneMapping.
        int toneMapping() const { return _toneMapping; }
        void setToneMapping(const int value) { _toneMapping = value; }

        // Normalized viewport (x, y, width, height).
        const Vector4& rect() const { return _rect; }
        void setRect(const Vector4& value) { _rect = value; }

        // Normalized scissor rectangle.
        const Vector4& scissorRect() const { return _scissorRect; }
        void setScissorRect(const Vector4& value) { _scissorRect = value; }

        /**
         * The fraction of the viewport height this world sphere covers, in [0, 1] (1 when inside
         * it). Ranks lights when there are more than shader slots.
         */
        float screenSize(const BoundingSphere& sphere) const;

        /// ANDed with MeshInstance::mask() during culling.
        uint32_t cullingMask() const { return _cullingMask; }
        void setCullingMask(const uint32_t value) { _cullingMask = value; }

        /// Set by the renderer every frame: cleared while a camera frame effect renders the sky
        /// in its place.
        bool skyVisible() const { return _skyVisible; }
        void setSkyVisible(const bool value) { _skyVisible = value; }

        /// Multiplies the camera's exposure; set each frame by its camera frame from its effects
        /// (auto exposure), 1 without a frame. Read through Scene::exposureFor.
        float exposureScale() const { return _exposureScale; }
        void setExposureScale(const float value) { _exposureScale = value; }

        /// Fog used in place of the scene's (Scene::fogFor); copied, null for the scene's.
        const FogParams* fog() const { return _fog.get(); }
        void setFog(const FogParams* fog);

        /// Writes linear colour: no exposure, tone mapping or gamma (an HDR target a later camera
        /// reads). Only without a camera frame.
        bool linearOutput() const { return _linearOutput; }
        void setLinearOutput(const bool value) { _linearOutput = value; }

        /// A draw whose shader or pipeline is still building is left out of this camera's frames
        /// until it is ready (GraphicsDevice::setDeferUnreadyDraws). Off for a capture that must be
        /// complete in the frame it renders.
        bool deferUnreadyDraws() const { return _deferUnreadyDraws; }
        void setDeferUnreadyDraws(const bool value) { _deferUnreadyDraws = value; }

        /// A probe volume bake's capture: lights with the previous bounce's probes.
        bool probeVolumeCapture() const { return _probeVolumeCapture; }
        void setProbeVolumeCapture(const bool value) { _probeVolumeCapture = value; }
        /// A probe volume bake's geometry capture (VT_FEATURE_PROBE_GBUFFER); blended materials
        /// are not drawn.
        bool probeVolumeGeometryPass() const { return _probeVolumeGeometryPass; }
        void setProbeVolumeGeometryPass(const bool value) { _probeVolumeGeometryPass = value; }
        /// False draws every face, whatever a material culls (a bake capturing back faces).
        bool cullFaces() const { return _cullFaces; }
        void setCullFaces(const bool value) { _cullFaces = value; }

        /**
         * World-space clipping planes for every pass of the camera except shadows and screen-space
         * elements; combined with a mesh instance's own planes. See ARCHITECTURE.md.
         */
        void setClippingPlanes(std::span<const Plane> planes) { _clip.setPlanes(planes); }
        const std::vector<Plane>& clippingPlanes() const { return _clip.planes(); }
        void setClipIntersection(const bool value) { _clip.setIntersection(value); }
        bool clipIntersection() const { return _clip.intersection(); }
        const ClipPlanes& clipping() const { return _clip; }

        GraphNode* node() const { return _node; }
        // Non-owning.
        void setNode(GraphNode* value);
        // Owns the node (private shadow / light cameras).
        void setOwnedNode(std::unique_ptr<GraphNode> value);

        /// Copies every setting; not the node, grab or render passes, or per-frame matrices.
        void copy(const Camera& other)
        {
            _aspectRatio = other._aspectRatio;
            _aspectRatioMode = other._aspectRatioMode;
            _farClip = other._farClip;
            _nearClip = other._nearClip;
            _fov = other._fov;
            _horizontalFov = other._horizontalFov;
            _orthoHeight = other._orthoHeight;
            _projection = other._projection;
            _projectionOffset = other._projectionOffset;
            _calculateProjection = other._calculateProjection;
            _cullingMask = other._cullingMask;
            _exposureScale = other._exposureScale;
            _fog = other._fog;
            _linearOutput = other._linearOutput;
            _probeVolumeCapture = other._probeVolumeCapture;
            _probeVolumeGeometryPass = other._probeVolumeGeometryPass;
            _cullFaces = other._cullFaces;
            _clearColor = other._clearColor;
            _attachmentClearColors = other._attachmentClearColors;
            _clearColorBuffer = other._clearColorBuffer;
            _clearDepthBuffer = other._clearDepthBuffer;
            _clearStencilBuffer = other._clearStencilBuffer;
            _scissorRectClear = other._scissorRectClear;
            _rect = other._rect;
            _scissorRect = other._scissorRect;
            _renderTarget = other._renderTarget;
            _toneMapping = other._toneMapping;
            _jitter = other._jitter;
            _debugShaderPass = other._debugShaderPass;
            _aperture = other._aperture;
            _shutter = other._shutter;
            _sensitivity = other._sensitivity;
            _sceneColorMapMipmaps = other._sceneColorMapMipmaps;
            _sceneColorMapMipmapFilter = other._sceneColorMapMipmapFilter;
            if (!(_clip == other._clip)) {
                _clip = other._clip;
            }
            _projMatDirty = true;
        }

        void setScissorRectClear(bool value) { _scissorRectClear = value; }

        void setClearDepthBuffer(bool value) { _clearDepthBuffer = value; }

        void setClearStencilBuffer(bool value) { _clearStencilBuffer = value; }

        void setClearColorBuffer(bool value) { _clearColorBuffer = value; }
        bool clearColorBufferEnabled() const { return _clearColorBuffer; }
        bool clearDepthBufferEnabled() const { return _clearDepthBuffer; }
        bool clearStencilBufferEnabled() const { return _clearStencilBuffer; }

        const std::shared_ptr<RenderPassColorGrab>& renderPassColorGrab() const { return _renderPassColorGrab; }

        const std::shared_ptr<RenderPass>& renderPassDepthGrab() const { return _renderPassDepthGrab; }

        void _enableRenderPassColorGrab(const std::shared_ptr<GraphicsDevice>& device, bool enable);
        void _enableRenderPassDepthGrab(const std::shared_ptr<GraphicsDevice>& device, bool enable);

        /// Builds the Hi-Z pyramid among the after-passes; null unless requested
        /// (CameraComponent::requestHiZ).
        const std::shared_ptr<RenderPassHiZ>& renderPassHiZ() const { return _renderPassHiZ; }
        void _enableHiZ(const std::shared_ptr<GraphicsDevice>& device, bool enable);

        /// Set while the camera frame culls GPU-culled instances against this frame's depth;
        /// the graph-build cull then tests the frustum alone.
        bool gpuOcclusionInFrame() const { return _gpuOcclusionInFrame; }
        void setGpuOcclusionInFrame(const bool value) { _gpuOcclusionInFrame = value; }

        /// Without a camera frame, GPU occlusion culls in TWO phases (on by default): the graph-build
        /// cull tests the previous frame's pyramid, and what it dropped for occlusion alone is tested
        /// again against this frame's, after the depth grab, and drawn by a late pass. Off, what
        /// comes into view is drawn a frame late.
        bool gpuOcclusionSecondPhase() const { return _gpuOcclusionSecondPhase; }
        void setGpuOcclusionSecondPhase(const bool value) { _gpuOcclusionSecondPhase = value; }
        /// The frame whose graph-build cull marked instances for the second phase.
        int occlusionRejectedVersion() const { return _occlusionRejectedVersion; }
        void setOcclusionRejectedVersion(const int version) { _occlusionRejectedVersion = version; }

        /// This camera's scene map handles (sceneMapHandles.h): stable for its life, shareable
        /// past it.
        const std::shared_ptr<SceneDepthMapHandle>& sceneDepthMapHandle() const { return _sceneDepthMapHandle; }
        const std::shared_ptr<SceneColorMapHandle>& sceneColorMapHandle() const { return _sceneColorMapHandle; }
        /// Built only on request.
        const std::shared_ptr<HiZMapHandle>& hiZMapHandle() const { return _hiZMapHandle; }

        /// Whether the grabbed scene colour has mipmaps (default true), which rough refraction
        /// samples; off refracts sharply and saves the chain.
        bool sceneColorMapMipmaps() const { return _sceneColorMapMipmaps; }
        void setSceneColorMapMipmaps(const bool value) { _sceneColorMapMipmaps = value; }

        /// The filter of that chain (Texture::mipmapFilter).
        MipmapFilter sceneColorMapMipmapFilter() const { return _sceneColorMapMipmapFilter; }
        void setSceneColorMapMipmapFilter(const MipmapFilter value) { _sceneColorMapMipmapFilter = value; }

        /// Records the depth a producer rendered for this camera, in the handle only. A producer
        /// publishing before the camera drew this frame must pass `viewProjection`, or the handle
        /// carries the previous frame's matrix.
        void publishSceneDepthMap(const std::shared_ptr<Texture>& texture, int renderVersion,
            bool linear, bool packed, bool reciprocal, const Matrix4* viewProjection = nullptr);
        /// Records the colour a producer rendered for this camera; `gamma` when gamma-encoded.
        void publishSceneColorMap(const std::shared_ptr<Texture>& texture, bool gamma);

        /// Records this frame's motion-vector map (RenderPassMotionVectors); `drawn` 0 means a map
        /// of the clear alone.
        void publishMotionVectorMap(const std::shared_ptr<Texture>& texture, const int renderVersion,
            const int drawn)
        {
            _motionVectorMap = texture;
            _motionVectorVersion = renderVersion;
            _motionVectorDraws = drawn;
        }
        /// Instances drawn into the map of frame `renderVersion`; 0 when nothing moved.
        int motionVectorDraws(const int renderVersion) const
        {
            return _motionVectorVersion == renderVersion ? _motionVectorDraws : 0;
        }
        /// Held weakly: null once the camera frame was rebuilt.
        std::shared_ptr<Texture> motionVectorMap(const int renderVersion) const
        {
            return _motionVectorVersion == renderVersion ? _motionVectorMap.lock() : nullptr;
        }

        // Frustum corners in camera space for a depth slice: near (BR, TR, TL, BL), then far.
        std::array<Vector3, 8> getFrustumCorners(const float nearDist, const float farDist) const
        {
            const float fovRad = _fov * (std::numbers::pi_v<float> / 180.0f);
            float xNear, yNear, xFar, yFar;

            if (_projection == ProjectionType::Perspective) {
                if (_horizontalFov) {
                    xNear = nearDist * std::tan(fovRad * 0.5f);
                    yNear = xNear / _aspectRatio;
                    xFar = farDist * std::tan(fovRad * 0.5f);
                    yFar = xFar / _aspectRatio;
                } else {
                    yNear = nearDist * std::tan(fovRad * 0.5f);
                    xNear = yNear * _aspectRatio;
                    yFar = farDist * std::tan(fovRad * 0.5f);
                    xFar = yFar * _aspectRatio;
                }
            } else {
                yNear = yFar = _orthoHeight;
                xNear = xFar = _orthoHeight * _aspectRatio;
            }

            // Offset is in half-frustum units, so it scales with each slice's half-extent.
            const float cxNear = _projectionOffset.x * xNear;
            const float cyNear = _projectionOffset.y * yNear;
            const float cxFar = _projectionOffset.x * xFar;
            const float cyFar = _projectionOffset.y * yFar;

            return {{
                Vector3(cxNear + xNear, cyNear - yNear, -nearDist),  // 0: near bottom-right
                Vector3(cxNear + xNear, cyNear + yNear, -nearDist),  // 1: near top-right
                Vector3(cxNear - xNear, cyNear + yNear, -nearDist),  // 2: near top-left
                Vector3(cxNear - xNear, cyNear - yNear, -nearDist),  // 3: near bottom-left
                Vector3(cxFar  + xFar,  cyFar  - yFar,  -farDist),   // 4: far bottom-right
                Vector3(cxFar  + xFar,  cyFar  + yFar,  -farDist),   // 5: far top-right
                Vector3(cxFar  - xFar,  cyFar  + yFar,  -farDist),   // 6: far top-left
                Vector3(cxFar  - xFar,  cyFar  - yFar,  -farDist),   // 7: far bottom-left
            }};
        }
    private:
        void evaluateProjectionMatrix();

        AspectRatioMode _aspectRatioMode = AspectRatioMode::ASPECT_AUTO;

        float _aspectRatio = 16 / 9.0f;

        float _fov = 45.0f;

        float _nearClip = 0.1f;
        float _farClip = 1000.0f;
        float _aperture = 16.0f;
        float _shutter = 1.0f / 1000.0f;
        float _sensitivity = 1000.0f;
        ClipPlanes _clip;

        uint32_t _cullingMask = 0xFFFFFFFFu;
        bool _skyVisible = true;
        float _exposureScale = 1.0f;
        std::shared_ptr<const FogParams> _fog;
        bool _linearOutput = false;
        bool _deferUnreadyDraws = true;
        bool _probeVolumeCapture = false;
        bool _probeVolumeGeometryPass = false;
        bool _cullFaces = true;
        float _orthoHeight = 10.0f;

        ProjectionType _projection = ProjectionType::Perspective;

        Vector2 _projectionOffset;

        bool _horizontalFov = false;

        CalculateProjection _calculateProjection;

        std::vector<CameraView> _views;
        bool _multiView = false;

        Matrix4 _projMat;
        bool _projMatDirty = true;

        Matrix4 _projMatSkybox;

        // TAA jitter and matrices.
        float _jitter = 0.0f;
        int _shaderMatricesVersion = -1;
        Matrix4 _viewProjInverse = Matrix4::identity();
        Matrix4 _viewProjCurrent = Matrix4::identity();
        Matrix4 _viewProjPrevious = Matrix4::identity();
        std::array<const class Light*, 2> _contactShadowLights{};
        bool _ssrHiZ = false;
        std::weak_ptr<Texture> _motionVectorMap;
        int _motionVectorVersion = -1;
        int _motionVectorDraws = 0;
        std::array<float, 4> _jitters = {0.0f, 0.0f, 0.0f, 0.0f};
        bool _hasViewProjCurrent = false;

        // Empty: the camera renders with the default passes.
        std::vector<std::shared_ptr<RenderPass>> _renderPasses;
        std::vector<std::shared_ptr<RenderPass>> _afterPasses;

        std::shared_ptr<RenderTarget> _renderTarget;

        Color _clearColor = Color(0.75f, 0.75f, 0.75f, 1.0f);
        std::array<std::optional<Color>, 3> _attachmentClearColors;
        int _toneMapping = TONEMAP_INHERIT;
        Vector4 _rect = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
        Vector4 _scissorRect = Vector4(0.0f, 0.0f, 1.0f, 1.0f);

        GraphNode* _node = nullptr;
        std::unique_ptr<GraphNode> _ownedNode;

        bool _scissorRectClear = false;

        bool _clearDepthBuffer = true;

        bool _clearStencilBuffer = true;

        bool _clearColorBuffer = true;

        std::shared_ptr<RenderPassColorGrab> _renderPassColorGrab;

        std::shared_ptr<RenderPass> _renderPassDepthGrab;

        std::shared_ptr<SceneDepthMapHandle> _sceneDepthMapHandle = std::make_shared<SceneDepthMapHandle>();
        std::shared_ptr<SceneColorMapHandle> _sceneColorMapHandle = std::make_shared<SceneColorMapHandle>();
        std::shared_ptr<HiZMapHandle> _hiZMapHandle = std::make_shared<HiZMapHandle>();
        std::shared_ptr<RenderPassHiZ> _renderPassHiZ;
        bool _gpuOcclusionInFrame = false;
        bool _gpuOcclusionSecondPhase = true;
        int _occlusionRejectedVersion = -1;
        bool _sceneColorMapMipmaps = true;
        MipmapFilter _sceneColorMapMipmapFilter = MipmapFilter::MIPMAPFILTER_BOX;

        // Outputs distance from the reflection plane (blurred planar reflection depth camera).
        bool _planarReflectionDepthPass = false;
        bool _lightmapBakePass = false;
        bool _lightmapBakeAccumulate = false;

        DebugShaderPass _debugShaderPass = DebugShaderPass::DEBUGPASS_NONE;
    public:
        void setPlanarReflectionDepthPass(bool v) { _planarReflectionDepthPass = v; }
        [[nodiscard]] bool planarReflectionDepthPass() const { return _planarReflectionDepthPass; }

        // Lightmap bake: rasterises the UV1 unwrap and outputs the diffuse light per texel
        // (GpuLightmapper).
        void setLightmapBakePass(bool v) { _lightmapBakePass = v; }
        [[nodiscard]] bool lightmapBakePass() const { return _lightmapBakePass; }

        // Blends additively into the lightmap (ambient-occlusion virtual lights).
        void setLightmapBakeAccumulate(bool v) { _lightmapBakeAccumulate = v; }
        [[nodiscard]] bool lightmapBakeAccumulate() const { return _lightmapBakeAccumulate; }

        /**
         * Replaces the forward output of lit materials with one surface quantity. Exact only
         * without a camera frame, whose compose still tone maps and gamma-encodes.
         */
        void setDebugShaderPass(const DebugShaderPass value) { _debugShaderPass = value; }
        [[nodiscard]] DebugShaderPass debugShaderPass() const { return _debugShaderPass; }
    };
}
