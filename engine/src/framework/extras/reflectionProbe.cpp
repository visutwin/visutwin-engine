// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 14.07.2026
//
#include "reflectionProbe.h"

#include "framework/engine.h"
#include "framework/entity.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/renderTarget.h"
#include "platform/graphics/texture.h"
#include "scene/graphics/envBake.h"
#include "scene/camera.h"
#include "scene/constants.h"
#include "scene/renderer/lightCamera.h"
#include "scene/scene.h"

namespace visutwin::canvas
{
    namespace
    {
        // A COLOUR cubemap's faces, +X, -X, +Y, -Y, +Z, -Z. Not the omni shadow rotations, which
        // roll the side faces upside down for the shadow lookup.
        const Quaternion kFaceRotations[6] = {
            Quaternion::fromEulerAngles(0.0f, 90.0f, 0.0f),
            Quaternion::fromEulerAngles(0.0f, -90.0f, 0.0f),
            Quaternion::fromEulerAngles(-90.0f, 0.0f, 180.0f),
            Quaternion::fromEulerAngles(90.0f, 0.0f, 180.0f),
            Quaternion::fromEulerAngles(0.0f, 180.0f, 0.0f),
            Quaternion::fromEulerAngles(0.0f, 0.0f, 0.0f)
        };

        int mipLevelsFor(int size)
        {
            int levels = 1;
            while (size > 1) {
                size >>= 1;
                ++levels;
            }
            return levels;
        }
    }

    ReflectionProbe::ReflectionProbe(Engine* engine, const int faceSize, const bool hdr)
        : _engine(engine)
    {
        auto device = _engine->graphicsDevice();
        _hdr = hdr && device->textureHalfFloatRenderable();

        // The faces render into a one-level capture cube; update() fills the sampled cube's
        // mips from it in LINEAR space (bakeCubeMipsLinear).
        TextureOptions captureOptions;
        captureOptions.width = static_cast<uint32_t>(faceSize);
        captureOptions.height = static_cast<uint32_t>(faceSize);
        captureOptions.format = _hdr ? PixelFormat::PIXELFORMAT_RGBA16F : PixelFormat::PIXELFORMAT_RGBA8;
        captureOptions.cubemap = true;
        captureOptions.mipmaps = false;
        captureOptions.numLevels = 1;
        captureOptions.name = "reflectionProbeCapture";
        _capture = std::make_shared<Texture>(device.get(), captureOptions);

        TextureOptions cubeOptions = captureOptions;
        cubeOptions.mipmaps = true;
        cubeOptions.numLevels = static_cast<uint32_t>(mipLevelsFor(faceSize));
        cubeOptions.name = "reflectionProbeCube";
        _cube = std::make_shared<Texture>(device.get(), cubeOptions);
        _cube->upload();

        // The face cameras hang off the probe root, so setPosition() moves them all.
        _node.reset(new Entity());
        _node->setEngine(_engine);
        _engine->root()->addChild(_node.get());

        _faceTargets.resize(6);
        for (int face = 0; face < 6; ++face) {
            RenderTargetOptions rtOptions;
            rtOptions.graphicsDevice = device.get();
            rtOptions.colorBuffer = _capture.get();
            rtOptions.face = face;
            rtOptions.depth = true;
            rtOptions.name = "reflectionProbeFace";
            _faceTargets[face] = device->createRenderTarget(rtOptions);

            auto* faceEntity = new Entity();
            faceEntity->setEngine(_engine);
            faceEntity->setLocalRotation(kFaceRotations[face]);
            _node->addChild(faceEntity);
            _faceEntities[face] = faceEntity;

            auto* cameraComponent = static_cast<CameraComponent*>(faceEntity->addComponent<CameraComponent>());
            cameraComponent->setLayers({LAYERID_WORLD, LAYERID_SKYBOX});
            Camera* camera = cameraComponent->camera();
            camera->setRenderTarget(_faceTargets[face]);
            camera->setProjection(ProjectionType::Perspective);
            camera->setFov(90.0f);
            camera->setAspectRatioMode(AspectRatioMode::ASPECT_MANUAL);
            camera->setAspectRatio(1.0f);
            camera->setNearClip(0.1f);
            camera->setFarClip(500.0f);
            camera->setClearColor(Color(0.0f, 0.0f, 0.0f, 1.0f));
            camera->setLinearOutput(_hdr);
            // A capture is sampled as it renders: nothing may be left out of it.
            camera->setDeferUnreadyDraws(false);
            _faceCameras[face] = cameraComponent;
        }
    }

    ReflectionProbe::~ReflectionProbe()
    {
        if (_installed && _engine && _engine->scene()) {
            _engine->scene()->clearReflectionProbe();
        }
        _node.reset();
        _faceEntities.fill(nullptr);
        _faceCameras.fill(nullptr);
    }

    void ReflectionProbe::setPosition(const Vector3& worldPosition)
    {
        _position = worldPosition;
        if (_node) {
            _node->setLocalPosition(worldPosition);
        }
        if (_installed) {
            applyProbe();
        }
    }

    void ReflectionProbe::setBox(const Vector3& boxMin, const Vector3& boxMax, const bool boxProjection)
    {
        _boxMin = boxMin;
        _boxMax = boxMax;
        _boxProjection = boxProjection;
        if (_installed) {
            applyProbe();
        }
    }

    void ReflectionProbe::setIntensity(const float intensity)
    {
        _intensity = intensity;
        if (_installed) {
            applyProbe();
        }
    }

    void ReflectionProbe::setNearFar(const float nearClip, const float farClip)
    {
        for (auto* cameraComponent : _faceCameras) {
            if (cameraComponent && cameraComponent->camera()) {
                cameraComponent->camera()->setNearClip(nearClip);
                cameraComponent->camera()->setFarClip(farClip);
            }
        }
    }

    void ReflectionProbe::setLayers(const std::vector<int>& layers)
    {
        for (auto* cameraComponent : _faceCameras) {
            if (cameraComponent) {
                cameraComponent->setLayers(layers);
            }
        }
    }

    void ReflectionProbe::setToneMapping(const int toneMapping)
    {
        for (auto* cameraComponent : _faceCameras) {
            if (cameraComponent) {
                cameraComponent->setToneMapping(toneMapping);
            }
        }
    }

    void ReflectionProbe::setDynamic(const bool dynamic)
    {
        _dynamic = dynamic;
        if (_dynamic && !_capturing) {
            setCapturingEnabled(true);
        }
    }

    void ReflectionProbe::setClearColor(const Color& color)
    {
        for (auto* cameraComponent : _faceCameras) {
            if (cameraComponent && cameraComponent->camera()) {
                cameraComponent->camera()->setClearColor(color);
            }
        }
    }

    void ReflectionProbe::requestBake()
    {
        if (!_capturing) {
            setCapturingEnabled(true);
        }
    }

    void ReflectionProbe::update()
    {
        if (!_capturing) {
            return;
        }

        bakeCubeMipsLinear(_engine->graphicsDevice().get(), _capture.get(), _cube.get(), _mipTargets);

        if (!_installed) {
            applyProbe();
            _installed = true;
        }

        // One-shot: stop the faces after the first successful bake.
        if (!_dynamic) {
            setCapturingEnabled(false);
        }
    }

    void ReflectionProbe::applyProbe()
    {
        if (auto scene = _engine->scene()) {
            scene->setReflectionProbe(_cube.get(), _position, _boxMin, _boxMax, _boxProjection, _intensity);
        }
    }

    void ReflectionProbe::setCapturingEnabled(const bool enabled)
    {
        _capturing = enabled;
        for (auto* cameraComponent : _faceCameras) {
            if (cameraComponent) {
                cameraComponent->setEnabled(enabled);
            }
        }
    }
}
