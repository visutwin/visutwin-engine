// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
#include "motionVectorDraw.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/scopedTimer.h"
#include "cullModeResolve.h"
#include "framework/batching/skinBatchInstance.h"
#include "multiDraw.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/camera.h"
#include "scene/clipPlanes.h"
#include "scene/graphNode.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "scene/morph.h"
#include "scene/shader-lib/programLibrary.h"
#include "scene/skinInstance.h"
#include "shadowCasterFiltering.h"

namespace visutwin::canvas
{
    Matrix4 motionPreviousClipFromWorld(const Matrix4& previousViewProjection, const std::array<float, 4>& jitters)
    {
        // clip.xy += (previous offset - current offset) * clip.w: a shift of the NDC position.
        const float dx = jitters[2] - jitters[0];
        const float dy = jitters[3] - jitters[1];
        Matrix4 result = previousViewProjection;
        for (int col = 0; col < 4; ++col) {
            const float w = previousViewProjection.getElement(col, 3);
            result.setElement(col, 0, previousViewProjection.getElement(col, 0) + dx * w);
            result.setElement(col, 1, previousViewProjection.getElement(col, 1) + dy * w);
        }
        return result;
    }

    void motionMorphParams(const float* weights, const float* previousWeights, const size_t weightCount,
        const uint32_t vertexCount, MorphInstance::GpuMorphParams& params,
        std::array<float, MorphInstance::MAX_ACTIVE_TARGETS>& previousOut)
    {
        params = MorphInstance::GpuMorphParams{};
        params.vertexCount = vertexCount;
        previousOut.fill(0.0f);

        constexpr float epsilon = 1e-5f;
        const auto strength = [&](const int i) {
            return std::max(std::abs(weights[i]), previousWeights ? std::abs(previousWeights[i]) : 0.0f);
        };
        static thread_local std::vector<int> active;
        active.clear();
        for (int i = 0; i < static_cast<int>(weightCount); ++i) {
            if (strength(i) > epsilon) {
                active.push_back(i);
            }
        }
        constexpr int maxActive = MorphInstance::MAX_ACTIVE_TARGETS;
        if (static_cast<int>(active.size()) > maxActive) {
            std::partial_sort(active.begin(), active.begin() + maxActive, active.end(),
                [&](const int a, const int b) { return strength(a) > strength(b); });
            active.resize(maxActive);
        }
        params.activeCount = static_cast<uint32_t>(active.size());
        for (size_t k = 0; k < active.size(); ++k) {
            params.indices[k] = static_cast<uint32_t>(active[k]);
            params.weights[k] = weights[active[k]];
            previousOut[k] = previousWeights ? previousWeights[active[k]] : weights[active[k]];
        }
    }

    void buildMotionPalette(std::vector<float>& out, const Matrix4& previousClipFromLocal,
        const std::array<float, MorphInstance::MAX_ACTIVE_TARGETS>& previousWeights,
        const float* palette, const float* previousPalette, const size_t matrixCount)
    {
        out.assign((2 + 2 * matrixCount) * 16, 0.0f);
        previousClipFromLocal.store(out.data());
        std::copy(previousWeights.begin(), previousWeights.end(), out.begin() + 16);
        for (size_t i = 0; i < matrixCount; ++i) {
            float* pair = out.data() + (2 + 2 * i) * 16;
            std::memcpy(pair, palette + i * 16, 16 * sizeof(float));
            std::memcpy(pair + 16, (previousPalette ? previousPalette : palette) + i * 16, 16 * sizeof(float));
        }
    }

    bool drawMotionVectors(GraphicsDevice* device, ProgramLibrary* programLibrary, MeshInstance* meshInstance,
        const MotionVectorView& view, Camera* camera)
    {
        if (!device || !programLibrary || !meshInstance || !meshInstance->mesh()) {
            return false;
        }
        // A screen-space instance has no place in the scene, and a splat cloud is drawn by a
        // program of its own, which writes no motion.
        if (meshInstance->screenSpace() || meshInstance->gsplatInstance()) {
            return false;
        }
        const auto* mesh = meshInstance->mesh();
        GraphNode* node = meshInstance->node();
        const bool dynamicBatch = meshInstance->isDynamicBatch();
        // A dynamic batch's vertices are placed by its palette alone.
        const Matrix4 world = node && !dynamicBatch ? node->worldTransform() : Matrix4::identity();

        // What deforms it, as it is this frame. The skin's palette is the one the forward
        // pass drew with (the update is once a frame, whoever asks first).
        auto* skin = dynamicBatch ? nullptr : meshInstance->skinInstance();
        auto* morph = dynamicBatch ? nullptr : meshInstance->morphInstance();
        auto* batch = dynamicBatch ? meshInstance->skinBatchInstance() : nullptr;
        const float* palette = nullptr;
        size_t matrixCount = 0;
        if (skin) {
            {
                const ScopedMilliseconds skinTimer(device->frameCounters().skinTime);
                skin->updateMatrixPalette(node);
            }
            palette = static_cast<const float*>(skin->paletteData());
            matrixCount = skin->paletteSizeBytes() / sizeof(Matrix4);
        } else if (batch) {
            palette = batch->paletteData();
            matrixCount = batch->paletteSizeBytes() / sizeof(Matrix4);
        }
        const bool morphed = morph && morph->morph() && morph->morph()->deltaBuffer();
        const float* weights = morphed ? morph->weights().data() : nullptr;
        const size_t weightCount = morphed ? morph->weights().size() : 0;

        // Every visit keeps the history, whether or not the instance is drawn.
        const MotionHistory::State& history = meshInstance->motionHistory().update(view.frame, world,
            palette, matrixCount * 16, weights, weightCount);
        if (!history.moved) {
            return false;
        }

        // Outside its visibility range it is not there, and inside a fade band it is dithered
        // as its forward draw is.
        MeshInstance::LodFadeDraw lod;
        if (view.lodViewer) {
            lod.state = meshInstance->visibilityFrom(*view.lodViewer);
            lod.viewer = *view.lodViewer;
            lod.jitter[0] = view.lodJitter[0];
            lod.jitter[1] = view.lodJitter[1];
        }
        if (lod.state.hidden()) {
            return false;
        }

        const auto& instancing = meshInstance->instancingData();
        const bool instanced = !dynamicBatch && instancing.vertexBuffer && instancing.count > 0;
        // A skinned or morphed mesh takes its deformation's vertex stage, not the instanced one.
        const bool skinned = skin != nullptr;
        const bool instancedDraw = instanced && !skinned && !morphed;

        // The material is bound when its opacity decides where the surface is, or when the
        // instance's copy of its block carries clipping planes or a crossfade.
        const Material* frontendMaterial = shadowFrontendMaterial(meshInstance);
        Material* material = meshInstance->material();
        const ClipPlanes* cameraClip = view.cameraClip && !view.cameraClip->empty() ? view.cameraClip : nullptr;
        uint32_t clip = CLIP_PLANES_NONE;
        if (material) {
            clip |= meshInstance->clipped() ? CLIP_PLANES_MESH : 0u;
            clip |= cameraClip ? CLIP_PLANES_CAMERA : 0u;
            if (lod.state.perInstance && instancedDraw) {
                clip |= CLIP_LOD_FADE_INSTANCED;
            } else if (!lod.state.perInstance && visibilityFadePartial(lod.state.fade)) {
                clip |= CLIP_LOD_FADE;
            }
        }

        const bool instanceColor = instancedDraw && instancing.vertexBuffer->format() &&
            instancing.vertexBuffer->format()->hasInstanceColor();
        const auto shader = programLibrary->getMotionShader(frontendMaterial, dynamicBatch, skinned, morphed,
            instancedDraw, instanceColor, clip);
        // A variant whose program is still compiling in a precompile draws nothing.
        if (!shader && !device->precompilePass()) {
            return false;
        }

        device->setCullMode(resolveCullMode(material, node));
        device->setVertexBuffer(mesh->getVertexBuffer(), 0);
        device->setMaterial(clip ? material : frontendMaterial);
        const MaterialUniforms* clipUniforms = clip
            ? meshInstance->overriddenUniforms(material, cameraClip,
                (clip & (CLIP_LOD_FADE | CLIP_LOD_FADE_INSTANCED)) ? &lod : nullptr)
            : nullptr;
        device->setInstanceMaterialUniforms(clipUniforms, clipUniforms ? meshInstance->overriddenUniformsVersion() : 0);
        device->setShader(shader);

        // The motion palette: the previous transform for every draw, the previous weights of a
        // morphed one and the joint pairs of a skinned or batched one.
        MorphInstance::GpuMorphParams morphParams;
        std::array<float, MorphInstance::MAX_ACTIVE_TARGETS> previousWeights{};
        if (morphed) {
            const ScopedMilliseconds morphTimer(device->frameCounters().morphTime);
            motionMorphParams(weights, history.previousWeights, weightCount,
                static_cast<uint32_t>(morph->morph()->vertexCount()), morphParams, previousWeights);
        }
        static thread_local std::vector<float> motionPalette;
        buildMotionPalette(motionPalette, view.previousClipFromWorld * history.previousWorld, previousWeights,
            palette, history.previousPalette, matrixCount);
        device->setDynamicBatchPalette(motionPalette.data(), motionPalette.size() * sizeof(float), 0);
        if (morphed) {
            device->setMorphState(morph->morph()->deltaBuffer(), &morphParams, sizeof(morphParams));
        }
        if ((skinned || morphed) && node && !device->precompilePass()) {
            node->markDeformedRendered(device->renderVersion());
            if (skin && skin->rootBone()) {
                skin->rootBone()->markDeformedRendered(device->renderVersion());
            }
        }

        const auto primitive = mesh->getPrimitive(mesh->drawStyle(meshInstance->renderStyle()));
        const auto indexBuffer = mesh->getIndexBuffer(mesh->drawStyle(meshInstance->renderStyle()));
        device->setTransformUniforms(view.viewProjection, world, meshInstance->ditherId(world));
        if (instancedDraw) {
            device->setVertexBuffer(instancing.vertexBuffer, 5);
            drawWithCommands(*device, primitive, indexBuffer, instancing.count, meshInstance->drawCommandsFor(camera));
            // The backends pick the instancing layout by scanning the bound slots.
            device->setVertexBuffer(nullptr, 5);
        } else if (dynamicBatch || skinned || morphed) {
            device->draw(primitive, indexBuffer, 1, -1, true, true);
        } else {
            drawWithCommands(*device, primitive, indexBuffer, 1, meshInstance->drawCommandsFor(camera));
        }
        if (clipUniforms) {
            device->setInstanceMaterialUniforms(nullptr, 0);
        }
        ++device->frameCounters().motionDraws;
        return true;
    }
}
