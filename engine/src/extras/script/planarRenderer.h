// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 18.10.2026
//
// Renders the scene from a camera mirrored by a plane (reflection) or matching the scene camera
// (refraction) into a texture a material samples at screen positions. The script's entity carries
// that camera, whose layers say what is rendered (never the sampling surface's); the script owns
// its target, transform and projection. Call frameUpdate() each frame once the scene camera has
// its final transform.
//
// The texture is RGBA8 holding gamma-encoded output, or with hdr RGBA16F holding linear colour
// (Camera::setLinearOutput). The camera takes the scene camera's jitter, so TAA antialiases the
// reflection too.
// DEVIATIONS: upstream renders into an sRGB texture the sampler decodes, and fires
// "onPlanarPostRender", which nothing here needs yet.
//
//
#pragma once

#include <array>
#include <memory>

#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "framework/destroyWatch.h"
#include "framework/script/script.h"
#include "framework/script/scriptRegistry.h"
#include "platform/graphics/constants.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class Entity;
    class RenderTarget;
    class Texture;

    class PlanarRenderer : public Script
    {
    public:
        SCRIPT_NAME("PlanarRenderer")

        enum class Mode
        {
            Reflection,
            Refraction
        };

        PlanarRenderer();
        ~PlanarRenderer() override;

        void initialize() override;

        /// The scene's main camera, which this camera follows.
        void setSceneCameraEntity(Entity* entity);
        [[nodiscard]] Entity* sceneCameraEntity() const { return _sceneCameraEntity; }

        void setMode(const Mode mode) { _mode = mode; }
        [[nodiscard]] Mode mode() const { return _mode; }

        /// Relative to the scene camera's target (0.05-1, default 0.5).
        void setScale(const float value) { _scale = value; }
        [[nodiscard]] float scale() const { return _scale; }

        /// Default on.
        void setDepth(const bool value) { _depth = value; }

        /// Mips regenerated after each render, for rough surfaces' blurred reads (default off).
        void setMipmaps(const bool value) { _mipmaps = value; }
        [[nodiscard]] bool mipmaps() const { return _mipmaps; }

        /// Gaussian by default: the box filter's small levels show blocks that flicker as the
        /// camera moves. Applies to the next render.
        void setMipmapFilter(const MipmapFilter value) { _mipmapFilter = value; }
        [[nodiscard]] MipmapFilter mipmapFilter() const { return _mipmapFilter; }

        /// RGBA16F holding linear colours (default off); the camera drawing the reading material
        /// applies exposure, tone mapping and gamma. Falls back to RGBA8 where half floats cannot
        /// be rendered.
        void setHdr(const bool value) { _hdr = value; }
        [[nodiscard]] bool hdr() const { return _hdr; }

        /// A point on the plane and its normal.
        void setPlane(const Vector3& point, const Vector3& normal)
        {
            _planePoint = point;
            _planeNormal = normal;
        }
        [[nodiscard]] const Vector3& planePoint() const { return _planePoint; }
        [[nodiscard]] const Vector3& planeNormal() const { return _planeNormal; }

        /// Lengyel's oblique near plane at the plane, so nothing on the wrong side renders (default on).
        void setObliqueClipping(const bool value) { _obliqueClipping = value; }
        [[nodiscard]] bool obliqueClipping() const { return _obliqueClipping; }

        /// Moves the clipping plane against the kept side, hiding the seam at the waterline (default 0.05).
        void setClipBias(const float value) { _clipBias = value; }
        [[nodiscard]] float clipBias() const { return _clipBias; }

        /// Null while the camera is disabled or missing.
        Texture* frameUpdate();

        [[nodiscard]] Texture* texture() const { return _texture.get(); }

        /// Projects a world position into the texture, for StandardMaterial::setPlanarReflectionMatrix.
        [[nodiscard]] const Matrix4& viewProjectionMatrix() const { return _viewProjectionMatrix; }

    private:
        CameraComponent* planarCamera() const;
        void updateRenderTarget();
        void updateViewSpaceClipPlane();
        void calculateProjection(Matrix4& projection) const;
        void destroyRenderTarget();
        void updateColorSettings(bool hdr);

        Entity* _sceneCameraEntity = nullptr;
        DestroyWatch _sceneCameraWatch;
        Mode _mode = Mode::Reflection;
        float _scale = 0.5f;
        bool _depth = true;
        bool _mipmaps = false;
        MipmapFilter _mipmapFilter = MipmapFilter::MIPMAPFILTER_GAUSSIAN;
        bool _hdr = false;
        // The camera's linear-output setting to restore after HDR.
        bool _ldrStored = false;
        bool _ldrLinearOutput = false;
        Matrix4 _viewProjectionMatrix = Matrix4::identity();
        Vector3 _planePoint = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 _planeNormal = Vector3(0.0f, 1.0f, 0.0f);
        bool _obliqueClipping = true;
        float _clipBias = 0.05f;
        bool _projectionInstalled = false;
        bool _warnedNoSceneCamera = false;

        std::shared_ptr<Texture> _texture;
        std::shared_ptr<RenderTarget> _renderTarget;
        // In the camera's view space (nx, ny, nz, d).
        std::array<float, 4> _viewSpaceClipPlane = {0.0f, 0.0f, 0.0f, 0.0f};
    };
}

REGISTER_SCRIPT(visutwin::canvas::PlanarRenderer, "PlanarRenderer")
