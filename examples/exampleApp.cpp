// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 22.08.2026
//
// The metal-cpp *_PRIVATE_IMPLEMENTATION translation unit for every example: exactly one per
// executable must define it, and the engine library has none.
//
#ifdef VISUTWIN_HAS_METAL
#define NS_PRIVATE_IMPLEMENTATION
#define MTL_PRIVATE_IMPLEMENTATION
#define MTK_PRIVATE_IMPLEMENTATION
#define CA_PRIVATE_IMPLEMENTATION
#endif

#include "exampleApp.h"
#include "motionVectorPreview.h"
#include "scene/graphics/motionBlurEffect.h"

#ifdef VISUTWIN_HAS_METAL
#include <QuartzCore/QuartzCore.hpp>
#endif

#include <utility>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "extras/script/cameraControls.h"
#include "framework/components/button/buttonComponentSystem.h"
#include "framework/components/element/elementComponentSystem.h"
#include "framework/components/screen/screenComponentSystem.h"
#include "framework/input/elementInput.h"
#include "framework/constants.h"
#include "scene/materials/standardMaterial.h"
#include "framework/extras/miniStats/miniStats.h"
#include "framework/handlers/fontResource.h"
#include "core/log.h"
#include "framework/components/componentRegistry.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/gsplat/gsplatComponent.h"
#include "framework/properties/propertyTable.h"
#include "scene/mesh.h"
#include "platform/graphics/instanceCuller.h"
#include "platform/graphics/vertexBuffer.h"
#include "platform/graphics/vertexFormat.h"
#include "scene/meshInstance.h"

namespace visutwin::canvas
{
    namespace
    {
        /// Events a person at the machine produces (not window, display or quit events).
        bool isUserInputEvent(const Uint32 type)
        {
            return (type >= SDL_EVENT_KEY_DOWN && type < SDL_EVENT_CLIPBOARD_UPDATE)
                || (type >= SDL_EVENT_PEN_PROXIMITY_IN && type < SDL_EVENT_CAMERA_DEVICE_ADDED);
        }
    }

    ExampleApp::ExampleApp(ExampleOptions options)
        : _options(std::move(options))
    {
    }

    ExampleApp::~ExampleApp()
    {
        // Normally a no-op: run() has already torn everything down.
        shutdown();
    }

    int ExampleApp::run()
    {
        log::init();
        if (_options.debugLogging) {
            log::set_level_debug();
        }

        spdlog::info("Example {} ({})", title(), exampleId());
        if (!initWindow() || !initEngine()) {
            shutdown();
            return -1;
        }

        if (!create()) {
            spdlog::error("{}: create() failed", exampleId());
            // Release what create() built before failing, while the engine is alive.
            destroy();
            shutdown();
            return -1;
        }

        // The HUD draws on the UI layer: give it a camera where the example has none (after
        // create(), which builds the example's cameras).
        if (_miniStats) {
            createUiCamera();
        }


        // VISUTWIN_AMBIENT_SH=r,g,b: a uniform SH probe on the scene (AGENTS.md, measuring a
        // backend divergence).
        if (const char* sh = std::getenv("VISUTWIN_AMBIENT_SH"); sh && *sh) {
            float r = 0.0f, g = 0.0f, b = 0.0f;
            if (std::sscanf(sh, "%f,%f,%f", &r, &g, &b) == 3) {
                std::array<Vector3, 9> coefficients{};
                coefficients[0] = Vector3(r, g, b);
                scene()->setAmbientSH(coefficients);
                spdlog::info("Ambient SH probe: uniform ({}, {}, {}) from VISUTWIN_AMBIENT_SH", r, g, b);
            } else {
                spdlog::warn("VISUTWIN_AMBIENT_SH='{}' is not r,g,b; ignored", sh);
            }
        }

        // VISUTWIN_SSR_FLOOR=y,size[,ssr[,pole[,gloss]]]: a mirror floor with SSR and both grabs
        // requested on every camera; ssr 0 is the control.
        if (const char* floor = std::getenv("VISUTWIN_SSR_FLOOR"); floor && *floor) {
            float y = 0.0f, size = 100.0f;
            int ssr = 1;
            // Fourth field: a magenta pole at x = pole; its reflection must be collinear with it.
            float pole = 0.0f;
            // Fifth field: the floor's gloss (default 0.98).
            float gloss = 0.98f;
            const int fields = std::sscanf(floor, "%f,%f,%d,%f,%f", &y, &size, &ssr, &pole, &gloss);
            if (fields >= 2) {
                auto* material = new StandardMaterial();
                material->setName("ssr-floor");
                // A mirror: a metal reflects its base colour, so a dark one hides the reflection.
                material->setDiffuse(Color(0.95f, 0.95f, 0.95f));
                material->setGloss(std::clamp(gloss, 0.0f, 1.0f));
                material->setMetalness(1.0f);
                material->setUseMetalness(true);
                material->setUseScreenSpaceReflection(ssr != 0);
                createPrimitive("plane", material, Vector3(0.0f, y, 0.0f), Vector3(size, 1.0f, size));
                if (fields >= 4) {
                    auto* poleMaterial = new StandardMaterial();
                    poleMaterial->setName("ssr-pole");
                    poleMaterial->setDiffuse(Color(0.0f, 0.0f, 0.0f));
                    poleMaterial->setEmissive(Color(1.0f, 0.0f, 1.0f));
                    const float height = size / 10.0f;
                    createPrimitive("box", poleMaterial, Vector3(pole, y + height * 0.5f, 0.0f),
                        Vector3(height * 0.3f, height, height * 0.3f));
                }
                int cameras = 0;
                for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                        auto* e = dynamic_cast<Entity*>(n);
                        return e && e->findComponent<CameraComponent>() != nullptr; })) {
                    auto* camera = static_cast<Entity*>(node)->findComponent<CameraComponent>();
                    camera->requestSceneColorMap(true);
                    camera->requestSceneDepthMap(true);
                    ++cameras;
                }
                spdlog::info("SSR floor: y {} size {} ssr {} gloss {} from VISUTWIN_SSR_FLOOR; grabs requested on {} camera(s)",
                    y, size, ssr, gloss, cameras);
            } else {
                spdlog::warn("VISUTWIN_SSR_FLOOR='{}' is not y,size[,ssr]; ignored", floor);
            }
        }

        // VISUTWIN_BLOOM_THRESHOLD=t on every camera; t = 0 must be bit-identical to unset.
        if (const char* bloom = std::getenv("VISUTWIN_BLOOM_THRESHOLD"); bloom && *bloom) {
            float threshold = 0.0f;
            if (std::sscanf(bloom, "%f", &threshold) == 1) {
                int cameras = 0;
                for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                        auto* e = dynamic_cast<Entity*>(n);
                        return e && e->findComponent<CameraComponent>() != nullptr; })) {
                    static_cast<Entity*>(node)->findComponent<CameraComponent>()->rendering().bloomThreshold = threshold;
                    ++cameras;
                }
                spdlog::info("Bloom threshold {} on {} camera(s) from VISUTWIN_BLOOM_THRESHOLD", threshold, cameras);
            } else {
                spdlog::warn("VISUTWIN_BLOOM_THRESHOLD='{}' is not a number; ignored", bloom);
            }
        }

        // VISUTWIN_MOTION_VECTORS=1 renders a motion-vector map for every camera, 2 also shows the
        // first camera's, 0 turns it off everywhere (TAA's request included).
        if (const char* motion = std::getenv("VISUTWIN_MOTION_VECTORS"); motion && *motion == '0') {
            for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                    auto* e = dynamic_cast<Entity*>(n);
                    return e && e->findComponent<CameraComponent>() != nullptr; })) {
                auto* camera = static_cast<Entity*>(node)->findComponent<CameraComponent>();
                camera->rendering().motionVectors = false;
                camera->taa().motionVectors = false;
            }
            spdlog::info("Motion vectors off on every camera from VISUTWIN_MOTION_VECTORS");
        } else if (motion && (*motion == '1' || *motion == '2')) {
            int cameras = 0;
            CameraComponent* first = nullptr;
            for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                    auto* e = dynamic_cast<Entity*>(n);
                    return e && e->findComponent<CameraComponent>() != nullptr; })) {
                auto* camera = static_cast<Entity*>(node)->findComponent<CameraComponent>();
                camera->rendering().motionVectors = true;
                first = first ? first : camera;
                ++cameras;
            }
            if (*motion == '2' && first) {
                _motionVectorPreview = std::make_shared<MotionVectorPreviewPass>(_device, first);
                _motionVectorPreview->init(nullptr);
                _engine->renderer()->addAppendPass(_motionVectorPreview);
            }
            spdlog::info("Motion vectors on {} camera(s) from VISUTWIN_MOTION_VECTORS{}", cameras,
                *motion == '2' ? ", shown over the window" : "");
        }

        // VISUTWIN_TAA=1 turns TAA on for every camera, 2 with upscaling from half resolution.
        if (const char* taa = std::getenv("VISUTWIN_TAA"); taa && (*taa == '1' || *taa == '2')) {
            int cameras = 0;
            for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                    auto* e = dynamic_cast<Entity*>(n);
                    return e && e->findComponent<CameraComponent>() != nullptr; })) {
                auto* camera = static_cast<Entity*>(node)->findComponent<CameraComponent>();
                camera->taa().enabled = true;
                if (*taa == '2') {
                    camera->taa().upscale = true;
                    camera->rendering().renderTargetScale = 0.5f;
                }
                ++cameras;
            }
            spdlog::info("TAA{} on {} camera(s) from VISUTWIN_TAA", *taa == '2' ? " upscaling from half resolution" : "",
                cameras);
        }

        // VISUTWIN_TAA_PLATFORM=1 resolves every camera's TAA through the platform's temporal scaler
        // (MetalFX), =0 through the engine's.
        if (const char* platform = std::getenv("VISUTWIN_TAA_PLATFORM"); platform && (*platform == '0' || *platform == '1')) {
            int cameras = 0;
            for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                    auto* e = dynamic_cast<Entity*>(n);
                    return e && e->findComponent<CameraComponent>() != nullptr; })) {
                static_cast<Entity*>(node)->findComponent<CameraComponent>()->taa().platformScaler = *platform == '1';
                ++cameras;
            }
            spdlog::info("TAA platform scaler {} on {} camera(s) from VISUTWIN_TAA_PLATFORM",
                *platform == '1' ? "on" : "off", cameras);
        }

        // VISUTWIN_ATLAS_IMPORTANCE=1: importance-sized clustered atlas slots, any split dropped.
        if (const char* importance = std::getenv("VISUTWIN_ATLAS_IMPORTANCE"); importance && *importance == '1') {
            auto& lighting = _engine->scene()->lighting();
            lighting.atlasImportanceSizing = true;
            lighting.atlasSplit.clear();
            spdlog::info("Importance-sized shadow atlas from VISUTWIN_ATLAS_IMPORTANCE");
        }

        // VISUTWIN_SSR_HIZ=1 traces every camera's SSR through its Hi-Z pyramid.
        if (const char* hiZ = std::getenv("VISUTWIN_SSR_HIZ"); hiZ && *hiZ == '1') {
            int cameras = 0;
            for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                    auto* e = dynamic_cast<Entity*>(n);
                    return e && e->findComponent<CameraComponent>() != nullptr; })) {
                static_cast<Entity*>(node)->findComponent<CameraComponent>()->setSsrHiZ(true);
                ++cameras;
            }
            spdlog::info("Hi-Z screen-space reflections on {} camera(s) from VISUTWIN_SSR_HIZ", cameras);
        }

        // VISUTWIN_GSPLAT_GPU_SORT=1 sorts and culls every splat component on the GPU.
        if (const char* gpuSort = std::getenv("VISUTWIN_GSPLAT_GPU_SORT"); gpuSort && *gpuSort == '1') {
            int components = 0;
            for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                    auto* e = dynamic_cast<Entity*>(n);
                    return e && e->findComponent<GSplatComponent>() != nullptr; })) {
                static_cast<Entity*>(node)->findComponent<GSplatComponent>()->setGpuSort(true);
                ++components;
            }
            spdlog::info("GPU splat sorting on {} component(s) from VISUTWIN_GSPLAT_GPU_SORT", components);
        }

        // VISUTWIN_CONTACT_SHADOWS=<length>[,thickness[,steps]] on every camera (world units).
        if (const char* contact = std::getenv("VISUTWIN_CONTACT_SHADOWS"); contact && *contact) {
            float length = 0.0f;
            float thickness = 0.0f;
            int steps = 0;
            std::sscanf(contact, "%f,%f,%d", &length, &thickness, &steps);
            int cameras = 0;
            if (length > 0.0f) {
                for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                        auto* e = dynamic_cast<Entity*>(n);
                        return e && e->findComponent<CameraComponent>() != nullptr; })) {
                    auto& settings = static_cast<Entity*>(node)->findComponent<CameraComponent>()->contactShadows();
                    settings.enabled = true;
                    settings.length = length;
                    if (thickness > 0.0f) {
                        settings.thickness = thickness;
                    }
                    if (steps > 0) {
                        settings.steps = steps;
                    }
                    ++cameras;
                }
            }
            spdlog::info("Contact shadows (length {}) on {} camera(s) from VISUTWIN_CONTACT_SHADOWS", length, cameras);
        }

        // VISUTWIN_MOTION_BLUR=<shutter>[,samples] gives every camera a MotionBlurEffect.
        if (const char* blur = std::getenv("VISUTWIN_MOTION_BLUR"); blur && *blur) {
            float shutter = 0.0f;
            int samples = 0;
            std::sscanf(blur, "%f,%d", &shutter, &samples);
            int cameras = 0;
            if (shutter > 0.0f) {
                for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                        auto* e = dynamic_cast<Entity*>(n);
                        return e && e->findComponent<CameraComponent>() != nullptr; })) {
                    auto effect = std::make_shared<MotionBlurEffect>();
                    effect->shutter = shutter;
                    if (samples > 0) {
                        effect->samples = samples;
                    }
                    if (static_cast<Entity*>(node)->findComponent<CameraComponent>()->addFrameEffect(effect)) {
                        ++cameras;
                    }
                }
            }
            spdlog::info("Motion blur (shutter {}) on {} camera(s) from VISUTWIN_MOTION_BLUR", shutter, cameras);
        }

        // VISUTWIN_BLOOM_HIGH_QUALITY=1 blooms every camera from its full-resolution scene.
        if (const char* hq = std::getenv("VISUTWIN_BLOOM_HIGH_QUALITY"); hq && *hq == '1') {
            int cameras = 0;
            for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                    auto* e = dynamic_cast<Entity*>(n);
                    return e && e->findComponent<CameraComponent>() != nullptr; })) {
                static_cast<Entity*>(node)->findComponent<CameraComponent>()->rendering().bloomHighQuality = true;
                ++cameras;
            }
            spdlog::info("High-quality bloom on {} camera(s) from VISUTWIN_BLOOM_HIGH_QUALITY", cameras);
        }

        // VISUTWIN_DEBUG_PASS=n renders every camera with DebugShaderPass n.
        if (const char* pass = std::getenv("VISUTWIN_DEBUG_PASS"); pass && *pass) {
            int value = -1;
            if (std::sscanf(pass, "%d", &value) == 1 && value >= 0) {
                int cameras = 0;
                for (GraphNode* node : _engine->root()->find([](GraphNode* n) {
                        auto* e = dynamic_cast<Entity*>(n);
                        return e && e->findComponent<CameraComponent>() != nullptr; })) {
                    if (auto* camera = static_cast<Entity*>(node)->findComponent<CameraComponent>()->camera()) {
                        camera->setDebugShaderPass(static_cast<DebugShaderPass>(value));
                        ++cameras;
                    }
                }
                spdlog::info("Debug shader pass {} on {} camera(s) from VISUTWIN_DEBUG_PASS", value, cameras);
            } else {
                spdlog::warn("VISUTWIN_DEBUG_PASS='{}' is not a DebugShaderPass value; ignored", pass);
            }
        }

        // VISUTWIN_TONE_MAPPING=n sets Tonemap n on the scene and every camera; an example setting
        // its own later wins.
        if (const char* mode = std::getenv("VISUTWIN_TONE_MAPPING"); mode && *mode) {
            int value = -2;
            if (std::sscanf(mode, "%d", &value) == 1 && value >= TONEMAP_LINEAR && value <= TONEMAP_AGX_PUNCHY) {
                _engine->scene()->setToneMapping(value);
                int cameras = 0;
                for (auto* camera : _engine->components().instances<CameraComponent>()) {
                    if (camera) {
                        camera->setToneMapping(value);
                        ++cameras;
                    }
                }
                spdlog::info("Tone mapping {} on the scene and {} camera(s) from VISUTWIN_TONE_MAPPING", value, cameras);
            } else {
                spdlog::warn("VISUTWIN_TONE_MAPPING='{}' is not a Tonemap value; ignored", mode);
            }
        }

        // VISUTWIN_HIZ=1 requests the Hi-Z pyramid (and the scene depth map) on every camera.
        if (const char* hiZ = std::getenv("VISUTWIN_HIZ"); hiZ && *hiZ == '1') {
            int cameras = 0;
            for (auto* camera : _engine->components().instances<CameraComponent>()) {
                if (camera) {
                    camera->requestHiZ(true);
                    ++cameras;
                }
            }
            spdlog::info("Hi-Z pyramid requested on {} camera(s) from VISUTWIN_HIZ", cameras);
        }

        // VISUTWIN_CAMERA_FRAME=1 renders every camera through a camera frame.
        if (const char* frame = std::getenv("VISUTWIN_CAMERA_FRAME"); frame && *frame == '1') {
            int cameras = 0;
            for (auto* camera : _engine->components().instances<CameraComponent>()) {
                if (camera) {
                    camera->rendering().useCameraFrame = true;
                    ++cameras;
                }
            }
            spdlog::info("Camera frame on {} camera(s) from VISUTWIN_CAMERA_FRAME", cameras);
        }

        // VISUTWIN_GPU_CULL=1 GPU-culls every instanced mesh instance, 2 adds occlusion (and
        // requests the Hi-Z pyramid), 3 occlusion without the second phase (what comes into view
        // a frame late). The frames must match the ones without it.
        if (const char* gpuCull = std::getenv("VISUTWIN_GPU_CULL");
            gpuCull && (*gpuCull == '1' || *gpuCull == '2' || *gpuCull == '3')) {
            const bool occlusion = *gpuCull != '1';
            int culled = 0;
            for (auto* render : _engine->components().instances<RenderComponent>()) {
                for (MeshInstance* meshInstance : render ? render->meshInstances() : std::vector<MeshInstance*>{}) {
                    const auto& instancing = meshInstance ? meshInstance->instancingData() : MeshInstance::InstancingData{};
                    if (!meshInstance || !meshInstance->mesh() || !instancing.vertexBuffer || instancing.count <= 0) {
                        continue;
                    }
                    // The cull compacts 80-byte records: a 64-byte buffer gets a white colour.
                    if (instancing.vertexBuffer->format() && instancing.vertexBuffer->format()->size() == 64 &&
                        !instancing.vertexBuffer->storage().empty()) {
                        const auto& source = instancing.vertexBuffer->storage();
                        const size_t count = std::min(static_cast<size_t>(instancing.count), source.size() / 64);
                        VertexBufferOptions coloured;
                        coloured.data.resize(count * 80);
                        constexpr float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                        for (size_t i = 0; i < count; ++i) {
                            std::memcpy(coloured.data.data() + i * 80, source.data() + i * 64, 64);
                            std::memcpy(coloured.data.data() + i * 80 + 64, white, sizeof(white));
                        }
                        meshInstance->setInstancing(_engine->graphicsDevice()->createVertexBuffer(
                            VertexFormat::colorInstancingFormat(), static_cast<int>(count), coloured),
                            static_cast<int>(count));
                    }
                    // the largest axis of any instance matrix (64-byte records or wider)
                    const auto& storage = instancing.vertexBuffer->storage();
                    const size_t stride = instancing.vertexBuffer->format() ?
                        static_cast<size_t>(instancing.vertexBuffer->format()->size()) : 0u;
                    float scale = 1.0f;
                    for (size_t i = 0; stride >= 64 && (i + 1) * stride <= storage.size() &&
                         i < static_cast<size_t>(instancing.count); ++i) {
                        float m[16];
                        std::memcpy(m, storage.data() + i * stride, sizeof(m));
                        for (int c = 0; c < 3; ++c) {
                            scale = std::max(scale, std::sqrt(m[4 * c] * m[4 * c] + m[4 * c + 1] * m[4 * c + 1] +
                                m[4 * c + 2] * m[4 * c + 2]));
                        }
                    }
                    const BoundingBox& bounds = meshInstance->mesh()->aabb();
                    const float radius = (bounds.center().length() + bounds.halfExtents().length()) * scale;
                    meshInstance->enableGpuInstanceCulling(_engine->graphicsDevice().get(), radius);
                    meshInstance->setGpuOcclusionCulling(occlusion);
                    _gpuCulledInstances.push_back(meshInstance);
                    ++culled;
                }
            }
            int cameras = 0;
            if (occlusion) {
                for (auto* camera : _engine->components().instances<CameraComponent>()) {
                    if (camera) {
                        camera->requestHiZ(true);
                        camera->camera()->setGpuOcclusionSecondPhase(*gpuCull == '2');
                        ++cameras;
                    }
                }
            }
            spdlog::info("GPU instance culling on {} mesh instance(s){} from VISUTWIN_GPU_CULL", culled,
                occlusion ? std::format(", occlusion against the Hi-Z pyramid of {} camera(s)", cameras) : "");
        }

        // VISUTWIN_CLIP_PLANE=nx,ny,nz,d[,camera]: one clipping plane on every render component's
        // mesh instances, or with camera = 1 on every camera (no shadow clipping then).
        if (const char* clip = std::getenv("VISUTWIN_CLIP_PLANE"); clip && *clip) {
            float nx = 0.0f, ny = 0.0f, nz = 0.0f, d = 0.0f;
            int onCamera = 0;
            if (std::sscanf(clip, "%f,%f,%f,%f,%d", &nx, &ny, &nz, &d, &onCamera) >= 4) {
                const std::vector<Plane> planes{Plane(Vector3(nx, ny, nz), d)};
                int count = 0;
                if (onCamera) {
                    for (auto* camera : _engine->components().instances<CameraComponent>()) {
                        if (camera) {
                            camera->setClippingPlanes(planes);
                            ++count;
                        }
                    }
                } else {
                    for (auto* render : _engine->components().instances<RenderComponent>()) {
                        if (render) {
                            render->setClippingPlanes(planes);
                            ++count;
                        }
                    }
                }
                spdlog::info("Clipping plane ({}, {}, {}, {}) on {} {} from VISUTWIN_CLIP_PLANE", nx, ny, nz, d,
                    count, onCamera ? "camera(s)" : "render component(s)");
            } else {
                spdlog::warn("VISUTWIN_CLIP_PLANE='{}' is not nx,ny,nz,d[,camera]; ignored", clip);
            }
        }

        // VISUTWIN_SET_PROPERTY="path:type.property=value[;...]" sets entity properties through the
        // property table; VISUTWIN_DUMP_PROPERTIES=1 (or a path) logs them. Both once, after create().
        if (const char* assignments = std::getenv("VISUTWIN_SET_PROPERTY"); assignments && *assignments) {
            std::string_view rest(assignments);
            while (!rest.empty()) {
                const size_t end = std::min(rest.find(';'), rest.size());
                const std::string_view assignment = rest.substr(0, end);
                rest = end < rest.size() ? rest.substr(end + 1) : std::string_view();
                if (assignment.empty()) {
                    continue;
                }
                const PropertyStatus status = applyPropertyAssignment(*_engine, assignment);
                if (status == PropertyStatus::Ok) {
                    spdlog::info("Set {} from VISUTWIN_SET_PROPERTY", assignment);
                } else {
                    spdlog::warn("VISUTWIN_SET_PROPERTY '{}' not applied: {}", assignment, propertyStatusName(status));
                }
            }
        }
        if (const char* dump = std::getenv("VISUTWIN_DUMP_PROPERTIES"); dump && *dump) {
            const std::string_view under = std::string_view(dump) == "1" ? std::string_view() : std::string_view(dump);
            Entity* top = _engine->entityByPath(under);
            if (!top) {
                spdlog::warn("VISUTWIN_DUMP_PROPERTIES: no entity at '{}'", under);
            }
            const auto visit = [](const auto& self, GraphNode* node) -> void {
                if (auto* entity = dynamic_cast<Entity*>(node); entity && entity->parent()) {
                    spdlog::info("Properties of '{}' (id {}):\n{}", entity->path(), entity->id().value,
                        describeEntityProperties(*entity));
                }
                node->forEachChild([&](GraphNode* child) { self(self, child); });
            };
            if (top) {
                visit(visit, top);
            }
        }

        // VISUTWIN_SHADOW_TYPE=n on every shadow-casting directional light.
        if (const char* type = std::getenv("VISUTWIN_SHADOW_TYPE"); type && *type) {
            int value = -1;
            if (std::sscanf(type, "%d", &value) == 1 && value >= 0) {
                int lights = 0;
                for (auto* light : _engine->components().instances<LightComponent>()) {
                    if (light && light->type() == LightType::LIGHTTYPE_DIRECTIONAL && light->castShadows()) {
                        light->setShadowType(static_cast<ShadowType>(value));
                        ++lights;
                    }
                }
                spdlog::info("Shadow type {} on {} directional light(s) from VISUTWIN_SHADOW_TYPE", value, lights);
            } else {
                spdlog::warn("VISUTWIN_SHADOW_TYPE='{}' is not a ShadowType value; ignored", type);
            }
        }

        // VISUTWIN_LOCAL_SHADOW_TYPE=n on every shadow-casting spot and omni light.
        if (const char* type = std::getenv("VISUTWIN_LOCAL_SHADOW_TYPE"); type && *type) {
            int value = -1;
            if (std::sscanf(type, "%d", &value) == 1 && value >= 0) {
                int lights = 0;
                for (auto* light : _engine->components().instances<LightComponent>()) {
                    if (light && light->castShadows() && (light->type() == LightType::LIGHTTYPE_SPOT ||
                        light->type() == LightType::LIGHTTYPE_OMNI)) {
                        light->setShadowType(static_cast<ShadowType>(value));
                        ++lights;
                    }
                }
                spdlog::info("Shadow type {} on {} local light(s) from VISUTWIN_LOCAL_SHADOW_TYPE", value, lights);
            } else {
                spdlog::warn("VISUTWIN_LOCAL_SHADOW_TYPE='{}' is not a ShadowType value; ignored", type);
            }
        }

        // VISUTWIN_FILL_LIGHT=pitch,yaw,intensity[,shadows]: a second white directional light;
        // casting, it takes the second shadow slot with the key light's shadow settings.
        if (const char* fill = std::getenv("VISUTWIN_FILL_LIGHT"); fill && *fill) {
            float pitch = 0.0f, yaw = 0.0f, intensity = 1.0f;
            int shadows = 0;
            if (std::sscanf(fill, "%f,%f,%f,%d", &pitch, &yaw, &intensity, &shadows) >= 3) {
                const LightComponent* key = nullptr;
                for (const auto* light : _engine->components().instances<LightComponent>()) {
                    if (light && light->type() == LightType::LIGHTTYPE_DIRECTIONAL && light->castShadows()) {
                        key = light;
                        break;
                    }
                }
                Entity* fillEntity = createDirectionalLight(Vector3(pitch, yaw, 0.0f), Color(1.0f, 1.0f, 1.0f),
                    intensity, shadows != 0);
                auto* fillLight = fillEntity ? fillEntity->findComponent<LightComponent>() : nullptr;
                if (fillLight && shadows != 0 && key) {
                    fillLight->setShadowDistance(key->shadowDistance());
                    fillLight->setShadowResolution(key->shadowResolution());
                    fillLight->setShadowType(key->shadowType());
                    fillLight->setNumCascades(key->numCascades());
                    fillLight->setCascadeDistribution(key->cascadeDistribution());
                    fillLight->setShadowBias(key->shadowBias());
                    fillLight->setShadowNormalBias(key->shadowNormalBias());
                }
                spdlog::info("Fill light: euler ({}, {}) intensity {} shadows {}{} from VISUTWIN_FILL_LIGHT",
                    pitch, yaw, intensity, shadows,
                    (shadows != 0 && key) ? " (shadow settings copied from the key light)" : "");
            } else {
                spdlog::warn("VISUTWIN_FILL_LIGHT='{}' is not pitch,yaw,intensity[,shadows]; ignored", fill);
            }
        }

        // VISUTWIN_ATMOSPHERE=<nishita|hillaire>[,metresPerUnit[,altitude]]: the scene's sky drawn by
        // an atmosphere model, the camera `altitude` metres above the ground, the sun along the first
        // directional light (followed each frame); Hillaire adds aerial perspective at metresPerUnit.
        if (const char* atmosphere = std::getenv("VISUTWIN_ATMOSPHERE"); atmosphere && *atmosphere) {
            char model[16] = {};
            float metresPerUnit = 1.0f, altitude = 1.0f;
            if (std::sscanf(atmosphere, "%15[a-z],%f,%f", model, &metresPerUnit, &altitude) >= 1) {
                Scene* scene = _engine->scene().get();
                AtmosphereUniforms block = scene->atmosphereUniforms();
                block.planetCenter[1] = -(block.planetRadius + std::max(altitude, 0.0f));
                block.cameraAltitude = std::max(altitude, 0.0f);
                scene->setAtmosphereUniforms(block);
                scene->setAtmosphereModel(std::string_view(model) == "nishita" ? AtmosphereModel::Nishita
                                                                                : AtmosphereModel::Hillaire);
                scene->hillaireAtmosphere().metresPerUnit = metresPerUnit;
                scene->setAtmosphereEnabled(true);
                _engine->on("prerender", [this]() {
                    for (const auto* light : _engine->components().instances<LightComponent>()) {
                        if (light && light->active() && light->type() == LightType::LIGHTTYPE_DIRECTIONAL) {
                            Scene* s = _engine->scene().get();
                            AtmosphereUniforms b = s->atmosphereUniforms();
                            const Vector3 toSun = light->direction() * -1.0f;
                            b.sunDirection[0] = toSun.getX();
                            b.sunDirection[1] = toSun.getY();
                            b.sunDirection[2] = toSun.getZ();
                            s->setAtmosphereUniforms(b);
                            break;
                        }
                    }
                });
                spdlog::info("Atmosphere {} at {} m per unit, camera {} m up, from VISUTWIN_ATMOSPHERE", model,
                    metresPerUnit, altitude);
            } else {
                spdlog::warn("VISUTWIN_ATMOSPHERE='{}' is not <nishita|hillaire>[,metresPerUnit[,altitude]]; ignored",
                    atmosphere);
            }
        }

        // VISUTWIN_LOCAL_LIGHT=x,y,z,intensity,range[,shadows[,spotAngle[,clustered]]]: a white
        // omni light, a spot aimed down when spotAngle > 0, non-clustered when clustered is 0.
        if (const char* local = std::getenv("VISUTWIN_LOCAL_LIGHT"); local && *local) {
            float x = 0.0f, y = 0.0f, z = 0.0f, intensity = 1.0f, range = 10.0f;
            int shadows = 0, clustered = 1;
            float spotAngle = 0.0f;
            if (std::sscanf(local, "%f,%f,%f,%f,%f,%d,%f,%d", &x, &y, &z, &intensity, &range, &shadows, &spotAngle,
                    &clustered) >= 5) {
                auto* lightEntity = new Entity();
                lightEntity->setName("local-light");
                lightEntity->setEngine(_engine.get());
                _engine->root()->addChild(lightEntity);
                lightEntity->setLocalPosition(x, y, z);
                auto* light = static_cast<LightComponent*>(lightEntity->addComponent<LightComponent>());
                const bool spot = spotAngle > 0.0f;
                light->setType(spot ? LightType::LIGHTTYPE_SPOT : LightType::LIGHTTYPE_OMNI);
                if (spot) {
                    light->setOuterConeAngle(spotAngle);
                    light->setInnerConeAngle(spotAngle * 0.8f);
                }
                light->setColor(Color(1.0f, 1.0f, 1.0f));
                light->setIntensity(intensity);
                light->setRange(range);
                light->setCastShadows(shadows != 0);
                if (clustered == 0) {
                    _engine->scene()->setClusteredLightingEnabled(false);
                }
                spdlog::info("Local light: {} at ({}, {}, {}) intensity {} range {}{}{} from VISUTWIN_LOCAL_LIGHT",
                    spot ? "spot" : "omni", x, y, z, intensity, range, shadows != 0 ? ", casting" : "",
                    clustered == 0 ? ", non-clustered" : "");
            } else {
                spdlog::warn("VISUTWIN_LOCAL_LIGHT='{}' is not x,y,z,intensity,range[,shadows[,spotAngle[,clustered]]]; "
                    "ignored", local);
            }
        }

        // start() renders a frame: run the example's update and preRender first, as before every
        // frame of the loop, so that frame shows the example's state, not its defaults.
        _engine->once("postinitialize", [this]() { update(0.0f); });
        _engine->once("prerender", [this]() {
            preRender();
            syncUiCamera();
        });

        // A capture draws every frame whole, so it never depends on how fast shaders compile;
        // VISUTWIN_DEFER_DRAWS=0/1 overrides.
        bool deferDraws = std::getenv("VISUTWIN_SCREENSHOT") == nullptr;
        if (const char* defer = std::getenv("VISUTWIN_DEFER_DRAWS"); defer && *defer) {
            deferDraws = *defer == '1';
        }
        _engine->setDeferUnreadyDraws(deferDraws);

        // VISUTWIN_PRECOMPILE=1 precompiles the first frame's pipelines (Engine::precompile).
        if (const char* precompile = std::getenv("VISUTWIN_PRECOMPILE"); precompile && *precompile == '1' &&
            !_engine->precompiling()) {
            _engine->precompile();
        }
        // Wall time to the first frame that renders, logged once: the cold-start cost.
        const auto runStart = std::chrono::steady_clock::now();
        bool firstFrameLogged = false;
        const auto logFirstFrame = [&] {
            if (!firstFrameLogged && _engine->graphicsDevice()->renderVersion() > 0) {
                firstFrameLogged = true;
                spdlog::info("First frame rendered {:.0f} ms after start", std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - runStart).count());
            }
        };

        _engine->start();
        logFirstFrame();

        const uint64_t perfFrequency = SDL_GetPerformanceFrequency();
        uint64_t previousCounter = SDL_GetPerformanceCounter();

        // VISUTWIN_FIXED_DT=seconds replaces the measured frame time, for repeatable runs.
        float fixedDt = 0.0f;
        if (const char* value = std::getenv("VISUTWIN_FIXED_DT"); value && *value) {
            fixedDt = std::max(std::strtof(value, nullptr), 0.0f);
            spdlog::info("Fixed frame time {} s from VISUTWIN_FIXED_DT", fixedDt);
            // The engine's clamp must not cut a deliberately large step back to 0.1 s.
            _engine->setMaxDeltaTime(std::max(_engine->maxDeltaTime(), fixedDt));
        }

        // VISUTWIN_CPU_STATS=first,last prints the median of each CPU phase over those frames, and
        // GPU_PASSES each pass's median GPU time (a repeated pass as name#2).
        int cpuStatsFirst = -1;
        int cpuStatsLast = -1;
        if (const char* value = std::getenv("VISUTWIN_CPU_STATS"); value && *value) {
            if (std::sscanf(value, "%d,%d", &cpuStatsFirst, &cpuStatsLast) != 2 || cpuStatsLast < cpuStatsFirst) {
                cpuStatsFirst = cpuStatsLast = -1;
            }
        }
        // VISUTWIN_GPU_CAPTURE=<file.gputrace>: one frame (VISUTWIN_GPU_CAPTURE_FRAME, 60) as an
        // Xcode GPU trace. Metal only; the file must not exist yet.
        const char* gpuCapturePath = std::getenv("VISUTWIN_GPU_CAPTURE");
        int gpuCaptureFrame = -1;
        if (gpuCapturePath && *gpuCapturePath) {
            gpuCaptureFrame = 60;
            if (const char* value = std::getenv("VISUTWIN_GPU_CAPTURE_FRAME"); value && *value) {
                gpuCaptureFrame = std::max(std::atoi(value), 0);
            }
        }
        bool gpuCapturing = false;
        std::vector<std::array<double, 12>> cpuSamples;
        // Per-pass GPU times of the same frames, by pass name in first-seen order.
        std::vector<std::pair<std::string, std::vector<double>>> gpuPassSamples;
        // The frame the last pass timings describe: they resolve late and not once per CPU frame.
        int gpuPassVersion = -1;
        int frameIndex = 0;
        uint64_t previousFramesEnded = 0;

        // A scripted capture (VISUTWIN_SCREENSHOT) drops user input before anything sees it;
        // window and quit events still arrive. VISUTWIN_ISOLATE_INPUT=0/1 overrides it.
        const char* screenshotPath = std::getenv("VISUTWIN_SCREENSHOT");
        bool isolateInput = screenshotPath && *screenshotPath;
        if (const char* value = std::getenv("VISUTWIN_ISOLATE_INPUT"); value && *value) {
            isolateInput = *value != '0';
        }
        if (isolateInput) {
            spdlog::info("User input ignored for this run (scripted capture)");
        }

        while (_running) {
            // Wait for the frame BEFORE polling input, so the frame shows the freshest input.
            _engine->waitForNextFrame();
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                if (isolateInput && isUserInputEvent(event.type)) {
                    continue;
                }
                handleEvent(event);
            }

            const uint64_t nowCounter = SDL_GetPerformanceCounter();
            // A fixed step is taken once per frame that rendered: a window slow to become
            // drawable must not run the scene ahead of the frame a capture counts.
            const uint64_t framesEnded = _engine->graphicsDevice()->framesEnded();
            const bool renderStalled = frameIndex > 0 && framesEnded == previousFramesEnded;
            previousFramesEnded = framesEnded;
            const auto dt = fixedDt > 0.0f ? (renderStalled ? 0.0f : fixedDt) : static_cast<float>(
                static_cast<double>(nowCounter - previousCounter) / static_cast<double>(perfFrequency));
            previousCounter = nowCounter;
            // Clamped and scaled as Engine::update will, so both see the same time.
            const float frameDt = _engine->effectiveDeltaTime(dt);
            _elapsed += frameDt;

            // A click on the HUD must not also orbit the camera.
            if (_cameraControls) {
                _cameraControls->setInputBlocked(_miniStats && _miniStats->capturesPointer());
            }

            // The capture spans the update (compute dispatches) and the render.
            if (frameIndex == gpuCaptureFrame) {
                gpuCapturing = _engine->graphicsDevice()->beginGpuCapture(gpuCapturePath);
                if (!gpuCapturing) {
                    spdlog::warn("VISUTWIN_GPU_CAPTURE: frame {} not captured (a GPU trace document is "
                        "written on Metal only)", frameIndex);
                }
            }

            update(frameDt);
            const auto updateStart = std::chrono::steady_clock::now();
            _engine->update(dt);
            const double updateMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - updateStart).count();
            preRender();
            syncUiCamera();
            _engine->render();
            logFirstFrame();
            postRender();
            if (gpuCapturing) {
                _engine->graphicsDevice()->endGpuCapture();
                gpuCapturing = false;
                spdlog::info("Frame {} captured to {}: open it in Xcode, then Profile", frameIndex, gpuCapturePath);
            }

            if (cpuStatsFirst >= 0 && frameIndex >= cpuStatsFirst && frameIndex <= cpuStatsLast) {
                const auto& stats = _engine->stats();
                const auto& f = stats->frame();
                // The GPU time of the last resolved frame (a frame or two behind).
                const auto& profiler = _engine->graphicsDevice()->gpuProfiler();
                if (profiler && !profiler->enabled()) {
                    profiler->setEnabled(true);
                }
                const double gpuMs = profiler ? profiler->frameMilliseconds() : 0.0;
                if (profiler && profiler->renderVersion() >= 0 && profiler->renderVersion() != gpuPassVersion) {
                    gpuPassVersion = profiler->renderVersion();
                    // A pass name may repeat in a frame: each occurrence is its own column.
                    std::vector<std::string> seen;
                    for (const auto& pass : profiler->passTimings()) {
                        const auto occurrence = std::count(seen.begin(), seen.end(), pass.name);
                        seen.push_back(pass.name);
                        const std::string key = occurrence ? std::format("{}#{}", pass.name, occurrence + 1) : pass.name;
                        auto it = std::find_if(gpuPassSamples.begin(), gpuPassSamples.end(),
                            [&](const auto& entry) { return entry.first == key; });
                        if (it == gpuPassSamples.end()) {
                            it = gpuPassSamples.insert(gpuPassSamples.end(), {key, {}});
                        }
                        it->second.push_back(pass.milliseconds);
                    }
                }
                cpuSamples.push_back({updateMs, f.renderTime, f.cullTime, f.sortTime, f.forwardTime,
                    f.shadowMapTime, f.skinTime + f.morphTime, f.lightClustersTime,
                    static_cast<double>(stats->drawCalls().total), static_cast<double>(f.shaders), gpuMs,
                    static_cast<double>(f.cullSetsReused)});
                if (frameIndex == cpuStatsLast) {
                    // The visible counts of the instances VISUTWIN_GPU_CULL culls, per camera output.
                    for (const MeshInstance* meshInstance : _gpuCulledInstances) {
                        for (const auto& output : meshInstance->gpuCullOutputs()) {
                            if (output.culler) {
                                spdlog::warn("GPU_CULL instances {} visible {} late {}",
                                    meshInstance->instancingData().count, output.culler->visibleCountReadback(),
                                    output.lateVersion == output.culledVersion
                                        ? output.culler->visibleCountReadback(0, true) : 0u);
                            }
                        }
                    }
                    std::array<double, 12> median{};
                    for (size_t k = 0; k < median.size(); ++k) {
                        std::vector<double> column;
                        for (const auto& sample : cpuSamples) {
                            column.push_back(sample[k]);
                        }
                        std::nth_element(column.begin(), column.begin() + column.size() / 2, column.end());
                        median[k] = column[column.size() / 2];
                    }
                    spdlog::warn("CPU_STATS frames {}-{} median ms: update {:.3f} render {:.3f} | cull {:.3f} "
                        "sort {:.3f} forward {:.3f} shadow {:.3f} skin+morph {:.3f} clusters {:.3f} | draws {:.0f} "
                        "shaders {:.0f} cull sets reused {:.0f} | gpu {:.3f}", cpuStatsFirst, cpuStatsLast, median[0],
                        median[1], median[2], median[3], median[4], median[5], median[6], median[7], median[8],
                        median[9], median[11], median[10]);
                    std::string passes;
                    for (auto& [name, column] : gpuPassSamples) {
                        std::nth_element(column.begin(), column.begin() + column.size() / 2, column.end());
                        passes += std::format(" | {} {:.3f}", name, column[column.size() / 2]);
                    }
                    if (!passes.empty()) {
                        spdlog::warn("GPU_PASSES frames {}-{} median ms:{}", cpuStatsFirst, cpuStatsLast, passes);
                    }
                }
            }
            ++frameIndex;
        }

        // Here, not in a derived destructor: the engine and device must still be alive.
        destroy();

        shutdown();
        return 0;
    }

    bool ExampleApp::initWindow()
    {
        // Resolved before the window exists: Vulkan needs its window flag, Metal a CAMetalLayer
        // off an SDL renderer of the same window.
        _backend = defaultBackend();

        if (_backend == Backend::Metal) {
            SDL_SetHint(SDL_HINT_RENDER_DRIVER, "metal");
            // Metal writes a GPU trace only when MTL_CAPTURE_ENABLED is set before the FIRST Metal
            // device exists (SDL's renderer's, below).
            if (const char* capture = std::getenv("VISUTWIN_GPU_CAPTURE"); capture && *capture) {
                setenv("MTL_CAPTURE_ENABLED", "1", 0);
            }
        }

        if (!SDL_Init(SDL_INIT_VIDEO)) {
            spdlog::error("SDL_Init failed: {}", SDL_GetError());
            return false;
        }
        // Without the gamepad subsystem SDL sends no gamepad events.
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
            spdlog::warn("SDL gamepad subsystem unavailable: {}", SDL_GetError());
        }

        SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE;
        flags |= (_backend == Backend::Vulkan) ? SDL_WINDOW_VULKAN : SDL_WINDOW_METAL;

        // VISUTWIN_DISPLAY=n opens the window centred on display n (SDL's order).
        SDL_WindowFlags createFlags = flags;
        int displayIndex = -1;
        if (const char* value = std::getenv("VISUTWIN_DISPLAY"); value && *value) {
            displayIndex = std::atoi(value);
            createFlags |= SDL_WINDOW_HIDDEN;
        }
        _window = SDL_CreateWindow(title().c_str(), _options.width, _options.height, createFlags);
        if (!_window) {
            spdlog::error("SDL_CreateWindow failed: {}", SDL_GetError());
            return false;
        }
        if (displayIndex >= 0) {
            int count = 0;
            SDL_DisplayID* displays = SDL_GetDisplays(&count);
            for (int i = 0; i < count; ++i) {
                const SDL_DisplayMode* mode = SDL_GetDesktopDisplayMode(displays[i]);
                spdlog::info("Display {}: {} (pixel density {})", i, SDL_GetDisplayName(displays[i]),
                    mode ? mode->pixel_density : 0.0f);
            }
            if (displayIndex < count) {
                const int centred = static_cast<int>(SDL_WINDOWPOS_CENTERED_DISPLAY(displays[displayIndex]));
                SDL_SetWindowPosition(_window, centred, centred);
            } else {
                spdlog::warn("VISUTWIN_DISPLAY={}: there are {} displays; the window opens on the main one",
                    displayIndex, count);
            }
            SDL_free(displays);
            SDL_ShowWindow(_window);
            SDL_SyncWindow(_window);
        }

        // The SDL renderer only supplies Metal's CAMetalLayer; over a Vulkan window it would be a
        // second, competing presenter.
        if (_backend == Backend::Metal) {
            _renderer = SDL_CreateRenderer(_window, nullptr);
            if (!_renderer) {
                spdlog::error("SDL_CreateRenderer failed: {}", SDL_GetError());
                return false;
            }
            SDL_SetRenderVSync(_renderer, SDL_RENDERER_VSYNC_ADAPTIVE);
        }

        return true;
    }

    std::string ExampleApp::exampleId()
    {
        return std::string(visutwinExampleCategory) + "/" + visutwinExampleName;
    }

    std::string ExampleApp::title()
    {
        return displayName(visutwinExampleCategory) + " \u203a " + displayName(visutwinExampleName);
    }

    std::string ExampleApp::displayName(std::string_view kebab)
    {
        // The rule of upstream's example browser (toDisplayName), word lists included.
        static constexpr std::array<std::string_view, 20> acronyms = {
            "ao", "ar", "esm", "gl", "glb", "hdr", "html", "lod", "lut", "msaa", "obj", "sh", "spz", "taa",
            "ui", "usdz", "uv", "vat", "vr", "xr"};
        static constexpr std::array<std::string_view, 5> minorWords = {"and", "of", "on", "to", "without"};
        static constexpr std::array<std::pair<std::string_view, std::string_view>, 2> spellings = {{
            {"gltf", "glTF"}, {"gsplat", "GSplat"}}};

        std::vector<std::string> parts;
        for (size_t start = 0; start <= kebab.size();) {
            const size_t dash = std::min(kebab.find('-', start), kebab.size());
            parts.emplace_back(kebab.substr(start, dash - start));
            start = dash + 1;
        }
        // A run of single letters is one acronym ("lights-baked-a-o").
        const auto singleLetter = [](const std::string& part) {
            return part.size() == 1 && part[0] >= 'a' && part[0] <= 'z';
        };
        std::vector<std::string> words;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i > 0 && singleLetter(parts[i]) && singleLetter(parts[i - 1])) {
                words.back() += parts[i];
            } else {
                words.push_back(parts[i]);
            }
        }

        std::string result;
        for (size_t i = 0; i < words.size(); ++i) {
            std::string word = words[i];
            if (const auto it = std::ranges::find_if(spellings, [&](const auto& s) { return s.first == word; });
                it != spellings.end()) {
                word = it->second;
            } else if (std::ranges::find(acronyms, word) != acronyms.end() ||
                       std::ranges::any_of(word, [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
                std::ranges::transform(word, word.begin(), [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
            } else if (!(i > 0 && std::ranges::find(minorWords, word) != minorWords.end()) && !word.empty()) {
                word[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(word[0])));
            }
            result += (i ? " " : "") + word;
        }
        return result;
    }

    bool ExampleApp::initEngine()
    {
        GraphicsDeviceOptions deviceOptions;
        deviceOptions.backend = _backend;
        deviceOptions.window = _window;
        deviceOptions.antialias = _options.antialias;
        // One Vulkan pipeline cache per example, named with its category (names repeat).
        deviceOptions.pipelineCacheName = std::string(visutwinExampleCategory) + "-" + visutwinExampleName;
        // VISUTWIN_ANTIALIAS=0/1 overrides the example's choice.
        if (const char* env = std::getenv("VISUTWIN_ANTIALIAS"); env && *env) {
            deviceOptions.antialias = *env != '0';
            spdlog::info("Back-buffer antialiasing {} from VISUTWIN_ANTIALIAS",
                deviceOptions.antialias ? "on" : "off");
        }

        // VISUTWIN_DISPLAY_HDR=0/1 overrides the example's choice.
        deviceOptions.displayFormat = _options.hdrDisplay ? DisplayFormat::HDR : DisplayFormat::LDR;
        if (const char* env = std::getenv("VISUTWIN_DISPLAY_HDR"); env && *env) {
            deviceOptions.displayFormat = *env != '0' ? DisplayFormat::HDR : DisplayFormat::LDR;
            spdlog::info("HDR display output {} from VISUTWIN_DISPLAY_HDR", *env != '0' ? "asked for" : "off");
        }

        // VISUTWIN_NO_VSYNC=1 presents without waiting for the display, for CPU timing.
        if (const char* noVsync = std::getenv("VISUTWIN_NO_VSYNC"); noVsync && *noVsync == '1') {
            deviceOptions.vsync = false;
        }
        if (_backend == Backend::Metal) {
            deviceOptions.swapChain = SDL_GetRenderMetalLayer(_renderer);
            if (!deviceOptions.swapChain) {
                spdlog::error("SDL_GetRenderMetalLayer returned no layer — is the SDL metal renderer active?");
                return false;
            }
        }

        configureDevice(deviceOptions);
        auto device = createGraphicsDevice(deviceOptions);
        if (!device) {
            spdlog::error("Failed to create the {} graphics device", backendName(_backend));
            return false;
        }
        _device = std::shared_ptr<GraphicsDevice>(std::move(device));

        AppOptions appOptions;
        appOptions.graphicsDevice = _device;

        // Real input devices for every example; the camera controls read them through the engine.
        appOptions.keyboard = std::make_shared<Keyboard>();
        appOptions.mouse = std::make_shared<Mouse>();
        appOptions.touch = std::make_shared<TouchDevice>();
        appOptions.gamepads = std::make_shared<GamePads>();

        // The four systems every example uses.
        appOptions.registerComponentSystem<RenderComponentSystem>();
        appOptions.registerComponentSystem<CameraComponentSystem>();
        appOptions.registerComponentSystem<LightComponentSystem>();
        appOptions.registerComponentSystem<ScriptComponentSystem>();

        configure(appOptions);

        _engine = std::make_shared<Engine>(_window);
        _engine->init(appOptions);
        _engine->setCanvasFillMode(FillMode::FILLMODE_FILL_WINDOW);
        _engine->setCanvasResolution(ResolutionMode::RESOLUTION_AUTO);
        // One pixel per point on every display, as upstream's examples; VISUTWIN_MAX_PIXEL_RATIO
        // raises the cap.
        if (auto* gd = _engine->graphicsDevice().get()) {
            float cap = 1.0f;
            if (const char* env = std::getenv("VISUTWIN_MAX_PIXEL_RATIO")) {
                const float value = std::strtof(env, nullptr);
                if (value > 0.0f) {
                    cap = value;
                    spdlog::info("Max pixel ratio {} from VISUTWIN_MAX_PIXEL_RATIO", cap);
                }
            }
            gd->setMaxPixelRatio(cap);
            const auto [pw, ph] = gd->windowSizeInPoints();
            spdlog::info("Back buffer pixel ratio {} ({}x{} points)", gd->pixelRatio(), pw, ph);

            // tools/golden_images.py reads this line to pick the references for the display.
            spdlog::info("Display pixel density {} (back buffer {}x MSAA)", gd->devicePixelRatio(),
                gd->samples());
        }

        // The performance HUD, on the UI layer with the Roboto MSDF fonts. Off while
        // VISUTWIN_SCREENSHOT is armed; VISUTWIN_MINISTATS=0/1 overrides that, =detailed opens
        // it with graphs.
        const char* screenshotPath = std::getenv("VISUTWIN_SCREENSHOT");
        const bool screenshotArmed = screenshotPath && *screenshotPath;
        const char* hudOverride = std::getenv("VISUTWIN_MINISTATS");
        const bool wantHud = (hudOverride && *hudOverride)
            ? (*hudOverride != '0')
            : !screenshotArmed;
        if (wantHud) {
            const auto loadFont = [this](const char* path) {
                return std::shared_ptr<FontResource>(
                    loadBitmapFontResource(assetPath(path), _device).value_or(nullptr));
            };
            _hudRegularFont = loadFont("fonts/roboto-regular.json");
            _hudBoldFont = loadFont("fonts/roboto-bold.json");
            if (_hudRegularFont && _hudBoldFont) {
                MiniStatsOptions options;
                options.regularFont = _hudRegularFont.get();
                options.boldFont = _hudBoldFont.get();
                options.statPresets = _options.miniStatsPresets;
                if (hudOverride && std::string_view(hudOverride) == "detailed") {
                    options.startSizeIndex = static_cast<int>(options.sizes.size()) - 1;
                }
                _miniStats = std::make_unique<MiniStats>(_engine, std::move(options));
            } else {
                spdlog::warn("Performance HUD: the Roboto fonts did not load; the HUD is off");
            }
        }

        // NOT start() here: run() starts the engine after create() has built the scene, or the
        // initialize phase runs on an empty world.
        return true;
    }

    void ExampleApp::handleEvent(const SDL_Event& event)
    {
        // Devices first, unconditionally: a consumed event must not leave a key held.
        if (_engine) {
            _engine->handleInputEvent(event);
        }

        // The HUD next: it consumes a press on the panel, its release and its wheel steps.
        if (_miniStats && _miniStats->handleEvent(event)) {
            return;
        }

        // The example next, so it can override a default binding.
        if (onEvent(event)) {
            return;
        }

        switch (event.type) {
        case SDL_EVENT_QUIT:
            _running = false;
            break;

        case SDL_EVENT_KEY_DOWN:
            if (event.key.key == SDLK_ESCAPE) {
                _running = false;
            } else if (event.key.key == SDLK_R && _cameraControls) {
                _cameraControls->reset();
            } else if (event.key.key == SDLK_F1 && _miniStats) {
                // F1: every useful letter is some example's binding.
                _miniStats->setEnabled(!_miniStats->enabled());
            }
            break;

        default:
            break;
        }
    }

    void ExampleApp::shutdown()
    {
        // Ordered teardown: the engine first (its entities borrow the device), SDL last.
        _cameraControls = nullptr;
        // Holds the device: released while the engine is alive.
        _motionVectorPreview.reset();

        // The HUD first (it unhooks from "postrender" and the UI layer), then its fonts.
        _miniStats.reset();
        _hudRegularFont.reset();
        _hudBoldFont.reset();

        // destroy(), not only the reset: the engine holds itself through cycles (AGENTS.md,
        // engine lifetime).
        const std::weak_ptr<GraphicsDevice> device = _device;
        if (_engine) {
            _engine->destroy();
        }
        _engine.reset();
        _device.reset();
        if (const auto survivor = device.lock()) {
            spdlog::warn("{}: the graphics device outlived the engine ({} references)", exampleId(),
                survivor.use_count() - 1);
        }

        if (_renderer) {
            SDL_DestroyRenderer(_renderer);
            _renderer = nullptr;
        }
        if (_window) {
            SDL_DestroyWindow(_window);
            _window = nullptr;
            SDL_Quit();
        }
    }

    std::string ExampleApp::assetPath(const std::string_view relative)
    {
        std::string path = ASSET_DIR;
        if (!relative.empty() && relative.front() != '/') {
            path += '/';
        }
        path.append(relative);
        return path;
    }

    Entity* ExampleApp::createCamera(const Vector3& position, const Vector3& eulerAngles)
    {
        auto* camera = new Entity();
        camera->setEngine(_engine.get());
        camera->addComponent<CameraComponent>();
        camera->setLocalPosition(position);
        camera->setLocalEulerAngles(eulerAngles.getX(), eulerAngles.getY(), eulerAngles.getZ());
        _engine->root()->addChild(camera);
        return camera;
    }

    void ExampleApp::createUiCamera()
    {
        _uiCamera = new Entity();
        _uiCamera->setEngine(_engine.get());
        _uiCamera->setName("HUD UI camera");
        auto* component = static_cast<CameraComponent*>(_uiCamera->addComponent<CameraComponent>());
        component->setLayers({LAYERID_UI});
        // Last, over the example's frame: no clears (the UI layer clears depth itself).
        component->setPriority(1000000);
        if (Camera* camera = component->camera()) {
            camera->setClearColorBuffer(false);
            camera->setClearDepthBuffer(false);
            camera->setClearStencilBuffer(false);
        }
        _uiCamera->setEnabled(false);
        _engine->root()->addChild(_uiCamera);
    }

    void ExampleApp::syncUiCamera()
    {
        if (!_uiCamera) {
            return;
        }
        // Covered when an active camera renders the UI layer over the whole back buffer; checked
        // every frame because examples switch cameras.
        bool covered = false;
        for (const auto* candidate : instancesOf<CameraComponent>(&_engine->components())) {
            if (!candidate || candidate->entity() == _uiCamera || !candidate->active()) {
                continue;
            }
            const Camera* camera = candidate->camera();
            if (!camera || camera->renderTarget()) {
                continue;
            }
            const Vector4& rect = camera->rect();
            const bool fullWindow = rect.getX() <= 0.0f && rect.getY() <= 0.0f &&
                rect.getZ() >= 1.0f && rect.getW() >= 1.0f;
            const auto& layers = candidate->layers();
            if (fullWindow && std::find(layers.begin(), layers.end(), LAYERID_UI) != layers.end()) {
                covered = true;
                break;
            }
        }
        if (_uiCamera->enabled() == covered) {
            _uiCamera->setEnabled(!covered);
            spdlog::info("HUD UI camera {}: {} camera of the example renders the UI layer",
                covered ? "off" : "on", covered ? "a" : "no");
        }
    }

    void ExampleApp::registerUi(AppOptions& options, const UiSystems systems)
    {
        if (systems.screen) {
            options.registerComponentSystem<ScreenComponentSystem>();
        }
        options.registerComponentSystem<ElementComponentSystem>();
        if (systems.button) {
            options.registerComponentSystem<ButtonComponentSystem>();
        }
        _elementInput = std::make_shared<ElementInput>();
        options.elementInput = _elementInput;
    }

    ScreenComponent* ExampleApp::createScreen(const ScreenOptions& options)
    {
        auto* entity = new Entity();
        entity->setEngine(_engine.get());
        auto* screen = static_cast<ScreenComponent*>(entity->addComponent<ScreenComponent>());
        // Screen space first: a world-space screen refuses every scale mode but None.
        screen->setScreenSpace(options.screenSpace);
        screen->setReferenceResolution(options.referenceResolution);
        screen->setScaleMode(options.scaleMode);
        screen->setScaleBlend(options.scaleBlend);
        if (options.priority) {
            screen->setPriority(*options.priority);
        }
        _engine->root()->addChild(entity);
        return screen;
    }

    CameraControls* ExampleApp::addOrbitControls(Entity* camera, const Vector3& focusPoint)
    {
        if (!camera) {
            return nullptr;
        }

        if (!camera->script()) {
            camera->addComponent<ScriptComponent>();
        }

        auto* controls = camera->script()->create<CameraControls>();
        if (!controls) {
            spdlog::error("Failed to create CameraControls on the camera entity");
            return nullptr;
        }

        controls->setFocusPoint(focusPoint);
        controls->setEnableFly(false);
        controls->storeResetState();

        // Remembered so the default bindings can drive zoom and reset.
        _cameraControls = controls;
        return controls;
    }

    BoundingBox ExampleApp::entityBounds(Entity* entity)
    {
        BoundingBox bounds;
        bounds.setCenter(0.0f, 0.0f, 0.0f);
        bounds.setHalfExtents(0.0f, 0.0f, 0.0f);

        if (!entity) {
            return bounds;
        }

        bool hasAny = false;
        for (auto* render : entity->findComponents<RenderComponent>()) {
            if (!render || !render->entity()) {
                continue;
            }

            auto* owner = render->entity();
            if (owner != entity && !owner->isDescendantOf(entity)) {
                continue;
            }

            for (auto* meshInstance : render->meshInstances()) {
                if (!meshInstance) {
                    continue;
                }
                // The first box seeds the union, or every bounds would reach the origin.
                if (hasAny) {
                    bounds.add(meshInstance->aabb());
                } else {
                    bounds = meshInstance->aabb();
                }
                hasAny = true;
            }
        }

        if (!hasAny) {
            bounds.setCenter(entity->position());
            bounds.setHalfExtents(0.5f, 0.5f, 0.5f);
        }
        return bounds;
    }

    Entity* ExampleApp::createPrimitive(const char* type, Material* material,
        const Vector3& position, const Vector3& scale, const std::vector<int>& layers)
    {
        auto* entity = new Entity();
        entity->setEngine(_engine.get());
        entity->setLocalPosition(position);
        entity->setLocalScale(scale.getX(), scale.getY(), scale.getZ());

        if (auto* render = static_cast<RenderComponent*>(entity->addComponent<RenderComponent>())) {
            render->setMaterial(material);
            render->setType(type);
            if (!layers.empty()) {
                render->setLayers(layers);
            }
        }

        _engine->root()->addChild(entity);
        return entity;
    }

    Entity* ExampleApp::createDirectionalLight(const Vector3& eulerAngles, const Color& color,
        const float intensity, const bool castShadows)
    {
        auto* light = new Entity();
        light->setEngine(_engine.get());

        if (auto* component = static_cast<LightComponent*>(light->addComponent<LightComponent>())) {
            component->setType(LightType::LIGHTTYPE_DIRECTIONAL);
            component->setColor(color);
            component->setIntensity(intensity);
            component->setCastShadows(castShadows);
        }

        light->setLocalEulerAngles(eulerAngles.getX(), eulerAngles.getY(), eulerAngles.getZ());
        _engine->root()->addChild(light);
        return light;
    }
}
