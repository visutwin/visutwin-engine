# Graphics backends and draw submission

Metal and Vulkan behind `GraphicsDevice`, per-draw uniform rings, encoder state, command buffers and offline scopes.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Graphics Backends

Two production backends behind one `GraphicsDevice` abstraction, plus one planned.

**Metal** — primary and most complete. Every engine program is one precompiled metallib
from the Slang bundle (or the runtime compile), its `VT_FEATURE_*` words bound as function
constants per variant. A custom shader may still be MSL source (`createShader`), compiled at
run time.

**Vulkan 1.3** — dynamic rendering + synchronization2, MRT, PBR draw binding,
PCSS/VSM shadows + clustered shadow atlas, SSR, dynamic refraction, planar
reflections, shadow catcher, atmosphere, opacity dither, debug passes,
dual-source blending, compute/particles/culling, post-processing, async uploads,
MSAA, GPU profiling. Every engine program is SPIR-V from the Slang bundle, one module per
entry point, with its reflected layout checked against the descriptor contract when the
pipeline layer is built (`validateForwardLayout`). A pipeline declares only the vertex
attributes its vertex module reads (`VulkanShader::vertexInputLocations`, read from the
SPIR-V by `spirvInputLocations`), so a mesh format richer than the entry raises no validation
warning. The per-instance buffer is declared for an engine program's instanced variant, and
for an application's single vertex stage when it reads a location only the instance format
supplies; leave that second case out and its pipeline fails to compile and the draw is skipped.
Feature flags arrive as
**specialization constants**, not runtime branches, in BOTH stages. A custom shader may
still be GLSL source, compiled at run time through shaderc.

`VulkanGraphicsDevice` is split across
`vulkanGraphicsDevice{FrameSwapchain,Descriptors,Uploads,DrawBinding,Compute,ResourceInitialization}.cpp`
and `MetalGraphicsDevice` across `metalGraphicsDevice.cpp` (construction, resource creation,
capabilities) and `metalGraphicsDevice{Frame,DrawBinding,RenderPass,Compute,Transfers,Bindless}.cpp`
— add new code to the matching component, not one monolith.

**Metal-only today:** texture streaming and marching cubes. Volumetric fog
(the `fog-march`, `fog-local` and `fog-combine` quad programs) and the spec-gloss map
run on both backends.

**Planned next backend: WebGPU** — targets browser and native (Dawn/wgpu). WGSL
maps onto the same shared feature contract: Slang emits WGSL, and the feature words become
WGSL `override` constants as they are Vulkan specialization and Metal function constants. Keep new backend-specific code behind `GraphicsDevice`
so a third implementation stays additive.

Standard [0,1] depth (clear 1.0, `LESS_EQUAL` compare) — NOT reverse-Z. Vulkan is
natively [0,1]; every engine vertex stage remaps clip.z from GL [-1,1] (`forwardClip` and its
twins), so both backends share the convention. A custom user shader that skips the remap
wins every depth test on Vulkan.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **A black frame on Metal is usually a FAILED command buffer, and the log says so.** A shader
  that runs too long (one fragment looping over tens of thousands of texture reads did it)
  makes macOS declare a GPU hang; its recovery discards the buffers in flight, may flicker the
  whole screen, and then ignores the process's buffers for a while ("Ignored for causing
  prior/excessive GPU errors"), so frames are presented undrawn. `flushCommands` gives every
  buffer a completion handler that logs the failure (the first four, then every 256th). Bound
  the work of a single fragment; do not look for the cause in the frame that came out black.
- **An offline bake needs the per-draw uniform RINGS, which are frame-scoped, and a bake
  BEFORE THE FIRST FRAME (an env atlas built at load time, as upstream's examples do) is
  the special case.** `frameStart` is what advances a ring onto a region of its own. Before
  the first one, Metal's rings write into region 0 (a frame index of -1 used to put every
  write at a NEGATIVE offset: a SIGBUS in `MetalUniformRingBuffer::allocate` from inside
  `generateAtlas`), and `endOfflineWork` WAITS for that work and starts the region over
  (`resetBeforeFirstFrame`), because frame 0 reuses it. Load time only: once frames run, an
  offline scope outside a frame is committed and not waited on (`graphics/reflection-cubemap`
  re-bakes every frame in `postRender`). Both backends bake an atlas before the first frame
  byte-identically to one baked five frames later (`annotations`, read back with
  `Texture::read`); test a change here the same way.
- **A Metal quad draw must not key its uniform allocation on the material.**
  `submitPerDrawUniforms` reuses the previous ring offset when the material pointer
  is unchanged, and a quad pass has no material of its own — nothing clears the
  bound material for an offline bake either — so keyed on the material, every quad
  draw after the first in a pass silently shares ONE uniform block. That is invisible
  while a pass draws a single quad and breaks a pass that draws a rect list (the env
  atlas: its convolve draws would read the reproject block). `draw()`
  passes a null KEY whenever the quad block is in use. A key is what the material-slot
  block came from: the material, null for a block nothing may share, or
  `MetalUniformBinder::sharedDefaultBlockKey()` for a draw with no material at all, whose
  default block is uploaded once a pass (every opaque shadow caster and prepass draw
  carries it).
- **The per-draw uniform rings GROW inside the frame on both backends; Vulkan's then
  settles at the next frame boundary.** Metal's two rings (`MetalUniformRingBuffer`: transform, and the
  material + lighting slots) start at 256 slots a frame and DOUBLE on the allocation that
  does not fit: the new buffer takes over, the frame continues in its own region of it,
  and the old buffer is retired until `kMaxInflightFrames` frame starts later, since the
  draws already encoded bind it. So a Metal caller binds a ring offset against
  `buffer()` and re-binds the BUFFER when `buffer()` differs from the one the encoder
  holds; `MetalUniformBinder` tracks slots 2, 3 and 4 that way and drops every cached
  offset when the uniform ring changes buffer (`syncUniformRing`). No frame is wrong and
  nothing drains. Sized up front for 4096 draws, the two held 79 MB whatever the scene
  (`ambient-occlusion`'s VRAM 249.5 MB against upstream's 171; now 177). Starting at one
  slot, `taa`, `ambient-occlusion` and `clustered-lighting` grow 13-17 times in their first
  frames and render them bit-identically to a ring that never grows; skipping the slot-2
  rebind moves 147k pixels. Vulkan's ring cannot do the same in place: its offsets are named
  by persistent dynamic-UBO descriptor sets, which the draws already recorded hold. A frame
  that fills its region SPILLS (`VulkanUniformRingBuffer::spill`, `spillUniformRing`): the
  ring moves to a larger buffer holding every byte at the SAME offset plus an extension the
  rest of the frame allocates from, and the draws that follow bind NEW material and lighting
  sets from a new pool (`createUniformRingDescriptorSets`). So an offset handed out before a
  spill stays valid against either buffer, and nothing may cache `_materialDescriptorSet`,
  `_lightingDescriptorSet` or `buffer()` across an `allocateUniform`. The buffer and pool
  left behind live until the next frame start, where `growUniformRingIfNeeded` idles the
  device (`vkDeviceWaitIdle`, one stall per growth), frees them, reallocates to
  `max(requested, current * 2)` a frame and REWRITES the two sets through
  `writeUniformRingDescriptors`, which is also what creating them calls so the two paths
  cannot describe the buffer differently. No draw is skipped unless the larger buffer cannot
  be made. Every buffer ends in a reserve as wide as the widest dynamic range, so an
  allocation at the very end still binds inside it.
  `FrameStats::uniformRing` / `transformRing` (`GraphicsDevice::uniformRingStats`) report each
  ring's room, the last frame's demand, the peak, the growths and (Vulkan) the frames that
  spilled; a new ring or a new growth path keeps those counts, and `tests/uniformRingGpuTests.cpp`
  holds that the spilling frame draws the same image as the frames after it.
- **A matrix palette is uploaded once a FRAME, named by a version, and Metal's palette
  ring grows at a frame boundary, as Vulkan's uniform ring does.** `SkinInstance` and `SkinBatchInstance` take a new
  `paletteVersion()` (`GraphicsDevice::nextPaletteVersion()`, process-wide, never 0)
  each time they rewrite their palette, and pass it to `setDynamicBatchPalette`; Metal's
  ring (`MetalPaletteRingBuffer`, its bookkeeping in `PaletteFrameAllocator`) hands
  every draw carrying the same version the frame's one copy, so a skin drawn by the
  forward pass and three shadow passes costs one palette, not four. A palette writer
  that changes the bytes WITHOUT taking a new version makes later draws of the frame
  reuse the old copy; version 0 is never shared. A frame that asks for more than the
  region holds (256 KB to begin with) is counted in full and the ring reallocates at the
  next frame boundary behind a drain, with one message; in that one frame a draw that
  did not fit keeps the palette bound before it. Vulkan copies a palette per draw into
  its uniform ring, which already grows. `tests/paletteSharingTests.cpp` holds the
  sharing, the overflow count and the versions.
- **A CPU-written, GPU-read buffer needs `GraphicsDevice::maxFramesInFlight()`
  copies on Metal, and the write must happen at most once a frame.** A Metal
  `setData` is a memcpy into shared storage the GPU reads directly, and the ring
  semaphores let the CPU run three frames ahead, so a two-buffer ping-pong comes
  back round onto a buffer the frame before last has not finished with. Vulkan
  cannot tear the same way — `VulkanVertexBuffer::unlock` stages the bytes and
  the queue orders the copy behind the reads already submitted — so this is a
  Metal-only rule that a Vulkan run will never reproduce, and it costs one extra
  copy of the buffer. The splat ORDER buffer is the one such buffer today
  (`GSplatInstance`); upstream has no rule here because every upload it makes is
  queue-ordered. The once-a-frame half is what makes the cycle long enough — it
  is keyed on `GraphicsDevice::renderVersion()`, because the same splat drawn by
  several cameras in one frame would otherwise walk several slots and lap the
  frames still in flight. The symptom is torn splat ordering for one frame under
  continuous camera movement, which is exactly when nobody is looking closely.
  The CLUSTER light and cell buffers are the other one: every grid a frame binds
  takes its own pair from a per-frame slot (`MetalGraphicsDevice::setClusterBuffers`),
  a grid bound again reuses its pair, and the pair is bound on the open encoder at
  once — `startRenderPass` binds only what was set before the pass, and a layer
  binds its grid after its pass began. One shared buffer rewritten per layer lit a
  pass whose grid was the first ever written with NO buffer at all (a whole mesh of
  a lightmap bake missed its omni light on Metal alone), and lit every layer of a
  frame with the last grid written.
  The WIDE-LINE segment buffer and the IMMEDIATE line batches are rings too:
  `wideline::SegmentBufferRing` (a renderer's rebuild writes the slot of the frame named by
  `renderVersion()`, a second rebuild in the same frame rewrites that slot, the next frame
  moves on; `tests/wideLineSegmentBufferTests.cpp`) and `ImmediateBatch` (one upload a
  frame, `Immediate::prepareFrame`). A WideLineRenderer once rewrote its single buffer in
  place on every change, tearing lines that move every frame for a frame on Metal.
- **The lighting block is set once per LAYER, not per draw.** `renderForwardLayer`
  calls `setLightingUniforms` on a layer's first draw and again only when a draw's
  light mask or `receiveShadows` differs from the previous draw's — the only two
  inputs to that block that depend on the draw (the mask also picks which clustered
  lights the draw accepts). Anything genuinely per draw must go
  in the model or material block, never in the lighting block, or every draw after
  the first reads the first one's value.
- **A mesh instance's parameter overrides are a COPY of its material's block, keyed on
  itself.** `MeshInstance::setParameter` takes the material's names and conventions
  (`Material::applyParameterOverrides`, the one reader for both: colours authored sRGB, so
  `material_diffuse` is what `setDiffuse` takes, not upstream's linear uniform value).
  `overriddenUniforms(material)` packs `material->packedUniforms()` with the overrides over
  it, rebuilt when the material's `uniformsVersion()`, the material itself or the overrides
  change, and names the result with a fresh `Material::nextUniformsVersion()`. The forward
  loop hands it to the device (`setInstanceMaterialUniforms`, cleared after the loop like
  the instance lightmap), and both backends upload it IN PLACE of the material's block,
  keyed on (block, its version) where a material draw keys on (material, version): keyed on
  the material, two instances of it would share whichever block was uploaded first. Only
  uniforms override; textures and variants stay the material's, and shadow and depth-only
  draws take the material's block. `tests/meshInstanceParameterTests.cpp`;
  `material-instance-overrides` shows a copy following its material's animation.
- **Vulkan reuses per-draw uploads WITHIN A FRAME, keyed on what they came from.** Every
  draw of a material whose pack is unchanged shares one ring slot
  (`_materialUniformSlots`, keyed on the material and `Material::uniformsVersion()` — a
  process-wide counter bumped by `markUniformsDirty`, so a freed material's reused address
  can never match); material-less draws (every opaque shadow and prepass caster) share
  the constant default block; draws with the same cluster buffers share one set 5, and the
  zero cluster sentinels are allocated once a frame. `_frameSerial`, bumped in
  `onFrameStart` where the ring and the pools are rewound, invalidates all of it. Quad and
  custom uniform blocks are never reused — nothing versions them. So a MUTATOR THAT SKIPS
  `markUniformsDirty()` leaves Vulkan drawing the old block for the rest of the frame
  as well as the cache (Debug builds' re-pack comparison reports it).
- **A per-draw deduplication must not HASH the block it deduplicates.** Hashing the
  whole ~2.8 KB lighting block with FNV-1a on every draw is a serial 700-step multiply
  chain, about a microsecond a draw; a `memcmp` against a copy of the last upload is
  vectorised and exact (a hash can collide and reuse the wrong block) but still a large
  share of a 10-20k-draw frame, much of it in shadow passes whose draws never read
  lighting. So on Metal a draw compares a VERSION: every writer of
  `_lightingUniforms` calls `markLightingChanged()`, the three setters `draw()` itself
  calls per draw go through `writeLightingIfChanged` (an unconditional bump there would
  make every draw a lighting change), and the block is compared exactly only when the
  version has moved. A NEW WRITER THAT SKIPS THE BUMP leaves draws on the previous
  lighting block; Debug builds assert on it in `submitPerDrawUniforms`.
  Vulkan's image descriptor sets likewise remember the last set handed out per
  layout, with the exact image infos (`LastImageDescriptorSet`, tied to `_frameSerial`),
  before falling back to the hashed per-frame cache.
- **Metal's `draw()` issues encoder state only when it differs from what the encoder
  holds, and it is the ONLY writer of that state.** The pipeline, the vertex buffers at
  slots 0 and 5, the cull mode, the depth-stencil state, the stencil reference, the
  offsets of buffer slots 3 and 4 and the fragment samplers at slots 0-6 are remembered per
  encoder (`_pipelineState`, `_encoderVertexBuffer0` ..., the binder's
  `_encoderMaterialOffset` and the texture binder's `_boundSamplers`);
  `startRenderPass` forgets them with the new encoder (`resetEncoderStateCache`,
  `resetPassState`) and sets the front-face winding once. Code that sets any of these on
  `_renderPassEncoder` from anywhere else must update or reset the cache, or the next
  draw skips a bind it needed. Slot 1 is deliberately not cached (the scene block goes
  there through `setVertexBytes`). A call site that clears `_pipelineState` per draw
  (passing `first = true, last = true`) makes each draw re-issue all of it and the
  driver re-emit its render state per draw. `MetalRenderPipeline::get` also answers a
  repeat of one of the last FOUR keys from a memo, since a UI alternates between two
  pipelines (image, text, image, text) and a one-entry memo misses every draw of it.
- **Metal encodes into ONE open command buffer, and whatever must run before it, or
  needs its results, flushes it first.** `MetalGraphicsDevice::openCommandBuffer()` is
  the buffer every render pass, blit, mip generation, compute dispatch, particle
  simulation and the HUD encode into, in the order they are called; it is created on
  demand, is null while a render encoder is open (Metal allows one encoder at a time),
  and `flushCommands()` commits it. `onFrameEnd` attaches the present and the ring
  semaphores' completion handlers to whatever buffer is open then and commits it. A
  command buffer per pass and per dispatch cost a third of `post-processing`'s render
  CPU, and 200 particle emitters blocked in `commandBuffer()` once 64 buffers were
  uncommitted or in flight. Four rules follow. (1) A STANDALONE buffer committed on its
  own runs AHEAD of everything still in the open buffer, so code that reads a result
  back or waits (`MetalTexture::read`, the staging blit of a private texture write, the
  waited GPU-cull path) calls `flushCommands()` first, and code that draws over the
  frame (visutwin-sciviz's ImGui overlay) encodes into the open buffer instead of committing its own,
  or the frame is drawn over it. (2) Work encoded OUTSIDE a frame — a compute dispatch
  from `Engine::update`, where the particle systems simulate — stays in the open buffer
  until the next frame end, as Vulkan queues its dispatches; `copyRenderTarget`,
  `generateMipmaps` and an offline scope flush when no frame is open. (3) A pass that
  ends with at least 256 draws or 300,000 vertices in the open buffer commits it
  (`kEarlyCommitDraws` / `kEarlyCommitVertices` in `endRenderPass`), so the GPU starts
  on the shadow passes while the CPU encodes the forward pass; never wait on that
  commit. (4) Nothing may hold the pointer across a call that can flush: ask for it
  again.
- **A Vulkan compute dispatch made while a frame or offline scope records is RECORDED INTO
  THAT command buffer** (`currentCommandBuffer()`, after a barrier making every earlier write
  visible to the kernel; its descriptor pool and uniform block retired through
  `deferDestroy`); only outside them does it go through the upload queue and `flushUploads()`.
  The upload queue is submitted on its own the moment it is flushed, while the frame's buffer
  is submitted at frame end, so a dispatch queued there mid-frame ran AHEAD of every pass the
  frame had recorded: a `ComputePass` after a camera read the previous frame's colour.
  `tests/computePassGpuTests.cpp` (`gpu`) clears red, dispatches, clears blue in one frame
  and fails on blue. Anything else that records GPU work mid-frame owes the same choice.
- **A `ComputePass` has no target, and that is its whole frame-graph contract**: it starts no
  device pass, never merges, keeps the passes on either side of it apart, and does not
  displace the pass before it in the store propagation. A camera's after-passes
  (`CameraComponent::afterPasses()`) run after the block carrying its `lastCameraUse`
  action, grabs and camera frame included, or right after its own render passes, and before the next
  camera. `tests/frameGraphTests.cpp` holds both. Set a dispatch up from the frame's products in the pass's onBefore (the grabbed
  colour may be recreated on resize).
- **Vulkan's `draw()` does the same: it binds only what differs from the draw before it,
  and it is the ONLY writer of that state.** `BoundDrawState` (`_bound`) remembers, for
  the command buffer being recorded, the descriptor set and dynamic offset at each of
  sets 0-6, the vertex, instance and index buffers and the stencil reference;
  `bindSetIfChanged` is the one place a set is bound. The pipeline stays bound across
  draws (`_currentPipeline` is not cleared on `last`). On MoltenVK a redundant bind
  costs twice — recorded, then encoded into Metal at submit — and binding seven sets per
  draw was most of the gap to the Metal backend. Two repeats skip more than the bind: a
  draw whose material block has the key and version of the one before it skips the slot
  lookup, and a draw repeating the previous draw's material — same `uniformsVersion()`,
  which every mutator moves, texture setters included — and instance lightmap skips
  rebuilding set 1's image infos (a quad's inputs always rebuild). A material TEXTURE
  setter that skips `markUniformsDirty()` therefore leaves a later draw of the same pass
  on the old texture; `vulkanSmoke` swaps a material's texture between draws of one
  pass and fails if that goes unseen. The cache is forgotten wherever a
  pass begins (`beginPassState`), after the overlay, and at frame start
  (`resetBoundDrawState`). Code that binds a set, a vertex or index buffer, or the
  stencil reference on the graphics bind point from anywhere else must go through it or
  reset it, or the next draw skips a bind it needed. Per-draw work must not allocate:
  the pipeline's colour formats are a fixed array, and `_materialUniformSlots` is stamped
  with `_frameSerial` instead of cleared (clearing frees a node per material per frame).
- **Leftover instance bindings follow the next draw.** The backends pick the
  instancing vertex layout by scanning bound slots, so shadow passes must unbind
  slot 5 after an instanced caster.
- **metal-cpp framework extern constants** (e.g. `MTL::CommonCounterSetTimestamp`)
  only link in the `*_PRIVATE_IMPLEMENTATION` TU. Compare string values instead
  inside the engine library.
- **Vulkan's clip space is NOT Y-down for this engine.** The backend rasterises
  through a negated-height viewport so Metal projection matrices work unchanged,
  which puts NDC +Y at the TOP row of every target, back buffer and offscreen
  alike. A point projected in a shader therefore maps to a texture coordinate
  exactly as it does on Metal, `* vec2(0.5, -0.5) + 0.5`. A call site that
  assumes Y-down samples the grab upside down.
