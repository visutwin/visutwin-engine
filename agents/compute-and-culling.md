# Compute, indirect draws and culling

Compute parameter binding, indirect arguments, multi-draw and MultiMesh, dispatch sizing, CPU and GPU instance culling and light culling.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **`Compute` parameter binding is by NAME in sorted order, and the INDICES DIFFER
  PER BACKEND.** This port has no shader reflection, so the order is derived from
  the names — buffers, then textures, then the single uniform block, each group
  name-sorted, the block's members being the scalars again in name order. The
  order is the same on both backends; the numbering is not, because Metal gives
  each resource kind its own namespace and Vulkan has one flat descriptor set.
  Metal: `buffer(0..b-1)`, the uniform block at `buffer(b)`, textures at
  `texture(0..t-1)`. Vulkan set 0: bindings `0..b-1`, textures `b..b+t-1`, the
  block at `b+t`. So a kernel with BOTH buffers and textures needs different
  `register()` and `[[vk::binding]]` indices (`hiz-pyramid-compute` has both), and the
  table in `compute.h` is the contract rather than any existing kernel. A storage texture
  parameter may name ONE MIP LEVEL (`setParameter(name, texture, level)`, a write-only view
  of the level: `VulkanTexture::levelView`, `MetalTexture::levelView`), each level a parameter
  of its own, on a device answering `supportsComputeStorageLevels` (Vulkan needs
  `shaderStorageImageExtendedFormats`, enabled at creation, for an RG32F storage image). A shader
  that declares them in a different order silently reads the wrong data. Metal also
  binds NO sampler state to a compute kernel: a kernel that filters on Metal needs
  a sampler of its own. The ONE exception is the scene maps (next entry), which sit
  outside the table.
- **A compute kernel reads a camera's scene maps through its HANDLES, at FIXED slots.**
  Each `Camera` owns a `SceneDepthMapHandle` and a `SceneColorMapHandle`
  (`platform/graphics/sceneMapHandles.h`, `CameraComponent::sceneDepthMapHandle()` ...): the
  same objects for the camera's life, naming the map it rendered most recently with how it is
  stored (gamma or linear colour; depth buffer values or linear / reciprocal depth) and, for
  the depth, the camera parameters, the inverse view-projection the shaders were given
  (jitter included) and the viewport in texels (row 0 at the top), all captured at
  publication. The device's `sceneColorMap` / `sceneDepthGrabMap` stay the GLOBAL maps the
  forward shaders read (last publisher wins); a handle is per camera. Every producer publishes
  to its camera's handle: the standalone grabs (`RenderPassColorGrab` gamma, the standalone
  `RenderPassDepthGrab` its copy) and the camera frame (`publishSceneInputs`: its
  `_sceneDepthTexture`, single-sampled or written by the prepass; its colour grab linear). A
  new producer must publish too, or a kernel reads the substitute. The handle's matrices are
  the camera's stored ones (`storeShaderMatrices`, from the forward view) unless the producer
  passes its own: a producer that publishes BEFORE the camera has drawn in the frame must pass
  the matrix its depth is drawn with, as the camera frame does (it publishes in its first pass,
  and passes `prepassViewProjection`); until 2026-11-07 it did not, and its handle carried the
  previous frame's matrices, so a kernel unprojecting the depth placed every point where the
  camera looked a frame earlier. `tests/sceneDepthPublishTests.cpp` holds it, with and
  without TAA jitter. The texture is held WEAKLY,
  so a producer that frees it (a rebuilt camera frame) needs no withdrawal: it reads as no
  map. `Compute::setSceneDepthMap` / `setSceneColorMap` attach a handle once;
  `Compute::prepareDispatch`, which the backends call as they RECORD the dispatch, resolves it
  (a never-rendered or freed map binds a 1x1 substitute: depth 1, pink) and fills
  `ComputeSceneMapsBlock`. The kernel `import vtscenemaps;` (upstream's sceneDepthCS /
  sceneColorCS in one module) and the maps bind OUTSIDE the name-ordered table: Metal texture
  30 (depth) and 31 (colour), sampler 15 (the post sampler) and buffer 30 (the block); Vulkan
  descriptor SET 1, bindings 0-3, a layout the device shares between every such compute. The
  constants are in `compute.h` and the module; change both. The module unprojects a depth
  buffer value with NDC z = `d * 2 - 1` (the GL clip the matrices use). DEVIATION: upstream
  compiles a kernel variant per storage combination; the module reads the block's flags.
  `tests/sceneMapHandleTests.cpp` holds the handles and the resolution,
  `tests/sceneMapsGpuTests.cpp` (`gpu`) the slots and the decoded values on the real device;
  `scene-maps` is the example. A THIRD handle names the camera's Hi-Z pyramid
  (`HiZMapHandle`, `Camera::hiZMapHandle`, built only under `CameraComponent::requestHiZ`, which
  requests the scene depth map too): an RG32F chain of the nearest and farthest depth buffer
  value, level 0 half the depth map, published by the camera's `RenderPassHiZ`, which the
  forward renderer runs ahead of the camera's after-passes (`scene/graphics/hiZPyramid.h`), built
  in ONE compute dispatch (`hiz-pyramid-compute`, every level a storage view of its own) where
  the device takes it and by quad passes (`hiz-pyramid`) otherwise, and on MoltenVK
  (`GraphicsDevice::computeSerializesWithRenderPasses`): MoltenVK runs no compute encoder
  alongside the render passes after it, whatever the barriers say, while the quad passes overlap
  them (`HiZPyramidGenerator::setBuild` overrides). Values that cross
  workgroups inside that dispatch (each tile's last level, the count of finished tiles; the
  last workgroup reduces the rest) go through `Atomic<uint>` buffers only: atomics are coherent
  across workgroups on both backends, a plain store is not promised to be. It binds at Metal texture 32 and Vulkan set 1 binding 4
  (`Compute::setHiZMap`; unattached, Vulkan binds the white image there, so the layout has five
  bindings for every compute with scene maps), its block fields follow the depth's in the
  224-byte `ComputeSceneMapsBlock`, and a pyramid not built reads as 0 levels over a 1x1
  substitute whose range, 0 to 1, occludes nothing. The depth handle now carries the forward
  `viewProjection` beside its inverse, which a cull projects bounds with.
  `tests/hiZPyramidGpuTests.cpp` (`gpu`) holds every level of both builds exactly against a CPU
  reduction on both backends, and the slots.
- **Indirect draw and dispatch arguments live in DEVICE-OWNED buffers, by SLOT, and a slot
  lasts ONE frame.** `GraphicsDevice::getIndirectDrawSlot()` / `getIndirectDispatchSlot()` hand
  out consecutive slots of `indirectDrawBuffer()` (20 bytes: index count, instance count, first
  index, base vertex, first instance) and `indirectDispatchBuffer()` (12 bytes: workgroups x, y,
  z), the same layouts on Metal and Vulkan; `frameEnd` sets both counters back to 0 and moves
  `indirectFrame()` on. So a slot is taken again EVERY frame, before the kernel that writes it.
  A kernel binds the buffer as a storage buffer and writes its slot as uints;
  `MeshInstance::setIndirect(camera, slot)` (null camera: every camera) draws from it for that
  indirect frame only (`indirectSlotFor`), an instanced mesh from its whole instance buffer,
  with `getIndirectMetaData()` giving the index count, first index and base vertex;
  `Compute::setupIndirectDispatch(slot)` dispatches from it (Metal `dispatchThreadgroups` with an
  indirect buffer, Vulkan `vkCmdDispatchIndirect`, whose pre-dispatch barrier covers the
  indirect read). A skinned or morphed mesh, a batch, particles and splats ignore an indirect
  slot. `tests/indirectSlotsTests.cpp` holds the bookkeeping,
  `tests/computeDispatchThreadsGpuTests.cpp` (`gpu`) an indirect dispatch on the real device;
  `indirect-draw` and `indirect-dispatch` show both.
- **A mesh instance may draw as a list of SUB-DRAWS** (`MeshInstance::setMultiDraw(camera,
  maxCount)`, a `DrawCommands` the caller fills with `add` and makes live with `update`; a list for
  a camera wins over one for every camera, and it persists). `drawWithCommands`
  (`scene/renderer/multiDraw.h`) hands the live sub-draws that draw something to
  `GraphicsDevice::multiDraw`, whose records (`MultiDrawCommand`, `platform/graphics/
  multiDrawCommand.h`: count, instances, first, base vertex, first instance) ARE the 20-byte
  indexed-indirect command both APIs share. Vulkan binds the state once and issues the list as
  ONE `vkCmdDrawIndexedIndirect` / `vkCmdDrawIndirect` over a per-frame-slot host-visible
  argument buffer (`supportsMultiDrawIndirect`: the `multiDrawIndirect` and
  `drawIndirectFirstInstance` features, enabled together; `FrameCounters::multiDrawIndirectCalls`
  counts the calls); a list of one, or a device without the features, takes a draw call per
  sub-draw with the state bound once, which is also what Metal does, having no multi-draw call.
  The default (`GraphicsDevice::multiDraw`, the stub device) is a `draw()` per sub-draw. Each
  sub-draw keeps its own range, base vertex, instance count and FIRST INSTANCE
  (`Primitive::firstInstance`, Metal's base instance and Vulkan's firstInstance: per-instance
  vertex data is fetched from there on), each still counts as a draw in the frame statistics, and
  the vertex buffers stay bound until the list ends; the forward and depth-only draws take it, a
  skinned or morphed draw does not (its palette goes to the first draw only).
  `tests/multiDrawTests.cpp` holds the list; `tests/multiDrawGpuTests.cpp` (`gpu`) draws one on the
  real device and reads back the cells every record field selects, and the one indirect call on
  Vulkan; `multi-draw`, `multi-draw-instanced`.
- **Several meshes draw as ONE mesh instance through a `MultiMesh`** (`scene/multiMesh.h`,
  `MeshInstance::setMultiMesh`; an original feature): the meshes' vertices and indices copied into
  one pool (32-bit indices, each mesh's base vertex and first index its own), their instances into
  one 80-byte buffer GROUPED BY MESH, a uint member id per instance and a 32-byte row per member
  (`InstanceCullMember`: its command and its radius, the farthest vertex from its origin times
  its largest instance scale). Without GPU culling it is a multi-draw list of a sub-draw per mesh
  (above), so the forward, depth-only, shadow and motion-vector draws need nothing new. Under GPU
  culling the `instance-cull-multi` kernels (`vtinstancecullmulti`, five buffers in Compute's
  name order, all bound by both kernels) write ONE COMMAND PER MEMBER and compact each member's
  visible instances into its own range from its first instance, and the forward draw issues them
  with `GraphicsDevice::multiDrawIndirect` (consecutive GPU-written commands of the bound
  indirect buffer: one `vkCmdDrawIndexedIndirect` on Vulkan, an indirect draw per command with the
  state bound once on Metal). That needs a command whose first instance is not 0, which only a
  device answering `supportsIndirectFirstInstance` takes (Vulkan's `drawIndirectFirstInstance`,
  enabled with `multiDrawIndirect`; Apple GPUs); elsewhere the cull is skipped and the CPU list
  draws every instance. Every member shares the instance's material, and the meshes one vertex
  format (`addMesh` refuses another); the Hi-Z test both cull programs use is the
  `vthizocclusion` module. `tests/multiMeshTests.cpp` holds the pool, the grouping, the table and
  `setMultiMesh`; `tests/multiMeshGpuTests.cpp` (`gpu`) culls on the real device, reads every
  command and range back and draws them; `graphics/multi-mesh` draws the same field both ways.
- **A dispatch is sized from the workgroup size the SHADER declares, never a C++ copy of
  it.** `Compute::threadgroupSize()` is the shader's `[numthreads]`
  (`Shader::computeThreadGroupSize`: Slang's reflection on Metal, the SPIR-V LocalSize on
  Vulkan) whenever it has one; `setThreadgroupSize` only serves a custom MSL kernel, which
  declares none (Metal's dispatch supplies the size), and is ignored with a warning when it
  disagrees with a declared size. Size a dispatch by thread count with
  `setupDispatchThreads(x, y, z)`. A one-dimensional dispatch needing more workgroups than
  `maxComputeWorkgroupsPerDimension()` (2^30 on both backends here, 65535 the default) is
  spread over rows of them; a kernel that can get there takes `Compute::dispatchThreads()`
  (count xyz, row width w) in its OWN uniform block as one `uint4` and indexes through the
  `vtdispatch` module (`dispatchThreadInRange` / `dispatchThreadIndex`; DEVIATION: upstream
  assigns uniforms its chunk declares), as the instance cull does. A kernel indexing
  `SV_DispatchThreadID.x` alone reads a spread dispatch's rows as one. Both backends allow
  2^30, so `tests/computeDispatchThreadsGpuTests.cpp` (`gpu`) dispatches the spread that a
  limit of 4 makes, to prove the indexing on real devices.
- **Mesh instances are culled ONCE per (camera, layer) per frame, into a cache both
  sublayers read.** `ForwardRenderer::buildFrameGraph` registers the pairs it will
  render (`Renderer::requestMeshInstanceCull`) and culls them in one batch
  (`executeMeshInstanceCull`), which is where the `precull` and `postcull` events
  fire — once per camera, upstream's contract, which a lazy per-layer cull cannot
  give. `renderForwardLayer` then reads its own bucket; it does not sweep the scene
  or run the frustum test itself.

  **All of a camera's layers are culled in ONE sweep of the scene**
  (`Renderer::cullMeshInstances`): each component's layers are matched against the
  requested ones as a bitmask, and an instance is tested once and pushed into every
  requested layer's bucket it belongs to. Each bucket's ORDER is components in
  creation order, then the layer's own instances; keep it, since equal sort keys keep
  it too. `dispatchGpuInstanceCulling` returns at once when no mesh instance has GPU
  culling on (`MeshInstance::gpuCulledInstanceCount`) instead of sweeping the scene
  to find none.

  **A (camera, layer) set is KEPT across frames and reused while nothing it reads
  changed**, and so is each bucket's sorted draw order, so a static scene skips the
  sweep and the sort (`FrameCounters::cullSetsReused` counts the sets taken over; the
  CPU_STATS line prints it). The stamps are the layer's `CullVersion`
  (`scene/cullVersion.h`, `forLayer`), the camera's frustum, culling mask and sky flag, compared in
  `executeMeshInstanceCull` AFTER `precull` fires. `CullVersion::bump()` moves EVERY layer's
  stamp and is what every writer below calls, except a node moving: that calls `bumpLayers`
  with the layers whose sets read it, so a mover on one layer keeps the sets of the others.
  The node learns those layers from the SWEEP, not from its owners: `cullMeshInstances` calls
  `MeshInstance::addCullLayers` for every instance it visits for a layer, BEFORE the
  visibility tests (one culled now must still stamp the layer when it moves into view), which
  records the layer on the instance's node and its skin's bones. A node no sweep has visited
  names no layer and stamps them all. So a new way for an instance to reach a cull set must go
  through that call, and a new node the bounds or the sort read must be marked with the
  instance's layers (`GraphNode::markCullRelevant(bits)`). Layers share 64 stamp slots by id,
  which only costs reuse. EVERY writer of something the sweep
  (`cullMeshInstances`' classify) or the sort (`makeOpaqueSortKey`, the sort distance,
  `drawOrder`) reads bumps the version: a node a mesh instance is bounded through moving
  (`GraphNode::markCullRelevant`, set by `MeshInstance`'s constructors on its node and by
  its skinned bounds on each bone, read in `dirtifyWorldInternal`, so a camera or a light
  moving does not count), every `MeshInstance` setter of the material, mask, visibility,
  cull flag, bounds, instancing, skin, morph, bucket, draw order or sort callback and its
  destructor (a set holds raw pointers), `Mesh::setAabb` / `setVertexBuffer`,
  `Material::setTransparent` / `setIsSkybox` / `setAlphaMode`, `RenderComponent`'s layers,
  instances, `onEnable` / `onDisable`, `Layer::addMeshInstances` / `removeMeshInstances`,
  and a component joining or leaving a registry. A new input to the sweep or the sort is
  a new bump, or a camera draws last frame's set for good; a change nothing stamps (the
  picker's private layer) calls `invalidateCulledInstances`. The draw order is kept only
  as a permutation of the WHOLE bucket (an entry dropped for the frame, a
  `drawOncePerFrame` instance another camera claimed, would otherwise be missing for
  good) and never under `SORTMODE_CUSTOM` or a `calculateSortDistance` callback, whose
  inputs nothing stamps. `VISUTWIN_CULL_REUSE=0` culls every set every frame (the A/B
  control in one binary); `VISUTWIN_CULL_CHECK=1` culls every reused set again by the
  sweep and sorts every reused order again and logs a mismatch
  (`Renderer::cullCheckMismatches`), which is how a change here is proved across the
  animated examples in one process. `tests/cullSetReuseTests.cpp` moves each input.

  **The cache is keyed on the FRUSTUM, not just the pair.** Culling happens while the
  graph is built and the sets are read while it renders, and on the first frame a
  camera's aspect ratio can still change between the two because its render target is
  not sized yet — so the cached set answers for a differently shaped view. The entry
  stores the frustum it used and re-culls when the camera's differs; a miss also
  covers a camera the composition never registered, such as an app-appended pass,
  which must render its layer rather than nothing. Do not "optimise" that comparison
  away, and do not give it a tolerance: both frusta come from the same code, so they
  are bit-identical unless the camera really changed.

  **A set is culled from its layer's CULL LIST, not from the scene.** `Renderer::CullList`
  holds, per layer and in the bucket's order, a copy of what the sweep's classify reads of
  each instance that no camera changes: world bounds, mask, and the cull, skybox,
  transparent, sky-replacing, one-camera and visibility-range flags; an instance that is
  hidden or has no mesh or material is not in it. `cullFromLists` tests the copies, so a cull
  touches no instance, mesh, material or node. The list lives under the same stamps as the
  sets: it is REBUILT (`buildCullLists`, which also makes the `addCullLayers` calls) when
  `CullVersion::structure()` moved, that is on any `bump()`, and only its BOUNDS are refreshed
  when the layer's stamp alone moved, that is when a node did. So a writer of anything the
  list copies must call `bump()`, never `bumpLayers`: a layer bump re-reads bounds only, and
  only of an instance whose node's `aabbVer` changed or whose bounds come from bones
  (`MeshInstance::boundsSource`; bounds with no node or from a callback are asked for at
  every cull). What a camera decides (`onlyCamera`, the visibility range) is still read from
  the instance at each cull. `sweepMeshInstances`, the pass over the scene, is the reference:
  it serves a precompile frame, `VISUTWIN_CULL_LISTS=0` (the A/B control) and a layer whose
  structure stamp moved on consecutive frames (a list rebuilt for one cull costs more than
  the sweep; the list comes back once a frame leaves the stamp alone), and
  `VISUTWIN_CULL_CHECK=1` compares every set culled from a list with it. A new input to the
  sweep's classify is a change to BOTH, plus a `CullItem` field. A test of the list must
  leave a frame without a `bump()` before the change it makes, or the sweep serves it
  (`Renderer::cullListBuilds` tells which ran).

  `Camera::cullingMask` is ANDed with `MeshInstance::mask()` here. Verify a change to
  any of this by running the OLD sweep inline alongside the new one and comparing the
  two sets in one process (`VISUTWIN_CULL_CHECK` does it for the reuse) — the animated
  examples cannot be screenshot-diffed, and that comparison catches what no screenshot
  does, such as the aspect-ratio hole above.
- **Lights are CULLED per frame, and `Light::visibleThisFrame` answers a different
  question from the per-camera light list.** `visibleThisFrame` is a UNION over every
  camera — "does this light's shadow map and cookie need rendering at all" — cleared
  once by `Renderer::resetLightVisibility` and set by `Renderer::cullLights` per
  camera. The per-camera local-light list in `renderForwardLayer` does its OWN
  frustum test, because a light only a reflection camera can see must not light the
  main view. Do not substitute one for the other.

  Three things have to stay true. The cull runs at the TOP of
  `ForwardRenderer::buildFrameGraph`, before any shadow or cookie pass is built from
  its result — the obvious home, the per-camera loop further down that already culls
  shadow maps, is AFTER the local shadow passes are built, and a frame-late cull is
  worse than none. A directional light is never culled, having no bounds to test.
  And `ShadowRenderer::needsShadowRendering` is PURE: were it to consume a
  `SHADOWUPDATE_THISFRAME` request, a culled light would answer "no" and consume the
  request in the same breath, losing the shadow the caller asked for.
  `Renderer::consumeOneShotShadows`
  does that after the frame graph is built.

  The eight-slot main light array is ranked by `Camera::screenSize`, not by component
  order, so the slots go to the lights covering most of the picture. `tests/lightCullingTests.cpp`
  pins the bounds geometry and the cull decision, because NO example in the tree has a
  light off screen — every one of them keeps its lights in view, so a culled light is
  never exercised by a render at all.
- **`RenderAction::firstCameraUse` / `lastCameraUse` describe the camera's WHOLE FRAME and
  nothing rewrites them.** The composition sets them; `prerender` / `postrender` fire from
  them and the directional-shadow block split reads them, as upstream. The camera frame's
  clones get them re-marked across its scene, transparent and after passes
  (`RenderPassCameraFrame::updateCameraUseFlags`, upstream's), and
  `RenderPassForward::validateRenderActionOrder` works out block-local spans itself.
  Rewriting them per block (in `addMainRenderPass` or a forward pass) makes a camera
  frame fire both events twice a frame and feeds a grab-pass split the rewritten flag
  the next frame.
- **GPU instance culling is ONE implementation, `ComputeInstanceCuller`, over `Compute`**
  (the Slang programs `instance-cull-reset` and `instance-cull`); a backend gets it by supporting compute and
  indirect draws. `tests/gpuInstanceCullTests.cpp` (label `gpu`) culls on the real device
  and compares the read-back arguments and instances with a CPU cull; no example
  renders with GPU culling on (`VISUTWIN_GPU_CULL=1` turns it on for every instanced mesh in
  the examples, `=2` adds occlusion, `=3` occlusion without the second phase; it converts a
  64-byte instance buffer to the 80-byte coloured format the cull compacts, which on Metal
  changes the frame by itself, so compare `=1` with `=2`, not with neither). The compaction
  appends in atomic order, so overlapping instances can tie differently run to run (a pixel or
  two of `instancing-basic`).
- **GPU occlusion culling tests against THIS frame's depth under a camera frame, and against
  the PREVIOUS frame's pyramid otherwise.** `MeshInstance::setGpuOcclusionCulling` (off by
  default) plus a camera that builds a pyramid (`CameraComponent::requestHiZ`). Under a camera
  frame the request forces its depth prepass (`prepassRenders`: `CameraFrameOptions::hiZ`),
  which draws EVERY instance of a GPU-culled mesh (a depth-only draw binds no culled set), and
  `RenderPassOcclusionCull` right after it builds the pyramid from that depth and re-culls the
  camera's instances against it (`Renderer::cullGpuInstancesInFrame`) before the scene pass
  draws: exact for the frame, nothing drawn late. It marks the camera
  (`Camera::gpuOcclusionInFrame`), and the graph-build cull of a marked camera tests the frustum
  alone. A camera without a frame culls in TWO phases (`Camera::gpuOcclusionSecondPhase`, on by
  default): its graph-build cull tests the pyramid of the frame before (used only while
  `HiZMapHandle::renderVersion` is this frame's minus one) and marks in a per-instance flag
  buffer what occlusion ALONE dropped (variant `occlusion-first`, `Camera::occlusionRejectedVersion`);
  right after its depth grab a late `RenderPassOcclusionCull` builds this frame's pyramid and
  re-tests the marked instances (variant `late`, `Renderer::cullGpuInstancesLate`) into a late
  set of each output, and `RenderPassOcclusionLateDraw` draws those onto the camera's target
  (its opaque actions before the depth layer, nothing cleared, no layer events), before the
  colour grab. So nothing is drawn late, but three things follow: the DEPTH grab of a frame that
  reveals an instance lacks it (that frame only); the late pass loads and stores the target
  again whether or not anything was revealed (0.05-0.06 ms on a 4x MSAA back buffer at 900x700);
  and a new path drawing GPU-culled instances for such a camera owes the late set too
  (`MeshInstance::lateCulledOutput`). Every cull kernel binds all its buffers, the flag buffer
  `rejected` included, so the uniform block keeps its place in the name order. Off, what this
  frame uncovers is drawn one frame late. `RenderPassHiZ` builds at most once a frame. The projection is the depth's own
  matrix carried into the instances' space (`InstanceCullParams::occlusionMatrix`, radius in the
  instances' units in `occlusion[1]`): in the frame, the matrix the camera frame published
  with its depth (`prepassViewProjection`, jittered as the prepass and the forward view draw).
  The test keeps everything uncertain (a box crossing the near plane or leaving the
  depth's viewport, no pyramid) and drops an instance only when its nearest depth lies beyond
  the FARTHEST depth of every texel its rectangle covers. The frustum-only kernel is a variant
  of its own and unchanged. The GPU test's occluder has ODD-texel edges: on even ones every
  pyramid texel holds one depth and a kernel reading the nearest channel for the farthest passes.
- **GPU instance culling has one output PER CAMERA and runs once a frame, before
  anything draws.** `dispatchGpuInstanceCulling` culls every GPU-culled mesh instance once
  for each camera in the frame's render actions, into that camera's own output
  (`MeshInstance::gpuCullOutputFor`), and a draw binds the output culled for ITS camera in
  this frame (`culledOutput(camera, renderVersion)`); a camera with none — a picker, a
  bake, an appended pass, the depth prepass — draws the whole instance buffer. One
  output shared by the cameras made every view draw the last camera's set. An output not
  culled for 120 frames is dropped. `tests/gpuInstanceCullTests.cpp` (label `gpu`) culls
  for two cameras through the renderer and reads each output back. SHADOW FACES are views
  too: `dispatchGpuShadowCulling`, right after, culls the GPU-culled casters of every face
  whose caster list is this frame's (`LightRenderData::visibleCastersFrame`) against the
  face's frustum, frustum only, into an output keyed by the face's SHADOW CAMERA, which
  `drawDepthOnly` binds when the camera it is given has one this frame. So a new shadow path
  passes its face's camera to `drawDepthOnly`, and a face camera's transform must be final by
  the graph build (the caster cull's requirement already); a face drawn from a list of another
  frame draws everything. `tests/shadowCullGpuTests.cpp` (`gpu`) holds each face's count
  against a CPU test and every shadow map byte for byte against the culling off;
  `VISUTWIN_GPU_SHADOW_CULL=0` turns it off for an A/B in one binary.
- **An `ASPECT_AUTO` camera's aspect is resolved BEFORE culling**
  (`Renderer::resolveAutoAspectRatio` at the top of the graph build), and once when its
  component is created (`CameraComponent::initializeComponentData`), as upstream recomputes it
  on every read: an example that places its camera by `aspectRatio()` in `create()` read the 16:9
  default, and the four gizmo examples sat at their zoom limit, 1.12x too far (sweep 1.66 ->
  0.66); the draw-time
  assignment from the actual target stays and the cull cache's frustum compare still
  catches a disagreement. It changes FIRST-FRAME work only, which a one-shot shadow keeps:
  resolved later, `ambient-occlusion`'s directional shadow would be fitted on frame one
  with the default 16:9 aspect instead of the window's.
