// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "renderTarget.h"
#include "core/math/color.h"

namespace visutwin::canvas
{
    struct RenderPassOptions
    {
        float scaleX = 1.0f;

        float scaleY = 1.0f;

        std::shared_ptr<Texture> resizeSource;
    };

    /// How colour attachments are handled at the start and end of a render pass.
    class ColorAttachmentOps {
    public:
        Color clearValue{0.0f, 0.0f, 0.0f, 1.0f};        // Color to clear to (sRGB space)
        Color clearValueLinear{0.0f, 0.0f, 0.0f, 1.0f};  // Color to clear to (linear space)
        bool clear = false;                               // Clear before rendering
        bool store = false;                               // Store after render pass
        bool resolve = true;                              // Resolve multi-sampled surface
        bool genMipmaps = false;                          // Generate mipmaps after rendering

        ColorAttachmentOps() = default;
    };

    /// How depth and stencil attachments are handled at the start and end of a render pass.
    class DepthStencilAttachmentOps {
    public:
        float clearDepthValue = 1.0f;    // Depth value to clear to
        int clearStencilValue = 0;       // Stencil value to clear to
        bool clearDepth = false;         // Clear depth before rendering
        bool clearStencil = false;       // Clear stencil before rendering
        bool storeDepth = false;         // Store depth after render pass
        bool resolveDepth = false;       // Resolve multi-sampled depth
        bool storeStencil = false;       // Store stencil after render pass

        DepthStencilAttachmentOps() = default;
    };

    class GraphicsDevice;

    /// A node of the frame graph, rendering to a render target.
    class RenderPass
    {
    public:
        RenderPass(const std::shared_ptr<GraphicsDevice>& device) : _device(device) {};
        // Held through base pointers, so the destructor must dispatch.
        virtual ~RenderPass() = default;

        virtual void init(const std::shared_ptr<RenderTarget>& renderTarget = nullptr,
            const std::shared_ptr<RenderPassOptions>& options = nullptr);

        virtual void frameUpdate();

        virtual void before() {}
        virtual void after() {}
        virtual void execute() {}

        /// Work the pass's OWNER runs around it: onBefore right after before(), onAfter right after
        /// after() (a readAsync queued there copies what the pass rendered). Both run while
        /// execute() is disabled, neither while the pass is; the graph never merges across them,
        /// so they run outside any device pass.
        using Callback = std::function<void(RenderPass&)>;
        void setOnBefore(Callback callback) { _onBefore = std::move(callback); }
        void setOnAfter(Callback callback) { _onAfter = std::move(callback); }
        bool hasOnBefore() const { return static_cast<bool>(_onBefore); }
        bool hasOnAfter() const { return static_cast<bool>(_onAfter); }

        /// CREATES every shader the pass will draw with, before any pass executes, so Metal
        /// compiles a frame's new shaders side by side. Called every frame: must cost nothing once
        /// the shaders exist, and tolerate running before the pass's inputs do.
        virtual void prepareShaders() {}
        /// For this pass and its enabled before and after passes.
        void prepareShadersWithChildren();

        /// Engine::precompile: builds the pipelines the pass would draw with, through
        /// runPrecompileDraws. Must change nothing the next frame depends on (no events, no
        /// one-shot state consumed). Not overriding it builds them at first render.
        virtual void precompile() {}

        void render();

    protected:
        /// prepareShaders(), then `draws` inside a precompile pass of this pass's target.
        void runPrecompileDraws(const std::function<void()>& draws);

    public:

        /// What the pass set, or its class name: the name for the profiler and the HUD.
        const std::string& name() const;

        float scaleX() const { return _options ? _options->scaleX : 1.0f; }

        float scaleY() const { return _options ? _options->scaleY : 1.0f; }

        const std::vector<std::shared_ptr<RenderPass>>& beforePasses() const { return _beforePasses; }

        const std::vector<std::shared_ptr<RenderPass>>& afterPasses() const { return _afterPasses; }
        void addBeforePass(const std::shared_ptr<RenderPass>& renderPass);
        void addAfterPass(const std::shared_ptr<RenderPass>& renderPass);
        void clearBeforePasses();
        void clearAfterPasses();

        void setClearColor(const Color* color = nullptr);
        /// Clears colour attachment `attachment` alone (ignored if the target lacks it).
        void setClearColor(const Color& color, int attachment);
        void setClearDepth(const float* depthValue = nullptr);
        void setClearStencil(const int* stencilValue = nullptr);

        bool enabled() const { return _enabled; }
        void setEnabled(bool value);

        /// Whether execute() runs with its device pass; before(), after(), the callbacks and the
        /// child passes run regardless. Set before the frame is built: the graph merges no pass
        /// that does not execute.
        bool executeEnabled() const { return _executeEnabled; }
        void setExecuteEnabled(const bool value) { _executeEnabled = value; }

        std::shared_ptr<RenderTarget> renderTarget() const { return _renderTarget; };

        /// True once init() gave the pass a target (a null renderTarget() then is the back
        /// buffer). A pass without one starts no device pass.
        bool hasRenderTarget() const { return _renderTargetInitialized; }

        const std::vector<std::shared_ptr<ColorAttachmentOps>>& colorArrayOps() const { return _colorArrayOps; }

        std::shared_ptr<DepthStencilAttachmentOps> depthStencilOps() const { return _depthStencilOps; }

        void setSkipStart(const bool value) { _skipStart = value; }
        void setSkipEnd(const bool value) { _skipEnd = value; }
        bool skipStart() const { return _skipStart; }
        bool skipEnd() const { return _skipEnd; }

        /// FrameGraph::compile's edits to this pass's attachment flags last one frame: each is
        /// recorded and undone at the next compile, restoring only a flag still holding the
        /// graph's value.
        void setAttachmentFlagByGraph(const std::shared_ptr<void>& owner, bool& flag, bool value);
        void undoGraphAttachmentEdits();

        bool requiresCubemaps() const { return _requiresCubemaps; }
        void setRequiresCubemaps(bool value) { _requiresCubemaps = value; }

        /// The pass samples its depth attachment without writing it, so Vulkan binds it read-only.
        /// Cannot be inferred: preserving depth (storeDepth) looks the same as writing it.
        bool depthReadOnly() const { return _depthReadOnly; }
        void setDepthReadOnly(const bool value) { _depthReadOnly = value; }

        virtual void onEnable() {}
        virtual void onDisable() {}

        void setOptions(const std::shared_ptr<RenderPassOptions>& value);

        void allocateAttachments();

        virtual void postInit() {}

        std::shared_ptr<ColorAttachmentOps> colorOps() const;

    protected:
        std::shared_ptr<GraphicsDevice> device() const { return _device; }

        bool _requiresCubemaps = true;
        bool _depthReadOnly = false;

        std::string _name;
        mutable std::string _resolvedName;

        /**
         * True when render() skipped execute() (disabled, or the device could not begin the
         * pass); after() still runs, so lifecycle parity checks must allow it.
         */
        bool executeSkipped() const { return _executeSkipped; }

    private:
        std::shared_ptr<GraphicsDevice> _device;

        bool _executeSkipped = false;

        std::shared_ptr<RenderPassOptions> _options;

        std::shared_ptr<RenderTarget> _renderTarget;
        bool _renderTargetInitialized = false;

        std::vector<std::shared_ptr<RenderPass>> _beforePasses;
        std::vector<std::shared_ptr<RenderPass>> _afterPasses;

        bool _enabled = true;

        bool _executeEnabled = true;

        bool _skipStart = false;
        bool _skipEnd = false;

        Callback _onBefore;
        Callback _onAfter;

        struct GraphEdit
        {
            std::shared_ptr<void> owner;   // keeps the ops object the flag lives in alive
            bool* flag = nullptr;
            bool previous = false;
            bool written = false;
        };
        std::vector<GraphEdit> _graphEdits;

        std::vector<std::shared_ptr<ColorAttachmentOps>> _colorArrayOps;
        std::shared_ptr<DepthStencilAttachmentOps> _depthStencilOps;

        int _samples = 0;
    };
}
