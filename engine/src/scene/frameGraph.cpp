// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//

#include "frameGraph.h"

#include <algorithm>
#include <cassert>

namespace visutwin::canvas
{
    void FrameGraph::reset()
    {
        _renderPasses.clear();
    }

    void FrameGraph::addRenderPass(const std::shared_ptr<RenderPass>& renderPass)
    {
        // A disabled pass is skipped with all its before and after passes, and is not updated.
        if (!renderPass->enabled()) {
            return;
        }

        // Can add or remove before and after passes, and enable or disable them, but not
        // disable the pass itself.
        renderPass->frameUpdate();

        for (const auto& pass : renderPass->beforePasses()) {
            addRenderPass(pass);
        }

        // Disabling a scheduled pass (from a frameUpdate) is unsupported: it could drop its
        // camera's prerender or postrender. Disable it before the frame is built.
        assert(renderPass->enabled() && "a frame pass was disabled while it was added to the frame");
        if (renderPass->enabled()) {
            _renderPasses.push_back(renderPass);
        }

        for (const auto& pass : renderPass->afterPasses()) {
            addRenderPass(pass);
        }
    }

    void FrameGraph::compile() {
        // Passes persist across frames: reset last frame's merge flags, and undo the stores and
        // mipmap generation this graph changed, before deriving them from this frame.
        for (auto renderPass : _renderPasses) {
            renderPass->setSkipStart(false);
            renderPass->setSkipEnd(false);
            renderPass->undoGraphAttachmentEdits();
        }

        // Most recent pass per target within THIS frame; a stale entry would propagate stores
        // onto last frame's pass.
        _renderTargetMap.clear();

        for (auto renderPass : _renderPasses) {
            RenderTarget* renderTarget = renderPass->renderTarget().get();

            // The back buffer (null target) takes part like any other target. A pass with no
            // colour ops (a grab) must not displace the pass that filled the target.
            const auto& colorArrayOps = renderPass->colorArrayOps();
            const auto depthStencilOps = renderPass->depthStencilOps();
            const bool participates = !colorArrayOps.empty() || depthStencilOps != nullptr;

            // previous pass using the same render target
            if (auto it = _renderTargetMap.find(renderTarget); it != _renderTargetMap.end()) {
                auto prevPass = it->second;

                // if we use the RT without clearing, make sure the previous pass stores data
                const auto& prevColorOps = prevPass->colorArrayOps();
                const size_t count = std::min(colorArrayOps.size(), prevColorOps.size());
                for (size_t j = 0; j < count; j++) {
                    const auto colorOps = colorArrayOps[j];
                    if (!colorOps->clear) {
                        prevPass->setAttachmentFlagByGraph(prevColorOps[j], prevColorOps[j]->store, true);
                    }
                }

                if (const auto prevDepth = prevPass->depthStencilOps(); depthStencilOps && prevDepth) {
                    if (!depthStencilOps->clearDepth) {
                        prevPass->setAttachmentFlagByGraph(prevDepth, prevDepth->storeDepth, true);
                    }
                    if (!depthStencilOps->clearStencil) {
                        prevPass->setAttachmentFlagByGraph(prevDepth, prevDepth->storeStencil, true);
                    }
                }
            }

            // add the pass to the map
            if (participates) {
                _renderTargetMap[renderTarget] = renderPass;
            }
        }

        // merge passes if possible
        if (_renderPasses.size() < 2) return;
        for (size_t i = 0; i < _renderPasses.size() - 1; i++) {
            auto firstPass = _renderPasses[i];
            auto firstRT = firstPass->renderTarget();
            auto secondPass = _renderPasses[i + 1];
            auto secondRT = secondPass->renderTarget();

            // Only passes with a render target merge; a null target is the back buffer, while a
            // pass with no target at all (a grab, an orchestrator) never merges.
            if (firstRT != secondRT || !firstPass->hasRenderTarget() || !secondPass->hasRenderTarget()) {
                continue;
            }

            // a pass that does not execute starts and ends no device pass, which the other would
            // depend on
            if (!firstPass->executeEnabled() || !secondPass->executeEnabled()) {
                continue;
            }

            // do not merge if the second pass clears any of the attachments
            const auto secondDepthStencilOps = secondPass->depthStencilOps();
            if (secondDepthStencilOps &&
                (secondDepthStencilOps->clearDepth || secondDepthStencilOps->clearStencil)) {
                continue;
            }

            const auto& secondColorArrayOps = secondPass->colorArrayOps();
            bool anyColorClear = false;
            for (const auto& colorOps : secondColorArrayOps) {
                if (colorOps->clear) {
                    anyColorClear = true;
                    break;
                }
            }
            if (anyColorClear) {
                continue;
            }

            // first pass cannot contain after passes
            if (firstPass->afterPasses().size() > 0) {
                continue;
            }

            // second pass cannot contain before passes
            if (secondPass->beforePasses().size() > 0) {
                continue;
            }

            // a callback between the two must run outside a device pass
            if (firstPass->hasOnAfter() || secondPass->hasOnBefore()) {
                continue;
            }

            // merge the passes
            firstPass->setSkipEnd(true);
            secondPass->setSkipStart(true);
        }

        // A merged pass is begun with its FIRST pass's ops and backends fix the pass end at
        // begin, so the first pass takes its LAST pass's stores and resolves (walked backwards
        // for chains); undone at the next compile like the stores.
        // DEVIATION: upstream keeps the first pass's raised stores, writing an MSAA surface
        // nothing reads.
        for (size_t i = _renderPasses.size() - 1; i-- > 0;) {
            const auto& firstPass = _renderPasses[i];
            if (!firstPass->skipEnd()) {
                continue;
            }
            const auto& lastPass = _renderPasses[i + 1];
            const auto& firstColorOps = firstPass->colorArrayOps();
            const auto& lastColorOps = lastPass->colorArrayOps();
            const size_t count = std::min(firstColorOps.size(), lastColorOps.size());
            for (size_t j = 0; j < count; j++) {
                firstPass->setAttachmentFlagByGraph(firstColorOps[j], firstColorOps[j]->store, lastColorOps[j]->store);
                firstPass->setAttachmentFlagByGraph(firstColorOps[j], firstColorOps[j]->resolve,
                    lastColorOps[j]->resolve);
            }
            const auto firstDepth = firstPass->depthStencilOps();
            const auto lastDepth = lastPass->depthStencilOps();
            if (firstDepth && lastDepth) {
                firstPass->setAttachmentFlagByGraph(firstDepth, firstDepth->storeDepth, lastDepth->storeDepth);
                firstPass->setAttachmentFlagByGraph(firstDepth, firstDepth->storeStencil, lastDepth->storeStencil);
                firstPass->setAttachmentFlagByGraph(firstDepth, firstDepth->resolveDepth, lastDepth->resolveDepth);
            }
        }

        // Skip mipmap generation for a cubemap until the last pass rendering it, when the passes
        // between need no cubemap (shadows), so mips are not regenerated after every face.
        Texture* lastCubeTexture = nullptr;
        std::shared_ptr<RenderPass> lastCubeRenderPass = nullptr;

        for (auto renderPass : _renderPasses) {
            auto renderTarget = renderPass->renderTarget();
            Texture* thisTexture = renderTarget ? renderTarget->colorBuffer() : nullptr;

            if (thisTexture && thisTexture->isCubemap()) {
                // if the previous pass used the same cubemap texture, it does not need mipmaps generated
                if (lastCubeTexture == thisTexture) {
                    auto& lastColorArrayOps = lastCubeRenderPass->colorArrayOps();
                    size_t count = lastColorArrayOps.size();
                    for (size_t j = 0; j < count; j++) {
                        lastCubeRenderPass->setAttachmentFlagByGraph(lastColorArrayOps[j],
                            lastColorArrayOps[j]->genMipmaps, false);
                    }
                }

                lastCubeTexture = renderTarget->colorBuffer();
                lastCubeRenderPass = renderPass;
            } else if (renderPass->requiresCubemaps()) {
                // if the cubemap is required, break the cubemap rendering chain
                lastCubeTexture = nullptr;
                lastCubeRenderPass = nullptr;
            }
        }

        _renderTargetMap.clear();
    }

    void FrameGraph::precompile()
    {
        // The flat list holds every before and after pass too (addRenderPass).
        for (const auto& pass : _renderPasses) {
            if (pass && pass->enabled() && pass->executeEnabled()) {
                pass->precompile();
            }
        }
    }

    void FrameGraph::render(GraphicsDevice* /*device*/) {
        compile();

        // Every pass creates its shaders before any pass draws (RenderPass::prepareShaders).
        for (const auto& pass : _renderPasses) {
            pass->prepareShadersWithChildren();
        }

        for (auto pass : _renderPasses) {
            pass->render();
        }
    }
}