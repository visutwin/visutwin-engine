// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 14.07.2026
//
#pragma once

#include <array>
#include <memory>
#include <vector>

#include "core/math/color.h"
#include "core/math/vector3.h"
#include "framework/ownedEntity.h"
#include "scene/graphics/envBake.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class Engine;
    class Entity;
    class RenderTarget;
    class Texture;

    /**
     * @brief Runtime scene-capture reflection probe (dynamic cubemap bake).
     * @ingroup group_framework
     *
     * Renders the scene into a cubemap with six face cameras and installs it as the scene
     * reflection probe. The face cameras must render before the main camera: **construct the
     * probe BEFORE the main camera**, or give the main camera a higher priority.
     *
     * Mips are averaged in linear space (AGENTS.md, ReflectionProbe). DEVIATION: a single
     * scene-wide probe.
     */
    class ReflectionProbe
    {
    public:
        /// `hdr`: half-float cubes of LINEAR colour, so bright reflections keep their brightness;
        /// otherwise (or where half-float cannot render) RGBA8 gamma-encoded.
        explicit ReflectionProbe(Engine* engine, int faceSize = 128, bool hdr = false);

        [[nodiscard]] bool hdr() const { return _hdr; }

        /// Default black: the sky behind a room's windows.
        void setClearColor(const Color& color);
        ~ReflectionProbe();

        ReflectionProbe(const ReflectionProbe&) = delete;
        ReflectionProbe& operator=(const ReflectionProbe&) = delete;

        /// World-space capture origin, also the box-projection centre.
        void setPosition(const Vector3& worldPosition);

        /// Parallax-correction box in world space and whether to box-project.
        void setBox(const Vector3& boxMin, const Vector3& boxMax, bool boxProjection = true);

        void setIntensity(float intensity);

        void setNearFar(float nearClip, float farClip);

        /// Which layers the probe captures (default WORLD + SKYBOX).
        void setLayers(const std::vector<int>& layers);

        /// Of the capture cameras; default TONEMAP_INHERIT.
        void setToneMapping(int toneMapping);

        /// False captures once, then disables the face cameras.
        void setDynamic(bool dynamic);

        /// Force a (re)capture on the next update, even in one-shot mode.
        void requestBake();

        /// Once per frame AFTER engine->render(): rebuilds the mips and installs the probe.
        void update();

        Texture* cubemap() const { return _cube.get(); }

        // The owning pointer, for APIs that take a shared_ptr (reprojectTexture).
        const std::shared_ptr<Texture>& cubemapShared() const { return _cube; }

    private:
        void applyProbe();
        void setCapturingEnabled(bool enabled);

        Engine* _engine = nullptr;

        std::shared_ptr<Texture> _capture;   // level 0 only: what the face cameras render into
        std::shared_ptr<Texture> _cube;      // mipmapped, filled from _capture by update()
        CubeMipsCache _mipCache;
        std::vector<std::shared_ptr<RenderTarget>> _faceTargets;

        OwnedEntity _node;
        std::array<Entity*, 6> _faceEntities{};
        std::array<CameraComponent*, 6> _faceCameras{};

        Vector3 _position{0.0f, 0.0f, 0.0f};
        Vector3 _boxMin{-1.0f, -1.0f, -1.0f};
        Vector3 _boxMax{1.0f, 1.0f, 1.0f};
        bool _boxProjection = true;
        float _intensity = 1.0f;

        bool _dynamic = true;
        bool _hdr = false;
        bool _capturing = true;   // face cameras currently enabled
        bool _installed = false;  // probe installed on the scene
    };
}
