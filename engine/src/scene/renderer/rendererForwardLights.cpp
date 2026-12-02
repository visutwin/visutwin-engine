// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 22.11.2026
//
// Renderer: the forward layer's lights: the main light array and its shadow and cookie
// slots, the clustered lights and the layer's environment.
#include "rendererInternal.h"

#include "platform/graphics/bindlessResidency.h"
#include "platform/graphics/texture.h"
#include "platform/graphics/textureSamplerState.h"

namespace visutwin::canvas
{
    using namespace renderer_internal;

    namespace
    {
        // Cookie slots: two 2D (spot) and two cube (omni), as many as the local shadow slots.
        constexpr int kMaxCookies = 2;

        float toRadians(const float degrees)
        {
            return degrees * (std::numbers::pi_v<float> / 180.0f);
        }

        float toDegrees(const float radians)
        {
            return radians * (180.0f / std::numbers::pi_v<float>);
        }

        GpuLightData makeGpuLight(const LightComponent& lightComponent, const bool physicalUnits)
        {
            GpuLightData lightData{};
            switch (lightComponent.type()) {
                case LightType::LIGHTTYPE_DIRECTIONAL:
                    lightData.type = GpuLightType::Directional;
                    break;
                case LightType::LIGHTTYPE_SPOT:
                    lightData.type = GpuLightType::Spot;
                    break;
                case LightType::LIGHTTYPE_OMNI:
                case LightType::LIGHTTYPE_POINT:
                default:
                    lightData.type = GpuLightType::Point;
                    break;
            }

            lightData.position = lightComponent.position();
            lightData.direction = lightComponent.direction();
            if (lightData.direction.lengthSquared() > 1e-8f) {
                lightData.direction = lightData.direction.normalized();
            } else {
                lightData.direction = Vector3(0.0f, -1.0f, 0.0f);
            }
            lightData.color = lightComponent.color();
            lightData.intensity = std::max(lightComponent.renderIntensity(physicalUnits), 0.0f);
            lightData.range = std::max(lightComponent.range(), 1e-4f);
            // Cone angles are HALF-angles in degrees; do not halve them again.
            lightData.innerConeCos = std::cos(toRadians(std::max(lightComponent.innerConeAngle(), 0.0f)));
            lightData.outerConeCos = std::cos(toRadians(std::max(lightComponent.outerConeAngle(), 0.0f)));
            if (lightData.innerConeCos < lightData.outerConeCos) {
                lightData.innerConeCos = lightData.outerConeCos;
            }
            lightData.falloffModeLinear = lightComponent.falloffMode() == LightFalloff::LIGHTFALLOFF_LINEAR;
            lightData.castShadows = lightComponent.castShadows();

            // An area source: the world matrix's X and Z COLUMNS, halved (not getElement rows).
            lightData.shape = static_cast<uint32_t>(lightComponent.shape());
            if (lightData.shape != 0u && lightComponent.entity()) {
                const auto& wt = lightComponent.entity()->worldTransform();
                lightData.areaHalfWidth = Vector3(wt.getColumn(0)) * -0.5f;
                lightData.areaHalfHeight = Vector3(wt.getColumn(2)) * 0.5f;
            }
            return lightData;
        }

        // DEVIATION: at most kMaxDirectionalShadows shadowed directional lights per layer, each
        // through its own slot (shadowMapIndex); a light without a slot must be told it casts
        // nothing, or it samples another light's shadow. Every slot shares slot 0's shadow type,
        // since the filter is per variant. `camera` is the drawing camera, whose fit it samples.
        void assignDirectionalShadowSlot(const LightComponent& lightComponent, Camera* camera,
            GpuLightData& lightData, ShadowParams& shadowParams)
        {
            Light* sceneLight = lightComponent.light();
            Camera* fitCamera = sceneLight ? sceneLight->directionalFitCamera(camera) : camera;
            const bool vsm = sceneLight && sceneLight->shadowType() == SHADOW_VSM_16F;
            const bool pcss = sceneLight && sceneLight->shadowType() == SHADOW_PCSS_32F;
            const int slot = shadowParams.directionalCount;
            const char* refusal = nullptr;
            if (!sceneLight || !sceneLight->shadowMap()) {
                refusal = "";   // no map yet (first frame): unshadowed, silently
            } else if (slot >= ShadowParams::kMaxDirectionalShadows) {
                refusal = "more directional lights cast shadows on one layer than there are "
                          "directional shadow slots; the extra ones are unshadowed";
            } else if (slot > 0 && sceneLight->shadowType() != shadowParams.directionalType) {
                refusal = "a directional light's shadow type differs from the first shadowed "
                          "directional light's on the same layer; it is unshadowed";
            }
            if (refusal) {
                lightData.castShadows = false;
                static bool warned = false;
                if (*refusal && !warned) {
                    warned = true;
                    spdlog::warn("Renderer: {}", refusal);
                }
                return;
            }

            lightData.shadowMapIndex = slot;
            shadowParams.directionalCount = slot + 1;
            shadowParams.enabled = true;
            shadowParams.vsm = vsm;
            shadowParams.pcss = pcss;
            shadowParams.directionalType = sceneLight->shadowType();
            auto& dir = shadowParams.directional[slot];
            dir.shadowMap = sceneLight->shadowMap()->shadowTexture();
            dir.normalBias = lightComponent.shadowNormalBias();
            dir.strength = lightComponent.shadowIntensity();
            if (slot == 0) {
                // The tap counts are the variant's, one pair for both slots.
                shadowParams.pcssSamples = sceneLight->shadowSamples();
                shadowParams.pcssBlockerSamples = sceneLight->shadowBlockerSamples();
            }

            // CSM: the matrix palette and cascade distances (shadow bounds: one map, no cascades).
            dir.numCascades = sceneLight->shadowCascadeCount();
            dir.cascadeBlend = sceneLight->usesCascadeBlend() ? sceneLight->cascadeBlend() : 0.0f;
            std::memcpy(dir.shadowMatrixPalette, sceneLight->shadowMatrixPalette(fitCamera).data(),
                        sizeof(dir.shadowMatrixPalette));
            std::memcpy(dir.shadowCascadeDistances, sceneLight->shadowCascadeDistances(fitCamera).data(),
                        sizeof(dir.shadowCascadeDistances));

            // PCF takes a small fixed depth bias (the real bias is the pass's polygon offset);
            // VSM takes vsmBias, the variance floor. Depth is normalised over the fitted caster
            // range, so the bias is divided by cascade 0's fitted far / 7.
            LightRenderData* rd = sceneLight->getRenderData(fitCamera, 0);
            if (vsm) {
                const float farClip = rd && rd->shadowCamera ? rd->shadowCamera->farClip() : 0.0f;
                dir.bias = sceneLight->vsmBias() / (std::max(farClip, 1e-4f) / 7.0f);
            } else {
                dir.bias = kDirectionalPcfDepthBias;
            }
            dir.penumbraSize = sceneLight->penumbraSize();
            dir.penumbraFalloff = sceneLight->penumbraFalloff();

            if (rd && rd->shadowCamera && rd->shadowCamera->node()) {
                dir.viewProjection = rd->shadowCamera->projectionMatrix()
                    * rd->shadowCamera->node()->worldTransform().inverse();
            }
            if (pcss) {
                for (int cascade = 0; cascade < dir.numCascades && cascade < 4; ++cascade) {
                    LightRenderData* cascadeData = sceneLight->getRenderData(fitCamera, cascade);
                    if (cascadeData && cascadeData->shadowCamera) {
                        // Under shadow bounds: the world half size of the whole map.
                        const float radius = cascadeData->projectionCompensation > 0.0f
                            ? cascadeData->projectionCompensation : cascadeData->shadowCamera->orthoHeight();
                        dir.pcssCascadeRadii[cascade] = std::max(radius, 1e-4f);
                        dir.pcssCascadeDepthRanges[cascade] = std::max(
                            cascadeData->shadowCamera->farClip() - cascadeData->shadowCamera->nearClip(), 1e-4f);
                    }
                }
            }
        }

        // Local shadow slots for the NON-clustered path (cube maps for omni, 2D for spot). Under
        // clustered lighting no local light takes a main-array slot (AGENTS.md).
        void assignLocalShadowSlot(const LightComponent& lightComponent, GpuLightData& lightData,
            ShadowParams& shadowParams)
        {
            Light* sceneLight = lightComponent.light();
            if (!sceneLight || !sceneLight->shadowMap() ||
                shadowParams.localShadowCount >= ShadowParams::kMaxLocalShadows) {
                // No slot left: clear castShadows so the shader samples no map.
                lightData.castShadows = false;
                return;
            }

            const int shadowIdx = shadowParams.localShadowCount;
            lightData.shadowMapIndex = shadowIdx;

            const bool isOmni = (sceneLight->type() == LightType::LIGHTTYPE_OMNI);
            auto& ls = shadowParams.localShadows[shadowIdx];
            ls.shadowMap = sceneLight->shadowMap()->shadowTexture();
            ls.isOmni = isOmni;

            // Omni faces take near and far from ls below; only a spot projects through a matrix.
            if (!isOmni) {
                ls.viewProjection = sceneLight->shadowViewProjection();
            }
            // Positive here (Light::shadowBias() is negative); spot x20, omni raw. A PCF spot takes
            // none: its bias is the pass's polygon offset, its depth being crushed against 1.
            const bool pcfSpot = !isOmni && sceneLight->shadowType() != SHADOW_PCSS_32F;
            ls.bias = isOmni ? -sceneLight->shadowBias()
                             : (pcfSpot ? 0.0f : -sceneLight->shadowBias() * 20.0f);
            ls.normalBias = sceneLight->normalBias();
            // A VSM spot: a fixed 0.0002 off the distance ratio and the variance bias, no normal
            // offset.
            ls.vsm = !isOmni && sceneLight->shadowType() == SHADOW_VSM_16F;
            if (ls.vsm) {
                ls.bias = 0.00001f * 20.0f;
                ls.normalBias = sceneLight->vsmBias() / (std::max(sceneLight->range(), 0.1f) / 7.0f);
            }
            ls.intensity = sceneLight->shadowIntensity();
            ls.nearClip = sceneLight->localShadowNearClip();
            ls.farClip = std::max(sceneLight->range(), 0.1f);

            // PCSS blocker-search area in shadow-map UV: a spot scales by the shadow FOV ratio.
            if (sceneLight->shadowType() == SHADOW_PCSS_32F) {
                const float res = std::max(static_cast<float>(sceneLight->shadowResolution()), 1.0f);
                if (isOmni) {
                    ls.pcssSearchArea = sceneLight->penumbraSize() / res;
                } else {
                    const float fovRad = toRadians(std::min(sceneLight->outerConeAngle() * 2.0f, 179.0f));
                    const float fovRatio = 1.0f / std::max(std::tan(fovRad * 0.5f), 1e-4f);
                    ls.pcssSearchArea = sceneLight->penumbraSize() / res * fovRatio;
                }
            }

            shadowParams.localShadowCount++;
        }

        struct CookieSlots
        {
            int used2D = 0;
            int usedCube = 0;
        };

        // Cookies. A spot cookie needs the world-to-cookie matrix (a shadow caster's VP, else
        // evaluated here); an omni cookie is sampled by direction through the light's world
        // transform. DEVIATION: two slots per kind, as local shadows, not one per light.
        void assignCookieSlot(const LightComponent& lightComponent, GpuLightData& lightData, CookieSlots& slots)
        {
            Light* sceneLight = lightComponent.light();
            if (!sceneLight || !sceneLight->cookie() ||
                lightData.type == GpuLightType::Directional) {
                return;
            }

            const bool isOmniCookie = (sceneLight->type() == LightType::LIGHTTYPE_OMNI ||
                                       sceneLight->type() == LightType::LIGHTTYPE_POINT);
            const bool shapeMatches = (isOmniCookie == sceneLight->cookie()->isCubemap());
            int& poolCount = isOmniCookie ? slots.usedCube : slots.used2D;
            if (!shapeMatches || poolCount >= kMaxCookies) {
                return;
            }

            lightData.cookie = sceneLight->cookie();
            lightData.cookieIndex = poolCount++;
            lightData.cookieIntensity = sceneLight->cookieIntensity();
            lightData.cookieChannel = static_cast<uint32_t>(sceneLight->cookieChannel());
            lightData.cookieFalloff = sceneLight->cookieFalloff();
            lightData.cookieMatrix = isOmniCookie
                ? lightComponent.entity()->worldTransform()
                : LightCamera::evalSpotCookieTextureMatrix(*sceneLight);
            if (!isOmniCookie) {
                // A translation by offset * w ahead of the projection adds the cookie offset to
                // the projected xy, so it needs no uniform.
                const Vector2& offset = sceneLight->cookieOffset();
                if (offset.x != 0.0f || offset.y != 0.0f) {
                    lightData.cookieMatrix = Matrix4::translation(offset.x, offset.y, 0.0f) * lightData.cookieMatrix;
                }
                sceneLight->cookieTransform().store(lightData.cookieTransform);
            }
        }
    }

    namespace renderer_internal
    {
        // The shader preparation's guess at whether a layer has clustered lights (an active spot
        // or omni rendering it); renderForwardLayer decides from the gathered list.
        bool layerMayHaveClusteredLights(const Layer& layer, const Scene* scene)
        {
            for (const auto* lightComponent : instancesOf<LightComponent>(scene ? scene->componentRegistry() : nullptr)) {
                if (lightComponent && lightComponent->active() &&
                    lightComponent->type() != LightType::LIGHTTYPE_DIRECTIONAL &&
                    lightComponent->rendersLayer(layer.id())) {
                    return true;
                }
            }
            return false;
        }

        bool layerMayHaveDecals(const Layer& layer, const Scene* scene)
        {
            for (const auto* decal : instancesOf<DecalComponent>(scene ? scene->componentRegistry() : nullptr)) {
                if (decal && decal->active() && decal->opacity() > 0.0f && decal->rendersLayer(layer.id())) {
                    return true;
                }
            }
            return false;
        }

        void gatherClusterDecals(const ForwardView& view, const Layer& layer, const Scene* scene,
            std::vector<ClusterDecalData>& decals, std::vector<const void*>& members)
        {
            decals.clear();
            static thread_local std::vector<DecalComponent*> found;
            found.clear();
            for (auto* decal : instancesOf<DecalComponent>(scene ? scene->componentRegistry() : nullptr)) {
                if (!decal || !decal->active() || decal->opacity() <= 0.0f || !decal->rendersLayer(layer.id())) {
                    continue;
                }
                if (view.hasFrustum) {
                    // The box's bounding sphere: its centre and half its diagonal.
                    const Matrix4& world = decal->entity()->worldTransform();
                    const Vector3 diagonal = Vector3(world.getColumn(0)).abs() + Vector3(world.getColumn(1)).abs() +
                        Vector3(world.getColumn(2)).abs();
                    if (!view.frustum.checkSphere(Vector3(world.getColumn(3)), diagonal.length() * 0.5f)) {
                        continue;
                    }
                }
                found.push_back(decal);
            }
            // Stable: ties keep creation order.
            std::stable_sort(found.begin(), found.end(),
                [](const DecalComponent* a, const DecalComponent* b) { return a->priority() < b->priority(); });

            const auto laneOf = [](const Texture* texture) -> uint32_t {
                if (!texture) {
                    return 0u;
                }
                return packBindlessLane(texture->bindlessIndex(),
                    BindlessSamplers::indexOf(textureSamplerState(*texture, BindlessSamplers::kAnisotropy)));
            };
            for (DecalComponent* decal : found) {
                ClusterDecalData data;
                data.world = decal->entity()->worldTransform();
                Color color = decal->color();
                color.linear();
                data.linearColor = color;
                data.opacity = decal->opacity();
                data.textureLane = laneOf(decal->texture());
                data.normalLane = laneOf(decal->normalMap());
                data.normalStrength = decal->normalStrength();
                data.angleFade = decal->angleFade();
                data.edgeFade = decal->edgeFade();
                decals.push_back(data);
                members.push_back(decal);
            }
        }

        void gatherForwardLights(const ForwardView& view, const Layer& layer, const Scene* scene,
            const bool clusteredEnabled, Camera* camera, ForwardLights& out)
        {
            const bool physicalUnits = scene && scene->physicalUnits();
            CookieSlots cookieSlots;

            for (const auto* lightComponent : instancesOf<LightComponent>(scene ? scene->componentRegistry() : nullptr)) {
                if (!lightComponent || !lightComponent->active()) {
                    continue;
                }
                if (!lightComponent->rendersLayer(layer.id())) {
                    continue;
                }
                if (view.cameraComponent && !view.cameraComponent->rendersLayer(layer.id())) {
                    continue;
                }

                GpuLightData lightData = makeGpuLight(*lightComponent, physicalUnits);
                // A shaped directional light's LTC source sits at the camera's far clip, its
                // extents scaled by that distance, so it subtends the angle its entity gives.
                if (lightData.type == GpuLightType::Directional && lightData.shape != 0u && camera) {
                    const float far = camera->farClip();
                    lightData.position = view.position - lightData.direction * far;
                    lightData.areaHalfWidth = lightData.areaHalfWidth * far;
                    lightData.areaHalfHeight = lightData.areaHalfHeight * far;
                }
                // Zero intensity lights nothing, but a shadow caster stays for shadow catchers;
                // the cluster grid drops it.
                if (lightData.intensity <= 0.0f && !(lightData.castShadows &&
                        (lightData.type == GpuLightType::Directional || !clusteredEnabled))) {
                    continue;
                }

                if (lightData.type == GpuLightType::Directional && camera) {
                    lightData.contactShadowChannel = camera->contactShadowChannel(lightComponent->light());
                }

                if (lightData.castShadows) {
                    if (lightData.type == GpuLightType::Directional) {
                        assignDirectionalShadowSlot(*lightComponent, camera, lightData, out.shadowParams);
                    } else if (!clusteredEnabled) {
                        assignLocalShadowSlot(*lightComponent, lightData, out.shadowParams);
                    }
                }
                assignCookieSlot(*lightComponent, lightData, cookieSlots);

                LightDispatchEntry dispatchEntry{};
                dispatchEntry.light = lightData;
                dispatchEntry.mask = lightComponent->mask();
                dispatchEntry.sceneLight = lightComponent->light();

                if (dispatchEntry.light.type == GpuLightType::Directional) {
                    out.directional.push_back(dispatchEntry);
                    continue;
                }

                // Cull against THIS camera, not Light::visibleThisFrame (a union over cameras):
                // a light only a reflection camera sees must not light the main view. Feeds
                // both the main array and the cluster grid.
                if (view.hasFrustum && dispatchEntry.sceneLight) {
                    const BoundingSphere bounds = dispatchEntry.sceneLight->boundingSphere();
                    if (!view.frustum.checkSphere(bounds.center(), bounds.radius())) {
                        continue;
                    }
                    dispatchEntry.screenSize = view.camera->screenSize(bounds);
                }
                out.local.push_back(dispatchEntry);
            }

            // Rank by apparent size so the eight main slots go to the lights covering most of
            // the picture; stable for reproducible ties.
            std::stable_sort(out.local.begin(), out.local.end(),
                [](const LightDispatchEntry& a, const LightDispatchEntry& b) {
                    return a.screenSize > b.screenSize;
                });
        }

        // Set once per layer: these depend only on the scene.
        void bindLayerEnvironment(GraphicsDevice& device, const Scene* scene, const ForwardView& view)
        {
            const bool isDome = skyIsDome(scene);
            const Vector3 skyDomeCenter = isDome ? scene->sky()->centerWorldPos() : Vector3(0, 0, 0);
            device.setEnvironmentUniforms(scene ? scene->envAtlas() : nullptr,
                scene ? scene->skyboxIntensity() : 1.0f,
                static_cast<float>(scene ? scene->skyboxMip() : 0),
                skyDomeCenter, isDome,
                scene ? scene->skybox() : nullptr);
            device.setSkyboxRotation(scene ? scene->skyboxRotation() : Quaternion(0.0f, 0.0f, 0.0f, 1.0f));
            device.setUserShaderData(scene ? scene->userShaderData() : UserShaderData{});

            // A dynamic probe renders into the cube the scene samples: unbind it during its
            // own face passes (feedback; a layout conflict on Vulkan).
            if (scene && scene->reflectionProbe()) {
                Texture* probe = scene->reflectionProbe();
                const bool probeIsRenderTarget =
                    view.activeTarget && view.activeTarget->colorBuffer() == probe;
                // Unbind rather than skip, since the binding persists; zero intensity also
                // neutralises the shader term, the feature staying on for the frame.
                if (probeIsRenderTarget) {
                    device.setReflectionProbeUniforms(nullptr,
                        scene->reflectionProbeBoxMin(), scene->reflectionProbeBoxMax(),
                        scene->reflectionProbeBoxProjection(), 0.0f, 0.0f);
                } else {
                    // maxLod = highest mip index.
                    const int levels = std::max(1, static_cast<int>(probe->getNumLevels()));
                    device.setReflectionProbeUniforms(probe,
                        scene->reflectionProbeBoxMin(), scene->reflectionProbeBoxMax(),
                        scene->reflectionProbeBoxProjection(),
                        scene->reflectionProbeIntensity(),
                        static_cast<float>(levels - 1));
                }
            }

            // For SSR depth-grab linearization.
            device.setCameraClipPlanes(view.camera->nearClip(), view.camera->farClip());
            device.setDebugShaderPass(static_cast<uint32_t>(view.camera->debugShaderPass()));
        }

        /// The local lights in WorldClusters' input format, plus an order-independent hash of
        /// the set (the dispatch order differs per camera).
        void buildClusterLightInput(const std::vector<LightDispatchEntry>& localLights,
            const bool clusteredShadowsEnabled, const bool clusteredCookiesEnabled, const uint32_t clusteredAreaShapes,
            std::vector<ClusterLightData>& lights, std::vector<const void*>& members)
        {
            lights.clear();
            lights.reserve(localLights.size());
            members.clear();

            for (const auto& dispatchEntry : localLights) {
                const auto& ld = dispatchEntry.light;
                // A bake-only light lights nothing at runtime: out of the grid and the key.
                if (!clusterAdmitsLight(dispatchEntry.mask)) {
                    continue;
                }
                ClusterLightData lcd;
                // The shader accepts the light per draw against the mesh mask.
                lcd.lightMask = dispatchEntry.mask;
                // An area light only when its shape is enabled for clustered lighting, otherwise
                // punctual: the variants leave a disabled shape's code out of the cluster loop.
                if (ld.shape != 0u && ld.shape < 32u && (clusteredAreaShapes & (1u << ld.shape)) != 0u) {
                    lcd.shape = ld.shape;
                    lcd.areaHalfWidth = ld.areaHalfWidth;
                    lcd.areaHalfHeight = ld.areaHalfHeight;
                }
                lcd.position = ld.position;
                lcd.direction = ld.direction;
                lcd.color = ld.color;
                lcd.intensity = ld.intensity;
                lcd.range = ld.range;
                // Back to the half-angle in degrees that WorldClusters re-cosines.
                lcd.innerConeAngle = toDegrees(std::acos(std::clamp(ld.innerConeCos, -1.0f, 1.0f)));
                lcd.outerConeAngle = toDegrees(std::acos(std::clamp(ld.outerConeCos, -1.0f, 1.0f)));
                lcd.isSpot = (ld.type == GpuLightType::Spot);
                lcd.falloffModeLinear = ld.falloffModeLinear;

                // The atlas rect and, for a spot, cullLocalLights' VP into it. With scene shadows
                // off the lights stop sampling too, or they keep the last shadows drawn.
                if (clusteredShadowsEnabled && ld.castShadows && dispatchEntry.sceneLight &&
                    dispatchEntry.sceneLight->atlasViewportAllocated()) {
                    Light* atlasLight = dispatchEntry.sceneLight;
                    lcd.castShadows = true;
                    lcd.atlasViewport = atlasLight->atlasViewport();
                    lcd.shadowMatrix = atlasLight->shadowViewProjection();
                    // Omni: perspective depth over the range, the bias a fraction of the range.
                    lcd.shadowNear = atlasLight->localShadowNearClip();
                    lcd.shadowFar = std::max(atlasLight->range(), 0.1f);
                    lcd.shadowRangeBias = -atlasLight->shadowBias();
                    // Not the non-clustered depth bias: a spot's depth is crushed against 1. The
                    // atlas pass applies polygon offset; the receiver takes a normal offset.
                    lcd.shadowNormalBias = atlasLight->normalBias();
                    lcd.shadowIntensity = atlasLight->shadowIntensity();
                }
                // Cookie: the same rect of the cookie atlas; a shadowless spot's projection is
                // evaluated here.
                if (Light* cookieLight = dispatchEntry.sceneLight;
                    cookieLight && cookieLight->cookie() && cookieLight->atlasViewportAllocated() &&
                    cookieLight->cookie()->isCubemap() == !lcd.isSpot && clusteredCookiesEnabled) {
                    lcd.hasCookie = true;
                    lcd.cookieIntensity = cookieLight->cookieIntensity();
                    lcd.cookieChannel = static_cast<uint32_t>(cookieLight->cookieChannel());
                    lcd.atlasViewport = cookieLight->atlasViewport();
                    if (lcd.isSpot && !lcd.castShadows) {
                        const LightRenderData* rd = cookieLight->getRenderData(nullptr, 0);
                        lcd.shadowMatrix = LightCamera::evalSpotCookieMatrix(*cookieLight,
                            rd ? rd->shadowViewport : cookieLight->atlasViewport());
                    }
                }
                lights.push_back(lcd);
                members.push_back(dispatchEntry.sceneLight);
            }
        }

        // The main light array for one mask: directional lights, then local lights only
        // outside clustered lighting, up to kMaxMainLights.
        void filterLightsForMask(const ForwardLights& lights, const uint32_t mask, const bool clusteredEnabled,
            std::vector<GpuLightData>& out)
        {
            out.clear();
            for (const auto& dispatchEntry : lights.directional) {
                if ((dispatchEntry.mask & mask) == 0u) continue;
                out.push_back(dispatchEntry.light);
                if (out.size() >= kMaxMainLights) break;
            }
            if (clusteredEnabled) {
                return;
            }
            for (const auto& dispatchEntry : lights.local) {
                if (out.size() >= kMaxMainLights) break;
                if ((dispatchEntry.mask & mask) == 0u) continue;
                out.push_back(dispatchEntry.light);
            }
        }
    }
}
