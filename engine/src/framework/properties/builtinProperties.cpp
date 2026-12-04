// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 09.11.2026
//
// The engine's own property types: the entity node, the light, camera, render, element, screen,
// decal and splat components, the camera controls, the scene and the standard material. A
// property is named after the getter it reads, so a frontend's name and the C++ one agree.
//
#include "propertyTable.h"

#include "framework/components/camera/cameraComponent.h"
#include "framework/components/componentSystem.h"
#include "framework/components/decal/decalComponent.h"
#include "framework/components/element/elementComponent.h"
#include "framework/components/gsplat/gsplatComponent.h"
#include "framework/components/light/lightComponent.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/screen/screenComponent.h"
#include "framework/components/script/scriptComponent.h"
#include "extras/script/cameraControls.h"
#include "framework/entity.h"
#include "scene/camera.h"
#include "scene/constants.h"
#include "scene/graphics/motionBlurEffect.h"
#include "scene/materials/standardMaterial.h"
#include "scene/scene.h"

namespace visutwin::canvas
{
    namespace
    {
        template <class C>
        std::function<C*(Entity&)> componentOf()
        {
            return [](Entity& entity) { return entity.findComponent<C>(); };
        }

        // The component's own type: found on, added to and removed from an entity by name.
        template <class C>
        TypeBuilder<C> registerComponent(PropertyRegistry& registry, std::string name, std::string description)
        {
            auto type = registry.registerType<C>(std::move(name), std::move(description), componentOf<C>());
            type.component([](Entity& entity) { return entity.template addComponent<C>() != nullptr; },
                [](Entity& entity) { return entity.template removeComponent<C>(); });
            return type;
        }

        template <class C>
        void enabledProperty(TypeBuilder<C>& type)
        {
            type.property("enabled", [](const C& c) { return c.enabled(); },
                [](C& c, const bool value) { c.setEnabled(value); });
        }

        void registerNode(PropertyRegistry& registry)
        {
            auto type = registry.registerType<Entity>("node", "The entity: its name, state and local transform.",
                [](Entity& entity) { return &entity; });
            type.property("id", [](const Entity& e) { return e.id(); })
                    .describe("Unique in the process, never reused.")
                .property("name", [](const Entity& e) { return e.name(); },
                    [](Entity& e, const std::string& value) { e.setName(value); })
                .property("enabled", [](const Entity& e) { return e.enabledLocal(); },
                    [](Entity& e, const bool value) { e.setEnabled(value); })
                    .describe("The entity's own flag; it is drawn only when every parent is enabled too.")
                .property("parent", [](const Entity& e) {
                        const auto* parent = dynamic_cast<const Entity*>(e.parent());
                        return parent ? parent->id() : EntityId{};
                    })
                .property("position", [](const Entity& e) { return e.localPosition(); },
                    [](Entity& e, const Vector3& value) { e.setLocalPosition(value); })
                    .describe("Relative to the parent.")
                .property("rotation", [](const Entity& e) { return e.localRotation().getEulerAngles(); },
                    [](Entity& e, const Vector3& value) {
                        e.setLocalEulerAngles(value.getX(), value.getY(), value.getZ());
                    })
                    .unit("deg").describe("Euler angles relative to the parent.")
                .property("quaternion", [](const Entity& e) { return e.localRotation(); },
                    [](Entity& e, const Quaternion& value) { e.setLocalRotation(value); })
                    .describe("The same rotation as a unit quaternion (x, y, z, w).")
                .property("scale", [](const Entity& e) { return e.localScale(); },
                    [](Entity& e, const Vector3& value) { e.setLocalScale(value); })
                .property("worldPosition", [](const Entity& e) { return const_cast<Entity&>(e).position(); });
        }

        void registerLight(PropertyRegistry& registry)
        {
            auto type = registerComponent<LightComponent>(registry, "light", "A light component.");
            enabledProperty(type);
            type.property("type", &LightComponent::type, &LightComponent::setType)
                    .options({{static_cast<int>(LightType::LIGHTTYPE_DIRECTIONAL), "directional"},
                        {static_cast<int>(LightType::LIGHTTYPE_OMNI), "omni"},
                        {static_cast<int>(LightType::LIGHTTYPE_POINT), "point"},
                        {static_cast<int>(LightType::LIGHTTYPE_SPOT), "spot"}})
                .property("color", &LightComponent::color, &LightComponent::setColor)
                .property("intensity", &LightComponent::intensity, &LightComponent::setIntensity).range(0, 10, 0.05f)
                .property("luminance", &LightComponent::luminance, &LightComponent::setLuminance)
                    .unit("lm").describe("Under Scene::setPhysicalUnits, in place of the intensity.")
                .property("range", &LightComponent::range, &LightComponent::setRange).range(0, 1000, 0.1f)
                .property("innerConeAngle", &LightComponent::innerConeAngle, &LightComponent::setInnerConeAngle)
                    .range(0, 90, 0.5f).unit("deg").describe("Half-angle of the full-strength cone.")
                .property("outerConeAngle", &LightComponent::outerConeAngle, &LightComponent::setOuterConeAngle)
                    .range(0, 90, 0.5f).unit("deg").describe("Half-angle at which a spot's light ends.")
                .property("falloffMode", &LightComponent::falloffMode, &LightComponent::setFalloffMode)
                    .options({{static_cast<int>(LightFalloff::LIGHTFALLOFF_LINEAR), "linear"},
                        {static_cast<int>(LightFalloff::LIGHTFALLOFF_INVERSESQUARED), "inverseSquared"}})
                .property("shape", &LightComponent::shape, &LightComponent::setShape)
                    .options({{static_cast<int>(LightShape::LIGHTSHAPE_PUNCTUAL), "punctual"},
                        {static_cast<int>(LightShape::LIGHTSHAPE_RECT), "rect"},
                        {static_cast<int>(LightShape::LIGHTSHAPE_DISK), "disk"},
                        {static_cast<int>(LightShape::LIGHTSHAPE_SPHERE), "sphere"}})
                .property("castShadows", &LightComponent::castShadows, &LightComponent::setCastShadows)
                .property("shadowType", &LightComponent::shadowType, &LightComponent::setShadowType)
                    .options({{SHADOW_PCF3_32F, "pcf3"}, {SHADOW_VSM_16F, "vsm"}, {SHADOW_PCF5_32F, "pcf5"},
                        {SHADOW_PCF1_32F, "pcf1"}, {SHADOW_PCSS_32F, "pcss"}})
                .property("shadowUpdateMode", &LightComponent::shadowUpdateMode, &LightComponent::setShadowUpdateMode)
                    .options({{static_cast<int>(ShadowUpdateType::SHADOWUPDATE_NONE), "none"},
                        {static_cast<int>(ShadowUpdateType::SHADOWUPDATE_THISFRAME), "thisFrame"},
                        {static_cast<int>(ShadowUpdateType::SHADOWUPDATE_REALTIME), "realtime"}})
                .property("shadowResolution", &LightComponent::shadowResolution, &LightComponent::setShadowResolution)
                    .range(16, 8192)
                .property("shadowDistance", &LightComponent::shadowDistance, &LightComponent::setShadowDistance)
                    .range(0, 1000, 0.5f)
                .property("shadowBias", &LightComponent::shadowBias, &LightComponent::setShadowBias).range(0, 1, 0.001f)
                .property("shadowNormalBias", &LightComponent::shadowNormalBias,
                    &LightComponent::setShadowNormalBias).range(0, 1, 0.001f).describe("In world units.")
                .property("shadowIntensity", &LightComponent::shadowIntensity, &LightComponent::setShadowIntensity)
                    .range(0, 1, 0.01f)
                .property("numCascades", &LightComponent::numCascades, &LightComponent::setNumCascades).range(1, 4, 1)
                .property("cascadeDistribution", &LightComponent::cascadeDistribution,
                    &LightComponent::setCascadeDistribution).range(0, 1, 0.01f)
                .property("cascadeBlend", &LightComponent::cascadeBlend, &LightComponent::setCascadeBlend)
                    .range(0, 1, 0.01f).describe("A fraction of each cascade's end distance.")
                .property("shadowSamples", &LightComponent::shadowSamples, &LightComponent::setShadowSamples)
                    .range(1, 128, 1)
                .property("shadowBlockerSamples", &LightComponent::shadowBlockerSamples,
                    &LightComponent::setShadowBlockerSamples).range(1, 128, 1)
                .property("penumbraSize", &LightComponent::penumbraSize, &LightComponent::setPenumbraSize)
                    .range(0, 10, 0.05f)
                .property("penumbraFalloff", &LightComponent::penumbraFalloff, &LightComponent::setPenumbraFalloff)
                    .range(0, 10, 0.05f)
                .property("vsmBias", &LightComponent::vsmBias, &LightComponent::setVsmBias).range(0, 1, 0.0005f)
                .property("vsmBlurSize", &LightComponent::vsmBlurSize, &LightComponent::setVsmBlurSize).range(1, 25, 1)
                .property("cookieIntensity", &LightComponent::cookieIntensity, &LightComponent::setCookieIntensity)
                    .range(0, 1, 0.01f)
                .property("cookieAngle", &LightComponent::cookieAngle, &LightComponent::setCookieAngle).unit("deg")
                .property("cookieFalloff", &LightComponent::cookieFalloff, &LightComponent::setCookieFalloff)
                .property("volumetricScattering", &LightComponent::volumetricScattering,
                    &LightComponent::setVolumetricScattering).range(0, 10, 0.05f);
        }

        std::shared_ptr<MotionBlurEffect> motionBlurOf(const CameraComponent& camera)
        {
            return std::dynamic_pointer_cast<MotionBlurEffect>(camera.frameEffect("motionBlur"));
        }

        // A camera without the effect reads the effect's defaults.
        const MotionBlurEffect& motionBlurSettings(const CameraComponent& camera)
        {
            static const MotionBlurEffect defaults;
            const auto effect = motionBlurOf(camera);
            return effect ? *effect : defaults;
        }

        // A setting given before the effect exists adds it switched off.
        MotionBlurEffect& ensureMotionBlur(CameraComponent& camera)
        {
            auto effect = motionBlurOf(camera);
            if (!effect) {
                effect = std::make_shared<MotionBlurEffect>();
                effect->setEnabled(false);
                camera.addFrameEffect(effect);
            }
            return *effect;
        }

        void registerCamera(PropertyRegistry& registry)
        {
            auto type = registerComponent<CameraComponent>(registry, "camera", "A camera component.");
            enabledProperty(type);
            type.property("priority", &CameraComponent::priority, &CameraComponent::setPriority)
                    .describe("Cameras render in increasing priority.")
                .property("projection", [](const CameraComponent& c) { return c.camera()->projection(); },
                    [](CameraComponent& c, const ProjectionType value) { c.camera()->setProjection(value); })
                    .options({{static_cast<int>(ProjectionType::Orthographic), "orthographic"},
                        {static_cast<int>(ProjectionType::Perspective), "perspective"}})
                .property("fov", [](const CameraComponent& c) { return c.camera()->fov(); },
                    [](CameraComponent& c, const float value) { c.camera()->setFov(value); })
                    .range(1, 179, 0.5f).unit("deg").describe("Vertical, unless horizontalFov.")
                .property("horizontalFov", [](const CameraComponent& c) { return c.camera()->horizontalFov(); },
                    [](CameraComponent& c, const bool value) { c.camera()->setHorizontalFov(value); })
                .property("orthoHeight", [](const CameraComponent& c) { return c.camera()->orthoHeight(); },
                    [](CameraComponent& c, const float value) { c.camera()->setOrthoHeight(value); })
                    .range(0, 1000, 0.1f).describe("Half the height of an orthographic view.")
                .property("nearClip", [](const CameraComponent& c) { return c.camera()->nearClip(); },
                    [](CameraComponent& c, const float value) { c.camera()->setNearClip(value); })
                    .range(0, 1000, 0.01f)
                .property("farClip", [](const CameraComponent& c) { return c.camera()->farClip(); },
                    [](CameraComponent& c, const float value) { c.camera()->setFarClip(value); })
                    .range(0, 100000, 1)
                .property("aspectRatio", [](const CameraComponent& c) { return c.camera()->aspectRatio(); })
                .property("clearColor", [](const CameraComponent& c) { return c.camera()->clearColor(); },
                    [](CameraComponent& c, const Color& value) { c.camera()->setClearColor(value); })
                .property("clearColorBuffer",
                    [](const CameraComponent& c) { return c.camera()->clearColorBufferEnabled(); },
                    [](CameraComponent& c, const bool value) { c.camera()->setClearColorBuffer(value); })
                .property("clearDepthBuffer",
                    [](const CameraComponent& c) { return c.camera()->clearDepthBufferEnabled(); },
                    [](CameraComponent& c, const bool value) { c.camera()->setClearDepthBuffer(value); })
                .property("toneMapping", [](const CameraComponent& c) { return static_cast<Tonemap>(c.toneMapping()); },
                    [](CameraComponent& c, const Tonemap value) { c.setToneMapping(value); })
                    .options({{TONEMAP_INHERIT, "inherit"}, {TONEMAP_LINEAR, "linear"}, {TONEMAP_FILMIC, "filmic"},
                        {TONEMAP_HEJL, "hejl"}, {TONEMAP_ACES, "aces"}, {TONEMAP_ACES2, "aces2"},
                        {TONEMAP_NEUTRAL, "neutral"}, {TONEMAP_NONE, "none"}, {TONEMAP_AGX, "agx"},
                        {TONEMAP_AGX_PUNCHY, "agxPunchy"}})
                    .describe("Inherit takes the scene's.")
                .property("aperture", [](const CameraComponent& c) { return c.camera()->aperture(); },
                    [](CameraComponent& c, const float value) { c.camera()->setAperture(value); })
                    .unit("f-stop").describe("Under physical units.")
                .property("shutter", [](const CameraComponent& c) { return c.camera()->shutter(); },
                    [](CameraComponent& c, const float value) { c.camera()->setShutter(value); })
                    .unit("s").describe("Under physical units.")
                .property("sensitivity", [](const CameraComponent& c) { return c.camera()->sensitivity(); },
                    [](CameraComponent& c, const float value) { c.camera()->setSensitivity(value); })
                    .unit("ISO").describe("Under physical units.")
                .property("taaEnabled", [](const CameraComponent& c) { return c.taa().enabled; },
                    [](CameraComponent& c, const bool value) { c.setTaaEnabled(value); })
                .property("ssaoEnabled", [](const CameraComponent& c) { return c.ssao().enabled; },
                    [](CameraComponent& c, const bool value) { c.setSsaoEnabled(value); })
                .property("dofEnabled", [](const CameraComponent& c) { return c.dof().enabled; },
                    [](CameraComponent& c, const bool value) { c.setDofEnabled(value); })
                .property("renderTargetScale", [](const CameraComponent& c) { return c.rendering().renderTargetScale; },
                    [](CameraComponent& c, const float value) { c.rendering().renderTargetScale = value; })
                    .range(0.25f, 4, 0.05f).describe("The scene's size relative to the output (clamped to "
                        "0.25-4); under 1, TAA upscaling fills the difference.")
                .property("taaUpscale", [](const CameraComponent& c) { return c.taa().upscale; },
                    [](CameraComponent& c, const bool value) { c.taa().upscale = value; })
                .property("taaMotionVectors", [](const CameraComponent& c) { return c.taa().motionVectors; },
                    [](CameraComponent& c, const bool value) { c.taa().motionVectors = value; })
                    .describe("Reproject moving surfaces through a motion-vector map.")
                .property("taaPlatformScaler", [](const CameraComponent& c) { return c.taa().platformScaler; },
                    [](CameraComponent& c, const bool value) { c.taa().platformScaler = value; })
                    .describe("Resolve through the platform's temporal scaler (MetalFX) where there is one.")
                .property("motionVectors", [](const CameraComponent& c) { return c.rendering().motionVectors; },
                    [](CameraComponent& c, const bool value) { c.rendering().motionVectors = value; })
                    .describe("Render a motion-vector map every frame, whether or not TAA asks for one.")
                .property("ssrHiZ", &CameraComponent::ssrHiZ, &CameraComponent::setSsrHiZ)
                    .describe("Trace screen-space reflections through the Hi-Z pyramid (under a camera frame).")
                .property("contactShadowsEnabled", [](const CameraComponent& c) { return c.contactShadows().enabled; },
                    [](CameraComponent& c, const bool value) { c.contactShadows().enabled = value; })
                .property("contactShadowsLength", [](const CameraComponent& c) { return c.contactShadows().length; },
                    [](CameraComponent& c, const float value) { c.contactShadows().length = value; })
                    .range(0, 100, 0.01f).describe("World units, set to the scene's scale.")
                .property("contactShadowsThickness",
                    [](const CameraComponent& c) { return c.contactShadows().thickness; },
                    [](CameraComponent& c, const float value) { c.contactShadows().thickness = value; })
                    .range(0, 100, 0.01f).describe("World units; never less than one step is used.")
                .property("contactShadowsSteps", [](const CameraComponent& c) { return c.contactShadows().steps; },
                    [](CameraComponent& c, const int value) { c.contactShadows().steps = value; })
                    .range(4, 64, 1)
                .property("contactShadowsIntensity",
                    [](const CameraComponent& c) { return c.contactShadows().intensity; },
                    [](CameraComponent& c, const float value) { c.contactShadows().intensity = value; })
                    .range(0, 1, 0.01f)
                .property("motionBlurEnabled", [](const CameraComponent& c) {
                        const auto effect = motionBlurOf(c);
                        return effect && effect->enabled();
                    },
                    [](CameraComponent& c, const bool value) {
                        if (value) {
                            ensureMotionBlur(c).setEnabled(true);
                        } else if (const auto effect = motionBlurOf(c)) {
                            effect->setEnabled(false);
                        }
                    })
                    .describe("A motion blur effect in the camera's frame; its settings are kept while off.")
                .property("motionBlurShutter",
                    [](const CameraComponent& c) { return motionBlurSettings(c).shutter; },
                    [](CameraComponent& c, const float value) { ensureMotionBlur(c).shutter = value; })
                    .range(0, 4, 0.05f).describe("The fraction of the frame interval the shutter is open.")
                .property("motionBlurSamples",
                    [](const CameraComponent& c) { return motionBlurSettings(c).samples; },
                    [](CameraComponent& c, const int value) { ensureMotionBlur(c).samples = value; })
                    .range(4, 64, 1)
                .property("motionBlurMaxBlur",
                    [](const CameraComponent& c) { return motionBlurSettings(c).maxBlur; },
                    [](CameraComponent& c, const float value) { ensureMotionBlur(c).maxBlur = value; })
                    .range(0, 0.2f, 0.005f).describe("The longest blur either side of a pixel, as a fraction of "
                        "the scene height.");
        }

        void registerDecal(PropertyRegistry& registry)
        {
            auto type = registerComponent<DecalComponent>(registry, "decal",
                "A projected decal laid onto the surfaces inside the entity's unit box, down its local -Y; "
                "drawn under clustered lighting only. Its images are set with vt_decal_set_texture.");
            enabledProperty(type);
            type.property("color", &DecalComponent::color, &DecalComponent::setColor)
                    .describe("Authored in gamma space; multiplies the image.")
                .property("opacity", &DecalComponent::opacity, &DecalComponent::setOpacity).range(0, 1, 0.01f)
                .property("normalStrength", &DecalComponent::normalStrength, &DecalComponent::setNormalStrength)
                    .range(0, 1, 0.01f)
                .property("angleFade", &DecalComponent::angleFade, &DecalComponent::setAngleFade)
                    .range(0, 1, 0.01f).describe("The cosine from which it fades out toward surfaces at 90 degrees.")
                .property("edgeFade", &DecalComponent::edgeFade, &DecalComponent::setEdgeFade)
                    .range(0, 0.5f, 0.01f).describe("The fraction of the box depth it fades over at each end.")
                .property("priority", &DecalComponent::priority, &DecalComponent::setPriority)
                    .describe("Higher lies on top.");
        }

        void registerGSplat(PropertyRegistry& registry)
        {
            auto type = registry.registerType<GSplatComponent>("gsplat",
                "A gaussian splat component; created with its splat data, not by name.",
                componentOf<GSplatComponent>());
            enabledProperty(type);
            type.property("gpuSort", &GSplatComponent::gpuSort, &GSplatComponent::setGpuSort)
                    .describe("Sort and cull on the GPU, per camera, instead of on the sorting thread.")
                .property("castShadows", &GSplatComponent::castShadows, &GSplatComponent::setCastShadows)
                .property("alphaClip", &GSplatComponent::alphaClip, &GSplatComponent::setAlphaClip).range(0, 1, 0.01f)
                    .describe("Higher thins the shadow to the splats' dense cores.");
        }

        void registerRender(PropertyRegistry& registry)
        {
            auto type = registerComponent<RenderComponent>(registry, "render", "A render component.");
            enabledProperty(type);
            type.property("type", &RenderComponent::type, &RenderComponent::setType)
                    .describe("A primitive (box, sphere, cylinder, cone, capsule, plane) or asset.")
                .property("castShadows", &RenderComponent::castShadows, &RenderComponent::setCastShadows)
                .property("receiveShadows", &RenderComponent::receiveShadows, &RenderComponent::setReceiveShadows)
                .property("batchGroupId", &RenderComponent::batchGroupId, &RenderComponent::setBatchGroupId)
                    .describe("-1 for none.")
                .property("meshInstanceCount",
                    [](const RenderComponent& c) { return static_cast<int>(c.meshInstances().size()); });
        }

        void registerElement(PropertyRegistry& registry)
        {
            auto type = registerComponent<ElementComponent>(registry, "element", "A UI element component.");
            enabledProperty(type);
            type.property("type", &ElementComponent::type, &ElementComponent::setType)
                    .options({{static_cast<int>(ElementType::Group), "group"},
                        {static_cast<int>(ElementType::Image), "image"}, {static_cast<int>(ElementType::Text), "text"}})
                .property("anchor", &ElementComponent::anchor, &ElementComponent::setAnchor)
                    .describe("Left, bottom, right, top, as fractions of the parent.")
                .property("pivot", &ElementComponent::pivot, &ElementComponent::setPivot)
                .property("margin", &ElementComponent::margin, &ElementComponent::setMargin)
                    .describe("Left, bottom, right, top.")
                .property("width", &ElementComponent::width, &ElementComponent::setWidth)
                    .describe("Ignored on an axis whose anchors differ.")
                .property("height", &ElementComponent::height, &ElementComponent::setHeight)
                .property("calculatedWidth", &ElementComponent::calculatedWidth)
                .property("calculatedHeight", &ElementComponent::calculatedHeight)
                .property("color", &ElementComponent::color, &ElementComponent::setColor)
                .property("opacity", &ElementComponent::opacity, &ElementComponent::setOpacity).range(0, 1, 0.01f)
                .property("text", &ElementComponent::text, &ElementComponent::setText)
                .property("fontSize", &ElementComponent::fontSize, &ElementComponent::setFontSize).range(1, 512, 1)
                .property("lineHeight", &ElementComponent::lineHeight, &ElementComponent::setLineHeight)
                .property("spacing", &ElementComponent::spacing, &ElementComponent::setSpacing)
                .property("letterSpacing", &ElementComponent::letterSpacing, &ElementComponent::setLetterSpacing)
                .property("wrapLines", &ElementComponent::wrapLines, &ElementComponent::setWrapLines)
                .property("maxLines", &ElementComponent::maxLines, &ElementComponent::setMaxLines)
                    .describe("-1 for no limit.")
                .property("autoWidth", &ElementComponent::autoWidth, &ElementComponent::setAutoWidth)
                .property("autoHeight", &ElementComponent::autoHeight, &ElementComponent::setAutoHeight)
                .property("horizontalAlign", &ElementComponent::horizontalAlign, &ElementComponent::setHorizontalAlign)
                    .options({{static_cast<int>(ElementHorizontalAlign::Left), "left"},
                        {static_cast<int>(ElementHorizontalAlign::Center), "center"},
                        {static_cast<int>(ElementHorizontalAlign::Right), "right"}})
                .property("verticalAlign", &ElementComponent::verticalAlign, &ElementComponent::setVerticalAlign)
                    .range(0, 1, 0.01f)
                .property("enableMarkup", &ElementComponent::enableMarkup, &ElementComponent::setEnableMarkup)
                .property("outlineColor", &ElementComponent::outlineColor, &ElementComponent::setOutlineColor)
                .property("outlineThickness", &ElementComponent::outlineThickness,
                    &ElementComponent::setOutlineThickness).range(0, 1, 0.01f)
                .property("shadowColor", &ElementComponent::shadowColor, &ElementComponent::setShadowColor)
                .property("fitMode", &ElementComponent::fitMode, &ElementComponent::setFitMode)
                    .options({{static_cast<int>(ElementFitMode::Stretch), "stretch"},
                        {static_cast<int>(ElementFitMode::Contain), "contain"},
                        {static_cast<int>(ElementFitMode::Cover), "cover"}})
                .property("spriteFrame", &ElementComponent::spriteFrame, &ElementComponent::setSpriteFrame)
                .property("useInput", &ElementComponent::useInput, &ElementComponent::setUseInput)
                .property("mask", &ElementComponent::mask, &ElementComponent::setMask)
                .property("drawOrder", &ElementComponent::drawOrder, &ElementComponent::setDrawOrder)
                    .describe("Assigned by the element's screen; set to order by hand.");
        }

        void registerScreen(PropertyRegistry& registry)
        {
            auto type = registerComponent<ScreenComponent>(registry, "screen",
                "A UI screen component: the root its elements are laid out in.");
            enabledProperty(type);
            type.property("screenSpace", &ScreenComponent::screenSpace, &ScreenComponent::setScreenSpace)
                    .describe("Drawn over the view in canvas points; otherwise a plane in the world.")
                .property("resolution", &ScreenComponent::resolution, &ScreenComponent::setResolution)
                    .describe("A world-space screen's size; a screen-space one follows the canvas.")
                .property("referenceResolution", &ScreenComponent::referenceResolution,
                    &ScreenComponent::setReferenceResolution)
                .property("scaleMode", &ScreenComponent::scaleMode, &ScreenComponent::setScaleMode)
                    .options({{static_cast<int>(ScreenScaleMode::None), "none"},
                        {static_cast<int>(ScreenScaleMode::Blend), "blend"}})
                .property("scaleBlend", &ScreenComponent::scaleBlend, &ScreenComponent::setScaleBlend)
                    .range(0, 1, 0.01f)
                .property("priority", &ScreenComponent::priority, &ScreenComponent::setPriority)
                .property("scale", &ScreenComponent::scale);
        }

        void registerCameraControls(PropertyRegistry& registry)
        {
            const std::vector<EnumOption> buttons = {{static_cast<int>(CameraControls::MouseAction::ORBIT), "orbit"},
                {static_cast<int>(CameraControls::MouseAction::PAN), "pan"},
                {static_cast<int>(CameraControls::MouseAction::LOOK), "look"},
                {static_cast<int>(CameraControls::MouseAction::NONE), "none"}};
            auto type = registry.registerType<CameraControls>("cameraControls",
                "Mouse, touch, keyboard and gamepad controls on a camera entity: orbit, pan, zoom and "
                "fly. A script on the entity's script component; removing them removes that component.",
                [](Entity& entity) -> CameraControls* {
                    auto* scripts = entity.script();
                    return scripts ? dynamic_cast<CameraControls*>(scripts->get(CameraControls::scriptName())) : nullptr;
                });
            type.component(
                [](Entity& entity) {
                    // They move the entity's camera: without one there is nothing to control.
                    if (!entity.findComponent<CameraComponent>()) {
                        return false;
                    }
                    if (!entity.script() && !entity.addComponent<ScriptComponent>()) {
                        return false;
                    }
                    if (entity.script()->get(CameraControls::scriptName())) {
                        return true;
                    }
                    auto* controls = entity.script()->create<CameraControls>();
                    if (!controls) {
                        return false;
                    }
                    // An orbit camera looking where it already looks, as the examples set it up.
                    controls->setEnableFly(false);
                    controls->storeResetState();
                    return true;
                },
                [](Entity& entity) {
                    if (!entity.script() || !entity.script()->get(CameraControls::scriptName())) {
                        return false;
                    }
                    return entity.removeComponent<ScriptComponent>();
                });
            type.property("enabled", [](const CameraControls& c) { return c.enabled(); },
                    [](CameraControls& c, const bool value) { c.setEnabled(value); })
                .property("mode", &CameraControls::mode)
                    .options({{static_cast<int>(CameraControls::Mode::ORBIT), "orbit"},
                        {static_cast<int>(CameraControls::Mode::FLY), "fly"},
                        {static_cast<int>(CameraControls::Mode::FOCUS), "focus"}})
                    .describe("What the controls are doing; follows the input.")
                .property("focusPoint", &CameraControls::focusPoint, &CameraControls::setFocusPoint)
                    .describe("The point the camera orbits, keeping its position.")
                .property("orbitDistance", &CameraControls::orbitDistance, &CameraControls::setOrbitDistance)
                    .describe("The camera's distance from the focus point, along its view.")
                .property("enableOrbit", &CameraControls::enableOrbit, &CameraControls::setEnableOrbit)
                .property("enableFly", &CameraControls::enableFly, &CameraControls::setEnableFly)
                    .describe("WASD and the mouse to fly (off by default here).")
                .property("enablePan", &CameraControls::enablePan, &CameraControls::setEnablePan)
                .property("groundPan", &CameraControls::groundPan, &CameraControls::setGroundPan)
                    .describe("Panning slides the camera over the horizontal plane, keeping its height.")
                .property("leftButton", &CameraControls::leftButton, &CameraControls::setLeftButton).options(buttons)
                .property("middleButton", &CameraControls::middleButton, &CameraControls::setMiddleButton)
                    .options(buttons)
                .property("rightButton", &CameraControls::rightButton, &CameraControls::setRightButton).options(buttons)
                .property("zoomRange", &CameraControls::zoomRange, &CameraControls::setZoomRange)
                    .describe("The nearest and farthest orbit distance.")
                .property("pitchRange", &CameraControls::pitchRange, &CameraControls::setPitchRange).unit("deg")
                .property("yawRange", &CameraControls::yawRange, &CameraControls::setYawRange).unit("deg")
                .property("rotateDamping", &CameraControls::rotateDamping, &CameraControls::setRotateDamping)
                    .range(0, 0.999f, 0.01f)
                .property("zoomDamping", &CameraControls::zoomDamping, &CameraControls::setZoomDamping)
                    .range(0, 0.999f, 0.01f)
                .property("moveDamping", &CameraControls::moveDamping, &CameraControls::setMoveDamping)
                    .range(0, 0.999f, 0.01f)
                .property("focusDamping", &CameraControls::focusDamping, &CameraControls::setFocusDamping)
                    .range(0, 0.999f, 0.01f);
        }

        void registerScene(PropertyRegistry& registry)
        {
            auto type = registry.registerType<Scene>("scene",
                "The scene's own settings: ambient light, exposure, tone mapping, sky and fog. Carried "
                "by no entity; the C API names it with vt_engine_scene.");
            type.property("ambientLight", &Scene::ambientLight,
                    [](Scene& s, const Color& c) { s.setAmbientLight(c.r, c.g, c.b); })
                    .describe("Authored in gamma space; the flat ambient when no environment lights the scene.")
                .property("exposure", &Scene::exposure, &Scene::setExposure).range(0, 10, 0.05f)
                .property("toneMapping", [](const Scene& s) { return static_cast<Tonemap>(s.toneMapping()); },
                    [](Scene& s, const Tonemap value) { s.setToneMapping(value); })
                    .options({{TONEMAP_LINEAR, "linear"}, {TONEMAP_FILMIC, "filmic"}, {TONEMAP_HEJL, "hejl"},
                        {TONEMAP_ACES, "aces"}, {TONEMAP_ACES2, "aces2"}, {TONEMAP_NEUTRAL, "neutral"},
                        {TONEMAP_NONE, "none"}, {TONEMAP_AGX, "agx"}, {TONEMAP_AGX_PUNCHY, "agxPunchy"}})
                .property("physicalUnits", &Scene::physicalUnits, &Scene::setPhysicalUnits)
                    .describe("Lights shine with their luminance and cameras expose by aperture, shutter and ISO.")
                .property("skyboxIntensity", &Scene::skyboxIntensity, &Scene::setSkyboxIntensity).range(0, 10, 0.05f)
                .property("skyboxMip", &Scene::skyboxMip, &Scene::setSkyboxMip).range(0, 5, 1)
                .property("skyboxRotation", &Scene::skyboxRotation, &Scene::setSkyboxRotation)
                    .describe("Turns the sky and the environment it lights the scene with.")
                .property("clusteredLighting", &Scene::clusteredLightingEnabled, &Scene::setClusteredLightingEnabled)
                    .describe("Spot and omni lights through the cluster grid (off: at most eight, two shadowed).")
                .property("clusteredShadows", [](const Scene& s) { return s.lighting().shadowsEnabled; },
                    [](Scene& s, const bool value) { s.lighting().shadowsEnabled = value; })
                    .describe("Clustered lights render and sample their shadows.")
                .property("clusteredCookies", [](const Scene& s) { return s.lighting().cookiesEnabled; },
                    [](Scene& s, const bool value) { s.lighting().cookiesEnabled = value; })
                .property("cookieAtlasResolution", [](const Scene& s) { return s.lighting().cookieAtlasResolution; },
                    [](Scene& s, const int value) { s.lighting().cookieAtlasResolution = value; })
                    .range(4, 16384, 64).describe("The clustered lights' cookie atlas; clamped to the device's "
                        "texture limit.")
                .property("clusteredAreaLights", [](const Scene& s) { return s.lighting().areaLightsEnabled; },
                    [](Scene& s, const bool value) { s.lighting().areaLightsEnabled = value; })
                    .describe("Shaped clustered lights shade as area lights; off, as punctual ones.")
                .property("shadowAtlasResolution", [](const Scene& s) { return s.lighting().shadowAtlasResolution; },
                    [](Scene& s, const int value) { s.lighting().shadowAtlasResolution = value; })
                    .range(64, 16384, 64).describe("The clustered lights' shadow atlas, resized live; clamped to "
                        "64 and the device's texture limit.")
                .property("atlasImportanceSizing", [](const Scene& s) { return s.lighting().atlasImportanceSizing; },
                    [](Scene& s, const bool value) { s.lighting().atlasImportanceSizing = value; })
                    .describe("Size each clustered light's atlas slot by how much of the view it covers.")
                .property("fogEnabled", [](const Scene& s) { return s.fog().enabled; },
                    [](Scene& s, const bool value) { s.setFogEnabled(value); })
                .property("fogType", [](const Scene& s) { return s.fog().type; },
                    [](Scene& s, const FogType value) { s.setFogType(value); })
                    .options({{static_cast<int>(FogType::FOG_NONE), "none"},
                        {static_cast<int>(FogType::FOG_LINEAR), "linear"},
                        {static_cast<int>(FogType::FOG_EXP), "exp"}, {static_cast<int>(FogType::FOG_EXP2), "exp2"}})
                .property("fogColor", [](const Scene& s) { return s.fog().color; },
                    [](Scene& s, const Color& value) { s.setFogColor(value); })
                .property("fogStart", [](const Scene& s) { return s.fog().start; },
                    [](Scene& s, const float value) { s.setFogLinear(value, s.fog().end); })
                    .describe("Linear fog: the view depth it starts at.")
                .property("fogEnd", [](const Scene& s) { return s.fog().end; },
                    [](Scene& s, const float value) { s.setFogLinear(s.fog().start, value); })
                .property("fogDensity", [](const Scene& s) { return s.fog().density; },
                    [](Scene& s, const float value) { s.setFogDensity(value); }).range(0, 1, 0.001f)
                    .describe("Exponential fog.")
                .property("atmosphere", &Scene::atmosphereEnabled, &Scene::setAtmosphereEnabled)
                    .describe("The sky drawn by an atmosphere model in place of the skybox.")
                .property("atmosphereModel", &Scene::atmosphereModel, &Scene::setAtmosphereModel)
                    .options({{static_cast<int>(AtmosphereModel::Nishita), "nishita"},
                        {static_cast<int>(AtmosphereModel::Hillaire), "hillaire"}})
                    .describe("Hillaire adds multiple scattering, ozone and aerial perspective on geometry.")
                .property("atmospherePlanetCenter",
                    [](const Scene& s) {
                        const auto& c = s.atmosphereUniforms().planetCenter;
                        return Vector3(c[0], c[1], c[2]);
                    },
                    [](Scene& s, const Vector3& value) {
                        AtmosphereUniforms block = s.atmosphereUniforms();
                        block.planetCenter[0] = value.getX();
                        block.planetCenter[1] = value.getY();
                        block.planetCenter[2] = value.getZ();
                        s.setAtmosphereUniforms(block);
                    })
                    .unit("m").describe("The planet's centre relative to the camera, in world axes.")
                .property("atmospherePlanetRadius", [](const Scene& s) { return s.atmosphereUniforms().planetRadius; },
                    [](Scene& s, const float value) {
                        AtmosphereUniforms block = s.atmosphereUniforms();
                        block.planetRadius = value;
                        s.setAtmosphereUniforms(block);
                    }).unit("m")
                .property("atmosphereRadius", [](const Scene& s) { return s.atmosphereUniforms().atmosphereRadius; },
                    [](Scene& s, const float value) {
                        AtmosphereUniforms block = s.atmosphereUniforms();
                        block.atmosphereRadius = value;
                        s.setAtmosphereUniforms(block);
                    }).unit("m").describe("Where the atmosphere ends, from the planet's centre.")
                .property("atmosphereSunDirection",
                    [](const Scene& s) {
                        const auto& d = s.atmosphereUniforms().sunDirection;
                        return Vector3(d[0], d[1], d[2]);
                    },
                    [](Scene& s, const Vector3& value) {
                        AtmosphereUniforms block = s.atmosphereUniforms();
                        block.sunDirection[0] = value.getX();
                        block.sunDirection[1] = value.getY();
                        block.sunDirection[2] = value.getZ();
                        s.setAtmosphereUniforms(block);
                    })
                    .describe("Toward the sun, in world axes.")
                .property("atmosphereSunIntensity", [](const Scene& s) { return s.atmosphereUniforms().sunIntensity; },
                    [](Scene& s, const float value) {
                        AtmosphereUniforms block = s.atmosphereUniforms();
                        block.sunIntensity = value;
                        s.setAtmosphereUniforms(block);
                    }).range(0, 100, 0.1f)
                .property("aerialPerspective", [](const Scene& s) { return s.hillaireAtmosphere().aerialPerspective; },
                    [](Scene& s, const bool value) { s.hillaireAtmosphere().aerialPerspective = value; })
                    .describe("Hillaire: fogged materials take the air between the camera and them.")
                .property("aerialPerspectiveDepth", [](const Scene& s) { return s.hillaireAtmosphere().aerialDepth; },
                    [](Scene& s, const float value) { s.hillaireAtmosphere().aerialDepth = value; })
                    .unit("m").range(1000, 400000, 1000).describe("How far the aerial-perspective volume reaches.")
                .property("atmosphereMetresPerUnit", [](const Scene& s) { return s.hillaireAtmosphere().metresPerUnit; },
                    [](Scene& s, const float value) { s.hillaireAtmosphere().metresPerUnit = value; })
                    .range(0, 1000, 0.1f).describe("Hillaire: the metres in a world unit, for aerial perspective.")
                .property("atmosphereGroundAlbedo", [](const Scene& s) { return s.hillaireAtmosphere().groundAlbedo; },
                    [](Scene& s, const Color& value) { s.hillaireAtmosphere().groundAlbedo = value; })
                    .describe("Hillaire, linear: the ground the sky lights and that lights the sky.")
                .property("atmosphereMultipleScattering",
                    [](const Scene& s) { return s.hillaireAtmosphere().multipleScattering; },
                    [](Scene& s, const float value) { s.hillaireAtmosphere().multipleScattering = value; })
                    .range(0, 2, 0.05f).describe("Hillaire: scales the second and higher orders of scattering.");
        }

        void registerStandardMaterial(PropertyRegistry& registry)
        {
            auto type = registry.registerType<StandardMaterial>("standard",
                "A standard material: handed over directly, carried by no entity.");
            type.property("diffuse", &StandardMaterial::diffuse, &StandardMaterial::setDiffuse)
                    .describe("Authored in gamma space.")
                .property("opacity", &StandardMaterial::opacity, &StandardMaterial::setOpacity).range(0, 1, 0.01f)
                .property("useMetalness", &StandardMaterial::useMetalness, &StandardMaterial::setUseMetalness)
                    .describe("The metalness workflow; off, the specular colour gives F0.")
                .property("metalness", &StandardMaterial::metalness, &StandardMaterial::setMetalness)
                    .range(0, 1, 0.01f)
                .property("specular", &StandardMaterial::specular, &StandardMaterial::setSpecular)
                .property("specularityFactor", &StandardMaterial::specularityFactor,
                    &StandardMaterial::setSpecularityFactor).range(0, 1, 0.01f)
                .property("gloss", &StandardMaterial::gloss, &StandardMaterial::setGloss).range(0, 1, 0.01f)
                .property("glossInvert", &StandardMaterial::glossInvert, &StandardMaterial::setGlossInvert)
                    .describe("Read the gloss as roughness.")
                .property("emissive", &StandardMaterial::emissive, &StandardMaterial::setEmissive)
                .property("emissiveIntensity", &StandardMaterial::emissiveIntensity,
                    &StandardMaterial::setEmissiveIntensity).range(0, 100, 0.1f)
                .property("ambient", &StandardMaterial::ambient, &StandardMaterial::setAmbient)
                    .describe("Tints the ambient diffuse.")
                .property("bumpiness", &StandardMaterial::bumpiness, &StandardMaterial::setBumpiness)
                    .range(0, 2, 0.01f)
                .property("reflectivity", &StandardMaterial::reflectivity, &StandardMaterial::setReflectivity)
                    .range(0, 1, 0.01f)
                .property("anisotropy", &StandardMaterial::anisotropy, &StandardMaterial::setAnisotropy)
                    .range(0, 1, 0.01f)
                .property("anisotropyRotation", &StandardMaterial::anisotropyRotation,
                    &StandardMaterial::setAnisotropyRotation).unit("deg")
                .property("clearCoat", &StandardMaterial::clearCoat, &StandardMaterial::setClearCoat)
                    .range(0, 1, 0.01f)
                .property("clearCoatGloss", &StandardMaterial::clearCoatGloss, &StandardMaterial::setClearCoatGloss)
                    .range(0, 1, 0.01f)
                .property("transmissionFactor", &StandardMaterial::transmissionFactor,
                    &StandardMaterial::setTransmissionFactor).range(0, 1, 0.01f)
                .property("refractionIndex", &StandardMaterial::refractionIndex, &StandardMaterial::setRefractionIndex)
                    .range(1, 3, 0.01f).describe("An index of refraction.")
                .property("thickness", &StandardMaterial::thickness, &StandardMaterial::setThickness)
                .property("twoSidedLighting", &StandardMaterial::twoSidedLighting,
                    &StandardMaterial::setTwoSidedLighting)
                .property("useLighting", &StandardMaterial::useLighting, &StandardMaterial::setUseLighting)
                    .describe("Off: no direct lights.")
                .property("unlit", &StandardMaterial::unlit, &StandardMaterial::setUnlit)
                .property("useFog", &StandardMaterial::useFog, &StandardMaterial::setUseFog)
                .property("useTonemap", &StandardMaterial::useTonemap, &StandardMaterial::setUseTonemap)
                .property("useSkybox", &StandardMaterial::useSkybox, &StandardMaterial::setUseSkybox)
                .property("opacityFadesSpecular", &StandardMaterial::opacityFadesSpecular,
                    &StandardMaterial::setOpacityFadesSpecular);
        }
    }

    void registerBuiltinProperties(PropertyRegistry& registry)
    {
        registerNode(registry);
        registerLight(registry);
        registerCamera(registry);
        registerRender(registry);
        registerDecal(registry);
        registerGSplat(registry);
        registerElement(registry);
        registerScreen(registry);
        registerCameraControls(registry);
        registerScene(registry);
        registerStandardMaterial(registry);
    }
}
