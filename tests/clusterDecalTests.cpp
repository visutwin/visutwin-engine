// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 01.12.2026
//
// Projected decals in the cluster grid (DecalComponent, WorldClusters::ClusterDecalData).
//
// The grid half: a decal is an entry after the lights, packed with a NEGATIVE range and mask bits
// 0 (the light loop skips it), the inverse of its box's transform, its colour and opacity, and its
// bindless lanes as the bits of two floats; the grid's bounds and cells cover every corner of a
// rotated, scaled box; lights and decals share the 255 entries a cell's byte indices can name,
// lights first.
//
// The renderer half, through the real engine on a stub device: a layer's forward variants take
// VT_FEATURE_CLUSTER_DECALS only while a decal reaches it (active, on the layer, in the view
// frustum) and the material receives decals; the decals go into the layer's grid in priority
// order, then creation order, after its lights.

#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "core/math/quaternion.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/decal/decalComponent.h"
#include "framework/components/decal/decalComponentSystem.h"
#include "framework/components/light/lightComponent.h"
#include "framework/components/light/lightComponentSystem.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "platform/graphics/shader.h"
#include "scene/constants.h"
#include "scene/lighting/worldClusters.h"
#include "scene/materials/standardMaterial.h"
#include "support/check.h"
#include "support/stubDevice.h"
#include "support/testEngine.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    uint32_t bitsOf(const float value)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
    }

    ClusterLightData omniAt(const Vector3& position, const float range)
    {
        ClusterLightData light;
        light.position = position;
        light.range = range;
        light.intensity = 1.0f;
        light.color = Color(1.0f, 1.0f, 1.0f, 1.0f);
        return light;
    }

    // Whether the cell holding `point` lists entry `index` (0-based).
    bool cellLists(const WorldClusters& clusters, const Vector3& point, const int index)
    {
        const ClusterConfig& config = clusters.config();
        const Vector3 cell = ((point - clusters.boundsMin()) * clusters.cellsCountByBoundsSize()).floor();
        const int x = static_cast<int>(cell.getX());
        const int y = static_cast<int>(cell.getY());
        const int z = static_cast<int>(cell.getZ());
        if (x < 0 || y < 0 || z < 0 || x >= config.cellsX || y >= config.cellsY || z >= config.cellsZ) {
            return false;
        }
        const auto* cells = static_cast<const uint8_t*>(clusters.cellData());
        const int base = (y * config.cellsX * config.cellsZ + z * config.cellsX + x) * config.maxLightsPerCell;
        for (int slot = 0; slot < config.maxLightsPerCell; ++slot) {
            if (cells[base + slot] == index + 1) {
                return true;
            }
        }
        return false;
    }

    void gridTests()
    {
        // A box 2 x 0.5 x 1 turned 30 degrees about X and 50 about Y, away from the origin.
        ClusterDecalData decal;
        decal.world = Matrix4::trs(Vector3(3.0f, 1.0f, -2.0f), Quaternion::fromEulerAngles(30.0f, 50.0f, 0.0f),
            Vector3(2.0f, 0.5f, 1.0f));
        decal.linearColor = Color(0.25f, 0.5f, 0.75f, 1.0f);
        decal.opacity = 0.8f;
        decal.textureLane = 0x0300002Au;
        decal.normalLane = 0x01000007u;
        decal.normalStrength = 0.6f;
        decal.angleFade = 0.3f;
        decal.edgeFade = 0.15f;

        WorldClusters clusters;
        clusters.update({omniAt(Vector3(0.0f, 0.0f, 0.0f), 2.0f)}, {decal});
        check(clusters.lightCount() == 2 && clusters.decalCount() == 1, "one light and one decal: two entries");
        const auto* entries = static_cast<const GpuClusteredLight*>(clusters.lightData());
        check(entries[0].positionRange[3] == 2.0f, "the light comes first, with its range");
        const GpuClusteredLight& packed = entries[1];
        check(packed.positionRange[3] < 0.0f, "a decal's range is negative");
        check(packed.areaHalfHeight[3] == 0.0f, "a decal's mask bits are 0: the light loop skips it");
        check(nearStrict(packed.positionRange[0], 3.0f, 1e-6f) && nearStrict(packed.positionRange[2], -2.0f, 1e-6f),
            "the box's centre");
        check(bitsOf(packed.params[0]) == decal.textureLane && bitsOf(packed.params[1]) == decal.normalLane,
            "the lanes travel as the bits of their floats");
        check(packed.params[2] == 0.6f && packed.params[3] == 0.3f && packed.directionSpot[3] == 0.15f,
            "the normal strength, angle fade and edge fade");
        check(packed.colorIntensity[0] == 0.25f && packed.colorIntensity[2] == 0.75f && packed.colorIntensity[3] == 0.8f,
            "the linear colour and the opacity");

        const Vector3 up = Vector3(decal.world.getColumn(1)).normalized();
        const Vector3 across = Vector3(decal.world.getColumn(0)).normalized();
        check(nearStrict(packed.directionSpot[0], up.getX(), 1e-6f) && nearStrict(packed.directionSpot[1], up.getY(), 1e-6f),
            "the projector direction is the box's unit +Y");
        check(nearStrict(packed.areaHalfWidth[0], across.getX(), 1e-6f) &&
                nearStrict(packed.areaHalfWidth[2], across.getZ(), 1e-6f),
            "the image's u axis is the box's unit +X");

        // Every corner of the box (pulled in a hair) maps into the unit cube, sits inside the
        // grid's bounds and lies in a cell that lists the decal.
        const Matrix4 toBox = Matrix4::load(packed.shadowMatrix);
        bool unit = true;
        bool listed = true;
        for (int corner = 0; corner < 8; ++corner) {
            const Vector3 local((corner & 1) ? 0.499f : -0.499f, (corner & 2) ? 0.499f : -0.499f,
                (corner & 4) ? 0.499f : -0.499f);
            const Vector3 world = decal.world.transformPoint(local);
            const Vector3 back = toBox.transformPoint(world);
            unit = unit && std::abs(back.getX() - local.getX()) < 1e-4f && std::abs(back.getY() - local.getY()) < 1e-4f &&
                std::abs(back.getZ() - local.getZ()) < 1e-4f;
            listed = listed && cellLists(clusters, world, 1);
        }
        check(unit, "the packed matrix takes the world back into the unit box");
        check(listed, "every corner of the rotated box lies in a cell listing the decal");

        // 250 lights and 10 decals: 255 entries, the lights all kept and 5 decals.
        std::vector<ClusterLightData> lights(250, omniAt(Vector3(0.0f, 0.0f, 0.0f), 1.0f));
        std::vector<ClusterDecalData> decals(10, decal);
        WorldClusters full;
        full.update(lights, decals);
        check(full.lightCount() == 255 && full.decalCount() == 5, "lights first, decals in what is left of 255");
    }

    // Records, per forward draw, whether its shader lays decals, and the cluster entries bound.
    class RecordingDevice final : public StubGraphicsDevice
    {
    public:
        using StubGraphicsDevice::StubGraphicsDevice;

        std::vector<bool> decals;
        std::vector<bool> clustering;
        std::vector<GpuClusteredLight> entries;

        void draw(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer, const int numInstances,
            int indirectSlot, bool first, bool last) override
        {
            StubGraphicsDevice::draw(primitive, indexBuffer, numInstances, indirectSlot, first, last);
            if (_shader && _shader->definition().fshader.starts_with("forwardFragment")) {
                decals.push_back(_shader->features().test(ShaderFeature::ClusterDecals));
                clustering.push_back(_shader->features().test(ShaderFeature::LightClustering));
            }
        }

        void setClusterBuffers(const void* lightData, const size_t lightSize, const void*, size_t) override
        {
            const auto* first = static_cast<const GpuClusteredLight*>(lightData);
            entries.assign(first, first + lightSize / sizeof(GpuClusteredLight));
        }
    };

    Entity* addEntity(Engine& engine, const std::string& name)
    {
        auto owned = std::make_unique<Entity>();
        Entity* entity = owned.get();
        entity->setEngine(&engine);
        entity->setName(name);
        engine.root()->addChild(std::move(owned));
        return entity;
    }

    void rendererTests()
    {
        auto device = std::make_shared<RecordingDevice>(StubGraphicsDevice::Options{
            .size = {64, 64}, .cpuBuffers = true, .recordDraws = true, .renderTargets = true});
        auto engine = makeTestEngine<RenderComponentSystem, LightComponentSystem, CameraComponentSystem,
            DecalComponentSystem>(device);

        addEntity(*engine, "Camera")->addComponent<CameraComponent>();
        auto material = std::make_shared<StandardMaterial>();
        Entity* box = addEntity(*engine, "Box");
        box->setLocalPosition(0.0f, 0.0f, -5.0f);
        auto* render = static_cast<RenderComponent*>(box->addComponent<RenderComponent>());
        render->setMaterial(material.get());
        render->setType("box");

        engine->start();
        const auto frame = [&] {
            device->decals.clear();
            device->clustering.clear();
            device->entries.clear();
            engine->update(1.0f / 60.0f);
            engine->render();
        };
        const auto all = [](const std::vector<bool>& draws, const bool value) {
            if (draws.empty()) {
                return false;
            }
            for (const bool draw : draws) {
                if (draw != value) {
                    return false;
                }
            }
            return true;
        };

        frame();
        frame();
        check(all(device->decals, false), "no decal: the box draws without the decal loop");

        Entity* decalEntity = addEntity(*engine, "Decal");
        decalEntity->setLocalPosition(0.0f, 0.0f, -4.5f);
        decalEntity->setLocalScale(2.0f, 2.0f, 2.0f);
        auto* decal = static_cast<DecalComponent*>(decalEntity->addComponent<DecalComponent>());
        decal->setColor(Color(1.0f, 0.0f, 0.0f, 1.0f));
        frame();
        check(all(device->decals, true), "a decal over the box: the box draws with the decal loop");
        check(all(device->clustering, false), "and without the light loop, having no clustered light");
        check(device->entries.size() == 1 && device->entries[0].positionRange[3] < 0.0f,
            "the layer's grid holds the decal");

        decalEntity->setEnabled(false);
        frame();
        check(all(device->decals, false), "the decal's entity disabled: without it");
        decalEntity->setEnabled(true);

        decalEntity->setLocalPosition(0.0f, 0.0f, 10.0f);
        frame();
        check(all(device->decals, false), "a decal behind the camera: without it");
        decalEntity->setLocalPosition(0.0f, 0.0f, -4.5f);

        decal->setLayers({LAYERID_UI});
        frame();
        check(all(device->decals, false), "a decal on another layer only: without it");
        decal->setLayers({LAYERID_WORLD});

        material->setReceiveDecals(false);
        frame();
        check(all(device->decals, false), "a material that receives no decals: without it");
        material->setReceiveDecals(true);
        frame();
        check(all(device->decals, true), "receiving again: with it");

        // A second decal created later at a LOWER priority goes first; a light goes before both.
        Entity* secondEntity = addEntity(*engine, "Second");
        secondEntity->setLocalPosition(0.0f, 0.0f, -4.5f);
        auto* second = static_cast<DecalComponent*>(secondEntity->addComponent<DecalComponent>());
        second->setColor(Color(0.0f, 0.0f, 1.0f, 1.0f));
        decal->setPriority(2);
        second->setPriority(1);
        Entity* lightEntity = addEntity(*engine, "Omni");
        lightEntity->setLocalPosition(1.0f, 1.0f, -4.0f);
        auto* omni = static_cast<LightComponent*>(lightEntity->addComponent<LightComponent>());
        omni->setType(LightType::LIGHTTYPE_OMNI);
        omni->setRange(10.0f);
        frame();
        check(device->entries.size() == 3, "a light and two decals in the grid");
        check(device->entries.size() == 3 && device->entries[0].positionRange[3] > 0.0f &&
                device->entries[1].colorIntensity[2] == 1.0f && device->entries[2].colorIntensity[0] == 1.0f,
            "the light, then the decals by priority (the later created, lower one first)");
        check(all(device->decals, true) && all(device->clustering, true), "both loops");

        second->setPriority(2);
        frame();
        check(device->entries.size() == 3 && device->entries[1].colorIntensity[0] == 1.0f,
            "equal priorities keep creation order");

        engine->destroy();
    }
}

int main()
{
    std::cout << std::unitbuf;
    gridTests();
    rendererTests();
    return finish("cluster decals");
}
