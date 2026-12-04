// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
#pragma once

#include <array>
#include <memory>
#include <unordered_map>

#include "colorTarget.h"
#include "renderPassShaderQuad.h"

namespace visutwin::canvas
{
    class Camera;
    class FrameGraph;
    class GraphicsDevice;
    class Scene;

    /**
     * The tables of the Hillaire atmosphere (Scene::setAtmosphereModel, AtmosphereModel::Hillaire)
     * and the passes that build them (the program atmosphere-lut): transmittance and multiple
     * scattering whenever the medium changes, the sky view every frame, and an aerial-perspective
     * volume per camera every frame. ARCHITECTURE.md, atmosphere.
     */
    class HillaireAtmosphere
    {
    public:
        // The tables' sizes; vtatmosphere.slang's constants: change both.
        static constexpr int kTransmittanceWidth = 256;
        static constexpr int kTransmittanceHeight = 64;
        static constexpr int kMultiScatteringSize = 32;
        static constexpr int kSkyViewWidth = 192;
        static constexpr int kSkyViewHeight = 108;
        /// The aerial volume's slices are kAerialSize x kAerialSize, side by side along x.
        static constexpr int kAerialSize = 32;
        static constexpr int kAerialSlices = 32;

        /// AtmosphereLutUniforms in the program.
        struct Uniforms
        {
            float radii[4];
            float rayleigh[4];
            float mie[4];
            float ozone[4];
            float ground[4];
            float camera[4];
            float sun[4];
            float rayFromClip[16];
        };

        explicit HillaireAtmosphere(const std::shared_ptr<GraphicsDevice>& device);
        ~HillaireAtmosphere();

        /// Adds this frame's table passes to `graph`, each only when what it is built from changed:
        /// transmittance and multiple scattering (the medium), the sky view (and the camera's height
        /// and the sun), and the aerial volume of each of `cameras` (and that camera's view; a
        /// multi-view camera gets none). Every camera's transform must be final. A `precompile`
        /// frame's passes only build pipelines, so they leave every table to be built again.
        void addPasses(FrameGraph& graph, const Scene& scene, const std::vector<Camera*>& cameras,
            bool precompile = false);

        /// Hands the device the tables `camera` draws with; its aerial volume only if it was among
        /// this frame's cameras. Returns whether it has one.
        bool bind(GraphicsDevice& device, const Camera* camera, const Scene& scene) const;

        [[nodiscard]] Texture* transmittanceLut() const { return _transmittance.texture.get(); }
        [[nodiscard]] Texture* multiScatteringLut() const { return _multiScattering.texture.get(); }
        [[nodiscard]] Texture* skyViewLut() const { return _skyView.texture.get(); }
        /// The camera's aerial volume, or null when it was not among this frame's cameras.
        [[nodiscard]] Texture* aerialLut(const Camera* camera) const;

        /// How many table passes the last addPasses added.
        [[nodiscard]] int passesAdded() const { return _passesAdded; }

        /// The uniforms every pass of this frame shares, the camera's apart.
        [[nodiscard]] static Uniforms uniformsFor(const Scene& scene);

    private:
        class LutPass;

        struct Aerial
        {
            ColorTarget target;
            std::shared_ptr<LutPass> pass;
            uint64_t frame = 0;
            // The uniforms the volume was built from.
            Uniforms builtFrom{};
            bool built = false;
        };

        void createTables();

        std::shared_ptr<GraphicsDevice> _device;
        ColorTarget _transmittance;
        ColorTarget _multiScattering;
        ColorTarget _skyView;
        std::shared_ptr<LutPass> _transmittancePass;
        std::shared_ptr<LutPass> _multiScatteringPass;
        std::shared_ptr<LutPass> _skyViewPass;
        std::unordered_map<const Camera*, Aerial> _aerial;
        // The medium the transmittance and multiple scattering tables were built for.
        std::array<float, 20> _builtMedium{};
        bool _tablesBuilt = false;
        // The medium, the sun's intensity, the camera's radius and the sun's zenith cosine.
        std::array<float, 23> _builtSkyView{};
        bool _skyViewBuilt = false;
        uint64_t _frame = 0;
        int _passesAdded = 0;
    };
}
