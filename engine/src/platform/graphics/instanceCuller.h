// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.04.2026
//
// Backend-agnostic interface for GPU frustum (and occlusion) culling of instanced draws into a
// compacted instance buffer and indirect draw arguments. One implementation: ComputeInstanceCuller.
//
#pragma once

#include <cstdint>
#include <memory>

namespace visutwin::canvas
{
    class VertexBuffer;
    struct HiZMapHandle;

    /// Must match CullParams in the vtinstancecull Slang module.
    struct alignas(16) InstanceCullParams
    {
        float frustumPlanes[6][4];  ///< 6 planes: (nx, ny, nz, d). dot(n,p)+d >= 0 = inside.
        float boundingSphereRadius; ///< Bounding sphere radius shared by all instances.
        uint32_t instanceCount;     ///< Total input instances.
        uint32_t indexCount;        ///< Mesh Primitive.count -> indirect args.
        uint32_t indexStart;        ///< Mesh Primitive.base -> indirect args.
        int32_t  baseVertex;        ///< Mesh Primitive.baseVertex -> indirect args.
        uint32_t baseInstance;      ///< Always 0.
        /// Written by the culler (Compute::dispatchRowThreads); the kernel builds its vtdispatch
        /// uint4 from it and instanceCount.
        uint32_t dispatchRowThreads;
        float    _pad;
        /// Instances' space -> the clip space of the pyramid's depth, column-major.
        float occlusionMatrix[16];
        /// x: 1 to test occlusion, y: the sphere radius in the instances' space (the one above is
        /// world units, for the planes).
        float occlusion[4];
    };
    static_assert(sizeof(InstanceCullParams) == 208,
        "InstanceCullParams must be 208 bytes to match backend kernel layout");

    /**
     * @brief Backend-agnostic handle for per-frame GPU instance culling.
     * @ingroup group_platform_graphics
     *
     * Owned by one MeshInstance; its output buffers are overwritten by each cull(). Main thread only.
     */
    class InstanceCuller
    {
    public:
        virtual ~InstanceCuller() = default;

        /// Grows the compacted buffer to `maxInstances` when needed; call before the first
        /// compactedNativeBuffer().
        virtual void reserve(uint32_t maxInstances) = 0;

        /// Culls `input` (80-byte InstanceData) into the compacted and indirect buffers. With a
        /// pyramid and `params.occlusion[0]` set, also drops instances something nearer covers.
        virtual void cull(const std::shared_ptr<VertexBuffer>& input, const InstanceCullParams& params,
            const std::shared_ptr<HiZMapHandle>& hiZ = nullptr) = 0;

        /// The native compacted instance buffer, stable unless reserve() grows it.
        [[nodiscard]] virtual void* compactedNativeBuffer() const = 0;

        /// The native indirect draw arguments buffer (20 bytes).
        [[nodiscard]] virtual void* indirectArgsNativeBuffer() const = 0;

        [[nodiscard]] virtual uint32_t maxInstances() const = 0;

        /// The last visible count, read back on the CPU (0 before allocation). Diagnostics only.
        [[nodiscard]] virtual uint32_t visibleCountReadback() const = 0;

        /// Normalized planes (inside: dot(n, p) + d >= 0) of a column-major view-projection.
        static void extractFrustumPlanes(const float* vpColMajor, float outPlanes[6][4]);
    };

} // namespace visutwin::canvas
