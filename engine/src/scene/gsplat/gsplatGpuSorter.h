// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.11.2026
//
// The gaussian splat depth sort on the GPU (program `gsplat-sort`): per camera and frame, an
// order buffer and an indirect draw slot whose instance count is the splats in view. Run by
// Renderer::dispatchGSplatSorts before any pass draws; a draw with no result for its camera
// (viewFor) falls back to the CPU sorter's order.
//
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>

#include "core/math/matrix4.h"
#include "core/math/vector3.h"

namespace visutwin::canvas
{
    class BoundingBox;
    class Camera;
    class Compute;
    class GraphicsDevice;
    class Shader;
    class VertexBuffer;

    class GSplatGpuSorter
    {
    public:
        /// Depth bins of the counting sort, in blocks of kBlockBins.
        static constexpr uint32_t kBins = 65536u;
        static constexpr uint32_t kBlockBins = 256u;
        /// A camera's buffers are dropped once it has not sorted for this many frames.
        static constexpr int kIdleFrames = 120;
        /// A centre further outside the frustum than this, in NDC, is culled; footprints are
        /// capped at two NDC units, so nothing drawn is lost.
        static constexpr float kCullNdc = 3.0f;

        /// The uniform block of the kernels (GSplatSortParams in the program).
        struct Params
        {
            float clipFromLocal[16];
            float direction[4];
            float range[4];
            uint32_t dispatch[4];
            uint32_t counts[4];
            uint32_t draw[4];
        };

        /// One camera's result.
        struct View
        {
            std::shared_ptr<VertexBuffer> order;
        /// The slot of the device's indirect draw buffer; good for the frame it was sorted in.
            int slot = -1;
            int renderVersion = -1;
        };

        GSplatGpuSorter(GraphicsDevice* device, uint32_t splatCount);
        ~GSplatGpuSorter();

        /// False on a device without compute or indirect draws, or once the kernels failed.
        [[nodiscard]] bool available();

        /// Sorts `splats` (GSplatResource::splatBuffer) for `camera` in the frame being built.
        /// `clipFromLocal`, `localDirection` and `bounds` are in the splats' space; `drawMeta`
        /// is MeshInstance::getIndirectMetaData. Returns the view, or null when nothing sorted.
        const View* sort(const Camera* camera, const std::shared_ptr<VertexBuffer>& splats,
            const Matrix4& clipFromLocal, const Vector3& localDirection, const BoundingBox& bounds,
            const std::array<int32_t, 4>& drawMeta);

        /// The result sorted for `camera` in frame `renderVersion`, or null.
        [[nodiscard]] const View* viewFor(const Camera* camera, int renderVersion) const;

        /// The nearest and farthest distance of `bounds` along `direction`.
        static std::array<float, 2> distanceRange(const BoundingBox& bounds, const Vector3& direction);

        /// The block for a sort: everything but the per-kernel dispatch.
        static Params makeParams(const Matrix4& clipFromLocal, const Vector3& localDirection,
            const std::array<float, 2>& range, uint32_t splatCount, int slot, const std::array<int32_t, 4>& drawMeta);

    private:
        struct State;

        bool ensureShaders();
        State* stateFor(const Camera* camera);

        GraphicsDevice* _device = nullptr;
        uint32_t _splatCount = 0;
        bool _unavailable = false;
        std::array<std::shared_ptr<Shader>, 6> _shaders{};
        std::unordered_map<const Camera*, std::unique_ptr<State>> _states;
    };
}
