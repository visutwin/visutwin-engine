// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 11.09.2025
//
#pragma once

#include <cstdint>
#include <chrono>

#include <array>
#include <atomic>
#include <map>
#include <algorithm>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "atmosphereLutBinding.h"
#include "blendState.h"
#include "depthState.h"
#include "frameCounters.h"
#include "gpuProfiler.h"
#include "indexBuffer.h"
#include "renderPass.h"
#include "renderTarget.h"
#include "shaderBindings.h"
#include "shader.h"
#include "stencilParameters.h"
#include "instanceCuller.h"
#include "probeVolumeBlock.h"
#include "vertexBuffer.h"
#include "core/math/color.h"
#include "core/math/matrix4.h"
#include "core/math/vector3.h"
#include "scene/materials/materialMapLanes.h"
#include "core/eventHandler.h"
#include "scene/constants.h"
#include "scene/mesh.h"
#include "multiDrawCommand.h"
#include "temporalUpscaler.h"
#include "core/scopedTimer.h"

namespace visutwin::canvas
{
    class ShaderDiskCache;
    /// Size of the per-draw uniform slot (Metal buffer 3 / Vulkan set 0 binding 0): the largest
    /// block any shader declares there, quad blocks included. Vulkan's descriptor range and padded
    /// allocation match it, so a shader never reads past its allocation.
    inline constexpr size_t kPerDrawUniformCapacity = 1104;

    class Compute;
    class Texture;
    struct BindlessTableDesc;
    class BindlessTable;
    class Material;
    struct MaterialUniforms;
    struct RenderTargetOptions;

    /// One-time warning that the backend does not implement a device entry point.
    void logUnsupportedDeviceFeature(const char* name);

    /**
     * @brief Shader source language a backend's createShader() accepts.
     *
     * Handing a backend the wrong language is a hard error, not a fallback.
     */
    enum class ShaderLanguage
    {
        Msl,
        Glsl,
    };

    /**
     * @brief Marks a GraphicsDevice entry point a backend has not implemented.
     *
     * Turns a silently dropped feature into one warning per call site, process-wide. Silent on a
     * device that draws nothing by design (reportsUnsupportedFeatures() false).
     */
#define VT_DEVICE_FEATURE_UNSUPPORTED(name)                                        \
    do {                                                                           \
        static std::atomic_flag vtFeatureWarned = ATOMIC_FLAG_INIT;                \
        if (reportsUnsupportedFeatures() &&                                        \
            !vtFeatureWarned.test_and_set(std::memory_order_relaxed)) {            \
            ::visutwin::canvas::logUnsupportedDeviceFeature(name);                  \
        }                                                                          \
    } while (false)

    enum class GpuLightType : uint32_t
    {
        Directional = 0u,
        Point = 1u,
        Spot = 2u
    };

    /// GPU particle, mirroring the simulation kernel's struct. A life <= 0 is unborn.
    struct GpuParticle
    {
        float posAge[4];        // xyz = position, w = life (<= 0 unborn)
        float velLifetime[4];   // xyz = integrated velocity (initial + gravity/damping), w = lifetime
        float rotSeedSize[4];   // x = angle (rad), y = rotation speed, z = unused, w = hidden flag
        float motion[4];        // xyz = total velocity this step (graphs included), w = per-life random seed
    };
    static_assert(sizeof(GpuParticle) == 64);

    /// Mirrors the parameter block of programs/particle-sim.slang.
    struct GpuParticleSimParams
    {
        Matrix4 emitterTransform;   // world transform for spawn (identity in local space)
        Matrix4 worldToEmitter;     // local space: inverse node transform (world velocity graph); else identity
        float gravityDamping[4];    // xyz = gravity, w = damping (fraction/s)
        float shapeParams[4];       // xyz = box half-extents or x=radius, w = shape type
        float velocityBase[4];      // x = initial speed (radial / -Z), w = localSpace flag
        float velocitySpread[4];    // xyz = ± spread, w = loop flag
        float timeParams[4];        // dt, time, emission period (numParticles * rate), particle count
        float lifeRot[4];           // lifetime min/max, rotSpeed min/max (radians/s)
        float angleParams[4];       // startAngle min/max (radians), hash step counter, on-stop flag
        float graphParams[4];       // x velocity graphs on, y rotation speed graph on, z radial speed graph on, w rate2 - rate
        // 16 samples over normalized life: xyz local velocity, w rotation speed (rad/s); the
        // world velocity pair's w is the radial speed.
        float localVelocityLut[16][4];
        float localVelocityLut2[16][4];
        float velocityLut[16][4];
        float velocityLut2[16][4];
    };
    static_assert(sizeof(GpuParticleSimParams) == 1280);

    /// Mirrors the particle render program's parameter block (vertex slot 11).
    struct GpuParticleRenderParams
    {
        Matrix4 modelView;
        Matrix4 projection;          // GL-style clip; z remapped in-shader
        Matrix4 view;                // the camera's view (world offsets of mesh / custom-face particles)
        float animParams[4];         // tilesX, tilesY, numFrames, animSpeed
        float miscParams[4];         // intensity, particle count, hasColorMap, animIndex
        float motionParams[4];       // alignToMotion, stretch, screenSpace, viewport height / width
        float outputParams[4];       // exposure, tone mapping mode, linear HDR target, sorted draw order
        // xyz the face tangent / binormal of a WORLD or EMITTER oriented quad; faceTangent.w = 1
        // for such a quad, faceBinorm.w = 1 for mesh particles.
        float faceTangent[4];
        float faceBinorm[4];
        float wrapParams[4];         // xyz wrap bounds, w = 1 when wrapping
        float emitterPosition[4];    // xyz the emitter's world position (the wrap origin), w = localSpace
        float softParams[4];         // x softening, y camera near, z camera far, w = 1 when soft
        // The camera's fog: rgb linear colour, w its weight (0 for additive, which fades to black).
        float fogColor[4];
        float fogParams[4];          // start, end, density, type (0 none, 1 linear, 2 exp, 3 exp2)
        // Light cube for lit particles; [0].w lit, [1].w half Lambert, [2].w normal map,
        // [3].w animation count, [4].w random animation per particle.
        float lightCube[6][4];
        float colorLut[16][4];       // rgb + alpha over normalized life
        // x = size (quad half-extent), y = scale graph2, z = alpha graph2
        float scaleLut[16][4];
    };
    static_assert(sizeof(GpuParticleRenderParams) == 976);

    /// Largest splat parameter block a backend stages per draw (setGSplatState).
    inline constexpr size_t kGSplatParamsCapacity = 256;

    struct GpuLightData
    {
        GpuLightType type = GpuLightType::Directional;
        Vector3 position = Vector3(0.0f);
        Vector3 direction = Vector3(0.0f, -1.0f, 0.0f);
        Color color = Color(1.0f, 1.0f, 1.0f, 1.0f);
        float intensity = 0.0f;
        float range = 0.0f;
        float innerConeCos = 1.0f;
        float outerConeCos = 1.0f;
        bool falloffModeLinear = true;
        bool castShadows = false;

        int shadowMapIndex = -1;    // -1 = no shadow, 0 = slot 11, 1 = slot 12

        // The contact shadow mask channel holding this directional light's visibility, -1 for none.
        int contactShadowChannel = -1;

        // Projected cookie: 2D for spot, cube for omni, with separate slot pools; cookieIndex
        // indexes the pool of the light's type, -1 for none.
        Texture* cookie = nullptr;
        int cookieIndex = -1;
        float cookieIntensity = 1.0f;
        uint32_t cookieChannel = 0u;   // CookieChannel: 0=rgb, 1=r, 2=g, 3=b, 4=a
        bool cookieFalloff = true;     // spot only — keep the cone falloff alongside the cookie
        // Spot: world -> cookie UV projection. Omni: the light's world transform.
        Matrix4 cookieMatrix = Matrix4::identity();
        // Spot: 2x2 transform (columns xy, zw) about the cookie centre, after the projection.
        // The cookie offset is already folded into cookieMatrix.
        float cookieTransform[4] = {1.0f, 0.0f, 0.0f, 1.0f};

        // LightShape (0 punctual, 1 rect, 2 disk, 3 sphere) and an area light's world half axes.
        uint32_t shape = 0u;
        Vector3 areaHalfWidth = Vector3(0.0f);
        Vector3 areaHalfHeight = Vector3(0.0f);
    };

    /// Fog falloff curve, uploaded in `fogStartEndType.z`, where 0 also means off: a disabled
    /// scene uploads NONE whatever the type.
    enum class FogType : uint32_t
    {
        FOG_NONE = 0u,
        FOG_LINEAR = 1u,   ///< (end - depth) / (end - start), uses start/end
        FOG_EXP = 2u,      ///< exp(-depth * density)
        FOG_EXP2 = 3u,     ///< exp(-(depth * density)^2)
        /// A DynamicSkyEffect's haze, given to a camera by the effect (Camera::setFog);
        /// FogParams::skyHaze carries the sky. Particles and splats take no fog under it.
        FOG_DYNAMIC_SKY_HAZE = 4u
    };

    /// The sky a FOG_DYNAMIC_SKY_HAZE fog is coloured by, in sky space (world turned by
    /// `rotation`, then X flipped).
    struct SkyHazeData
    {
        float sunDir[4] = {0.0f, 1.0f, 0.0f, 0.0f};     // xyz toward the sun (sky space), w its intensity E
        float betaR[4] = {};                             // xyz Rayleigh scattering, w Mie anisotropy
        float betaM[4] = {};                             // xyz Mie scattering, w the scale of the radiance
        float night[4] = {};                             // xyz the night colour, w the night blend
        float nightParams[4] = {};                       // w the twilight glow
        float rotation[12] = {1.0f, 0.0f, 0.0f, 0.0f,    // world to sky space (before the X flip),
                              0.0f, 1.0f, 0.0f, 0.0f,    // by columns
                              0.0f, 0.0f, 1.0f, 0.0f};
        float haze[4] = {};                              // density, 1 / height, base height, unused
    };

    struct FogParams
    {
        bool enabled = false;
        /// LINEAR by default, for scenes that only enable fog and set start/end.
        FogType type = FogType::FOG_LINEAR;
        Color color = Color(0.0f, 0.0f, 0.0f, 1.0f);
        float start = 10.0f;
        float end = 100.0f;
        float density = 0.01f;
        /// The sky of a FOG_DYNAMIC_SKY_HAZE fog; unread by the other types.
        SkyHazeData skyHaze;
    };

    /// Scene-wide values and texture for an application's forward chunk overrides
    /// (`lighting.userData[i]`, `userMap`). The engine reads neither.
    struct UserShaderData
    {
        static constexpr int kVectors = 4;
        float values[kVectors * 4] = {};
        Texture* texture = nullptr;
    };

    struct ShadowParams
    {
        bool enabled = false;
        // The filter is per shader variant, one for every slot: a directional light of another
        // shadow type is left unshadowed. vsm: the map holds EVSM moments and `bias` is vsmBias.
        bool vsm = false;
        bool pcss = false;
        // Slot 0's whole ShadowType (PCF1/3/5 differ per variant too); slot 1 must match it.
        int directionalType = 0;
        int pcssSamples = 16;
        int pcssBlockerSamples = 16;

        // DEVIATION: two directional shadow slots (upstream samples every caster's map); the
        // shaders carry one block and texture per slot, and a third caster is left unshadowed.
        struct DirectionalShadow
        {
            Texture* shadowMap = nullptr;
            float bias = 0.001f;
            float normalBias = 0.0f;
            float strength = 1.0f;
            // Cascade 0's VP matrix, for passes that need one (volumetric fog).
            Matrix4 viewProjection = Matrix4::identity();
            int numCascades = 1;
            float cascadeBlend = 0.0f;
            float shadowMatrixPalette[64] = {};      // 4 cascade VP matrices (viewport-scaled)
            float shadowCascadeDistances[4] = {};    // per-cascade split distances
            // PCSS: penumbra shape, per-cascade ortho half-extent and caster depth range.
            float penumbraSize = 1.0f;
            float penumbraFalloff = 1.0f;
            float pcssCascadeRadii[4] = {1.0f, 1.0f, 1.0f, 1.0f};
            float pcssCascadeDepthRanges[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        };
        static constexpr int kMaxDirectionalShadows = 2;
        int directionalCount = 0;
        DirectionalShadow directional[kMaxDirectionalShadows];

        static constexpr int kMaxLocalShadows = 2;
        int localShadowCount = 0;
        struct LocalShadow {
            Texture* shadowMap = nullptr;
            Matrix4 viewProjection = Matrix4::identity();
            float bias = 0.0001f;
            float normalBias = 0.0f;
            float intensity = 1.0f;
            bool isOmni = false;    // true = cubemap shadow (omni), false = 2D shadow (spot)
            // A spot VSM map: EVSM moments of distance / range; `normalBias` is then the
            // variance bias, vsmBias / (range / 7).
            bool vsm = false;
            // PCSS blocker-search area in shadow-map UV (0 = off) and the shadow camera's clips.
            float pcssSearchArea = 0.0f;
            float nearClip = 0.01f;
            float farClip = 100.0f;
        } localShadows[kMaxLocalShadows];
    };


    // DEVIATION: blurred planar reflection parameters live on the device (upstream: per-material
    // script parameters), so the forward pass reads them from the lighting block.
    struct ReflectionBlurParams
    {
        float intensity = 1.0f;       // Reflection intensity (0..1). 0 = no reflection visible.
        float blurAmount = 0.0f;      // Blur radius multiplier (0..2). 0 = sharp, 1+ = blurry.
        float fadeStrength = 1.0f;    // Distance-based fade strength (0..5). Higher = quicker fade.
        float angleFade = 0.5f;       // Fresnel fade exponent (0..1). Higher = more fade when looking straight down.
        Color fadeColor = Color(0.5f, 0.5f, 0.5f, 1.0f); // Color to fade reflections into.
        float planeDistance = 0.0f;   // World Y of reflection plane (negated: d = -dot(normal, pointOnPlane)).
        float heightRange = 10.0f;    // Height normalization range for depth pass distance output.
    };

    struct DeviceVRAM
    {
        int texShadow = 0;
        int texAsset = 0;
        int texLightmap = 0;

        int tex = 0;
        int vb = 0;
        int ib = 0;
        // Uniform memory the backend owns (its rings, every frame in flight), set at frame start.
        int ub = 0;
        // Storage buffers: every VertexBuffer once bound as storage (moved from vb), plus the
        // backend's own storage buffers.
        int sb = 0;
    };

    /**
     * @brief Abstract GPU interface for resource creation, state management, and draw submission.
     * @ingroup group_platform_graphics
     */
    class GraphicsDevice : public EventHandler
    {
    public:
        virtual ~GraphicsDevice();

        void frameStart();

        /// Blocks until a frame slot and, where the backend paces to the display, a surface are
        /// free. Call it at the top of the loop, before input is polled (Engine::waitForNextFrame).
        /// Optional and idempotent.
        virtual void waitForNextFrame() {}

        void frameEnd();

        /// Captures the back buffer to a PNG at the end of the current frame
        /// (VISUTWIN_SCREENSHOT / VISUTWIN_SCREENSHOT_FRAME request one automatically).
        void requestScreenshot(const std::string& path) { _pendingScreenshotPath = path; }
        bool screenshotPending() const { return !_pendingScreenshotPath.empty(); }

        std::shared_ptr<RenderTarget> backBuffer() const { return _backBuffer; }

        virtual void draw(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer = nullptr,
            int numInstances = 1, int indirectSlot = -1, bool first = true, bool last = true) = 0;

        /// Draws `commands`, each narrowing `primitive`, with the state bound once; every command
        /// draws something. A backend issues the list as one multi-draw where it can.
        virtual void multiDraw(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer,
            std::span<const MultiDrawCommand> commands)
        {
            for (size_t i = 0; i < commands.size(); ++i) {
                draw(narrowedPrimitive(primitive, commands[i]), indexBuffer, commands[i].instanceCount, -1, true,
                    i + 1 == commands.size());
            }
        }
        /// Draws `drawCount` consecutive 20-byte indexed commands of the bound indirect buffer
        /// (setIndirectDrawBuffer) from `firstSlot` on, each narrowing `primitive`, with the state
        /// bound once: one call where the backend can. The commands are the GPU's to fill.
        virtual void multiDrawIndirect(const Primitive& primitive, const std::shared_ptr<IndexBuffer>& indexBuffer,
            int firstSlot, int drawCount)
        {
            (void)primitive; (void)indexBuffer; (void)firstSlot; (void)drawCount;
            VT_DEVICE_FEATURE_UNSUPPORTED("multiDrawIndirect");
        }
        /// The mesh's dither offset rides in the model's [0].w, which drawModel() clears again:
        /// Vulkan's 128-byte push block has no room for it on its own.
        virtual void setTransformUniforms(const Matrix4& viewProjection, const Matrix4& model,
            float ditherId = 0.0f)
        {
            (void)viewProjection; (void)model; (void)ditherId;
            VT_DEVICE_FEATURE_UNSUPPORTED("setTransformUniforms");
        }
        virtual void setLightingUniforms(const Color& ambientColor, const std::vector<GpuLightData>& lights,
            const Vector3& cameraPosition, bool enableNormalMaps, float exposure,
            const FogParams& fogParams = FogParams{}, const ShadowParams& shadowParams = ShadowParams{},
            int toneMapping = 0, const Vector3* ambientSH = nullptr,
            const Matrix4* viewProjection = nullptr, uint32_t meshLightMask = MASK_AFFECT_DYNAMIC)
        {
            (void)ambientColor; (void)lights; (void)cameraPosition; (void)enableNormalMaps;
            (void)exposure; (void)fogParams; (void)shadowParams; (void)toneMapping;
            (void)ambientSH; (void)viewProjection; (void)meshLightMask;
            VT_DEVICE_FEATURE_UNSUPPORTED("setLightingUniforms");
        }
        virtual void setEnvironmentUniforms(Texture* envAtlas, float skyboxIntensity, float skyboxMip,
            const Vector3& skyDomeCenter = Vector3(0,0,0), bool isDome = false,
            Texture* skyboxCubeMap = nullptr)
        {
            (void)envAtlas; (void)skyboxIntensity; (void)skyboxMip;
            (void)skyDomeCenter; (void)isDome; (void)skyboxCubeMap;
            VT_DEVICE_FEATURE_UNSUPPORTED("setEnvironmentUniforms");
        }

        /// Set with the environment, once per layer.
        virtual void setSkyboxRotation(const Quaternion& rotation) { (void)rotation; }

        /// The camera's per-frame opacity-dither offset (zero unless it jitters for TAA).
        virtual void setDitherJitter(const Vector4& jitter) { (void)jitter; }

        /// The application's data for its forward chunk overrides (Scene::setUserShaderData).
        virtual void setUserShaderData(const UserShaderData& data) { (void)data; }

        /// Set once per layer, with the block for that layer's camera.
        virtual void setProbeVolumeData(const ProbeVolumeBlock& block) { (void)block; }

        /// The active probe volume's blocks: what every camera shows and, during a bake, what
        /// its capture cameras read (null for none). A volume clears only its own (`owner`).
        void setProbeVolumeBlocks(const void* owner, const ProbeVolumeBlock& display, const ProbeVolumeBlock* capture)
        {
            _probeVolumeOwner = owner;
            _probeVolumeDisplay = display;
            _hasProbeVolumeCapture = capture != nullptr;
            if (capture) {
                _probeVolumeCapture = *capture;
            }
        }
        void clearProbeVolumeBlocks(const void* owner)
        {
            if (_probeVolumeOwner == owner) {
                _probeVolumeOwner = nullptr;
                _probeVolumeDisplay = ProbeVolumeBlock{};
                _hasProbeVolumeCapture = false;
            }
        }
        /// The capture block for a bake's capture camera while one is set, else the display block.
        const ProbeVolumeBlock& probeVolumeBlock(const bool capture) const
        {
            return capture && _hasProbeVolumeCapture ? _probeVolumeCapture : _probeVolumeDisplay;
        }

        virtual void setReflectionProbeUniforms(Texture* cubemap, const Vector3& boxMin,
            const Vector3& boxMax, bool boxProjection, float intensity, float maxLod)
        {
            (void)cubemap; (void)boxMin; (void)boxMax; (void)boxProjection; (void)intensity; (void)maxLod;
            VT_DEVICE_FEATURE_UNSUPPORTED("setReflectionProbeUniforms");
        }

        virtual void setCameraClipPlanes(float nearClip, float farClip)
        {
            (void)nearClip; (void)farClip;
            VT_DEVICE_FEATURE_UNSUPPORTED("setCameraClipPlanes");
        }

        /// A DebugShaderPass value; read only under VT_FEATURE_DEBUG_PASS.
        virtual void setDebugShaderPass(uint32_t mode)
        {
            // Called every frame, so warn only when a debug pass is actually selected.
            if (mode != 0) {
                VT_DEVICE_FEATURE_UNSUPPORTED("setDebugShaderPass");
            }
        }

        /// The LTC lookup textures for area lights; nullptrs to unbind.
        virtual void setAreaLightLuts(Texture* lut1, Texture* lut2)
        {
            (void)lut1; (void)lut2;
            VT_DEVICE_FEATURE_UNSUPPORTED("setAreaLightLuts");
        }

        virtual void setClusterShadowAtlas(Texture* atlas)
        {
            (void)atlas;
            VT_DEVICE_FEATURE_UNSUPPORTED("setClusterShadowAtlas");
        }

        /// The clustered cookie atlas (LightTextureAtlas::cookieAtlasTexture), sampled by
        /// the cluster loop for every clustered light with a cookie. Null when none.
        virtual void setClusterCookieAtlas(Texture* atlas) { (void)atlas; }

        /// `data` is an AtmosphereUniforms-compatible block (96 bytes).
        virtual void setAtmosphereUniforms(const void* data, size_t size)
        {
            (void)data; (void)size;
            VT_DEVICE_FEATURE_UNSUPPORTED("setAtmosphereUniforms");
        }

        void setAtmosphereEnabled(bool value) { _atmosphereEnabled = value; }
        bool atmosphereEnabled() const { return _atmosphereEnabled; }

        /// Language createShader() accepts for engine-supplied source.
        [[nodiscard]] virtual ShaderLanguage shaderLanguage() const
        {
            return ShaderLanguage::Msl;
        }

        virtual std::shared_ptr<Shader> createShader(const ShaderDefinition& definition,
            const std::string& sourceCode = "");

        /// The persistent shader cache this device keeps between runs, or null.
        [[nodiscard]] virtual const ShaderDiskCache* shaderDiskCache() const { return nullptr; }

        /// Swaps recompiled code into an existing shader (Shader::adoptCode), which takes a new
        /// id. False, with the target unchanged, when the device refuses the code.
        bool replaceShaderCode(Shader& target, const ShaderCode& code);

        /// A shader from code already compiled for this backend (Slang output or the bundle).
        virtual std::shared_ptr<Shader> createShaderFromCode(const ShaderDefinition& definition,
            const ShaderCode& code);

        void setShader(const std::shared_ptr<Shader>& shader)
        {
            // Counted for stats.frame.shaders.
            if (shader != _shader) {
                ++_shaderSwitchesPerFrame;
            }
            _shader = shader;
        }

        void setVertexBuffer(const std::shared_ptr<VertexBuffer>& vertexBuffer, const size_t slot = 0)
        {
            if (_vertexBuffers.size() <= slot) {
                _vertexBuffers.resize(slot + 1);
            }
            _vertexBuffers[slot] = vertexBuffer;
        }

        void setBlendState(const std::shared_ptr<BlendState>& blendState) { _blendState = blendState; }

        void setDepthState(const std::shared_ptr<DepthState>& depthState) { _depthState = depthState; }

        // Hardware polygon-offset bias for shadow rendering, in depth-buffer units.
        virtual void setDepthBias(float depthBias, float slopeScale, float clamp)
        {
            (void)depthBias; (void)slopeScale; (void)clamp;
            VT_DEVICE_FEATURE_UNSUPPORTED("setDepthBias");
        }

        /// The indirect draw buffer for the next draw, consumed by one indirect draw.
        virtual void setIndirectDrawBuffer(void* nativeBuffer)
        {
            (void)nativeBuffer;
            VT_DEVICE_FEATURE_UNSUPPORTED("setIndirectDrawBuffer");
        }

        // ── Indirect draw and dispatch slots ────────────────────────────────
        // Device-owned indirect draw (20 bytes a slot) and dispatch (12 bytes) argument buffers,
        // same layout on both backends. A slot lasts ONE frame: take it again every frame,
        // before the work that writes it. -1 (one warning) once the frame's slots run out.

        /// Takes `count` consecutive draw slots for this frame; the first, or -1.
        int getIndirectDrawSlot(int count = 1);
        /// Takes `count` consecutive dispatch slots for this frame; the first, or -1.
        int getIndirectDispatchSlot(int count = 1);
        /// Created on first use; bind it as a storage buffer.
        const std::shared_ptr<VertexBuffer>& indirectDrawBuffer();
        const std::shared_ptr<VertexBuffer>& indirectDispatchBuffer();
        /// A slot is valid only while this is the value it was taken under.
        uint64_t indirectFrame() const { return _indirectFrame; }
        int maxIndirectDrawCount() const { return _maxIndirectDrawCount; }
        int maxIndirectDispatchCount() const { return _maxIndirectDispatchCount; }
        static constexpr int kIndirectDrawArgsSize = 20;
        static constexpr int kIndirectDispatchArgsSize = 12;

        /// The skin or dynamic batch matrix palette for the next draw (slot 6). `contentVersion`
        /// (nextPaletteVersion) names the bytes, so one upload serves every draw of the frame
        /// carrying it; 0 uploads for this draw alone.
        virtual void setDynamicBatchPalette(const void* data, size_t size, uint64_t contentVersion = 0)
        {
            (void)data;
            (void)size;
            (void)contentVersion;
            VT_DEVICE_FEATURE_UNSUPPORTED("setDynamicBatchPalette");
        }

        /// Never 0 and never repeated, so a freed palette's reused address cannot match.
        static uint64_t nextPaletteVersion();

        /// Morph target state for the next draw: deltas at vertex slot 9, GpuMorphParams at 10.
        virtual void setMorphState(const std::shared_ptr<VertexBuffer>& deltaBuffer,
            const void* params, size_t paramsSize)
        {
            (void)deltaBuffer;
            (void)params;
            (void)paramsSize;
            VT_DEVICE_FEATURE_UNSUPPORTED("setMorphState");
        }

        /// Null when unsupported; disabled until setEnabled(true).
        const std::shared_ptr<GpuProfiler>& gpuProfiler() const { return _gpuProfiler; }


        // The three per-draw state setters below bind at fixed slots, like setVertexBuffer; they
        // are separate calls because their arity and slots differ (particle and gsplat share 7/11).

        /// Particle emitter state for the next draw: pool (slot 7), sorted order (8), mesh
        /// emitter vertices (9), GpuParticleRenderParams (11, both stages). Shares slots with gsplat.
        virtual void setParticleState(const std::shared_ptr<VertexBuffer>& particles,
            const std::shared_ptr<VertexBuffer>& order, const std::shared_ptr<VertexBuffer>& meshVertices,
            const void* params, size_t paramsSize)
        {
            (void)particles; (void)order; (void)meshVertices; (void)params; (void)paramsSize;
        }
        void setParticleState(const std::shared_ptr<VertexBuffer>& particles, const void* params,
            const size_t paramsSize)
        {
            setParticleState(particles, nullptr, nullptr, params, paramsSize);
        }

        /// An app storage buffer and parameter block for the next draw, on the particle slots, so
        /// a draw is a storage, particle or splat draw, never two.
        void setStorageDrawState(const std::shared_ptr<VertexBuffer>& buffer,
            const void* params, const size_t paramsSize)
        {
            setParticleState(buffer, params, paramsSize);
        }

        /// Splat state for the next draw: splats (slot 7), order farthest first (8), SH (12),
        /// GpuGSplatParams (11).
        virtual void setGSplatState(const std::shared_ptr<VertexBuffer>& splats,
            const std::shared_ptr<VertexBuffer>& order, const std::shared_ptr<VertexBuffer>& sh,
            const void* params, size_t paramsSize)
        {
            (void)splats;
            (void)order;
            (void)sh;
            (void)params;
            (void)paramsSize;
        }

        /// Clustered light data and the cell-to-light index map.
        virtual void setClusterBuffers(const void* lightData, size_t lightSize,
            const void* cellData, size_t cellSize)
        {
            (void)lightData;
            (void)lightSize;
            (void)cellData;
            (void)cellSize;
        }

        /// Clustered grid parameters, set after WorldClusters::update().
        virtual void setClusterGridParams(const float* boundsMin, const float* boundsRange,
            const float* cellsCountByBoundsSize,
            int cellsX, int cellsY, int cellsZ, int maxLightsPerCell,
            int numClusteredLights)
        {
            (void)boundsMin;
            (void)boundsRange;
            (void)cellsCountByBoundsSize;
            (void)cellsX;
            (void)cellsY;
            (void)cellsZ;
            (void)maxLightsPerCell;
            (void)numClusteredLights;
        }

        void setCullMode(const CullMode cullMode) { _cullMode = cullMode; }
        CullMode cullMode() const { return _cullMode; }
        void setStencilState(const std::shared_ptr<StencilParameters>& stencilFront = nullptr,
            const std::shared_ptr<StencilParameters>& stencilBack = nullptr)
        {
            _stencilFront = stencilFront;
            _stencilBack = stencilBack;
            _stencilEnabled = (_stencilFront != nullptr || _stencilBack != nullptr);
        }

        virtual void setViewport(float x, float y, float w, float h)
        {
            _vx = x;
            _vy = y;
            _vw = w;
            _vh = h;
        }

        virtual void setScissor(int x, int y, int w, int h)
        {
            _sx = x;
            _sy = y;
            _sw = w;
            _sh = h;
        }

        float vx() const { return _vx; }
        float vy() const { return _vy; }
        float vw() const { return _vw; }
        float vh() const { return _vh; }
        int sx() const { return _sx; }
        int sy() const { return _sy; }
        int sw() const { return _sw; }
        int sh() const { return _sh; }
        std::shared_ptr<VertexBuffer> quadVertexBuffer();
        void setQuadTextureBinding(const size_t slot, Texture* texture)
        {
            if (slot < _quadTextureBindings.size()) {
                _quadTextureBindings[slot] = texture;
            }
        }
        void clearQuadTextureBindings()
        {
            _quadTextureBindings.fill(nullptr);
            _quadTextureOwnSampler.fill(false);
        }
        /// Reads quad input `slot` through its texture's own sampler on Metal too, for an input
        /// that must repeat (Vulkan's combined inputs always do).
        void setQuadTextureOwnSampler(const size_t slot, const bool value)
        {
            if (slot < _quadTextureOwnSampler.size()) {
                _quadTextureOwnSampler[slot] = value;
            }
        }
        bool quadTextureOwnSampler(const size_t slot) const
        {
            return slot < _quadTextureOwnSampler.size() && _quadTextureOwnSampler[slot];
        }
        void setQuadRenderActive(const bool active) { _quadRenderActive = active; }
        bool quadRenderActive() const { return _quadRenderActive; }
        Texture* quadTextureBinding(const size_t slot) const
        {
            return slot < _quadTextureBindings.size() ? _quadTextureBindings[slot] : nullptr;
        }
        const std::array<Texture*, kQuadTextureInputs>& quadTextureBindings() const { return _quadTextureBindings; }

        /// Uniform block for the next quad draw, on the per-draw material slot. Copied; a block
        /// over kPerDrawUniformCapacity is rejected, not truncated.
        void setQuadUniformData(const void* data, const size_t size)
        {
            if (size > kPerDrawUniformCapacity) {
                VT_DEVICE_FEATURE_UNSUPPORTED("quad uniform block exceeds kPerDrawUniformCapacity");
                _quadUniformData.clear();
                return;
            }
            _quadUniformData.assign(static_cast<const uint8_t*>(data),
                                    static_cast<const uint8_t*>(data) + size);
        }
        void clearQuadUniformData() { _quadUniformData.clear(); }
        const std::vector<uint8_t>& quadUniformData() const { return _quadUniformData; }

        void setMaterial(const Material* material) { _material = material; }
        const Material* material() const { return _material; }

        // The drawing instance's own lightmap, over the material's lightmap lane. Set per draw
        // by the forward renderer and cleared after its loop. Non-owning.
        void setInstanceLightMap(Texture* texture) { _instanceLightMap = texture; }
        /// The draw's map lanes: the material's with the instance lightmap over the lightmap lane
        /// (zero without a material). The version names the result for a backend's reuse check.
        const MaterialMapLanes& drawMapLanes();
        uint64_t drawMapLanesVersion() const { return _drawLanesVersion; }
        Texture* instanceLightMap() const { return _instanceLightMap; }

        // The instance's material block with its parameter overrides, uploaded in place of the
        // material's and keyed on (block, version). Set per draw and cleared like the lightmap.
        // A custom uniform block still wins.
        void setInstanceMaterialUniforms(const MaterialUniforms* block, uint64_t version)
        {
            _instanceMaterialUniforms = block;
            _instanceMaterialUniformsVersion = block ? version : 0;
        }
        const MaterialUniforms* instanceMaterialUniforms() const { return _instanceMaterialUniforms; }
        uint64_t instanceMaterialUniformsVersion() const { return _instanceMaterialUniformsVersion; }

        // Forward shaders output linear HDR, leaving tone mapping and gamma to compose.
        void setHdrPass(bool hdr) { _hdrPass = hdr; }
        bool hdrPass() const { return _hdrPass; }

        virtual void startRenderPass(RenderPass* renderPass) = 0;

        virtual void endRenderPass(RenderPass* renderPass) = 0;

        /**
         * A precompile pass (Engine::precompile): the draw loop runs, nothing is recorded, and
         * each draw asks for the pipeline it would bind, built on a compile thread. Setters that
         * take frame memory do nothing here. `renderPass` names the target the pipelines are for.
         */
        void beginPrecompilePass(RenderPass* renderPass);
        void endPrecompilePass();
        [[nodiscard]] bool precompilePass() const { return _precompilePass; }

        /// Render pipelines a precompile pass asked for that are still building.
        [[nodiscard]] virtual int precompilePendingCount() const { return 0; }
        /// Render pipelines precompile passes have asked to build, since the device was made.
        [[nodiscard]] virtual int precompilePipelineRequests() const { return 0; }
        /// Blocks until no pipeline is building (a shader's code is about to change under it).
        virtual void waitPrecompileIdle() {}

        /// Whether a draw may be skipped while what it needs builds (DrawDeferralScope).
        enum class DrawDeferral : uint8_t
        {
            /// Outside any scope: draws never wait out; a run-time program may compile in the
            /// background (its draws then skip it).
            Auto,
            /// A draw whose pipeline is not built starts it on a compile thread and is skipped.
            Allowed,
            /// Everything is built before the draw, as for a capture or a one-shot shadow.
            Forbidden
        };

        /**
         * Once on (the engine turns it on after its first rendered frame), a material that first
         * appears is left out of the frames its shader and pipeline take to build, on compile
         * threads, instead of stalling the frame: inside an Allowed scope, a draw whose pipeline
         * is not ready is skipped, and a variant whose run-time Slang program is still compiling
         * resolves to null outside a Forbidden one. Never in a precompile pass or offline work.
         */
        void setDeferUnreadyDraws(const bool value) { _deferUnreadyDraws = value; }
        [[nodiscard]] bool deferUnreadyDraws() const { return _deferUnreadyDraws; }

        /// Sets the deferral of the draws inside it, restoring the enclosing one after.
        class DrawDeferralScope
        {
        public:
            DrawDeferralScope(GraphicsDevice& device, const DrawDeferral deferral)
                : _device(device), _previous(device._drawDeferral)
            {
                device._drawDeferral = deferral;
            }
            ~DrawDeferralScope() { _device._drawDeferral = _previous; }
            DrawDeferralScope(const DrawDeferralScope&) = delete;
            DrawDeferralScope& operator=(const DrawDeferralScope&) = delete;

        private:
            GraphicsDevice& _device;
            DrawDeferral _previous;
        };

        /// The backends' test: this draw may be skipped while its pipeline builds.
        [[nodiscard]] bool drawMayDefer() const
        {
            return _deferUnreadyDraws && _drawDeferral == DrawDeferral::Allowed && !_precompilePass &&
                !offlineWorkActive();
        }
        /// The program library's test: a variant may resolve to null while its program compiles.
        [[nodiscard]] bool programsMayDefer() const
        {
            return _deferUnreadyDraws && _drawDeferral != DrawDeferral::Forbidden && !_precompilePass &&
                !offlineWorkActive();
        }
        /// Whether a null variant clears the bound shader (so the draw is skipped, not drawn with the
        /// previous one): in a precompile pass, or while draws may be deferred.
        [[nodiscard]] bool nullVariantSkipsDraw() const { return _precompilePass || drawMayDefer(); }
        /// Counts a draw left out for what it needs to build (FrameCounters::deferredDraws).
        void noteDeferredDraw() { ++_frameCounters.deferredDraws; }
        /// Between beginOfflineWork and endOfflineWork.
        [[nodiscard]] virtual bool offlineWorkActive() const { return false; }

        virtual std::unique_ptr<gpu::HardwareTexture> createGPUTexture(Texture* texture) = 0;

        virtual std::shared_ptr<VertexBuffer> createVertexBuffer(const std::shared_ptr<VertexFormat>& format,
            int numVertices, const VertexBufferOptions& options = VertexBufferOptions{}) = 0;

        virtual std::shared_ptr<IndexBuffer> createIndexBuffer(IndexFormat format, int numIndices,
            const std::vector<uint8_t>& data = {}) = 0;

        /// The back buffer's sample count: 1, or kBackBufferSamples under
        /// GraphicsDeviceOptions::antialias.
        int samples() const { return std::max(_samples, 1); }
        static constexpr int kBackBufferSamples = 4;

        /// Sizes the back buffer for a canvas in POINTS (points x pixelRatio()).
        void resizeCanvas(int width, int height);
        virtual void setResolution(int width, int height) = 0;

        /// The most back-buffer pixels per canvas point; resizes at once. DEVIATION: unlimited by
        /// default, where upstream's browser default is 1.
        float maxPixelRatio() const { return _maxPixelRatio; }
        void setMaxPixelRatio(float value);
        /// SDL's pixel density for the window; 1 without one.
        virtual float devicePixelRatio() const { return 1.0f; }
        float pixelRatio() const { return std::min(_maxPixelRatio, devicePixelRatio()); }
        /// {0, 0} for a device with no window.
        virtual std::pair<int, int> windowSizeInPoints() const { return {0, 0}; }

        virtual std::pair<int, int> size() const = 0;

        int drawCallsPerFrame() const { return _drawCallsPerFrame; }
        void resetDrawCallsPerFrame() { _drawCallsPerFrame = 0; }
        /// This frame's rendering statistics; Engine::fillFrameStats reads and resets them.
        FrameCounters& frameCounters() { return _frameCounters; }

        /// CPU milliseconds since the last reset spent blocked on the display rather than
        /// working; Engine::render subtracts it from FrameStats::renderTime and resets it.
        double displayWaitMilliseconds() const { return _displayWaitMs; }
        void resetDisplayWaitMilliseconds() { _displayWaitMs = 0.0; }

        /// Tracked GPU memory in bytes: a lower bound (texture CONTENT size, no padding, fixed at
        /// construction). The texture sub-buckets deliberately do not sum to `tex`.
        [[nodiscard]] const DeviceVRAM& vram() const { return _vram; }

        /// Live resources of this device (the HUD's Resources rows). Pipelines are the entries of
        /// the backend's never-evicting pipeline caches.
        struct LiveResourceCounts
        {
            int textures = 0;
            int renderTargets = 0;
            int vertexBuffers = 0;
            int storageBuffers = 0;
            int indexBuffers = 0;
            int shaders = 0;
            int renderPipelines = 0;
            int computePipelines = 0;
        };
        [[nodiscard]] LiveResourceCounts liveResourceCounts();

    protected:
        /// A backend adds the counts only it knows (its pipeline caches) to `counts`.
        virtual void addBackendResourceCounts(LiveResourceCounts& /*counts*/) const {}

        /// The uniform and storage memory the backend owns; storage VertexBuffers are added here.
        void setBackendBufferVram(const size_t uniformBytes, const size_t storageBytes)
        {
            _vram.ub = static_cast<int>(uniformBytes);
            _vram.sb = _storageVertexBufferBytes + static_cast<int>(storageBytes);
        }

    public:

        bool contextLost() const { return _contextLost; }

        virtual void update();

        void updateClientRect();

        int maxSamples() const { return _maxSamples; }

        /**
         * Largest 2D texture edge and cube face edge this device allocates. A resolution derived
         * from content (lightmap, skybox cube, shadow map) clamps to these, never to a literal.
         */
        int maxTextureSize() const { return _maxTextureSize; }
        /// Largest side of a volume (3D) texture; Metal's until a backend answers.
        int maxVolumeSize() const { return _maxVolumeSize; }
        int maxCubeMapSize() const { return _maxCubeMapSize; }

        /**
         * Highest anisotropy ratio the samplers accept (1: none). Both backends filter at it, so
         * neither filters harder than the other.
         */
        float maxAnisotropy() const { return _maxAnisotropy; }

        /**
         * Most compute workgroups in one dimension of a dispatch; Compute::setupDispatchThreads
         * spreads a larger one-dimensional dispatch over rows. Default 65535 (Vulkan's minimum).
         */
        uint32_t maxComputeWorkgroupsPerDimension() const { return _maxComputeWorkgroupsPerDimension; }

        /**
         * Whether a half / full float colour format can be a RENDER TARGET (distinct from sampling
         * one). False by default, so an unanswered capability loses the feature (VSM falls back to
         * PCF3) rather than allocating a target the driver rejects.
         */
        bool textureHalfFloatRenderable() const { return _textureHalfFloatRenderable; }
        bool textureFloatRenderable() const { return _textureFloatRenderable; }
        /**
         * Whether a 32-bit float texture (R32F, RGBA32F) can be sampled with LINEAR filtering.
         * Where it cannot, a sampler on one reads the nearest texel whatever filter it asks for,
         * so a shader that needs smooth values must blend the texels itself. False by default.
         */
        bool textureFloatFilterable() const { return _textureFloatFilterable; }
        /// Whether R16 can be sampled with linear filtering (false by default). R16F always can.
        bool textureNorm16Filterable() const { return _textureNorm16Filterable; }
        /// Whether RG11B10F can be rendered to, filtered and blended (false by default).
        bool textureRG11B10Renderable() const { return _textureRG11B10Renderable; }

        /// Derived from the profiler, which both backends build only with timestamp support.
        bool supportsTimestampQuery() const { return _gpuProfiler != nullptr; }

        /**
         * How many frames the CPU may run ahead of the GPU: how many copies a CPU-written,
         * GPU-read resource cycles through. Binding on Metal, whose shared buffers the GPU reads
         * directly; Vulkan reports its count so both size the same way.
         */
        virtual int maxFramesInFlight() const { return 1; }

        /// Room and demand of the ring holding each draw's material and lighting uniforms, as
        /// of the last frame rendered.
        virtual UniformRingStats uniformRingStats() const { return {}; }
        /// The same for the ring of each draw's model matrices, where a backend keeps one apart
        /// (Metal; Vulkan passes them as push constants).
        virtual UniformRingStats transformRingStats() const { return {}; }

        std::shared_ptr<RenderTarget> renderTarget() const { return _renderTarget; }
        void setRenderTarget(const std::shared_ptr<RenderTarget>& target) { _renderTarget = target; }
        bool insideRenderPass() const { return _insideRenderPass; }

        /// False for a device that draws nothing by design: VT_DEVICE_FEATURE_UNSUPPORTED is silent.
        virtual bool reportsUnsupportedFeatures() const { return true; }

        /**
         * False when no work can be recorded this frame (a Vulkan frame skipped at acquire), so
         * RenderPass::render() skips a pass whole. Known from frameStart on.
         */
        virtual bool frameRenderable() const { return true; }
        Texture* sceneDepthMap() const { return _sceneDepthMap; }
        void setSceneDepthMap(Texture* depthMap) { _sceneDepthMap = depthMap; }

        /// The back buffer is 16-bit float extended sRGB (DisplayFormat::HDR on an HDR display):
        /// what is written above 1 is shown brighter than SDR white.
        bool isHdr() const { return _isHdr; }

        /// Whether presenting waits for the display's refresh (GraphicsDeviceOptions::vsync). Off,
        /// frames are shown as they complete and may tear. Changeable at any time outside a frame.
        bool vsync() const { return _vsync; }
        void setVsync(bool value);

        /// The back buffer's colour and depth formats, for a copy destination of the back buffer.
        virtual PixelFormat backBufferColorFormat() const
        {
            return PixelFormat::PIXELFORMAT_RGBA8;
        }
        virtual PixelFormat backBufferDepthFormat() const
        {
            return PixelFormat::PIXELFORMAT_DEPTH;
        }

        /// Copies a render target's colour and/or depth into existing textures. A null
        /// destination skips that aspect; a null source means the back buffer.
        virtual void copyRenderTarget(RenderTarget* source, Texture* colorDestination,
            Texture* depthDestination)
        {
            (void)source;
            (void)colorDestination;
            (void)depthDestination;
            VT_DEVICE_FEATURE_UNSUPPORTED("copyRenderTarget");
        }

        Texture* sceneColorMap() const { return _sceneColorMap; }
        void setSceneColorMap(Texture* colorMap) { _sceneColorMap = colorMap; }

        Texture* sceneDepthGrabMap() const { return _sceneDepthGrabMap; }
        void setSceneDepthGrabMap(Texture* depthMap) { _sceneDepthGrabMap = depthMap; }

        /// Regenerates a texture's mip chain with a blit.
        virtual void generateMipmaps(Texture* texture)
        {
            (void)texture;
            VT_DEVICE_FEATURE_UNSUPPORTED("generateMipmaps");
        }

        // DEVIATION: planar reflection textures and parameters are device-level bindings set by
        // the application (upstream: a script), so the forward pass reads them.
        Texture* reflectionMap() const { return _reflectionMap; }
        void setReflectionMap(Texture* tex) { _reflectionMap = tex; }

        const ReflectionBlurParams& reflectionBlurParams() const { return _reflectionBlurParams; }
        void setReflectionBlurParams(const ReflectionBlurParams& params) { _reflectionBlurParams = params; }

        // The planar reflection's distance-from-plane depth, for a per-pixel blur radius.
        Texture* reflectionDepthMap() const { return _reflectionDepthMap; }
        void setReflectionDepthMap(Texture* tex) { _reflectionDepthMap = tex; }

        // SSAO texture the forward pass reads under VT_FEATURE_SSAO.
        Texture* ssaoForwardTexture() const { return _ssaoForwardTexture; }
        void setSsaoForwardTexture(Texture* tex) { _ssaoForwardTexture = tex; }

        /// The contact shadow mask of the camera frame being drawn, one directional light per
        /// channel. Shaders read it by its bindless lane in flagsAndPad[2]; null reads white.
        Texture* contactShadowMask() const { return _contactShadowMask; }
        void setContactShadowMask(Texture* texture);
        [[nodiscard]] uint32_t contactShadowLane() const { return _contactShadowLane; }

        /// The drawing camera's Hi-Z pyramid of this frame's depth, for SSR tracing; its bindless
        /// lane goes in flagsAndPad[3] (0 when null).
        Texture* hiZForwardMap() const { return _hiZForwardMap; }
        void setHiZForwardMap(Texture* texture);
        [[nodiscard]] uint32_t hiZForwardLane() const { return _hiZForwardLane; }

        /// The Hillaire atmosphere's tables for the camera drawn next (any may be null), which both
        /// binders copy into the lighting block's atmosphere lanes.
        void setAtmosphereLuts(Texture* transmittance, Texture* skyView, Texture* aerial, float aerialDepth,
            float metresPerUnit);
        [[nodiscard]] const AtmosphereLutBinding& atmosphereLutBinding() const { return _atmosphereLutBinding; }

        /// A VertexBuffer adopting an existing native GPU buffer (zero-copy).
        virtual std::shared_ptr<VertexBuffer> createVertexBufferFromNativeBuffer(
            const std::shared_ptr<VertexFormat>& /*format*/,
            int /*numVertices*/, void* nativeBuffer) { (void)nativeBuffer; return nullptr; }

        /// Whether the BLENDMODE_SRC1_* factors are supported; a blend state using them is
        /// invalid otherwise.
        virtual bool supportsDualSourceBlending() const { return false; }

        /// True when each colour attachment can take its own blend state and write mask
        /// (BlendState::setAttachment); without it every attachment uses attachment 0's.
        virtual bool supportsIndependentBlending() const { return false; }

        /// True when multiDraw issues a list as ONE draw call; otherwise a draw per sub-draw.
        virtual bool supportsMultiDrawIndirect() const { return false; }
        /// True when an indirect draw's command may start past instance 0 (multiDrawIndirect over
        /// several meshes' instance ranges: a GPU-culled MultiMesh).
        virtual bool supportsIndirectFirstInstance() const { return false; }
        /// True when a compute kernel may write one mip level of a storage texture
        /// (Compute::setParameter with a level), RG32F included.
        virtual bool supportsComputeStorageLevels() const { return false; }
        /// True when a compute dispatch never runs alongside the render passes recorded after it
        /// (MoltenVK), so a chain of small render passes that can overlap them may be cheaper.
        virtual bool computeSerializesWithRenderPasses() const { return false; }

        /// Whether createTemporalUpscaler can make the platform's temporal scaler at all (MetalFX on
        /// Metal); a given set of formats and sizes may still be refused.
        virtual bool supportsTemporalUpscaler() const { return false; }

        /// The platform's temporal scaler for `desc`, or null where there is none or it refuses the
        /// formats or the scale.
        virtual std::unique_ptr<TemporalUpscaler> createTemporalUpscaler(const TemporalUpscalerDesc& /*desc*/)
        {
            return nullptr;
        }

        /// Captures GPU work until endGpuCapture into a trace at `path` (Metal: .gputrace, needs
        /// MTL_CAPTURE_ENABLED=1 before the device exists, and a path that does not exist).
        /// False, with the reason logged, when nothing is captured.
        virtual bool beginGpuCapture(const std::string& /*path*/) { return false; }
        virtual void endGpuCapture() {}

        /// Whether this block-compressed format can be created and sampled here (ASTC on Apple,
        /// BC on desktop). Ask before choosing a transcode target. Uncompressed formats: true.
        virtual bool supportsCompressedFormat(PixelFormat format) const;

        /// The transcode target for Basis/KTX2: ASTC, then BC, then RGBA8.
        PixelFormat preferredCompressedRgbaFormat() const;

        /// The first of `formats` this device can render to, filter and blend; RGBA8 when none.
        PixelFormat renderableHdrFormat(std::span<const PixelFormat> formats) const;

        /// True when createInstanceCuller() returns a culler (any device with compute).
        bool supportsGpuInstanceCulling() const { return supportsCompute(); }

        /// A GPU instance culler for a hardware-instanced mesh, or null without compute.
        std::unique_ptr<InstanceCuller> createInstanceCuller();

        /// A scope for GPU work outside the frame loop (environment bakes), in which the ordinary
        /// pass and draw API works. Metal encodes into its open command buffer without waiting;
        /// Vulkan records a one-shot buffer and waits, its rings and pools being frame-scoped.
        /// Nesting is counted: only the outermost end submits.
        virtual void beginOfflineWork() {}
        virtual void endOfflineWork() {}

        virtual std::shared_ptr<RenderTarget> createRenderTarget(const RenderTargetOptions& options) = 0;
        virtual bool supportsCompute() const { return false; }

        /// Whether createBindlessTable() is supported (bindlessTable.h).
        virtual bool supportsBindlessTextures() const { return false; }
        /// The array sizes a program declares for the table (0 without support).
        virtual uint32_t bindlessTextureCapacity() const { return 0; }
        virtual uint32_t bindlessSamplerCapacity() const { return 0; }
        /// Null without support, or when the description exceeds the capacities.
        virtual std::shared_ptr<BindlessTable> createBindlessTable(const BindlessTableDesc& desc)
        {
            (void)desc;
            return nullptr;
        }
        /// The table every following draw binds (null: none); set before the pass or between draws.
        virtual void setBindlessTable(BindlessTable* table) { (void)table; }
        virtual void computeDispatch(const std::vector<Compute*>& computes, const std::string& label = "")
        {
            (void)computes; (void)label;
            VT_DEVICE_FEATURE_UNSUPPORTED("computeDispatch");
        }

        void addTexture(const std::shared_ptr<Texture>& texture)
        {
            _textures.push_back(texture);
        }

        int renderVersion() const { return _renderVersion; }

        /// Frames ended so far. A Texture::readAsync is staged when this next advances, so a
        /// texture redrawn before then is read as redrawn.
        uint64_t framesEnded() const { return _framesEnded; }

        /// The view of a multi-view camera the current pass draws, or -1 outside such a pass.
        int currentViewIndex() const { return _currentViewIndex; }
        void setCurrentViewIndex(const int index) { _currentViewIndex = index; }

        // Device-level cache of utility shaders created once.
        std::shared_ptr<Shader> getCachedShader(const std::string& name) const
        {
            const auto it = _shaderCache.find(name);
            return it != _shaderCache.end() ? it->second : nullptr;
        }
        void setCachedShader(const std::string& name, const std::shared_ptr<Shader>& shader)
        {
            _shaderCache[name] = shader;
        }

    protected:
        virtual void onFrameStart() {}
        virtual void onFrameEnd() {}
        void setBackBuffer(const std::shared_ptr<RenderTarget>& target) { _backBuffer = target; }
        /** Highest MSAA sample count the backend supports; RenderTarget clamps to it. */
        void setMaxSamples(const int value) { _maxSamples = value > 1 ? value : 1; }
        void setHdr(const bool value) { _isHdr = value; }
        /// The creation option, before the swapchain or layer exists; setVsync then calls onVsyncChanged.
        void initVsync(const bool value) { _vsync = value; }
        virtual void onVsyncChanged() {}
        /** The back buffer's sample count for `antialias`; call after setMaxSamples. */
        int resolveBackBufferSamples(const bool antialias)
        {
            _samples = antialias ? std::min(kBackBufferSamples, _maxSamples) : 1;
            return _samples;
        }
        /** Texture dimension limits; see maxTextureSize(). */
        void setMaxVolumeSize(const int value) { _maxVolumeSize = value > 1 ? value : 1; }
        void setMaxTextureSize(const int value) { _maxTextureSize = value > 1 ? value : 1; }
        void setMaxCubeMapSize(const int value) { _maxCubeMapSize = value > 1 ? value : 1; }
        /** See maxComputeWorkgroupsPerDimension(). */
        void setMaxComputeWorkgroupsPerDimension(const uint32_t value)
        {
            _maxComputeWorkgroupsPerDimension = value > 1u ? value : 1u;
        }
        /** Highest anisotropy ratio the device's samplers accept; see maxAnisotropy(). */
        void setMaxAnisotropy(const float value) { _maxAnisotropy = value > 1.0f ? value : 1.0f; }
        /** Float colour-attachment support; see textureHalfFloatRenderable(). */
        void setTextureHalfFloatRenderable(const bool value) { _textureHalfFloatRenderable = value; }
        void setTextureFloatRenderable(const bool value) { _textureFloatRenderable = value; }
        /** Linear filtering of 32-bit float textures; see textureFloatFilterable(). */
        void setTextureFloatFilterable(const bool value) { _textureFloatFilterable = value; }
        /** Sampling and linear filtering of R16; see textureNorm16Filterable(). */
        void setTextureNorm16Filterable(const bool value) { _textureNorm16Filterable = value; }
        void setTextureRG11B10Renderable(const bool value) { _textureRG11B10Renderable = value; }
        void recordDrawCall(int count = 1) { _drawCallsPerFrame += count; }
        /// Each backend's computeDispatch calls it once per call (frame statistics).
        void recordComputePass(const int dispatches)
        {
            _frameCounters.compute.dispatches += dispatches;
            ++_frameCounters.compute.passes;
        }
        /// Running total of createRenderTarget time (stats.misc), never reset.
        double& renderTargetCreationTimeTotal() { return _renderTargetCreationTime; }
        /// Each backend's draw() calls it: draw calls and primitives for the frame statistics.
        void recordDraw(const Primitive& primitive, const int numInstances)
        {
            ++_drawCallsPerFrame;
            const auto type = static_cast<size_t>(primitive.type);
            if (type < _primsPerFrame.size()) {
                _primsPerFrame[type] += primitive.count * (numInstances > 1 ? numInstances : 1);
            }
        }
        void recordDisplayWait(const double milliseconds) { _displayWaitMs += milliseconds; }

        /**
         * Times a call that may block on the display, recording as display wait only the wall
         * time the thread spent NOT running. MoltenVK's vkQueueSubmit2 both encodes the frame
         * and waits for the drawable, so wall time alone would hide the encode.
         */
        class DisplayWaitScope
        {
        public:
            explicit DisplayWaitScope(GraphicsDevice& device)
                : _device(device), _wallStart(std::chrono::steady_clock::now()),
                  _cpuStart(threadCpuMilliseconds()) {}
            ~DisplayWaitScope()
            {
                const double wall = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - _wallStart).count();
                const double cpuEnd = _cpuStart >= 0.0 ? threadCpuMilliseconds() : -1.0;
                const double cpu = cpuEnd >= 0.0 ? cpuEnd - _cpuStart : 0.0;
                _device.recordDisplayWait(wall > cpu ? wall - cpu : 0.0);
            }
            DisplayWaitScope(const DisplayWaitScope&) = delete;
            DisplayWaitScope& operator=(const DisplayWaitScope&) = delete;

        private:
            GraphicsDevice& _device;
            std::chrono::steady_clock::time_point _wallStart;
            double _cpuStart;
        };

        void clearVertexBuffer();
        // A backend that destroys its native device in its destructor calls this first; it also
        // detaches every surviving resource (detachResources).
        void releaseGpuReferences();

        /// Detaches every live render target, buffer and texture, in that order, releasing GPU
        /// objects while the device can free them. Idempotent.
        void detachResources();

        std::shared_ptr<Shader> _shader;

        std::vector<std::shared_ptr<VertexBuffer>> _vertexBuffers;

        std::shared_ptr<RenderTarget> _renderTarget;

        std::shared_ptr<BlendState> _blendState;
        std::shared_ptr<DepthState> _depthState;

        CullMode _cullMode = CullMode::CULLFACE_BACK;
        bool _insideRenderPass = false;
        bool _precompilePass = false;
        bool _deferUnreadyDraws = false;
        DrawDeferral _drawDeferral = DrawDeferral::Auto;

        /// The backend's half of begin/endPrecompilePass: take the target's attachment formats
        /// without beginning anything, and drop them.
        virtual void onBeginPrecompilePass(RenderPass* /*renderPass*/) {}
        virtual void onEndPrecompilePass() {}

        bool _stencilEnabled = false;

        std::shared_ptr<StencilParameters> _stencilFront;
        std::shared_ptr<StencilParameters> _stencilBack;
        const Material* _material = nullptr;
        Texture* _instanceLightMap = nullptr;
        MaterialMapLanes _drawLanes{};
        const Material* _drawLanesMaterial = nullptr;
        uint64_t _drawLanesMaterialVersion = 0;
        const Texture* _drawLanesLightMap = nullptr;
        uint64_t _drawLanesVersion = 0;
        bool _drawLanesValid = false;
        const MaterialUniforms* _instanceMaterialUniforms = nullptr;
        uint64_t _instanceMaterialUniformsVersion = 0;

        std::shared_ptr<GpuProfiler> _gpuProfiler;

        // Empty when idle.
        std::string _pendingScreenshotPath;
        bool _screenshotEnvChecked = false;
        std::string _screenshotEnvPath;
        uint64_t _screenshotEnvFrame = 60;
        // VISUTWIN_SCREENSHOT_COUNT: consecutive frames, written as `<stem>_<frame><ext>`.
        uint64_t _screenshotEnvCount = 1;
        // VISUTWIN_SCREENSHOT_TIME: arm by seconds since the first frame (negative: unused).
        double _screenshotEnvTime = -1.0;
        std::chrono::steady_clock::time_point _firstFrameTime{};
        bool _firstFrameSeen = false;
        uint64_t _frameCounter = 0;

    private:
        friend class Engine;
        friend class RenderPass;
        friend class VertexBuffer;
        friend class IndexBuffer;
        friend class Texture;
        friend class RenderTarget;
        friend class Shader;

        int _renderPassIndex = 0;

        // Incremented every frame; frameStart increments it before it is first read.
        int _renderVersion = 0;
        uint64_t _framesEnded = 0;
        int _currentViewIndex = -1;

        std::shared_ptr<VertexBuffer> _indirectDrawArgs;
        std::shared_ptr<VertexBuffer> _indirectDispatchArgs;
        int _indirectDrawNext = 0;
        int _indirectDispatchNext = 0;
        uint64_t _indirectFrame = 1;
        const void* _probeVolumeOwner = nullptr;
        ProbeVolumeBlock _probeVolumeDisplay;
        ProbeVolumeBlock _probeVolumeCapture;
        bool _hasProbeVolumeCapture = false;

        int _maxIndirectDrawCount = 1024;
        int _maxIndirectDispatchCount = 256;
        bool _warnedIndirectDrawSlots = false;
        bool _warnedIndirectDispatchSlots = false;

        std::shared_ptr<RenderTarget> _backBuffer;

        std::shared_ptr<VertexBuffer> _quadVertexBuffer;
        std::array<Texture*, kQuadTextureInputs> _quadTextureBindings{};
        std::array<bool, kQuadTextureInputs> _quadTextureOwnSampler{};
        std::vector<uint8_t> _quadUniformData;
        bool _quadRenderActive = false;
        bool _hdrPass = false;
        bool _atmosphereEnabled = false;
        float _vx = 0.0f;
        float _vy = 0.0f;
        float _vw = 0.0f;
        float _vh = 0.0f;
        int _sx = 0;
        int _sy = 0;
        int _sw = 0;
        int _sh = 0;

        int _samples = 0;

        float _maxPixelRatio = std::numeric_limits<float>::infinity();

        int _shaderSwitchesPerFrame = 0;
        int _drawCallsPerFrame = 0;
        FrameCounters _frameCounters;
        double _displayWaitMs = 0.0;

        double _renderTargetCreationTime = 0.0;

        bool _contextLost = false;

        std::pair<int, int> _clientRect;

        std::unordered_set<std::map<void*, void*>*> _mapsToClear;


        std::array<int, PRIMITIVE_TRIFAN + 1> _primsPerFrame{};

        int _maxSamples = 1;
        bool _isHdr = false;
        bool _vsync = true;

        // Conservative defaults, so an unanswered capability degrades rather than allocates.
        int _maxTextureSize = 4096;
        int _maxVolumeSize = 2048;
        int _maxCubeMapSize = 4096;
        float _maxAnisotropy = 1.0f;
        uint32_t _maxComputeWorkgroupsPerDimension = 65535u;
        bool _textureHalfFloatRenderable = false;
        bool _textureFloatRenderable = false;
        bool _textureFloatFilterable = false;
        bool _textureNorm16Filterable = false;
        bool _textureRG11B10Renderable = false;

        // Resources alive on this device, so teardown can detach those that outlive it. The mutex
        // covers all four: textures and buffers may be created off the main thread.
        std::unordered_set<Texture*> _liveTextures;
        std::unordered_set<RenderTarget*> _liveRenderTargets;
        std::unordered_set<VertexBuffer*> _liveVertexBuffers;
        std::unordered_set<IndexBuffer*> _liveIndexBuffers;
        std::mutex _liveResourcesMutex;
        // A count, not a registry: a shader may outlive the device, so each co-owns the counter.
        std::shared_ptr<std::atomic<int>> _liveShaders = std::make_shared<std::atomic<int>>(0);

        DeviceVRAM _vram;
        int _storageVertexBufferBytes = 0;   // VertexBuffers bound as storage (in _vram.sb)

        std::vector<std::shared_ptr<Texture>> _textures;

        Texture* _sceneDepthMap = nullptr;
        Texture* _sceneColorMap = nullptr;
        Texture* _sceneDepthGrabMap = nullptr;
        Texture* _reflectionMap = nullptr;
        Texture* _reflectionDepthMap = nullptr;
        Texture* _ssaoForwardTexture = nullptr;
        Texture* _contactShadowMask = nullptr;
        Texture* _hiZForwardMap = nullptr;
        uint32_t _hiZForwardLane = 0;
        AtmosphereLutBinding _atmosphereLutBinding;
        uint32_t _contactShadowLane = 0;
        ReflectionBlurParams _reflectionBlurParams;

        std::unordered_map<std::string, std::shared_ptr<Shader>> _shaderCache;
    };
}
