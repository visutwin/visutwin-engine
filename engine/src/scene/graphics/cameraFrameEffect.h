// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 12.10.2026
//
// An application's extension of a camera frame (CameraComponent::addFrameEffect): render passes
// at fixed stages, the frame resources they read, and/or a chunk in the compose pass.
//
// Stages, in frame order: preScene (after the prepass), postOpaque (before the transparent
// layers), postScene (before the resolve), resolve (passes that render a new scene colour,
// resolveScene; the built-in TAA first) and postResolve (before the composition). Within a
// stage, frame passes first, then effects in registration order. Requiring a resource turns on
// what produces it; passes are recreated when the active effects, their resources or a
// buildKey() change.
//
// A compose chunk (Slang) defines `apply<Id>` for its ComposeSlot and may provide debug views
// `float3 debug<Name>()`. The frame declares its uniforms (setUniform, setTextureUniform), so
// the chunk declares none; it reads `sceneTexture`, `sceneTextureSize` and, with
// FrameResource::Depth, `getLinearScreenDepth(uv)`. A new set of chunks, defines or uniform
// names compiles another compose shader; a uniform's value does not.
//
// DEVIATIONS: the effect is registered on (and co-owned by) the camera component, since the
// renderer creates the camera frame; the chunk is Slang, declares no uniforms, cannot be
// overridden through ShaderChunks, and samples textures through the quad sampler.
//
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace visutwin::canvas
{
    class CameraComponent;
    struct Color;
    class GraphicsDevice;
    struct Matrix4;
    struct Vector2;
    struct Vector3;
    struct Vector4;
    class RenderPass;
    class RenderTarget;
    class Texture;

    /// A resource of the camera frame an effect's passes read.
    enum class FrameResource
    {
        /// The scene depth, [0, 1] device depth; valid from postOpaque on.
        Depth,
        /// The same texture holding the opaque depth BEFORE the scene renders (renders the prepass).
        PrepassDepth,
        /// The resolved scene colour at half resolution. Valid at postResolve.
        SceneColorHalf,
        /// Copy of the opaque scene colour (linear HDR) before the transparents; from postOpaque on.
        SceneColorGrab,
        /// A render target onto the scene colour, for a pass that draws into the scene.
        SceneTarget,
        /// The camera's motion-vector map (Camera::motionVectorMap, asked for each frame: it is
        /// recreated with the scene). Requiring it renders the map. Valid from the resolve stage on.
        MotionVectors,
    };

    /// Where in the compose chain an effect's chunk is called: Scene after the scene sample, Hdr
    /// before tone mapping, Ldr before gamma, Output after gamma.
    enum class ComposeSlot
    {
        None,
        Scene,
        Hdr,
        Ldr,
        Output,
    };

    /// An effect's declarations; fixed for its life.
    struct CameraFrameEffectOptions
    {
        ComposeSlot slot = ComposeSlot::None;
        /// The compose chunk; read only while the slot is not None.
        std::string slang;
        /// Debug views the chunk provides, each a `float3 debug<Name>()`.
        std::vector<std::string> debugViews;
        /// The function called at the slot; empty for `apply<Id>`.
        std::string entryPoint;
        std::vector<FrameResource> requiredResources;
    };

    /// A uniform's float4 rows (1, or 4 for a matrix) and the lanes the shader reads.
    struct ComposeEffectUniform
    {
        std::string name;
        int components = 1;
        std::array<float, 16> value{};
    };

    /// What the frame hands an effect to create its passes from.
    struct CameraFrameEffectResources
    {
        std::shared_ptr<GraphicsDevice> device;
        CameraComponent* camera = nullptr;

        /// Depth / PrepassDepth. Single-sampled it is the scene target's depth attachment, which is why
        /// sceneTarget is colour-only then.
        Texture* depth = nullptr;

        Texture* sceneColorHalf = nullptr;

        /// The scene target's colour, for sizing a resolving pass; the texture to read each frame comes
        /// through resolveScene.
        Texture* sceneColor = nullptr;

        /// Reallocated when the scene resizes: keep the function, not its answer.
        std::function<Texture*()> sceneColorGrab;

        /// Colour-only when single-sampled, the multisampled scene target under MSAA. A pass loads what
        /// is there and its result stays in the scene.
        std::shared_ptr<RenderTarget> sceneTarget;
    };

    /// The passes an effect adds, one list per stage.
    struct CameraFrameEffectPasses
    {
        std::vector<std::shared_ptr<RenderPass>> preScene;
        std::vector<std::shared_ptr<RenderPass>> postOpaque;
        std::vector<std::shared_ptr<RenderPass>> postScene;
        std::vector<std::shared_ptr<RenderPass>> resolve;
        std::vector<std::shared_ptr<RenderPass>> postResolve;
    };

    /// The scene colour handed through the resolving effects in turn; each replaces it with what it
    /// renders to this frame.
    struct CameraFrameEffectScene
    {
        Texture* texture = nullptr;
        /// This frame's size (the texture may still have last frame's); set too by a resolving effect
        /// that changes the resolution.
        int width = 0;
        int height = 0;
        /// The size the frame composes into, which TAA upscaling resolves to.
        int outputWidth = 0;
        int outputHeight = 0;
    };

    /// Per-frame values an effect's frameUpdate() gets.
    struct CameraFrameEffectContext
    {
        /// The resolved scene colour this frame (alternates under TAA).
        Texture* sceneTexture = nullptr;
        int sceneWidth = 0;
        int sceneHeight = 0;
        /// The scene render target's size; differs from sceneWidth only when a resolve rescales.
        int renderWidth = 0;
        int renderHeight = 0;
        /// The exposure the composition shows the scene with (1 under tone mapping NONE).
        float displayExposure = 1.0f;
        /// World time advanced since the frame last rendered, in seconds; 0 while paused, on the first
        /// frame, and on a frame rendered again without an update.
        float dt = 0.0f;
    };

    class CameraFrameEffect
    {
    public:
        /// `id` is unique on its camera.
        explicit CameraFrameEffect(std::string id, std::vector<FrameResource> requiredResources = {});
        CameraFrameEffect(std::string id, CameraFrameEffectOptions options);
        virtual ~CameraFrameEffect() = default;

        CameraFrameEffect(const CameraFrameEffect&) = delete;
        CameraFrameEffect& operator=(const CameraFrameEffect&) = delete;

        [[nodiscard]] const std::string& id() const { return _id; }

        /// A new effect with this one's settings, for a cloned camera; null (the default) when the
        /// effect is not copied with its camera.
        [[nodiscard]] virtual std::shared_ptr<CameraFrameEffect> cloneSettings() const { return nullptr; }

        /// A disabled effect's passes are destroyed at the next rebuild.
        [[nodiscard]] bool enabled() const { return _enabled; }
        void setEnabled(bool value) { _enabled = value; }

        /// The enabled flag; a subclass may also say no for parameters that do nothing.
        [[nodiscard]] virtual bool active() const { return _enabled; }

        /// While active, the camera does not draw the scene's sky, which the effect replaces.
        [[nodiscard]] virtual bool rendersSky() const { return false; }

        [[nodiscard]] virtual std::vector<FrameResource> requiredResources() const { return _requiredResources; }

        [[nodiscard]] virtual bool ownsPasses() const { return false; }

        /// Creates the passes and adds each to its stage, when the frame (re)builds.
        virtual void createPasses(const CameraFrameEffectResources& /*resources*/, CameraFrameEffectPasses& /*passes*/) {}

        /// Releases what createPasses made; before a rebuild and when the frame goes away.
        virtual void destroyPasses() {}

        /// What else the passes are built from: a change rebuilds them. Per-frame settings do not go here.
        [[nodiscard]] virtual std::string buildKey() const { return {}; }

        /// Every frame, before the passes render: hand the settings to the passes.
        virtual void update() {}

        /// For an effect with resolve-stage passes, every frame after update(): hand the passes
        /// `scene.texture` and replace it with what they render to.
        virtual void resolveScene(CameraFrameEffectScene& /*scene*/) {}

        /// Scale on the camera's exposure this frame (the camera uses the product over its effects).
        [[nodiscard]] virtual float cameraExposureScale() const { return 1.0f; }

        /// Called on removal from the camera, to undo what the effect set on it; not on camera destroy.
        virtual void detached() {}

        [[nodiscard]] CameraComponent* camera() const { return _camera; }

        /// The sub-pixel projection jitter (0-1) the effect needs; the camera takes the largest asked.
        [[nodiscard]] virtual float cameraJitter() const { return 0.0f; }

        /// Every frame after update() and the resolve.
        virtual void frameUpdate(const CameraFrameEffectContext& /*context*/) {}

        [[nodiscard]] ComposeSlot slot() const { return _slot; }
        [[nodiscard]] const std::string& slang() const { return _slang; }
        [[nodiscard]] const std::vector<std::string>& debugViews() const { return _debugViews; }
        /// The function the composition calls: `apply<Id>` unless given.
        [[nodiscard]] std::string entryPoint() const;
        /// Defined on the compose shader while active: `colorEnhance` gives `COLOR_ENHANCE`.
        [[nodiscard]] std::string defineName() const;

        /// An empty value removes the define. A change compiles another compose shader.
        void setDefine(const std::string& name, const std::string& value = "1");
        [[nodiscard]] const std::vector<std::pair<std::string, std::string>>& defines() const { return _defines; }

        /// A new name or type compiles another compose shader; a new value does not.
        void setUniform(const std::string& name, float value);
        void setUniform(const std::string& name, const Vector2& value);
        void setUniform(const std::string& name, const Vector3& value);
        void setUniform(const std::string& name, const Vector4& value);
        void setUniform(const std::string& name, const Color& value);   // float4, rgba
        void setUniform(const std::string& name, const Matrix4& value); // float4x4, as the engine's matrices
        [[nodiscard]] const std::vector<ComposeEffectUniform>& uniforms() const { return _uniforms; }

        /// A Texture2D the chunk reads by `name` through `quadSampler`; null unbinds it. Borrowed: keep
        /// it alive and set it again when replaced. Effects share four texture inputs.
        void setTextureUniform(const std::string& name, Texture* texture);
        [[nodiscard]] const std::vector<std::pair<std::string, Texture*>>& textureUniforms() const
        {
            return _textureUniforms;
        }

        /// Process-wide: a new instance with a removed one's id still rebuilds the passes.
        [[nodiscard]] uint64_t serial() const { return _serial; }

    private:
        friend class CameraComponent;
        ComposeEffectUniform& uniformSlot(const std::string& name, int components);

        CameraComponent* _camera = nullptr;

        std::string _id;
        std::vector<FrameResource> _requiredResources;
        ComposeSlot _slot = ComposeSlot::None;
        std::string _slang;
        std::vector<std::string> _debugViews;
        std::string _entryPoint;
        std::vector<std::pair<std::string, std::string>> _defines;
        std::vector<ComposeEffectUniform> _uniforms;
        std::vector<std::pair<std::string, Texture*>> _textureUniforms;
        bool _enabled = true;
        uint64_t _serial = 0;
    };
}
