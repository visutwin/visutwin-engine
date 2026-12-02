// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 19.11.2026
//
// A probe volume: a grid of L1 spherical-harmonic light probes over a box, giving the ambient
// diffuse of the materials it is applied to, blended back to the environment's outside the box.
// Baked by ProbeVolumeBaker; one volume is active at a time, the last created or changed
// (AGENTS.md, probe volumes).
//
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "core/math/vector3.h"
#include "core/shape/boundingBox.h"
#include "platform/graphics/constants.h"
#include "platform/graphics/probeVolumeBlock.h"

namespace visutwin::canvas
{
    class GraphicsDevice;
    class Material;
    class Texture;

    class ProbeVolume
    {
    public:
        /// L0 and the three L1 coefficients of each of r, g and b.
        static constexpr int kFloatsPerProbe = 12;

        /// `resolution` cells (each at least 1) over `aabb`, a probe at the centre of each. An RGBA8
        /// `format` halves the memory but stores the coefficients relative to L0, which filtering
        /// interpolates only approximately.
        ProbeVolume(GraphicsDevice* device, const BoundingBox& aabb, const std::array<uint32_t, 3>& resolution,
            PixelFormat format = PixelFormat::PIXELFORMAT_RGBA16F);
        ~ProbeVolume();

        ProbeVolume(const ProbeVolume&) = delete;
        ProbeVolume& operator=(const ProbeVolume&) = delete;

        GraphicsDevice* device() const { return _device; }
        const BoundingBox& aabb() const { return _aabb; }
        /// Computed in double precision, so a deserialized volume keeps its corners to the bit.
        const Vector3& aabbMin() const { return _min; }
        const Vector3& aabbMax() const { return _max; }
        const std::array<uint32_t, 3>& resolution() const { return _resolution; }
        uint32_t probeCount() const { return _resolution[0] * _resolution[1] * _resolution[2]; }

        /// The probe texture's format; a change encodes the probes again from their data.
        PixelFormat format() const { return _format; }
        void setFormat(PixelFormat format);

        /// Three sub-volumes stacked along depth, for red, green and blue.
        Texture* texture() const { return _texture.get(); }
        /// Per probe: rgb its offset in cells mapped from -0.5..0.5 to 1..255 (128 none), alpha the
        /// validity bits of the eight probes of the cell it is the first corner of.
        Texture* validityTexture() const { return _validityTexture.get(); }
        /// Octahedral visibility maps, in tiles with a one-texel border.
        Texture* visibilityTexture() const { return _visibilityTexture.get(); }

        /// A volume has one when created; setData adds more.
        uint32_t lightingCount() const { return static_cast<uint32_t>(_lightings.size()); }
        uint32_t activeLighting() const { return _activeLighting; }
        void setActiveLighting(uint32_t index);
        /// kFloatsPerProbe per probe, the probes ordered along x, then y, then z.
        std::span<const float> data(uint32_t index = 0) const;
        /// `index` lightingCount() adds one.
        void setData(std::span<const float> data, uint32_t index = 0);
        /// Until set (setData, a bake or deserialize) the volume shows the environment's ambient.
        bool hasData() const { return _hasData; }

        /// The probes a bake's cameras capture with (Camera::probeVolumeCapture), at the baked
        /// intensity whatever the volume's settings. Empty releases them.
        void setBakeData(std::span<const float> data);
        /// The geometry a bake's lighting quad reads; released with the bake data.
        void setBakeGeometry(const ProbeVolumeBlock& source);

        /// 1 valid, 0 invalid, in probe order.
        const std::vector<uint8_t>& validity() const { return _validity; }
        /// Empty makes every probe valid.
        void setValidity(std::span<const uint8_t> validity);
        uint32_t invalidProbeCount() const;

        /// Per probe, three floats from its position to where it was captured (empty: none), at
        /// most half a cell per axis. Interpolation uses the positions, leak reduction and
        /// visibility the captured ones.
        const std::vector<float>& offsets() const { return _offsets; }
        void setOffsets(std::span<const float> offsets);

        /// Per probe an octahedral map of `size` x `size` texels, two floats each: the mean and mean
        /// squared distance to the closest surface. Empty removes it.
        void setVisibility(std::span<const float> data, uint32_t size = 0);
        const std::vector<float>& visibilityData() const { return _visibility; }
        uint32_t visibilitySize() const { return _visibilitySize; }

        /// World distance along the normal a surface samples from, against darkening by probes
        /// behind it.
        float normalBias() const { return _normalBias; }
        void setNormalBias(float value);
        float intensity() const { return _intensity; }
        void setIntensity(float value);
        /// Sharpens the L1 reconstruction with a zonal harmonic along the dominant light direction
        /// (ZH3).
        bool shSharpening() const { return _shSharpening; }
        void setShSharpening(bool value);
        /// Surfaces ignore invalid probes and favour those in front of them.
        bool leakReduction() const { return _leakReduction; }
        void setLeakReduction(bool value);
        /// Surfaces ignore the probes they are hidden from (Chebyshev bound); needs visibility.
        bool visibility() const { return _useVisibility; }
        void setVisibilityEnabled(bool value);
        /// Darkens environment reflections where the probes are darker than the environment.
        bool reflectionOcclusion() const { return _reflectionOcclusion; }
        void setReflectionOcclusion(bool value);
        /// Distance over which the ambient blends to the environment's outside the box.
        float blendDistance() const { return _blendDistance; }
        void setBlendDistance(float value);
        /// Off, materials take the environment's ambient.
        bool enabled() const { return _enabled; }
        void setEnabled(bool value);

        /// The centre of its cell.
        Vector3 probePosition(uint32_t index) const;
        Vector3 cellSize() const;

        /// Applies the probe lighting to a material (Material::setProbeVolume), or removes it.
        static void applyToMaterial(Material& material, bool apply = true);

        /// In the format upstream's volumes are saved in.
        std::vector<uint8_t> serialize() const;
        /// Shows the first lighting; null for data it cannot read.
        static std::unique_ptr<ProbeVolume> deserialize(GraphicsDevice* device, std::span<const uint8_t> buffer,
            PixelFormat format = PixelFormat::PIXELFORMAT_RGBA16F);

        /// As handed to the device: what every camera shows, and what a bake's cameras capture.
        const ProbeVolumeBlock& displayBlock() const { return _display; }
        const ProbeVolumeBlock& captureBlock() const { return _capture; }

    private:
        std::unique_ptr<Texture> createProbeTexture(const char* name, PixelFormat format) const;
        void updateTexture();
        void uploadData();
        void encodeProbes(Texture& texture, std::span<const float> data, bool eightBit) const;
        void uploadValidity();
        void updateVisibilityTexture();
        void updateUniforms();

        GraphicsDevice* _device = nullptr;
        BoundingBox _aabb;
        Vector3 _min;
        Vector3 _max;
        std::array<uint32_t, 3> _resolution{1, 1, 1};
        PixelFormat _format = PixelFormat::PIXELFORMAT_RGBA16F;

        std::vector<std::vector<float>> _lightings;
        uint32_t _activeLighting = 0;
        std::vector<uint8_t> _validity;
        std::vector<float> _offsets;
        std::vector<float> _visibility;
        uint32_t _visibilitySize = 0;
        uint32_t _visibilityTilesPerRow = 1;
        bool _hasData = false;
        float _l0Scale = 1.0f;

        std::unique_ptr<Texture> _texture;
        // Half floats whatever the format; only while a bake runs.
        std::unique_ptr<Texture> _captureTexture;
        std::unique_ptr<Texture> _validityTexture;
        std::unique_ptr<Texture> _visibilityTexture;

        float _normalBias = 0.5f;
        float _intensity = 1.0f;
        bool _shSharpening = true;
        bool _leakReduction = true;
        bool _useVisibility = true;
        bool _reflectionOcclusion = true;
        float _blendDistance = 1.0f;
        bool _enabled = true;

        ProbeVolumeBlock _bakeGeometry;
        ProbeVolumeBlock _display;
        ProbeVolumeBlock _capture;
    };
}
