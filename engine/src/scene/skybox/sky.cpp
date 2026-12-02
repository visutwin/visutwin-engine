// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.10.2025
//

#include "sky.h"

#include "spdlog/spdlog.h"
#include "platform/graphics/constants.h"
#include "platform/graphics/texture.h"
#include "scene/scene.h"

namespace visutwin::canvas
{
    Sky::Sky(const std::shared_ptr<GraphicsDevice>& device, Scene* scene) : _device(device), _scene(scene)
    {
    }

    Sky::~Sky()
    {
    }

    void Sky::setEnabled(const bool value)
    {
        if (_enabled != value) {
            _enabled = value;
            // The materials' variants stay: the lighting they read does not change.
            if (value) {
                updateSkyMesh();
            } else {
                resetSkyMesh();
            }
        }
    }

    void Sky::setType(const int value)
    {
        if (_type != value) {
            _type = value;
            updateSkyMesh();
        }
    }

    // Stored, and handed to the sky mesh now and whenever one is built.
    void Sky::setDepthWrite(const bool value)
    {
        _depthWrite = value;
        if (_skyMesh) {
            _skyMesh->setDepthWrite(value);
        }
    }

    void Sky::updateSkyMesh()
    {
        if (!_scene || !_enabled) {
            resetSkyMesh();
            return;
        }

        // A sky material draws without a texture of its own.
        if (_scene->skyMaterial()) {
            resetSkyMesh();
            _skyMesh = std::make_unique<SkyMesh>(_device, _scene, &_node, nullptr, _type);
            _skyMesh->setDepthWrite(_depthWrite);
            return;
        }

        // Atmosphere scattering needs the sky mesh without a cubemap or atlas: a 1x1 dummy
        // stands in as the sky texture and the scene's envAtlas, so every declared slot binds.
        if (_scene->atmosphereEnabled() && !_scene->skybox() && !_scene->envAtlas()) {
            if (!_atmosphereDummyTexture) {
                TextureOptions dummyOpts;
                dummyOpts.width = 1;
                dummyOpts.height = 1;
                dummyOpts.mipmaps = false;
                dummyOpts.minFilter = FilterMode::FILTER_NEAREST;
                dummyOpts.magFilter = FilterMode::FILTER_NEAREST;
                dummyOpts.name = "atmosphere-dummy";
                _atmosphereDummyTexture = std::make_shared<Texture>(_device.get(), dummyOpts);
                const uint8_t black[4] = {0, 0, 0, 255};
                _atmosphereDummyTexture->setLevelData(0, black, sizeof(black));
                _atmosphereDummyTexture->upload();
            }
            if (_atmosphereDummyTexture) {
                // The sphere mesh: a box shows seams at its face edges.
                spdlog::debug("Sky::updateSkyMesh: creating SkyMesh for atmosphere (sphere, layers={})",
                    _scene->layers() ? "yes" : "no");
                resetSkyMesh();
                _skyMesh = std::make_unique<SkyMesh>(_device, _scene, &_node, _atmosphereDummyTexture.get(), SKYTYPE_ATMOSPHERE);
                _skyMesh->setDepthWrite(_depthWrite);
                return;
            }
        }

        // need either skybox cubemap or envAtlas to create the sky mesh
        if (!_scene->skybox() && !_scene->envAtlas()) {
            spdlog::trace("Sky::updateSkyMesh: no scene or skybox/envAtlas — resetting");
            resetSkyMesh();
            return;
        }

        // skyboxMip 0 prefers the skybox cubemap, above 0 the env atlas (blurred levels).
        Texture* skyTex = nullptr;
        if (_scene->skyboxMip() == 0 && _scene->skybox()) {
            skyTex = _scene->skybox();
        } else {
            skyTex = _scene->envAtlas();
        }

        if (!skyTex) {
            // Fallback: use whatever is available
            skyTex = _scene->skybox() ? _scene->skybox() : _scene->envAtlas();
        }

        if (!skyTex) {
            resetSkyMesh();
            return;
        }

        spdlog::debug("Sky::updateSkyMesh: creating SkyMesh (type={}, tex={}x{}, cubemap={}, layers={})",
            _type, skyTex->width(), skyTex->height(),
            skyTex->isCubemap() ? "yes" : "no",
            _scene->layers() ? "yes" : "no");
        resetSkyMesh();
        _skyMesh = std::make_unique<SkyMesh>(_device, _scene, &_node, skyTex, _type);
        _skyMesh->setDepthWrite(_depthWrite);
    }

    void Sky::resetSkyMesh()
    {
        _skyMesh.reset();
    }

    SkyMesh* Sky::skyMesh()
    {
        if (!_skyMesh) {
            updateSkyMesh();
        }
        return _skyMesh.get();
    }

    Vector3 Sky::centerWorldPos() const
    {
        // transform the local center by the sky node's world transform
        return const_cast<GraphNode&>(_node).worldTransform().transformPoint(_center);
    }
}
