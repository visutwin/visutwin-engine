// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.12.2026
//
// The Hillaire atmosphere through the engine on this build's real device, against a CPU model of
// the same integrals in double precision: texels of the transmittance, multiple scattering,
// sky-view and aerial-perspective tables, then the frame itself, the sky above a wall and the air
// in front of a black wall 10 km away. Label `gpu`.
// This executable carries the metal-cpp implementation unit.
#ifdef VISUTWIN_HAS_METAL
#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#include <QuartzCore/QuartzCore.hpp>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "core/math/halfFloat.h"
#include "core/math/vector4.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "platform/graphics/graphicsDeviceCreate.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "scene/graphics/hillaireAtmosphere.h"
#include "scene/materials/standardMaterial.h"
#include "scene/renderer/forwardRenderer.h"
#include "scene/scene.h"
#include "support/check.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    constexpr int kSize = 128;
    constexpr double kPi = 3.14159265358979323846;

    struct V3
    {
        double x = 0.0, y = 0.0, z = 0.0;
        V3 operator+(const V3& o) const { return {x + o.x, y + o.y, z + o.z}; }
        V3 operator-(const V3& o) const { return {x - o.x, y - o.y, z - o.z}; }
        V3 operator*(const double s) const { return {x * s, y * s, z * s}; }
        V3 operator*(const V3& o) const { return {x * o.x, y * o.y, z * o.z}; }
        V3 operator/(const V3& o) const { return {x / o.x, y / o.y, z / o.z}; }
        [[nodiscard]] double dot(const V3& o) const { return x * o.x + y * o.y + z * o.z; }
        [[nodiscard]] double length() const { return std::sqrt(dot(*this)); }
    };

    V3 expV(const V3& v) { return {std::exp(v.x), std::exp(v.y), std::exp(v.z)}; }

    /// The model atmosphere-lut.slang integrates, in double precision, from the uniforms the
    /// engine hands its passes.
    struct Model
    {
        double rg, rt, sun, ms;
        V3 rayleigh;
        double rayleighH, mie, mieAbsorption, mieH, g;
        V3 ozone;
        double ozoneCentre, ozoneHalfWidth;
        V3 albedo;
        V3 camera;
        V3 sunDir;
        double aerialDepth;

        explicit Model(const HillaireAtmosphere::Uniforms& u)
        {
            rg = u.radii[0];
            rt = u.radii[1];
            sun = u.radii[2];
            ms = u.radii[3];
            rayleigh = {u.rayleigh[0], u.rayleigh[1], u.rayleigh[2]};
            rayleighH = u.rayleigh[3];
            mie = u.mie[0];
            mieAbsorption = u.mie[1];
            mieH = u.mie[2];
            g = u.mie[3];
            ozone = {u.ozone[0], u.ozone[1], u.ozone[2]};
            ozoneCentre = u.ozone[3];
            ozoneHalfWidth = u.ground[3];
            albedo = {u.ground[0], u.ground[1], u.ground[2]};
            camera = {u.camera[0], u.camera[1], u.camera[2]};
            sunDir = {u.sun[0], u.sun[1], u.sun[2]};
            aerialDepth = u.sun[3];
        }

        struct Medium
        {
            V3 rayleigh;
            double mie;
            V3 scattering;
            V3 extinction;
        };

        [[nodiscard]] Medium medium(const double r) const
        {
            const double h = std::max(r - rg, 0.0);
            const double dr = std::exp(-h / rayleighH);
            const double dm = std::exp(-h / mieH);
            const double dozone = std::max(0.0, 1.0 - std::abs(h - ozoneCentre) / std::max(ozoneHalfWidth, 1.0));
            Medium m;
            m.rayleigh = rayleigh * dr;
            m.mie = mie * dm;
            m.scattering = m.rayleigh + V3{m.mie, m.mie, m.mie};
            const double absorption = mieAbsorption * dm;
            m.extinction = m.scattering + V3{absorption, absorption, absorption} + ozone * dozone;
            return m;
        }

        [[nodiscard]] bool hitsGround(const double r, const double mu) const
        {
            return mu < 0.0 && r * r * (mu * mu - 1.0) + rg * rg >= 0.0;
        }

        static double farDistance(const double r, const double mu, const double radius)
        {
            return std::max(-r * mu + std::sqrt(std::max(r * r * (mu * mu - 1.0) + radius * radius, 0.0)), 0.0);
        }

        static double nearDistance(const double r, const double mu, const double radius)
        {
            return std::max(-r * mu - std::sqrt(std::max(r * r * (mu * mu - 1.0) + radius * radius, 0.0)), 0.0);
        }

        /// Transmittance to the top of the atmosphere, 40 midpoint steps as the table's pass.
        [[nodiscard]] V3 transmittance(const double r, const double mu) const
        {
            const double end = farDistance(r, mu, rt);
            const int steps = 40;
            const double dt = end / steps;
            V3 depth;
            for (int i = 0; i < steps; ++i) {
                const double t = (i + 0.5) * dt;
                depth = depth + medium(std::sqrt(t * t + 2.0 * r * mu * t + r * r)).extinction * dt;
            }
            return expV(depth * -1.0);
        }

        struct Segment
        {
            double start = 0.0, end = 0.0;
            bool ground = false;
        };

        [[nodiscard]] Segment segment(const V3& origin, const V3& dir) const
        {
            Segment s;
            const double r = origin.length();
            const double mu = origin.dot(dir) / r;
            if (r > rt) {
                const double d = r * r * (mu * mu - 1.0) + rt * rt;
                if (d < 0.0 || mu >= 0.0) {
                    return s;
                }
                s.start = -r * mu - std::sqrt(d);
            }
            s.ground = hitsGround(r, mu);
            s.end = s.ground ? nearDistance(r, mu, rg) : farDistance(r, mu, rt);
            return s;
        }

        struct Scattered
        {
            V3 inscattered;
            V3 transmittance{1.0, 1.0, 1.0};
            V3 multipleAsOne;
        };

        [[nodiscard]] Scattered integrate(const V3& origin, const V3& dir, const V3& sunTo, const double start,
            const double end, const int steps, const bool isotropic) const
        {
            const double c = dir.dot(sunTo);
            const double phaseR = 3.0 / (16.0 * kPi) * (1.0 + c * c);
            const double g2 = g * g;
            const double phaseM = 3.0 / (8.0 * kPi) * ((1.0 - g2) * (1.0 + c * c)) /
                ((2.0 + g2) * std::pow(std::max(1.0 + g2 - 2.0 * g * c, 1e-6), 1.5));
            Scattered result;
            const double span = std::max(end - start, 0.0);
            if (span <= 0.0) {
                return result;
            }
            const double dt = span / steps;
            for (int i = 0; i < steps; ++i) {
                const double t = start + (i + 0.5) * dt;
                const V3 p = origin + dir * t;
                const double len = p.length();
                const double r = std::max(len, rg);
                const V3 up = p * (1.0 / std::max(len, 1.0));
                const Medium m = medium(r);
                const V3 stepT = expV(m.extinction * -dt);
                const double muSun = up.dot(sunTo);
                const V3 sunT = hitsGround(r, muSun) ? V3{} : transmittance(r, muSun);
                V3 source;
                if (isotropic) {
                    source = m.scattering * sunT * (1.0 / (4.0 * kPi));
                    result.multipleAsOne = result.multipleAsOne +
                        result.transmittance * (m.scattering - m.scattering * stepT) / m.extinction;
                } else {
                    source = sunT * (m.rayleigh * phaseR + V3{m.mie, m.mie, m.mie} * phaseM) +
                        m.scattering * psi(r, muSun) * ms;
                }
                result.inscattered = result.inscattered + result.transmittance * (source - source * stepT) / m.extinction;
                result.transmittance = result.transmittance * stepT;
            }
            return result;
        }

        [[nodiscard]] V3 ground(const V3& origin, const V3& dir, const V3& sunTo, const Segment& s,
            const V3& throughput) const
        {
            const V3 p = origin + dir * s.end;
            const V3 n = p * (1.0 / p.length());
            const double muSun = n.dot(sunTo);
            return throughput * transmittance(rg, muSun) * albedo * (std::max(muSun, 0.0) / kPi);
        }

        /// The multiple scattering table's value, computed directly.
        [[nodiscard]] V3 psi(const double r, const double muSun) const
        {
            const V3 origin{0.0, r, 0.0};
            const V3 sunTo{std::sqrt(std::max(1.0 - muSun * muSun, 0.0)), muSun, 0.0};
            V3 second;
            V3 asOne;
            for (int k = 0; k < 64; ++k) {
                const double z = 1.0 - (2.0 * k + 1.0) / 64.0;
                const double phi = k * 2.39996323;
                const double s = std::sqrt(std::max(1.0 - z * z, 0.0));
                const V3 dir{s * std::cos(phi), z, s * std::sin(phi)};
                const Segment seg = segment(origin, dir);
                const Scattered sc = integrate(origin, dir, sunTo, seg.start, seg.end, 20, true);
                V3 l = sc.inscattered;
                if (seg.ground) {
                    l = l + ground(origin, dir, sunTo, seg, sc.transmittance);
                }
                second = second + l * (1.0 / 64.0);
                asOne = asOne + sc.multipleAsOne * (1.0 / 64.0);
            }
            return second / V3{std::max(1.0 - asOne.x, 1e-4), std::max(1.0 - asOne.y, 1e-4),
                std::max(1.0 - asOne.z, 1e-4)};
        }

        /// The sky toward `dir` (world) from the camera, 32 steps as the sky-view table's pass.
        [[nodiscard]] V3 sky(const V3& dir) const
        {
            const V3 origin = camera;
            const Segment seg = segment(origin, dir);
            const Scattered sc = integrate(origin, dir, sunDir, seg.start, seg.end, 32, false);
            V3 l = sc.inscattered;
            if (seg.ground && seg.end > seg.start) {
                l = l + ground(origin, dir, sunDir, seg, sc.transmittance);
            }
            return l * sun;
        }

        /// In-scattering and mean transmittance over `distance` along `dir` from where the ray enters
        /// the air (the camera, inside it), ending at the ground.
        [[nodiscard]] std::array<double, 4> air(const V3& dir, const double distance, const int steps) const
        {
            const double r = camera.length();
            const double mu = camera.dot(dir) / r;
            if (r > rt && (mu >= 0.0 || r * r * (mu * mu - 1.0) + rt * rt < 0.0)) {
                return {0.0, 0.0, 0.0, 1.0};
            }
            const double start = r > rt ? nearDistance(r, mu, rt) : 0.0;
            const double limit = hitsGround(r, mu) ? nearDistance(r, mu, rg) : farDistance(r, mu, rt);
            const double end = std::min(start + distance, limit);
            const Scattered sc = integrate(camera, dir, sunDir, std::min(start, end), end, steps, false);
            return {sc.inscattered.x * sun, sc.inscattered.y * sun, sc.inscattered.z * sun,
                (sc.transmittance.x + sc.transmittance.y + sc.transmittance.z) / 3.0};
        }
    };

    double texelToUnit(const double u, const double n) { return (u - 0.5 / n) / (1.0 - 1.0 / n); }

    struct HalfImage
    {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> bytes;

        [[nodiscard]] std::array<double, 4> at(const int x, const int y) const
        {
            std::array<double, 4> v{};
            for (int c = 0; c < 4; ++c) {
                uint16_t h = 0;
                std::memcpy(&h, bytes.data() + (static_cast<size_t>(y) * width + x) * 8 + c * 2, 2);
                v[c] = halfToFloat(h);
            }
            return v;
        }
    };

    HalfImage readHalf(Texture* texture)
    {
        HalfImage image;
        if (texture && texture->read(image.bytes)) {
            image.width = static_cast<int>(texture->width());
            image.height = static_cast<int>(texture->height());
        }
        return image;
    }

    /// Worst relative difference of the rgb channels, over `floor` for values near zero.
    double relative(const std::array<double, 4>& gpu, const V3& cpu, const double floor)
    {
        const double c[3] = {cpu.x, cpu.y, cpu.z};
        double worst = 0.0;
        for (int i = 0; i < 3; ++i) {
            worst = std::max(worst, std::abs(gpu[i] - c[i]) / std::max(std::abs(c[i]), floor));
        }
        return worst;
    }

    double srgbToLinear(const double c)
    {
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    }

    std::string show(const V3& v)
    {
        return "(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.z) + ")";
    }

    std::string show(const std::array<double, 4>& v)
    {
        return "(" + std::to_string(v[0]) + ", " + std::to_string(v[1]) + ", " + std::to_string(v[2]) + ", " +
            std::to_string(v[3]) + ")";
    }
}

int main()
{
    const Backend backend = defaultBackend();
    if (backend == Backend::Metal) {
        SDL_SetHint(SDL_HINT_RENDER_DRIVER, "metal");
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << '\n';
        return 1;
    }
    const SDL_WindowFlags flags = SDL_WINDOW_HIDDEN | (backend == Backend::Vulkan ? SDL_WINDOW_VULKAN : SDL_WINDOW_METAL);
    SDL_Window* window = SDL_CreateWindow("atmosphere", 64, 64, flags);
    SDL_Renderer* renderer = backend == Backend::Metal ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!window || (backend == Backend::Metal && !renderer)) {
        std::cerr << "window or renderer failed: " << SDL_GetError() << '\n';
        return 1;
    }

    {
        GraphicsDeviceOptions deviceOptions;
        deviceOptions.backend = backend;
        deviceOptions.window = window;
        if (renderer) {
            deviceOptions.swapChain = SDL_GetRenderMetalLayer(renderer);
        }
        std::shared_ptr<GraphicsDevice> device = createGraphicsDevice(deviceOptions);
        check(device != nullptr, std::string("a ") + backendName(backend) + " device is created");
        if (!device) {
            return finish("atmosphere");
        }
        auto engine = makeTestEngine<RenderComponentSystem, CameraComponentSystem>(device);
        Scene* scene = engine->scene().get();

        // Earth's defaults, the camera 8 km up (the ray to the wall meets it before the ground), the
        // sun behind and to the right of the view.
        AtmosphereUniforms block;
        block.planetCenter[1] = -(block.planetRadius + 8000.0f);
        block.sunIntensity = 5.0f;
        const float sun[3] = {0.6f, 0.4f, 0.5f};
        const float sunLength = std::sqrt(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
        for (int i = 0; i < 3; ++i) {
            block.sunDirection[i] = sun[i] / sunLength;
        }
        scene->setAtmosphereUniforms(block);
        scene->setAtmosphereModel(AtmosphereModel::Hillaire);
        scene->hillaireAtmosphere().metresPerUnit = 100.0f;
        scene->setAtmosphereEnabled(true);

        TextureOptions colourOptions;
        colourOptions.name = "atmosphere-colour";
        colourOptions.width = kSize;
        colourOptions.height = kSize;
        colourOptions.format = PixelFormat::PIXELFORMAT_RGBA8;
        colourOptions.mipmaps = false;
        auto colour = std::make_shared<Texture>(device.get(), colourOptions);
        RenderTargetOptions targetOptions;
        targetOptions.graphicsDevice = device.get();
        targetOptions.colorBuffer = colour.get();
        targetOptions.depth = true;
        targetOptions.name = "atmosphere-target";
        const auto target = device->createRenderTarget(targetOptions);

        // The camera at the origin looking down -Z, 90 degrees vertically.
        auto* cameraEntity = addTo(engine->root(), newEntity(engine.get(), "camera"));
        auto* cameraComponent = static_cast<CameraComponent*>(cameraEntity->addComponent<CameraComponent>());
        Camera* camera = cameraComponent->camera();
        camera->setFov(90.0f);
        camera->setNearClip(0.5f);
        camera->setFarClip(1000.0f);
        camera->setRenderTarget(target);

        // A black, unlit-by-anything wall filling the lower half, its face at z = -99.5 (9.95 km).
        auto material = std::make_shared<StandardMaterial>();
        material->setDiffuse(Color(0.0f, 0.0f, 0.0f, 1.0f));
        auto* wall = addTo(engine->root(), newEntity(engine.get(), "wall"));
        wall->setLocalPosition(0.0f, -150.0f, -100.0f);
        wall->setLocalScale(2000.0f, 300.0f, 1.0f);
        auto* wallRender = static_cast<RenderComponent*>(wall->addComponent<RenderComponent>());
        wallRender->setType("box");
        wallRender->setMaterial(material.get());

        engine->setDeferUnreadyDraws(false);
        engine->start();
        const auto frame = [&] {
            engine->update(1.0f / 60.0f);
            engine->render();
        };
        frame();
        frame();
        const auto& atmosphere = engine->renderer()->hillaireAtmosphere();
        check(atmosphere != nullptr, "the renderer made the atmosphere's tables");
        if (!atmosphere) {
            engine->destroy();
            return finish("atmosphere");
        }
        const Model model(HillaireAtmosphere::uniformsFor(*scene));

        std::cout << "\ntransmittance table\n";
        {
            const HalfImage image = readHalf(atmosphere->transmittanceLut());
            const double h = std::sqrt(model.rt * model.rt - model.rg * model.rg);
            double worst = 0.0;
            for (const int x : {0, 64, 128, 200, 255}) {
                for (const int y : {0, 20, 40, 63}) {
                    const double u = (x + 0.5) / HillaireAtmosphere::kTransmittanceWidth;
                    const double v = (y + 0.5) / HillaireAtmosphere::kTransmittanceHeight;
                    const double xr = texelToUnit(u, HillaireAtmosphere::kTransmittanceWidth);
                    const double yr = texelToUnit(v, HillaireAtmosphere::kTransmittanceHeight);
                    const double rho = h * yr;
                    const double r = std::sqrt(rho * rho + model.rg * model.rg);
                    const double dMin = model.rt - r;
                    const double d = dMin + xr * (rho + h - dMin);
                    const double mu = d <= 0.0 ? 1.0 : std::clamp((h * h - rho * rho - d * d) / (2.0 * r * d), -1.0, 1.0);
                    const V3 expected = model.transmittance(r, mu);
                    const auto got = image.width ? image.at(x, y) : std::array<double, 4>{};
                    worst = std::max(worst, relative(got, expected, 1e-3));
                }
            }
            check(image.width == HillaireAtmosphere::kTransmittanceWidth && worst < 0.01,
                "20 texels match the CPU integral to 1%: worst " + std::to_string(worst));
            // From the ground (row 0), straight up (x 0) loses little; along the horizon most of the blue.
            const auto up = image.at(0, 0);
            const auto horizon = image.at(255, 0);
            check(up[2] > 0.6 && horizon[2] < up[2] * 0.5, "the zenith keeps more than the horizon: " +
                show(up) + " against " + show(horizon));
        }

        std::cout << "\nmultiple scattering table\n";
        {
            const HalfImage image = readHalf(atmosphere->multiScatteringLut());
            double worst = 0.0;
            for (const auto& [x, y] : std::array<std::pair<int, int>, 4>{{{5, 0}, {16, 3}, {25, 10}, {31, 31}}}) {
                const double n = HillaireAtmosphere::kMultiScatteringSize;
                const double xs = std::clamp(texelToUnit((x + 0.5) / n, n), 0.0, 1.0);
                const double ys = std::clamp(texelToUnit((y + 0.5) / n, n), 0.0, 1.0);
                const double r = model.rg + ys * (model.rt - model.rg);
                const double muSun = xs * 2.0 - 1.0;
                const V3 expected = model.psi(r, muSun);
                const auto got = image.width ? image.at(x, y) : std::array<double, 4>{};
                const double diff = relative(got, expected, 1e-6);
                std::cout << "  texel (" << x << ", " << y << "): " << show(got) << " expected " << show(expected) << '\n';
                worst = std::max(worst, diff);
            }
            check(image.width == HillaireAtmosphere::kMultiScatteringSize && worst < 0.03,
                "4 texels match the CPU integral to 3%: worst " + std::to_string(worst));
        }

        std::cout << "\nsky-view table\n";
        {
            const HalfImage image = readHalf(atmosphere->skyViewLut());
            const double r = model.camera.length();
            const V3 up = model.camera * (1.0 / r);
            const double muSun = up.dot(model.sunDir);
            // The table's frame: up +Y, the sun in the xy plane; the CPU model's camera is on +Y too.
            const V3 sunLocal{std::sqrt(std::max(1.0 - muSun * muSun, 0.0)), muSun, 0.0};
            Model local = model;
            local.sunDir = sunLocal;
            double worst = 0.0;
            for (const auto& [x, y] : std::array<std::pair<int, int>, 5>{{{10, 20}, {96, 40}, {150, 52}, {50, 80}, {180, 100}}}) {
                const double u = std::clamp(texelToUnit((x + 0.5) / HillaireAtmosphere::kSkyViewWidth,
                    HillaireAtmosphere::kSkyViewWidth), 0.0, 1.0);
                const double v = std::clamp(texelToUnit((y + 0.5) / HillaireAtmosphere::kSkyViewHeight,
                    HillaireAtmosphere::kSkyViewHeight), 0.0, 1.0);
                const double beta = std::acos(std::sqrt(std::max(r * r - model.rg * model.rg, 0.0)) / r);
                const double horizonZenith = kPi - beta;
                double zenith;
                if (v < 0.5) {
                    double c = 1.0 - 2.0 * v;
                    zenith = horizonZenith * (1.0 - c * c);
                } else {
                    const double c = v * 2.0 - 1.0;
                    zenith = horizonZenith + beta * c * c;
                }
                const double azimuth = u * kPi;
                const V3 dir{std::sin(zenith) * std::cos(azimuth), std::cos(zenith), std::sin(zenith) * std::sin(azimuth)};
                const V3 expected = local.sky(dir);
                const auto got = image.width ? image.at(x, y) : std::array<double, 4>{};
                const double diff = relative(got, expected, 1e-3);
                std::cout << "  texel (" << x << ", " << y << "): " << show(got) << " expected " << show(expected) << '\n';
                worst = std::max(worst, diff);
            }
            check(image.width == HillaireAtmosphere::kSkyViewWidth && worst < 0.03,
                "5 texels, above and below the horizon, match the CPU integral to 3%: worst " + std::to_string(worst));
        }

        // The camera's rays as the aerial pass takes them.
        const Matrix4 viewProjection = camera->projectionMatrix() * camera->node()->worldTransform().inverse();
        const Matrix4 rayFromClip = viewProjection.inverse();
        const auto rayAt = [&](const double uvx, const double uvy) {
            const float nx = static_cast<float>(uvx * 2.0 - 1.0);
            const float ny = static_cast<float>(1.0 - uvy * 2.0);
            const Vector4 n = rayFromClip * Vector4(nx, ny, -1.0f, 1.0f);
            const Vector4 f = rayFromClip * Vector4(nx, ny, 1.0f, 1.0f);
            const V3 nearP{n.getX() / n.getW(), n.getY() / n.getW(), n.getZ() / n.getW()};
            const V3 farP{f.getX() / f.getW(), f.getY() / f.getW(), f.getZ() / f.getW()};
            const V3 d = farP - nearP;
            return d * (1.0 / d.length());
        };

        std::cout << "\naerial-perspective volume\n";
        {
            const HalfImage image = readHalf(atmosphere->aerialLut(camera));
            double worst = 0.0;
            for (const auto& [x, y, slice] : std::array<std::array<int, 3>, 4>{{{16, 16, 3}, {16, 20, 15}, {5, 28, 20},
                     {30, 2, 31}}}) {
                const double n = HillaireAtmosphere::kAerialSize;
                const V3 dir = rayAt((x + 0.5) / n, (y + 0.5) / n);
                const double w = (slice + 1.0) / HillaireAtmosphere::kAerialSlices;
                const auto expected = model.air(dir, model.aerialDepth * w * w, 8 + slice / 2);
                const auto got = image.width ? image.at(slice * HillaireAtmosphere::kAerialSize + x, y)
                                             : std::array<double, 4>{};
                std::cout << "  froxel (" << x << ", " << y << ") slice " << slice << ": " << show(got) << " expected "
                          << show(expected) << '\n';
                worst = std::max({worst, relative(got, V3{expected[0], expected[1], expected[2]}, 1e-3),
                    std::abs(got[3] - expected[3])});
            }
            check(image.width == HillaireAtmosphere::kAerialSize * HillaireAtmosphere::kAerialSlices && worst < 0.03,
                "4 froxels match the CPU integral to 3%: worst " + std::to_string(worst));
        }

        std::cout << "\nthe frame\n";
        std::vector<uint8_t> pixels;
        const auto pixelLinear = [&](const int x, const int y) {
            V3 v;
            if (pixels.size() >= static_cast<size_t>(kSize * kSize * 4)) {
                const uint8_t* p = pixels.data() + (static_cast<size_t>(y) * kSize + x) * 4;
                v = {srgbToLinear(p[0] / 255.0), srgbToLinear(p[1] / 255.0), srgbToLinear(p[2] / 255.0)};
            }
            return v;
        };
        colour->read(pixels);
        {
            // A sky pixel 30 degrees up, and a wall pixel 9.95 km away.
            const int skyX = kSize / 2;
            const int skyY = static_cast<int>((0.5 - 0.5 * std::tan(30.0 * kPi / 180.0)) * kSize);
            const V3 skyDir = rayAt((skyX + 0.5) / kSize, (skyY + 0.5) / kSize);
            const V3 expectedSky = model.sky(skyDir);
            const V3 gotSky = pixelLinear(skyX, skyY);
            const double skyDiff = relative({gotSky.x, gotSky.y, gotSky.z, 0.0}, expectedSky, 0.02);
            check(skyDiff < 0.05, "the sky 30 degrees up is the CPU's: " + show(gotSky) + " against " +
                show(expectedSky));

            const int wallX = kSize / 2 + 10;
            const int wallY = kSize * 3 / 4;
            const V3 wallDir = rayAt((wallX + 0.5) / kSize, (wallY + 0.5) / kSize);
            const double wallDistance = 99.5 / -wallDir.z * 100.0;
            const auto expectedAir = model.air(wallDir, wallDistance, 64);
            const V3 gotAir = pixelLinear(wallX, wallY);
            const double airDiff = relative({gotAir.x, gotAir.y, gotAir.z, 0.0},
                V3{expectedAir[0], expectedAir[1], expectedAir[2]}, 0.02);
            check(expectedAir[2] > 0.02 && airDiff < 0.06, "the black wall " + std::to_string(wallDistance / 1000.0) +
                " km away shows the air in front of it: " + show(gotAir) + " against " +
                show(V3{expectedAir[0], expectedAir[1], expectedAir[2]}));

            // Single scattering alone (no higher orders, ozone or ground) is the Nishita model's sky,
            // an independent implementation: they agree to the frame's 8 bits.
            const HillaireAtmosphereSettings full = scene->hillaireAtmosphere();
            scene->hillaireAtmosphere().multipleScattering = 0.0f;
            scene->hillaireAtmosphere().ozoneAbsorption = Vector3(0.0f, 0.0f, 0.0f);
            scene->hillaireAtmosphere().groundAlbedo = Color(0.0f, 0.0f, 0.0f, 1.0f);
            frame();
            colour->read(pixels);
            const V3 single = pixelLinear(skyX, skyY);
            scene->setAtmosphereModel(AtmosphereModel::Nishita);
            frame();
            colour->read(pixels);
            const V3 nishita = pixelLinear(skyX, skyY);
            check(relative({single.x, single.y, single.z, 0.0}, nishita, 0.02) < 0.04,
                "single scattering alone is the Nishita sky: " + show(single) + " against " + show(nishita));
            check(gotSky.z > single.z * 1.2, "and the higher orders, ozone and ground brighten it");
            scene->setAtmosphereModel(AtmosphereModel::Hillaire);
            scene->setHillaireAtmosphere(full);
            frame();

            // Each table is built again only when what it is built from changes.
            frame();
            const int still = atmosphere->passesAdded();
            colour->read(pixels);
            const V3 kept = pixelLinear(wallX, wallY);
            check(kept.x == gotAir.x && kept.y == gotAir.y && kept.z == gotAir.z,
                "a frame drawn from the tables of an earlier one is the same: " + show(kept));
            AtmosphereUniforms moved = scene->atmosphereUniforms();
            moved.sunDirection[0] *= 0.9f;
            scene->setAtmosphereUniforms(moved);
            frame();
            const int sunMoved = atmosphere->passesAdded();
            cameraEntity->setLocalEulerAngles(0.0f, 5.0f, 0.0f);
            frame();
            const int cameraTurned = atmosphere->passesAdded();
            scene->hillaireAtmosphere().groundAlbedo = Color(0.2f, 0.2f, 0.2f, 1.0f);
            frame();
            const int mediumChanged = atmosphere->passesAdded();
            check(still == 0 && sunMoved == 2 && cameraTurned == 1 && mediumChanged == 4,
                "a still frame builds no table, a moved sun the sky view and the volume, a turned camera "
                "its volume, a changed medium all four: " + std::to_string(still) + ", " + std::to_string(sunMoved) +
                ", " + std::to_string(cameraTurned) + ", " + std::to_string(mediumChanged));
            cameraEntity->setLocalEulerAngles(0.0f, 0.0f, 0.0f);
            frame();

            scene->hillaireAtmosphere().aerialPerspective = false;
            frame();
            colour->read(pixels);
            const V3 plain = pixelLinear(wallX, wallY);
            check(plain.x + plain.y + plain.z < 0.01, "and without aerial perspective it is black: " + show(plain));
            check(atmosphere->aerialLut(camera) == nullptr, "with no volume built for the camera");

            // From orbit, looking straight down: the slices measure the path from where the ray
            // enters the air and stop at the ground, so the slices past it hold the whole column.
            scene->hillaireAtmosphere().aerialPerspective = true;
            scene->hillaireAtmosphere().aerialDepth = 300000.0f;
            AtmosphereUniforms orbit = scene->atmosphereUniforms();
            orbit.planetCenter[0] = 0.0f;
            orbit.planetCenter[1] = -(orbit.planetRadius + 2000000.0f);
            orbit.planetCenter[2] = 0.0f;
            scene->setAtmosphereUniforms(orbit);
            cameraEntity->setLocalEulerAngles(-90.0f, 0.0f, 0.0f);
            frame();
            frame();
            const Model orbitModel(HillaireAtmosphere::uniformsFor(*scene));
            const Matrix4 orbitRays = (camera->projectionMatrix() * camera->node()->worldTransform().inverse()).inverse();
            const HalfImage image = readHalf(atmosphere->aerialLut(camera));
            double worst = 0.0;
            std::array<double, 4> deep{};
            std::array<double, 4> deeper{};
            for (const auto& [x, y, slice] : std::array<std::array<int, 3>, 4>{{{16, 16, 4}, {16, 16, 20}, {16, 16, 31},
                     {4, 26, 12}}}) {
                const double n = HillaireAtmosphere::kAerialSize;
                const float nx = static_cast<float>((x + 0.5) / n * 2.0 - 1.0);
                const float ny = static_cast<float>(1.0 - (y + 0.5) / n * 2.0);
                const Vector4 a = orbitRays * Vector4(nx, ny, -1.0f, 1.0f);
                const Vector4 b = orbitRays * Vector4(nx, ny, 1.0f, 1.0f);
                const V3 d{b.getX() / b.getW() - a.getX() / a.getW(), b.getY() / b.getW() - a.getY() / a.getW(),
                    b.getZ() / b.getW() - a.getZ() / a.getW()};
                const V3 dir = d * (1.0 / d.length());
                const double w = (slice + 1.0) / HillaireAtmosphere::kAerialSlices;
                const auto expected = orbitModel.air(dir, orbitModel.aerialDepth * w * w, 8 + slice / 2);
                const auto got = image.width ? image.at(slice * HillaireAtmosphere::kAerialSize + x, y)
                                             : std::array<double, 4>{};
                std::cout << "  orbit froxel (" << x << ", " << y << ") slice " << slice << ": " << show(got)
                          << " expected " << show(expected) << '\n';
                worst = std::max({worst, relative(got, V3{expected[0], expected[1], expected[2]}, 1e-3),
                    std::abs(got[3] - expected[3])});
                if (x == 16 && slice == 20) {
                    deep = got;
                } else if (x == 16 && slice == 31) {
                    deeper = got;
                }
            }
            check(image.width != 0 && worst < 0.03, "from orbit, 4 froxels match the CPU integral to 3%: worst " +
                std::to_string(worst));
            // (The two take 18 and 23 steps over the same column.)
            check(deep[2] > 0.0 && std::abs(deep[2] - deeper[2]) < 0.01 * deep[2] && std::abs(deep[3] - deeper[3]) < 0.005,
                "and past the ground the column stays what it was at the ground: " + show(deep) + " and " +
                show(deeper));
        }

        engine->destroy();
    }

    if (renderer) {
        SDL_DestroyRenderer(renderer);
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
    return finish("atmosphere");
}
