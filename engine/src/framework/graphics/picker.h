// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 21.03.2026
//
// Picker: prepare() renders the chosen layers into an offscreen buffer with
// each mesh instance's id as its colour (and the depth beside it), and the queries read
// that buffer — so a selection is what is VISIBLE at those pixels, occlusion and alpha
// test included, and getWorldPoint is a point on the rendered surface.
//
// The id pass draws a private clone of each mesh instance (sharing its mesh, node, skin
// and morph targets) with a clone of its material set to the pick variant
// (Material::setPick, VT_FEATURE_PICK): after the material's own alpha test and dither,
// the fragment writes the id packed into rgb. The buffers are read back with
// Texture::read once per prepare().
//
// prepareAsync() draws the same pass and reads nothing back; getSelectionAsync and
// getWorldPointAsync then read only the pixels asked for, without blocking, and answer a
// few frames later.
//
// A device that cannot render or read the buffer back (no backend: a test stub) falls
// back to the bounds of the mesh instances: a selection by projected bounding box,
// nearest first, and getWorldPoint on the bounding sphere. DEVIATION, that fallback only.
// Instanced draws (MeshInstance::setInstancing) are not cloned, so they are not picked.
//
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "core/shape/boundingSphere.h"
#include "framework/destroyWatch.h"

namespace visutwin::canvas
{
    class CameraComponent;
    class Engine;
    class Layer;
    class Material;
    class MeshInstance;
    class RenderTarget;
    class Scene;
    class Texture;

    class Picker
    {
    public:
        Picker(Engine* app, int width, int height, bool depth = false);
        ~Picker();

        Picker(const Picker&) = delete;
        Picker& operator=(const Picker&) = delete;

        /// A change of size drops the last prepare()'s results: nothing is picked until the next one.
        void resize(int width, int height);

        void prepare(CameraComponent* camera, Scene* scene, const std::vector<int>& layers = {});

        std::vector<MeshInstance*> getSelection(int x, int y, int width = 1, int height = 1) const;
        MeshInstance* getSelectionSingle(int x, int y) const;
        std::optional<Vector3> getWorldPoint(int x, int y) const;

        /**
         * prepare() without the blocking read-back of the whole buffer, for the Async queries.
         * The synchronous queries answer from bounds after it (usesIdBuffer() is false).
         */
        void prepareAsync(CameraComponent* camera, Scene* scene, const std::vector<int>& layers = {});

        using SelectionCallback = std::function<void(const std::vector<MeshInstance*>&)>;
        using WorldPointCallback = std::function<void(const std::optional<Vector3>&)>;

        /**
         * The queries above without blocking: only the rectangle is read back, and `callback`
         * runs on this thread at a later frame start, with what the LAST prepare before this
         * call drew. It names the mesh instances of that prepare: one destroyed since is a
         * dangling pointer. A query whose buffer is redrawn before its frame ends answers
         * nothing; a destroyed picker's queries are never answered. Where the device cannot
         * read back without blocking, `callback` runs before the call returns, with the
         * synchronous answer.
         */
        void getSelectionAsync(int x, int y, int width, int height, SelectionCallback callback);
        void getWorldPointAsync(int x, int y, WorldPointCallback callback);

        int width() const { return _width; }
        int height() const { return _height; }

        /// False when the last prepare() fell back to bounds.
        bool usesIdBuffer() const { return _idBufferValid; }

        /// The last id buffer and its depth, for display; null before the first prepare().
        Texture* colorBuffer() const { return _colorBuffer.get(); }
        Texture* depthBuffer() const { return _depthBuffer.get(); }

    private:
        struct Candidate
        {
            MeshInstance* meshInstance = nullptr;
            float minX = 0.0f;
            float minY = 0.0f;
            float maxX = 0.0f;
            float maxY = 0.0f;
            float distanceSq = 0.0f;
            BoundingSphere bounds;
        };

        /// The id pass's stand-in for one instance, kept while the source's mesh, node and material
        /// state stay the same.
        struct PickDraw
        {
            const void* mesh = nullptr;
            const void* node = nullptr;
            const Material* sourceMaterial = nullptr;
            uint64_t sourceVersion = 0;
            uint32_t id = 0;
            std::shared_ptr<Material> material;
            std::unique_ptr<MeshInstance> clone;
            bool used = false;
        };

        struct Rect
        {
            int x = 0;
            int y = 0;
            int width = 1;
            int height = 1;
        };

        /// One asynchronous query, shared with its read-back callback.
        struct AsyncQuery
        {
            uint64_t framesEnded = 0;   // the device's count when queued: staged when it advances
            bool stale = false;         // the buffer was redrawn before it was staged
            bool cancelled = false;     // the picker is gone
        };

        void beginPrepare(CameraComponent* camera, Scene* scene, const std::vector<int>& layers);
        void collectCandidates();
        bool drawIdPass();
        bool readIdBuffer();
        std::shared_ptr<AsyncQuery> trackQuery();
        void ensureTargets();
        PickDraw& pickDrawFor(MeshInstance* source, uint32_t id);

        bool projectPoint(const Matrix4& viewMatrix, const Matrix4& projMatrix, const Vector3& worldPos,
            float& outX, float& outY) const;
        bool buildRay(int x, int y, Vector3& outOrigin, Vector3& outDirection) const;
        Rect sanitizeRect(int x, int y, int width, int height) const;
        bool isLayerAllowed(const std::vector<int>& objectLayers) const;

        std::vector<MeshInstance*> boundsSelection(const Rect& rect) const;
        std::optional<Vector3> boundsWorldPoint(int x, int y) const;

        Engine* _app = nullptr;
        void dropCamera();
        void forgetCamera();

        CameraComponent* _camera = nullptr;
        // Forgets the camera (and its cached view of the pick layer) when its entity is destroyed.
        DestroyWatch _cameraWatch;
        Scene* _scene = nullptr;
        bool _depth = false;
        int _width = 1;
        int _height = 1;
        std::vector<int> _layers;
        std::vector<Candidate> _candidates;
        std::unordered_map<const MeshInstance*, size_t> _candidateIndex;

        // The id pass.
        std::shared_ptr<Texture> _colorBuffer;
        std::shared_ptr<Texture> _depthBuffer;
        std::shared_ptr<RenderTarget> _renderTarget;
        std::unique_ptr<Layer> _pickLayer;
        std::unordered_map<MeshInstance*, PickDraw> _pickDraws;
        // index = id - 1. Replaced, not rewritten, by each id pass: a query in flight keeps its own.
        std::shared_ptr<const std::vector<MeshInstance*>> _idToMeshInstance;
        std::vector<uint8_t> _idPixels;                 // RGBA8, row 0 at the top
        std::vector<float> _depthPixels;                // [0, 1] window depth
        Matrix4 _inverseViewProjection = Matrix4::identity();
        bool _idBufferValid = false;    // the pixels above are the last id pass
        bool _idPassDrawn = false;      // the textures hold an id pass of the current camera and size
        std::vector<std::weak_ptr<AsyncQuery>> _queries;
    };
}
