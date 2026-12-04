// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 13.04.2026
//
// Backend-agnostic interface for GPU frustum (and occlusion) culling of instanced draws into a
// compacted instance buffer and indirect draw arguments. One implementation: ComputeInstanceCuller.
//
#pragma once

#include <cstddef>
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

    /// Must match MultiCullParams in the vtinstancecullmulti Slang module.
    struct alignas(16) MultiCullParams
    {
        float frustumPlanes[6][4];  ///< In the instances' space, keeping world distances.
        /// Instances, members, and the Compute's dispatchRowThreads (written by the culler).
        uint32_t counts[4];
        /// Instances' space -> the clip space of the pyramid's depth, column-major.
        float occlusionMatrix[16];
        /// x: 1 to test occlusion, y: the factor taking a member radius to the planes' units.
        float occlusion[4];
    };
    static_assert(sizeof(MultiCullParams) == 192 && offsetof(MultiCullParams, occlusionMatrix) == 112,
        "MultiCullParams must match the vtinstancecullmulti layout");

    /// A multi-mesh cull's per-member table (vtinstancecullmulti CullMember), 32 bytes.
    struct alignas(16) InstanceCullMember
    {
        uint32_t indexCount = 0;
        uint32_t firstIndex = 0;
        int32_t baseVertex = 0;
        uint32_t firstInstance = 0;   ///< In the instance buffer and the compacted output alike.
        float radius = 0.0f;          ///< About each instance's origin, in the instances' space.
        float pad[3] = {};
    };
    static_assert(sizeof(InstanceCullMember) == 32, "InstanceCullMember must be 32 bytes");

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
        /// pyramid and `params.occlusion[0]` set, also drops instances something nearer covers;
        /// with `recordRejected` it marks those for cullLate().
        virtual void cull(const std::shared_ptr<VertexBuffer>& input, const InstanceCullParams& params,
            const std::shared_ptr<HiZMapHandle>& hiZ = nullptr, bool recordRejected = false) = 0;

        /// Culls several meshes' instances (MultiMesh): instance i belongs to member drawIds[i], and
        /// member m's visible instances land at its firstInstance, counted in command m of the
        /// arguments, which hold one 20-byte command per member.
        virtual void cullMulti(const std::shared_ptr<VertexBuffer>& input,
            const std::shared_ptr<VertexBuffer>& drawIds, const std::shared_ptr<VertexBuffer>& members,
            const MultiCullParams& params, const std::shared_ptr<HiZMapHandle>& hiZ = nullptr,
            bool recordRejected = false) = 0;

        /// The second phase of a two-phase cull: of the instances the last cull() with
        /// `recordRejected` dropped for occlusion alone, those `hiZ` does not hide, into the LATE
        /// compacted and indirect buffers. `params` as for that cull, with this pyramid's matrix.
        virtual void cullLate(const std::shared_ptr<VertexBuffer>& input, const InstanceCullParams& params,
            const std::shared_ptr<HiZMapHandle>& hiZ) = 0;
        /// cullLate() after a cullMulti() with `recordRejected`.
        virtual void cullMultiLate(const std::shared_ptr<VertexBuffer>& input,
            const std::shared_ptr<VertexBuffer>& drawIds, const std::shared_ptr<VertexBuffer>& members,
            const MultiCullParams& params, const std::shared_ptr<HiZMapHandle>& hiZ) = 0;

        /// The native compacted instance buffer, stable unless reserve() grows it.
        [[nodiscard]] virtual void* compactedNativeBuffer() const = 0;

        /// The native indirect draw arguments: 20 bytes, or 20 per member after cullMulti (a
        /// larger cull may reallocate it).
        [[nodiscard]] virtual void* indirectArgsNativeBuffer() const = 0;

        /// The late phase's buffers, laid out as the first phase's; null until a cullLate().
        [[nodiscard]] virtual void* lateCompactedNativeBuffer() const = 0;
        [[nodiscard]] virtual void* lateIndirectArgsNativeBuffer() const = 0;

        [[nodiscard]] virtual uint32_t maxInstances() const = 0;

        /// The last visible count of command `command`, read back on the CPU (0 before allocation),
        /// of the late phase with `late`. Diagnostics only.
        [[nodiscard]] virtual uint32_t visibleCountReadback(uint32_t command = 0, bool late = false) const = 0;

        /// Normalized planes (inside: dot(n, p) + d >= 0) of a column-major view-projection.
        static void extractFrustumPlanes(const float* vpColMajor, float outPlanes[6][4]);
    };

} // namespace visutwin::canvas
