// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 25.09.2026
//
// Where a camera frame's scene pass stops (findActionIndex): at the grab layer, placed by its
// POSITION in the composition when that layer is disabled (an env-atlas-only scene), or the grab
// runs after the transparents and refraction samples itself. And when the depth prepass renders
// (prepassRenders): single-sampled only for lighting-mode SSAO, under MSAA for every consumer.

#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "framework/components/camera/cameraComponent.h"
#include "framework/components/componentRegistry.h"
#include "framework/entity.h"
#include "scene/composition/layerComposition.h"
#include "scene/composition/renderAction.h"
#include "scene/constants.h"
#include "scene/graphics/renderPassCameraFrame.h"
#include "scene/layer.h"
#include "support/check.h"

using namespace visutwin::canvas;
using namespace visutwin::canvas::test;

namespace
{
    int indexOf(const std::vector<RenderAction*>& actions, const int layerId, const bool transparent)
    {
        for (size_t i = 0; i < actions.size(); ++i) {
            if (actions[i] && actions[i]->layer && actions[i]->layer->id() == layerId &&
                actions[i]->transparent == transparent) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }
}

int main()
{
    std::cout << std::unitbuf;

    // No engine: the composition and camera share a registry, declared first to outlive the camera.
    ComponentRegistry registry;
    auto root = std::make_unique<Entity>();
    root->setEnabledInHierarchy(true);   // a root with no parent: make it active
    auto* camera = static_cast<CameraComponent*>(
        root->addComponentInstance(std::make_unique<CameraComponent>(nullptr, root.get()), 9301));
    camera->initializeComponentData();
    camera->setLayers({LAYERID_WORLD, LAYERID_DEPTH, LAYERID_SKYBOX, LAYERID_UI});
    camera->joinRegistry(&registry);

    // The engine's default order: opaque world, depth, skybox, transparent world, UI.
    LayerComposition composition;
    composition.setComponentRegistry(&registry);
    auto world = std::make_shared<Layer>("World", LAYERID_WORLD);
    auto depth = std::make_shared<Layer>("Depth", LAYERID_DEPTH);
    auto skybox = std::make_shared<Layer>("Skybox", LAYERID_SKYBOX);
    auto ui = std::make_shared<Layer>("UI", LAYERID_UI);
    composition.pushOpaque(world);
    composition.pushOpaque(depth);
    composition.pushOpaque(skybox);
    composition.pushTransparent(world);
    composition.pushTransparent(ui);

    std::cout << "the grab stop with the Skybox layer enabled\n";
    {
        const auto actions = composition.renderActions();
        check(actions.size() == 5, "one action per enabled sublayer (" + std::to_string(actions.size()) + ")");
        const int stop = RenderPassCameraFrame::findActionIndex(actions, &composition, LAYERID_SKYBOX, false, 0);
        check(stop >= 0 && stop == indexOf(actions, LAYERID_SKYBOX, false), "the scene pass stops at the Skybox's own action");
        check(stop < indexOf(actions, LAYERID_WORLD, true), "before the transparent world");
    }

    std::cout << "\nthe grab stop with the Skybox layer DISABLED\n";
    {
        skybox->setEnabled(false);
        const auto actions = composition.renderActions();
        check(indexOf(actions, LAYERID_SKYBOX, false) == -1, "a disabled layer has no render action");
        const int stop = RenderPassCameraFrame::findActionIndex(actions, &composition, LAYERID_SKYBOX, false, 0);
        const int transparentWorld = indexOf(actions, LAYERID_WORLD, true);
        check(stop >= 0 && transparentWorld >= 0 && stop < transparentWorld,
            "the stop is still placed by the Skybox's POSITION: before the transparent world, so the grab "
            "runs before anything refractive draws (" + std::to_string(stop) + " < " +
            std::to_string(transparentWorld) + ")");
        check(stop == indexOf(actions, LAYERID_DEPTH, false) || stop == indexOf(actions, LAYERID_WORLD, false),
            "and it is the last action at or before that position");
        skybox->setEnabled(true);
    }

    std::cout << "\nedges\n";
    {
        const auto actions = composition.renderActions();
        check(RenderPassCameraFrame::findActionIndex(actions, &composition, 12345, false, 0) ==
              RenderPassCameraFrame::kStopLayerNotInComposition, "a layer not in the composition says so");
        const int uiIndex = indexOf(actions, LAYERID_UI, true);
        check(RenderPassCameraFrame::findActionIndex(actions, &composition, LAYERID_SKYBOX, false, uiIndex) ==
              uiIndex - 1, "searching past the stop renders nothing (fromIndex - 1)");
    }

    std::cout << "\nwhen the depth prepass renders\n";
    {
        // prepassEnabled is what sanitizeOptions sets for any depth consumer.
        CameraFrameOptions options;
        options.samples = 1;
        check(!RenderPassCameraFrame::prepassRenders(options), "no depth consumer: no prepass");

        options.prepassEnabled = true;
        options.taaEnabled = true;
        check(!RenderPassCameraFrame::prepassRenders(options),
            "single-sampled, a consumer after the scene pass (TAA) reads the scene's own depth");
        options.ssaoType = SSAOTYPE_COMBINE;
        check(!RenderPassCameraFrame::prepassRenders(options), "so does compose-mode SSAO");
        options.ssaoType = SSAOTYPE_LIGHTING;
        check(RenderPassCameraFrame::prepassRenders(options),
            "lighting-mode SSAO reads depth before the scene pass and needs the prepass");

        options.ssaoType = SSAOTYPE_NONE;
        options.contactShadows = true;
        check(RenderPassCameraFrame::prepassRenders(options),
            "so do contact shadows, whose mask the scene pass reads as it draws");
        options.contactShadows = false;
        options.samples = 4;
        check(RenderPassCameraFrame::prepassRenders(options),
            "under MSAA the prepass is the only sampleable depth");
        options.prepassEnabled = false;
        check(!RenderPassCameraFrame::prepassRenders(options), "and with no consumer it still does not render");
    }

    return finish("camera frame stop");
}
