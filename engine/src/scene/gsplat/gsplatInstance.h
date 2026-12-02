// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.07.2026
//
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <core/math/matrix4.h>
#include <core/math/vector3.h>

#include "gsplatGpuSorter.h"
#include "gsplatSorter.h"

namespace visutwin::canvas
{
    class GSplatResource;
    class VertexBuffer;

    /** Mirrors GSplatParams of the gsplat-render program, at vertex buffer slot 11. */
    struct GpuGSplatParams
    {
        Matrix4 modelView;
        Matrix4 projection;
        float viewport[4];      // width, height, 1/width, 1/height
        uint32_t splatCount;
        uint32_t shBands;       // 0 = SH0 only; 1-4 evaluate view-dependent color
        // 1 for an orthographic camera: SH is evaluated along the camera forward.
        uint32_t cameraOrtho;
        uint32_t pad;
        // Output stage: a splat's colour is GAMMA space. Filled by the renderer per draw.
        float fogColor[4];      // linear rgb, unused
        float fogParams[4];     // start, end, density, type (FogType; 0 = none)
        float output[4];        // exposure, tone mapping mode, linear HDR target (0/1), unused;
                                // a shadow draw's: alpha clip, VSM mode, far clip, unused
    };
    static_assert(sizeof(GpuGSplatParams) == 208);

    /**
     * Per-mesh-instance splat state: the background depth sorter and the order buffers it
     * fills (farthest first). The renderer calls update() each frame before drawing.
     */
    class GSplatInstance
    {
    public:
        explicit GSplatInstance(const std::shared_ptr<GSplatResource>& resource);
        ~GSplatInstance();

        /// Sorts and culls on the GPU per camera and frame (GSplatGpuSorter) instead of on the
        /// sorting thread. Off by default; ignored on a device without compute.
        bool gpuSort() const { return _gpuSort; }
        void setGpuSort(bool value);

        /// The GPU sorter while gpuSort is on and the device can run it, otherwise null.
        GSplatGpuSorter* gpuSorter();

        /// How many splat instances have gpuSort on, so a frame with none skips the sweep.
        static int gpuSortInstanceCount();

        GSplatResource* resource() const { return _resource.get(); }

        /**
         * Kicks / polls the sorter with this frame's camera and builds the GPU params. `model` is
         * the splat node's world transform (the sort runs in model space). `sortOnThread` false
         * leaves the sorting thread alone: the draw has a GPU order.
         */
        void update(const Vector3& cameraPosition, const Vector3& cameraForward,
                    const Matrix4& model, const Matrix4& view, const Matrix4& projection,
                    float viewportWidth, float viewportHeight, bool sortOnThread = true);

        /**
         * The model-space direction whose dot with a local centre orders splats by world depth
         * along cameraForward (exact for any affine model matrix). Static, for tests.
         */
        static Vector3 sortDirection(const Matrix4& model, const Vector3& cameraForward);

        /**
         * The parameter block of a SHADOW draw. `vsmMode` 0 writes depth only, 1 EVSM moments
         * of the depth, 2 of the light distance over `farClip` (a perspective pass).
         */
        GpuGSplatParams shadowParams(const Matrix4& model, const Matrix4& view, const Matrix4& projection,
            float viewportWidth, float viewportHeight, bool orthographic, int vsmMode, float farClip) const;

        /// A shadow fragment whose gaussian alpha is below this is not a caster (default 0.3).
        float alphaClip() const { return _alphaClip; }
        void setAlphaClip(const float value) { _alphaClip = value; }

        const std::shared_ptr<VertexBuffer>& orderBuffer() const { return _orderBuffers[_activeOrderBuffer]; }
        uint32_t visibleCount() const { return _visibleCount; }
        const GpuGSplatParams& gpuParams() const { return _gpuParams; }

    private:
        std::shared_ptr<GSplatResource> _resource;
        std::unique_ptr<GSplatSorter> _sorter;
        std::unique_ptr<GSplatGpuSorter> _gpuSorter;
        bool _gpuSort = false;

        // One order buffer per frame in flight: Metal writes shared storage in place, so fewer
        // copies tear the draw (frames-in-flight rule, AGENTS.md).
        std::vector<std::shared_ptr<VertexBuffer>> _orderBuffers;
        size_t _activeOrderBuffer = 0;
        uint32_t _visibleCount = 0;

        // Render version of the frame that last adopted a sort: one adoption a frame, or several
        // cameras walk the cycle several times.
        int _lastUploadVersion = -1;

        std::vector<uint32_t> _fetchScratch;
        GpuGSplatParams _gpuParams{};
        float _alphaClip = 0.3f;
    };
}
