// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#pragma once

#include "renderer.h"

#include <map>
#include <utility>
#include <vector>

#include "renderPassOit.h"
#include "../graphics/gaussianMipmaps.h"
#include "../graphics/renderPassDepthResolve.h"
#include "../frameGraph.h"
#include "../composition/layerComposition.h"

namespace visutwin::canvas
{
    /**
     * @brief Forward PBR renderer that builds a FrameGraph from the scene's layer composition.
     * @ingroup group_scene_renderer
     */
    class ForwardRenderer : public Renderer
    {
    public:
        /// Builds and updates once the camera frame of each camera rendering through one, so
        /// what its effects add exists before that camera's first frame. Called as the engine
        /// update begins, and again by the graph build.
        void createMissingCameraFrames(LayerComposition& layerComposition);

        ForwardRenderer(const std::shared_ptr<GraphicsDevice>& device, const std::shared_ptr<Scene>& scene) : Renderer(device, scene) {}

        void buildFrameGraph(FrameGraph* frameGraph, LayerComposition* layerComposition);

        void addMainRenderPass(FrameGraph* frameGraph, LayerComposition* layerComposition, RenderTarget* renderTarget,
            int startIndex, int endIndex);

    private:
        /// Takes or gives back each camera's OIT depth-map request, by whether it draws such a
        /// layer this frame.
        void syncOitDepthRequests(LayerComposition& layerComposition);
        /// The OIT pass of `camera` drawing `layer`, kept across frames; dropped when unused.
        std::shared_ptr<RenderPassOit> oitPassFor(CameraComponent* camera, const Layer* layer);

        struct OitPassEntry
        {
            std::shared_ptr<RenderPassOit> pass;
            uint64_t frame = 0;
        };
        std::map<std::pair<const CameraComponent*, const Layer*>, OitPassEntry> _oitPasses;

        std::vector<std::shared_ptr<RenderPassDepthResolve>> _depthResolvePasses;
        // One per target taking Gaussian mips, run after each block rendering it.
        std::vector<std::shared_ptr<RenderPassGaussianMipmaps>> _gaussianMipmapPasses;

        // buildFrameGraph's stages, in the order it runs them.


        /// Resolves ASPECT_AUTO cameras, then culls once per (camera, layer).
        void cullMeshInstancesForFrame(LayerComposition& layerComposition);
        void cullLightsForFrame(LayerComposition& layerComposition);
        /// The Hillaire atmosphere's table passes, for the cameras rendering this frame.
        void addAtmospherePasses(FrameGraph* frameGraph, LayerComposition& layerComposition);
        /// Culls the shadowed local lights and adds passes for those owning their maps;
        /// returns the lights the clustered atlas shadows.
        std::vector<Light*> addLocalShadowPasses(FrameGraph* frameGraph);
        void addClusteredLightingPass(FrameGraph* frameGraph, const std::vector<Light*>& atlasLights);

        // This frame's lights holding a clustered atlas slot, for the cookie pass.
        std::vector<Light*> _atlasSlotLights;
        void cullDirectionalShadowsAndInstances(LayerComposition& layerComposition);

        /// Groups the render actions into blocks, one pass each, plus the grabs between them.
        void addRenderActionPasses(FrameGraph* frameGraph, LayerComposition* layerComposition);
        void addDirectionalShadowPasses(FrameGraph* frameGraph, Camera* camera);
        /// The camera's after-passes, once everything it renders this frame is scheduled.
        void addCameraAfterPasses(FrameGraph* frameGraph, const CameraComponent* camera);
        /// Resolves a target's multisampled depth after a block rendering it.
        void addDepthResolvePass(FrameGraph* frameGraph, const std::shared_ptr<RenderTarget>& target);
        void addGaussianMipmapPass(FrameGraph* frameGraph, const std::shared_ptr<RenderTarget>& target);
        /// Whether the block that `action` belongs to ends with it.
        bool endsRenderActionBlock(const RenderAction& action, const RenderAction* next,
            const RenderTarget* blockTarget) const;
        void addRenderActionBlock(FrameGraph* frameGraph, LayerComposition* layerComposition,
            RenderTarget* renderTarget, int startIndex, int endIndex);
        void addCameraFramePass(FrameGraph* frameGraph, LayerComposition* layerComposition,
            int startIndex, int endIndex);
        /// The camera's grabs after its depth layer (action `depthIndex`), with the late pass of a
        /// two-phase occlusion cull between the depth grab and the colour grab.
        void addGrabPasses(FrameGraph* frameGraph, LayerComposition* layerComposition, int depthIndex);
        /// The actions a late pass of the camera's two-phase occlusion cull draws: none unless its
        /// graph-build cull marked instances for the second phase this frame.
        std::vector<RenderAction*> occlusionLateActions(LayerComposition* layerComposition, int depthIndex) const;

        /// The view index of the multi-view block being added, or -1.
        int _blockViewIndex = -1;
        int _blockViewCount = 0;
        std::shared_ptr<RenderTarget> _blockViewTarget;
        bool _multiViewLimitsWarned = false;
    };
}
