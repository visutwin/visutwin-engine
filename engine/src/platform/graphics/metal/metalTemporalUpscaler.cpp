// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 03.12.2026
//
// GraphicsDevice::createTemporalUpscaler on Metal: MetalFX's temporal scaler, encoded into the open
// command buffer between device passes.
//
// The MetalFX metal-cpp symbols are defined here, whatever the build: nothing else defines them.
#define MTLFX_PRIVATE_IMPLEMENTATION
#include <MetalFX/MetalFX.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>

#include "metalGraphicsDevice.h"
#include "metalTexture.h"
#include "metalUniformRingBuffer.h"
#include "platform/graphics/texture.h"
#include "spdlog/spdlog.h"

namespace visutwin::canvas
{
    namespace
    {
        MTL::Texture* metalTextureOf(const Texture* texture)
        {
            auto* hardware = texture ? dynamic_cast<gpu::MetalTexture*>(texture->impl()) : nullptr;
            return hardware ? hardware->raw() : nullptr;
        }

        class MetalTemporalUpscaler final : public TemporalUpscaler
        {
        public:
            MetalTemporalUpscaler(MetalGraphicsDevice* device, MTLFX::TemporalScaler* scaler)
                : _device(device), _scaler(scaler)
            {
                // The exposure the scaler blends at, one 1x1 texture per frame in flight.
                auto* descriptor = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatR16Float, 1, 1, false);
                descriptor->setUsage(MTL::TextureUsageShaderRead);
                descriptor->setStorageMode(MTL::StorageModeShared);
                for (auto& texture : _exposure) {
                    texture = device->raw()->newTexture(descriptor);
                }
            }

            ~MetalTemporalUpscaler() override
            {
                for (auto* texture : _exposure) {
                    if (texture) {
                        texture->release();
                    }
                }
                _scaler->release();
            }

            bool encode(const TemporalUpscaleInputs& inputs) override
            {
                MTL::Texture* color = metalTextureOf(inputs.color);
                MTL::Texture* depth = metalTextureOf(inputs.depth);
                MTL::Texture* motion = metalTextureOf(inputs.motion);
                MTL::Texture* output = metalTextureOf(inputs.output);
                if (!color || !depth || !motion || !output) {
                    return false;
                }
                MTL::CommandBuffer* commandBuffer = _device->openCommandBuffer();
                if (!commandBuffer) {
                    return false;
                }

                _exposureIndex = (_exposureIndex + 1) % _exposure.size();
                MTL::Texture* exposure = _exposure[_exposureIndex];
                const _Float16 value = static_cast<_Float16>(inputs.exposure > 0.0f ? inputs.exposure : 1.0f);
                uint16_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                exposure->replaceRegion(MTL::Region(0, 0, 1, 1), 0, &bits, sizeof(bits));

                _scaler->setColorTexture(color);
                _scaler->setDepthTexture(depth);
                _scaler->setMotionTexture(motion);
                _scaler->setOutputTexture(output);
                _scaler->setExposureTexture(exposure);
                _scaler->setInputContentWidth(color->width());
                _scaler->setInputContentHeight(color->height());
                _scaler->setJitterOffsetX(inputs.jitterX);
                _scaler->setJitterOffsetY(inputs.jitterY);
                _scaler->setMotionVectorScaleX(static_cast<float>(motion->width()));
                _scaler->setMotionVectorScaleY(static_cast<float>(motion->height()));
                _scaler->setReset(inputs.reset);
                _scaler->setDepthReversed(false);
                _scaler->encodeToCommandBuffer(commandBuffer);
                return true;
            }

        private:
            MetalGraphicsDevice* _device;
            MTLFX::TemporalScaler* _scaler;
            std::array<MTL::Texture*, MetalUniformRingBuffer::kMaxInflightFrames> _exposure{};
            size_t _exposureIndex = 0;
        };
    }

    bool MetalGraphicsDevice::supportsTemporalUpscaler() const
    {
        return MTLFX::TemporalScalerDescriptor::supportsDevice(_device);
    }

    std::unique_ptr<TemporalUpscaler> MetalGraphicsDevice::createTemporalUpscaler(const TemporalUpscalerDesc& desc)
    {
        if (!supportsTemporalUpscaler()) {
            return nullptr;
        }
        MTL::Texture* color = metalTextureOf(desc.color);
        MTL::Texture* depth = metalTextureOf(desc.depth);
        MTL::Texture* motion = metalTextureOf(desc.motion);
        MTL::Texture* output = metalTextureOf(desc.output);
        if (!color || !depth || !motion || !output || desc.inputWidth <= 0 || desc.inputHeight <= 0 ||
            desc.outputWidth <= 0 || desc.outputHeight <= 0) {
            return nullptr;
        }

        // The scale must be within what the device supports, on both axes.
        const float minScale = MTLFX::TemporalScalerDescriptor::supportedInputContentMinScale(_device);
        const float maxScale = MTLFX::TemporalScalerDescriptor::supportedInputContentMaxScale(_device);
        const float scaleX = static_cast<float>(desc.outputWidth) / static_cast<float>(desc.inputWidth);
        const float scaleY = static_cast<float>(desc.outputHeight) / static_cast<float>(desc.inputHeight);
        if (scaleX < minScale - 1e-4f || scaleY < minScale - 1e-4f || scaleX > maxScale + 1e-4f ||
            scaleY > maxScale + 1e-4f) {
            spdlog::warn("MetalFX temporal scaler: a scale of {:.3f} x {:.3f} is outside {:.3f} - {:.3f}",
                scaleX, scaleY, minScale, maxScale);
            return nullptr;
        }

        auto* descriptor = MTLFX::TemporalScalerDescriptor::alloc()->init();
        descriptor->setColorTextureFormat(color->pixelFormat());
        descriptor->setDepthTextureFormat(depth->pixelFormat());
        descriptor->setMotionTextureFormat(motion->pixelFormat());
        descriptor->setOutputTextureFormat(output->pixelFormat());
        descriptor->setInputWidth(static_cast<NS::UInteger>(desc.inputWidth));
        descriptor->setInputHeight(static_cast<NS::UInteger>(desc.inputHeight));
        descriptor->setOutputWidth(static_cast<NS::UInteger>(desc.outputWidth));
        descriptor->setOutputHeight(static_cast<NS::UInteger>(desc.outputHeight));
        descriptor->setAutoExposureEnabled(false);
        MTLFX::TemporalScaler* scaler = descriptor->newTemporalScaler(_device);
        descriptor->release();
        if (!scaler) {
            spdlog::warn("MetalFX temporal scaler refused colour {} / depth {} / motion {} / output {} at {}x{} -> {}x{}",
                static_cast<int>(color->pixelFormat()), static_cast<int>(depth->pixelFormat()),
                static_cast<int>(motion->pixelFormat()), static_cast<int>(output->pixelFormat()),
                desc.inputWidth, desc.inputHeight, desc.outputWidth, desc.outputHeight);
            return nullptr;
        }

        // The scaler reads and writes these with the usages it names.
        const auto lacks = [](const MTL::Texture* texture, const MTL::TextureUsage usage) {
            return (texture->usage() & usage) != usage;
        };
        if (lacks(color, scaler->colorTextureUsage()) || lacks(depth, scaler->depthTextureUsage()) ||
            lacks(motion, scaler->motionTextureUsage()) || lacks(output, scaler->outputTextureUsage())) {
            spdlog::warn("MetalFX temporal scaler: a texture lacks a usage the scaler needs");
            scaler->release();
            return nullptr;
        }
        return std::make_unique<MetalTemporalUpscaler>(this, scaler);
    }
}
