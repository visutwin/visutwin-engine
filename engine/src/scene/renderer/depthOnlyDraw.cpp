// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2026
//
#include "depthOnlyDraw.h"

#include "core/scopedTimer.h"
#include "framework/batching/skinBatchInstance.h"
#include "platform/graphics/graphicsDevice.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/camera.h"
#include "scene/clipPlanes.h"
#include "scene/graphNode.h"
#include "scene/gsplat/gsplatInstance.h"
#include "scene/gsplat/gsplatResource.h"
#include "scene/mesh.h"
#include "scene/meshInstance.h"
#include "scene/multiMesh.h"
#include "scene/morph.h"
#include "scene/skinInstance.h"
#include "scene/shader-lib/programLibrary.h"
#include "scene/shader-lib/slangShaders.h"
#include "shadowCasterFiltering.h"
#include "cullModeResolve.h"
#include "multiDraw.h"

namespace visutwin::canvas
{
    namespace
    {
        // A splat cloud cast as opaque footprints clipped at the instance's alpha clip, from
        // the pass's camera at the viewport's pixel size.
        bool drawGSplatDepthOnly(GraphicsDevice* device, MeshInstance* meshInstance, GSplatInstance& gsplat,
            const Matrix4& viewProjection, DepthOnlyShaders& shaders, Camera* camera)
        {
            GSplatResource* resource = gsplat.resource();
            // A pass that never set its viewport would size every footprint to nothing.
            if (!camera || !camera->node() || !resource || !resource->splatBuffer() || resource->numSplats() <= 0 ||
                device->vw() <= 0.0f || device->vh() <= 0.0f) {
                return false;
            }
            if (!shaders.gsplat) {
                shaders.gsplat = getOrCreateSlangShader(device, "gsplat-render", shaders.vsm ? "shadow-vsm" : "shadow");
                if (!shaders.gsplat) {
                    return false;
                }
            }
            const bool orthographic = camera->projection() == ProjectionType::Orthographic;
            // Perspective VSM stores the distance from the light, orthographic the depth.
            const int vsmMode = shaders.vsm ? (orthographic ? 1 : 2) : 0;
            const Matrix4 model = meshInstance->node() ? meshInstance->node()->worldTransform() : Matrix4::identity();
            const GpuGSplatParams params = gsplat.shadowParams(model, camera->node()->worldTransform().inverse(),
                camera->projectionMatrix(), device->vw(), device->vh(), orthographic, vsmMode, camera->farClip());

            device->setCullMode(CullMode::CULLFACE_NONE);
            device->setMaterial(nullptr);
            device->setShader(shaders.gsplat);
            device->setVertexBuffer(meshInstance->mesh()->getVertexBuffer(), 0);
            resource->splatBuffer()->markStorageUse();
            // The shadow variant reads no order; the splats stand in for the order binding.
            device->setGSplatState(resource->splatBuffer(), resource->splatBuffer(), resource->shBuffer(),
                &params, sizeof(params));
            device->setTransformUniforms(viewProjection, model);
            device->draw(meshInstance->mesh()->getPrimitive(), meshInstance->mesh()->getIndexBuffer(),
                resource->numSplats(), -1, true, true);
            device->setShader(shaders.plain);
            return true;
        }
    }

    void prepareDepthOnlyShaders(const std::shared_ptr<GraphicsDevice>& device, const bool vsm)
    {
        if (const auto programLibrary = getProgramLibrary(device)) {
            programLibrary->prepareDepthOnlyShaders(vsm);
        }
    }

    bool drawDepthOnly(GraphicsDevice* device, ProgramLibrary* programLibrary,
        MeshInstance* meshInstance, const Matrix4& viewProjection, DepthOnlyShaders& shaders,
        Camera* camera)
    {
        if (!device || !programLibrary || !meshInstance || !meshInstance->mesh()) {
            return false;
        }
        // A screen-space instance has no depth-only view.
        if (meshInstance->screenSpace()) {
            return false;
        }
        // Culled outside its visibility range, dithered inside a fade band.
        MeshInstance::LodFadeDraw lod;
        if (shaders.lodViewer) {
            lod.state = meshInstance->visibilityFrom(*shaders.lodViewer);
            lod.viewer = *shaders.lodViewer;
            lod.jitter[0] = shaders.lodJitter[0];
            lod.jitter[1] = shaders.lodJitter[1];
        }
        if (lod.state.hidden()) {
            return false;
        }

        if (auto* gsplat = meshInstance->gsplatInstance()) {
            if (!drawGSplatDepthOnly(device, meshInstance, *gsplat, viewProjection, shaders, camera)) {
                return false;
            }
            meshInstance->setVisibleThisFrame(true);
            return true;
        }

        meshInstance->setVisibleThisFrame(true);
        // The caster's own cull mode, or the previous draw's would apply (AGENTS.md).
        device->setCullMode(resolveCullMode(meshInstance->material(), meshInstance->node()));
        device->setVertexBuffer(meshInstance->mesh()->getVertexBuffer(), 0);

        // A masked or shadow-dithered caster binds its material for the opacity frontend.
        const Material* frontendMaterial = shadowFrontendMaterial(meshInstance);

        // A clipped caster's planes ride in its copy of the material block, so it binds the
        // material too.
        Material* material = meshInstance->material();
        const ClipPlanes* cameraClip = shaders.cameraClip && !shaders.cameraClip->empty() ? shaders.cameraClip : nullptr;
        uint32_t clip = CLIP_PLANES_NONE;
        const std::shared_ptr<Shader> ownShader = shaders.materialShaders && material ? material->depthShader() : nullptr;
        // A shader of the material's own reads its own block, without planes.
        if (material && !ownShader) {
            clip |= meshInstance->clipped() ? CLIP_PLANES_MESH : 0u;
            clip |= cameraClip ? CLIP_PLANES_CAMERA : 0u;
            const bool instancedDraw = meshInstance->instancingData().vertexBuffer && meshInstance->instancingData().count > 0;
            if (lod.state.perInstance && instancedDraw) {
                clip |= CLIP_LOD_FADE_INSTANCED;
            } else if (!lod.state.perInstance && visibilityFadePartial(lod.state.fade)) {
                clip |= CLIP_LOD_FADE;
            }
        }
        device->setMaterial(clip || ownShader ? material : frontendMaterial);
        const MaterialUniforms* clipUniforms = clip
            ? meshInstance->overriddenUniforms(material, cameraClip,
                (clip & (CLIP_LOD_FADE | CLIP_LOD_FADE_INSTANCED)) ? &lod : nullptr)
            : nullptr;
        device->setInstanceMaterialUniforms(clipUniforms, clipUniforms ? meshInstance->overriddenUniformsVersion() : 0);

        const auto* mesh = meshInstance->mesh();
        const auto& instancing = meshInstance->instancingData();
        const bool isInstanced = instancing.vertexBuffer && instancing.count > 0;

        if (isInstanced) {
            // Hardware instancing: the instance buffer at slot 5, drawn instanced.
            const bool instanceColor = instancing.vertexBuffer->format() &&
                instancing.vertexBuffer->format()->hasInstanceColor();
            auto& cachedVariant = instanceColor ? shaders.instancedColor : shaders.instanced;
            // A variant whose program is still compiling in a precompile draws nothing.
            if (const auto variant = ownShader ? ownShader : shadowCasterShader(programLibrary, frontendMaterial,
                    cachedVariant, false, false, false, true, instanceColor, shaders.vsm, clip); variant || device->nullVariantSkipsDraw()) {
                device->setShader(variant);
            }
            // Instances live in the node's space (matrix_model * instance).
            device->setTransformUniforms(viewProjection, meshInstance->node()
                ? meshInstance->node()->worldTransform() : Matrix4::identity());
            const auto& primitive = mesh->getPrimitive(mesh->drawStyle(meshInstance->renderStyle()));
            const auto& indexBuffer = mesh->getIndexBuffer(mesh->drawStyle(meshInstance->renderStyle()));
            // GPU-culled for this view (a shadow face's camera): its compacted set, counted by the
            // cull's indirect arguments.
            const MeshInstance::GpuCullOutput* culled = camera && meshInstance->gpuCullingEnabled()
                ? meshInstance->culledOutput(camera, device->renderVersion()) : nullptr;
            if (culled) {
                device->setVertexBuffer(culled->compacted, 5);
                device->setIndirectDrawBuffer(culled->culler->indirectArgsNativeBuffer());
                if (const auto& multiMesh = meshInstance->multiMesh()) {
                    device->multiDrawIndirect(primitive, indexBuffer, 0, multiMesh->memberCount());
                } else {
                    device->draw(primitive, indexBuffer, 0, 0, true, true);
                }
            } else {
                device->setVertexBuffer(instancing.vertexBuffer, 5);
                drawWithCommands(*device, primitive, indexBuffer, instancing.count,
                    meshInstance->drawCommandsFor(camera));
            }
            // Unbind slot 5: a leftover binding would follow the next caster into its pipeline.
            device->setVertexBuffer(nullptr, 5);
            device->setShader(shaders.plain);
        } else if (meshInstance->isDynamicBatch()) {
            // A variant whose program is still compiling in a precompile draws nothing.
            if (const auto variant = ownShader ? ownShader : shadowCasterShader(programLibrary, frontendMaterial,
                    shaders.dynamicBatch, true, false, false, false, false, shaders.vsm, clip); variant || device->nullVariantSkipsDraw()) {
                device->setShader(variant);
            }
            if (auto* sbi = meshInstance->skinBatchInstance()) {
                device->setDynamicBatchPalette(sbi->paletteData(), sbi->paletteSizeBytes(),
                    sbi->paletteVersion());
            }
            // The batch's dither offset, as the forward pass hands it.
            device->setTransformUniforms(viewProjection, Matrix4::identity(),
                meshInstance->ditherId(Matrix4::identity()));
            device->draw(mesh->getPrimitive(mesh->drawStyle(meshInstance->renderStyle())),
                mesh->getIndexBuffer(mesh->drawStyle(meshInstance->renderStyle())), 1, -1, true, true);
            device->setShader(shaders.plain);
        } else if (meshInstance->skinInstance() || meshInstance->morphInstance()) {
            // Skinned / morphed: the matching variant, the palette (slot 6), the morph buffers
            // (slots 9/10).
            const bool skinned = meshInstance->skinInstance() != nullptr;
            const bool morphed = meshInstance->morphInstance() != nullptr;
            auto& cachedVariant = skinned
                ? (morphed ? shaders.skinnedMorphed : shaders.skinned)
                : shaders.morphed;
            // A variant whose program is still compiling in a precompile draws nothing.
            if (const auto variant = ownShader ? ownShader : shadowCasterShader(programLibrary, frontendMaterial,
                    cachedVariant, false, skinned, morphed, false, false, shaders.vsm, clip); variant || device->nullVariantSkipsDraw()) {
                device->setShader(variant);
            }
            if (skinned) {
                auto* si = meshInstance->skinInstance();
                // Marks the mesh's and the skeleton's hierarchies drawn for their anim components.
                if (meshInstance->node() && !device->precompilePass()) {
                    meshInstance->node()->markDeformedRendered(device->renderVersion());
                }
                if (si->rootBone() && !device->precompilePass()) {
                    si->rootBone()->markDeformedRendered(device->renderVersion());
                }
                {
                    // The palette updates wherever first reached, so it is timed here too.
                    const ScopedMilliseconds skinTimer(device->frameCounters().skinTime);
                    si->updateMatrixPalette(meshInstance->node());
                }
                device->setDynamicBatchPalette(si->paletteData(), si->paletteSizeBytes(),
                    si->paletteVersion());
            }
            if (morphed) {
                auto* mi = meshInstance->morphInstance();
                if (meshInstance->node() && !device->precompilePass()) {
                    meshInstance->node()->markDeformedRendered(device->renderVersion());
                }
                if (mi->morph() && mi->morph()->deltaBuffer()) {
                    const MorphInstance::GpuMorphParams* params = nullptr;
                    {
                        const ScopedMilliseconds morphTimer(device->frameCounters().morphTime);
                        params = &mi->gpuParams();
                    }
                    device->setMorphState(mi->morph()->deltaBuffer(), params, sizeof(*params));
                }
            }
            const auto modelMatrix = meshInstance->node()
                ? meshInstance->node()->worldTransform() : Matrix4::identity();
            device->setTransformUniforms(viewProjection, modelMatrix, meshInstance->ditherId(modelMatrix));
            device->draw(mesh->getPrimitive(mesh->drawStyle(meshInstance->renderStyle())),
                mesh->getIndexBuffer(mesh->drawStyle(meshInstance->renderStyle())), 1, -1, true, true);
            device->setShader(shaders.plain);
        } else {
            // A caster with a frontend or clipping swaps in its own variant and restores the
            // plain one.
            if (ownShader || frontendMaterial || clip) {
                if (const auto variant = ownShader ? ownShader : programLibrary->getShadowShader(frontendMaterial,
                        false, false, false, false, false, shaders.vsm, clip); variant || device->nullVariantSkipsDraw()) {
                    device->setShader(variant);
                }
            }
            const auto modelMatrix = meshInstance->node()
                ? meshInstance->node()->worldTransform() : Matrix4::identity();
            // The mesh's dither offset, as its forward draws use.
            device->setTransformUniforms(viewProjection, modelMatrix, meshInstance->ditherId(modelMatrix));
            drawWithCommands(*device, mesh->getPrimitive(mesh->drawStyle(meshInstance->renderStyle())),
                mesh->getIndexBuffer(mesh->drawStyle(meshInstance->renderStyle())), 1,
                meshInstance->drawCommandsFor(camera));
            if (ownShader || frontendMaterial || clip) {
                device->setShader(shaders.plain);
            }
        }
        if (clipUniforms) {
            device->setInstanceMaterialUniforms(nullptr, 0);
        }
        return true;
    }
}
