// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
#include "hillaireAtmosphere.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "core/math/matrix4.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "scene/camera.h"
#include "scene/frameGraph.h"
#include "scene/graphNode.h"
#include "scene/scene.h"

namespace visutwin::canvas
{
    /// One table's quad pass: a variant of atmosphere-lut over the transmittance and multiple
    /// scattering tables, with the uniforms set when the frame is built.
    class HillaireAtmosphere::LutPass final : public RenderPassShaderQuad
    {
    public:
        LutPass(const std::shared_ptr<GraphicsDevice>& device, std::string variant,
            const std::shared_ptr<RenderTarget>& target)
            : RenderPassShaderQuad(device), _variant(std::move(variant))
        {
            _name = "RenderPassAtmosphere:" + _variant;
            init(target);
        }

        void setInputs(Texture* transmittance, Texture* multiScattering)
        {
            _transmittance = transmittance;
            _multiScattering = multiScattering;
        }

        void setUniforms(const Uniforms& uniforms) { _uniforms = uniforms; }

        void prepareShaders() override
        {
            if (!shader()) {
                useSlangShader("atmosphere-lut", _variant);
            }
        }

        void execute() override
        {
            prepareShaders();
            if (!shader()) {
                return;
            }
            setQuadTextureBinding(0, _transmittance);
            setQuadTextureBinding(1, _multiScattering);
            setQuadUniforms(_uniforms);
            RenderPassShaderQuad::execute();
        }

    private:
        std::string _variant;
        Texture* _transmittance = nullptr;
        Texture* _multiScattering = nullptr;
        Uniforms _uniforms{};
    };

    HillaireAtmosphere::HillaireAtmosphere(const std::shared_ptr<GraphicsDevice>& device) : _device(device)
    {
    }

    HillaireAtmosphere::~HillaireAtmosphere()
    {
        // The device keeps the tables by lane only; none may be named once they are freed.
        if (_device) {
            _device->setAtmosphereLuts(nullptr, nullptr, nullptr, 0.0f, 1.0f);
        }
    }

    void HillaireAtmosphere::createTables()
    {
        if (_transmittance.texture) {
            return;
        }
        GraphicsDevice* device = _device.get();
        _transmittance = createColorTarget(device, "AtmosphereTransmittance", PixelFormat::PIXELFORMAT_RGBA16F,
            kTransmittanceWidth, kTransmittanceHeight);
        _multiScattering = createColorTarget(device, "AtmosphereMultiScattering", PixelFormat::PIXELFORMAT_RGBA16F,
            kMultiScatteringSize, kMultiScatteringSize);
        _skyView = createColorTarget(device, "AtmosphereSkyView", PixelFormat::PIXELFORMAT_RGBA16F,
            kSkyViewWidth, kSkyViewHeight);
        _transmittancePass = std::make_shared<LutPass>(_device, "transmittance", _transmittance.target);
        _multiScatteringPass = std::make_shared<LutPass>(_device, "multiscattering", _multiScattering.target);
        _skyViewPass = std::make_shared<LutPass>(_device, "sky-view", _skyView.target);
        _multiScatteringPass->setInputs(_transmittance.texture.get(), nullptr);
        _skyViewPass->setInputs(_transmittance.texture.get(), _multiScattering.texture.get());
    }

    HillaireAtmosphere::Uniforms HillaireAtmosphere::uniformsFor(const Scene& scene)
    {
        const AtmosphereUniforms& block = scene.atmosphereUniforms();
        const HillaireAtmosphereSettings& settings = scene.hillaireAtmosphere();
        Uniforms u{};
        u.radii[0] = block.planetRadius;
        u.radii[1] = std::max(block.atmosphereRadius, block.planetRadius + 1.0f);
        u.radii[2] = block.sunIntensity;
        u.radii[3] = std::max(settings.multipleScattering, 0.0f);
        for (int i = 0; i < 3; ++i) {
            u.rayleigh[i] = block.rayleighScattering[i];
        }
        u.rayleigh[3] = std::max(block.rayleighScaleHeight, 1.0f);
        u.mie[0] = block.mieScattering;
        u.mie[1] = std::max(settings.mieAbsorption, 0.0f);
        u.mie[2] = std::max(block.mieScaleHeight, 1.0f);
        u.mie[3] = std::clamp(block.mieAnisotropy, -0.999f, 0.999f);
        u.ozone[0] = settings.ozoneAbsorption.getX();
        u.ozone[1] = settings.ozoneAbsorption.getY();
        u.ozone[2] = settings.ozoneAbsorption.getZ();
        u.ozone[3] = settings.ozoneAltitude;
        u.ground[0] = settings.groundAlbedo.r;
        u.ground[1] = settings.groundAlbedo.g;
        u.ground[2] = settings.groundAlbedo.b;
        u.ground[3] = std::max(settings.ozoneHalfWidth, 1.0f);
        for (int i = 0; i < 3; ++i) {
            u.camera[i] = -block.planetCenter[i];
        }
        const float sunLength = std::sqrt(block.sunDirection[0] * block.sunDirection[0] +
            block.sunDirection[1] * block.sunDirection[1] + block.sunDirection[2] * block.sunDirection[2]);
        for (int i = 0; i < 3; ++i) {
            u.sun[i] = sunLength > 0.0f ? block.sunDirection[i] / sunLength : (i == 1 ? 1.0f : 0.0f);
        }
        u.sun[3] = std::max(settings.aerialDepth, 1.0f);
        Matrix4::identity().store(u.rayFromClip);
        return u;
    }

    void HillaireAtmosphere::addPasses(FrameGraph& graph, const Scene& scene, const std::vector<Camera*>& cameras,
        const bool precompile)
    {
        ++_frame;
        _passesAdded = 0;
        createTables();
        const Uniforms uniforms = uniformsFor(scene);

        // The two tables of the medium alone, rebuilt only when it changes.
        std::array<float, 20> medium{};
        medium[0] = uniforms.radii[0];
        medium[1] = uniforms.radii[1];
        medium[2] = uniforms.radii[3];
        std::memcpy(&medium[3], uniforms.rayleigh, sizeof(uniforms.rayleigh));
        std::memcpy(&medium[7], uniforms.mie, sizeof(uniforms.mie));
        std::memcpy(&medium[11], uniforms.ozone, sizeof(uniforms.ozone));
        std::memcpy(&medium[15], uniforms.ground, sizeof(uniforms.ground));
        bool tablesChanged = false;
        if (!_tablesBuilt || medium != _builtMedium) {
            _tablesBuilt = !precompile;
            _builtMedium = medium;
            _transmittancePass->setUniforms(uniforms);
            _multiScatteringPass->setUniforms(uniforms);
            graph.addRenderPass(_transmittancePass);
            graph.addRenderPass(_multiScatteringPass);
            _passesAdded += 2;
            tablesChanged = true;
        }

        // The sky view holds the camera's height and the sun's zenith angle, nothing else of either.
        std::array<float, 23> skyView{};
        std::copy(medium.begin(), medium.end(), skyView.begin());
        const float cameraRadius = std::sqrt(uniforms.camera[0] * uniforms.camera[0] +
            uniforms.camera[1] * uniforms.camera[1] + uniforms.camera[2] * uniforms.camera[2]);
        skyView[20] = uniforms.radii[2];
        skyView[21] = cameraRadius;
        skyView[22] = cameraRadius > 0.0f ? (uniforms.camera[0] * uniforms.sun[0] + uniforms.camera[1] * uniforms.sun[1] +
            uniforms.camera[2] * uniforms.sun[2]) / cameraRadius : 0.0f;
        if (tablesChanged || !_skyViewBuilt || skyView != _builtSkyView) {
            _skyViewBuilt = !precompile;
            _builtSkyView = skyView;
            _skyViewPass->setUniforms(uniforms);
            graph.addRenderPass(_skyViewPass);
            ++_passesAdded;
        }

        for (Camera* camera : cameras) {
            if (!camera || camera->multiView() || !camera->node()) {
                continue;
            }
            Aerial& aerial = _aerial[camera];
            if (aerial.frame == _frame) {
                continue;
            }
            aerial.frame = _frame;
            if (!aerial.pass) {
                aerial.target = createColorTarget(_device.get(), "AtmosphereAerial", PixelFormat::PIXELFORMAT_RGBA16F,
                    kAerialSize * kAerialSlices, kAerialSize);
                aerial.pass = std::make_shared<LutPass>(_device, "aerial", aerial.target.target);
                aerial.pass->setInputs(_transmittance.texture.get(), _multiScattering.texture.get());
            }
            Uniforms cameraUniforms = uniforms;
            const Matrix4 viewProjection = camera->projectionMatrix() * camera->node()->worldTransform().inverse();
            viewProjection.inverse().store(cameraUniforms.rayFromClip);
            if (!tablesChanged && aerial.built &&
                std::memcmp(&cameraUniforms, &aerial.builtFrom, sizeof(Uniforms)) == 0) {
                continue;
            }
            aerial.built = !precompile;
            aerial.builtFrom = cameraUniforms;
            aerial.pass->setUniforms(cameraUniforms);
            graph.addRenderPass(aerial.pass);
            ++_passesAdded;
        }

        // A camera not seen for a while gives its volume back.
        std::erase_if(_aerial, [this](const auto& entry) { return entry.second.frame + 120 < _frame; });
    }

    Texture* HillaireAtmosphere::aerialLut(const Camera* camera) const
    {
        const auto it = _aerial.find(camera);
        return it != _aerial.end() && it->second.frame == _frame ? it->second.target.texture.get() : nullptr;
    }

    bool HillaireAtmosphere::bind(GraphicsDevice& device, const Camera* camera, const Scene& scene) const
    {
        const HillaireAtmosphereSettings& settings = scene.hillaireAtmosphere();
        Texture* aerial = settings.aerialPerspective ? aerialLut(camera) : nullptr;
        device.setAtmosphereLuts(transmittanceLut(), skyViewLut(), aerial, std::max(settings.aerialDepth, 1.0f),
            std::max(settings.metresPerUnit, 0.0f));
        return aerial != nullptr;
    }
}
