// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 16.10.2026
//
// A light-driven lens flare as a camera frame effect: each LensFlare places its look's shapes
// (from one texture-array shape library) along the axis from its source through the screen
// centre, fading with the GPU-measured occlusion of the source, the screen edge, the distance
// and a spot cone. Drawn at `scale` and added at the hdr compose slot; debug view "lensflare".
//
// DEVIATIONS: the occlusion fade advances by the world's time, so it pauses with the world; a
// flare follows an Entity rather than any graph node; the elements are placed on the CPU each
// frame.
//
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "cameraFrameEffect.h"
#include "core/math/color.h"
#include "core/math/vector3.h"
#include "framework/destroyWatch.h"

namespace visutwin::canvas
{
    class Entity;
    class LightComponent;
    class RenderTarget;
    class VertexBuffer;

    /// One shape placed on the axis from the flare's source through the screen centre.
    struct LensFlareElement
    {
        std::string shape;
        /// Along the axis: 0 the source, 1 the screen centre, 2 mirrored; negative beyond the source.
        float offset = 0.0f;
        /// Height, as a fraction of the screen height.
        float size = 0.1f;
        /// Width relative to height.
        float aspect = 1.0f;
        /// Degrees.
        float rotation = 0.0f;
        /// Aligns the element with the axis, for streaks.
        bool autoRotate = false;
        /// Linear.
        Color color{1.0f, 1.0f, 1.0f, 1.0f};
        float intensity = 1.0f;
        /// Copies spread along the axis around the offset: a train of ghosts.
        int count = 1;
        /// Spread of the copies, in offset units.
        float spread = 0.0f;
    };

    /// The look of a lens flare, shared by any number of flares.
    struct LensFlareLook
    {
        std::vector<LensFlareElement> elements;
    };

    /// What a flare follows: a light (direction for directional, position otherwise; a spot also
    /// limits it to its cone), else the entity, the position, then the direction.
    struct LensFlareSource
    {
        LightComponent* light = nullptr;
        Entity* entity = nullptr;
        std::optional<Vector3> position;
        std::optional<Vector3> direction;
    };

    /// A look placed in the world. Settings are read every frame; the look's elements are rebuilt on
    /// setLook (call it again after editing them).
    class LensFlare
    {
    public:
        explicit LensFlare(std::shared_ptr<const LensFlareLook> look = nullptr, const LensFlareSource& source = {});

        bool enabled = true;
        float intensity = 1.0f;
        /// Linear.
        Color color{1.0f, 1.0f, 1.0f, 1.0f};
        float scale = 1.0f;
        bool useLightColor = true;
        /// Scales with the light's intensity (its luminance under physical units).
        bool useLightIntensity = true;
        /// The radius tested against the scene depth, in screen heights; the flare fades with the covered
        /// fraction.
        float occlusionRadius = 0.02f;
        /// Seconds the visibility takes to follow a change; 0 follows at once.
        float occlusionFade = 0.15f;
        /// Moves the depth test towards the camera, in world units, so the light's own geometry does not
        /// cover its flare.
        float occlusionOffset = 0.0f;
        /// Edge band the flare fades over, as a fraction of half the screen.
        float edgeFade = 0.2f;
        bool allowOffScreen = true;
        /// Distance fade for a positional source, in world units; none unless fadeEnd > fadeStart.
        float fadeStart = 0.0f;
        float fadeEnd = 0.0f;

        [[nodiscard]] const std::shared_ptr<const LensFlareLook>& look() const { return _look; }
        void setLook(std::shared_ptr<const LensFlareLook> look);

        [[nodiscard]] const LensFlareSource& source() const { return _source; }
        /// A light's or entity's destruction clears it.
        void setSource(const LensFlareSource& source);

        [[nodiscard]] uint64_t version() const { return _version; }

    private:
        std::shared_ptr<const LensFlareLook> _look;
        LensFlareSource _source;
        DestroyWatch _lightWatch;
        DestroyWatch _entityWatch;
        uint64_t _version = 0;
    };

    /// The shape textures (shape in colour, coverage in alpha), copied at `resolution` (16-4096). A
    /// null texture leaves its layer empty.
    struct LensFlareShapeLibrary
    {
        int resolution = 512;
        /// Decode the shapes from sRGB as they are copied.
        bool srgb = true;
        std::vector<std::pair<std::string, Texture*>> shapes;
    };

    class LensFlareEffect final : public CameraFrameEffect
    {
    public:
        static constexpr int kMaxFlares = 32;

        LensFlareEffect();
        ~LensFlareEffect() override;

        /// 0 turns the effect off.
        float intensity = 1.0f;
        /// Resolution relative to the scene's, 0.1-1.
        float scale = 0.5f;

        /// Nothing is drawn until set. Copied at the next frame: set it again after editing it or once a
        /// texture has loaded.
        void setShapes(LensFlareShapeLibrary library);
        [[nodiscard]] const LensFlareShapeLibrary& shapes() const { return _library; }

        /// Drawn from the next frame; only the first kMaxFlares are drawn.
        void add(const std::shared_ptr<LensFlare>& flare);
        void remove(const std::shared_ptr<LensFlare>& flare);
        [[nodiscard]] const std::vector<std::shared_ptr<LensFlare>>& flares() const { return _flares; }

        /// Enabled, with a positive intensity and a flare.
        [[nodiscard]] bool active() const override;
        [[nodiscard]] bool ownsPasses() const override { return true; }
        [[nodiscard]] std::string buildKey() const override;
        void createPasses(const CameraFrameEffectResources& resources, CameraFrameEffectPasses& passes) override;
        void destroyPasses() override;
        void update() override;
        void frameUpdate(const CameraFrameEffectContext& context) override;

        /// Per drawn flare this frame: the source in NDC (y up), the fade (all but occlusion), whether
        /// on screen, and the occlusion test depth.
        struct FlareState
        {
            float x = 0.0f;
            float y = 0.0f;
            float fade = 0.0f;
            bool inFront = false;
            bool onScreen = false;
            float sourceDepth = 0.0f;
            Color color{0.0f, 0.0f, 0.0f, 1.0f};
        };
        [[nodiscard]] const std::vector<FlareState>& flareStates() const { return _states; }
        [[nodiscard]] int elementCount() const { return static_cast<int>(_elements.size()); }
        [[nodiscard]] int drawnElementCount() const { return _drawnElements; }
        /// The flare texture, the shape library, and a name's layer (-1).
        [[nodiscard]] Texture* flareTexture() const { return _flareTexture.get(); }
        [[nodiscard]] Texture* shapeTexture() const { return _shapeTexture.get(); }
        [[nodiscard]] int shapeLayer(const std::string& name) const;

    private:
        class Pass;
        class Geometry;

        struct ElementInstance
        {
            int flare = 0;
            int layer = 0;
            float offset = 0.0f;
            float size = 0.1f;
            float aspect = 1.0f;
            float rotation = 0.0f;   // radians
            bool autoRotate = false;
            float r = 1.0f, g = 1.0f, b = 1.0f;   // colour x intensity
        };

        void rebuildElements();
        [[nodiscard]] int libraryLayers() const;
        [[nodiscard]] int libraryResolution() const;

        std::vector<std::shared_ptr<LensFlare>> _flares;
        LensFlareShapeLibrary _library;
        bool _shapesDirty = true;
        uint64_t _shapesVersion = 0;

        std::vector<ElementInstance> _elements;
        std::string _builtKey;
        std::vector<FlareState> _states;
        int _drawnElements = 0;

        std::shared_ptr<Texture> _shapeTexture;
        std::vector<std::shared_ptr<RenderTarget>> _shapeTargets;
        std::vector<std::shared_ptr<Pass>> _shapePasses;
        std::array<std::shared_ptr<Texture>, 2> _visibility{};
        std::array<std::shared_ptr<RenderTarget>, 2> _visibilityTargets{};
        int _visibilityIndex = 0;
        bool _firstMeasurement = true;
        std::shared_ptr<Texture> _flareTexture;
        std::shared_ptr<RenderTarget> _flareTarget;
        std::shared_ptr<Pass> _occlusionPass;
        std::shared_ptr<Pass> _spritePass;
        std::unique_ptr<Geometry> _occlusionGeometry;
        std::unique_ptr<Geometry> _spriteGeometry;
        std::shared_ptr<GraphicsDevice> _device;
        Texture* _depth = nullptr;
    };
}
