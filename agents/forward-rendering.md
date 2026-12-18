# Forward rendering, layers and sorting

Sort keys, buckets, layers and sublayers, depth clears, batching, the picker, generated LODs, immediate lines, the HUD, OIT, clipping planes and visibility ranges.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **The picker renders an id buffer, as upstream, and unprojects through the pixel
  CENTRE.** `Picker::prepare` draws private clones of the candidates (hidden mesh
  instances, `visible() == false`, are not candidates; their material
  cloned with `Material::setPick`, `VT_FEATURE_PICK`: after the alpha test the fragment
  writes a 24-bit id into rgb) into an RGBA8 + depth target inside an offline scope, and
  reads both back with `Texture::read`; a selection is what is VISIBLE, and
  `getWorldPoint` unprojects the depth at the pixel centre (upstream 5cc6269d5), NDC z
  `depth * 2 - 1` on the GL-style projection. The pick layer's content changes under an
  unchanged frustum, so the picker calls `Renderer::invalidateCulledInstances` before
  drawing; the cull cache would otherwise hand back last prepare's clones. A device
  that cannot read back (a test stub) falls back to bounds: projected boxes, and a ray
  from the NEAR plane out against bounding spheres (a ray from the far plane back makes
  the nearest hit the FAR side). `tests/pickerTests.cpp` holds the fallback. The picker
  follows its camera's entity (`DestroyWatch`): destroyed, the camera is forgotten while it still
  exists, so neither a later pick nor the picker's destructor reads the freed component (a
  heap-use-after-free the C API's picking found under the sanitizers). It empties its private
  layer with `Layer::clearMeshInstances`; `removeMeshInstances` handed the layer's OWN list used
  to erase from the vector it iterated, leaving freed clones listed.
  `prepareAsync` draws the same pass and reads nothing back; `getSelectionAsync` /
  `getWorldPointAsync` then read only their rectangle with `Texture::readAsync`. That read is
  staged at the END of the frame, so a query whose buffer is redrawn before then would pair the
  new pixels with its old id table: the id pass marks every query queued since the last frame
  end (`GraphicsDevice::framesEnded`) stale, and it answers nothing. The id table is replaced,
  never rewritten, per pass, so a query in flight keeps its own (`tests/pickerGpuTests.cpp`).
- **The forward sort key packs its fields; it must never XOR them.** The layout is
  in `scene/renderer/sortKey.h` — draw bucket, alpha test, material ID, mesh — each
  owning its own bits, and `tests/sortKeyTests.cpp` holds it. XORing overlapping
  ranges makes two materials that differ in one of the colliding fields hash equal and
  interleave, and a caller that shifts the key and discards a half can drop the
  shader variant key — the most expensive state change in a frame — from the order.
  Material
  IDENTITY is what is sorted on, as upstream, because consecutive draws of one
  material skip binding entirely — state similarity cannot deliver that.
  The mesh field is `Mesh::id()`, a creation-order counter (upstream `mesh.id`), never
  the mesh's ADDRESS: that field orders the draws of one material, the last of two
  coplanar surfaces wins the depth test, and an order that follows the heap renders the
  same scene with different pixels from run to run (`orbit`'s statue: up to 190 pixels).
  Anything else that orders draws must likewise use an id or the collection order, not
  a pointer.
- **A draw BUCKET (default 127) is the primary key of MATERIALMESH and BACK2FRONT (higher
  first) and FRONT2BACK (lower first)**, ahead of the material or the depth
  (`makeForwardSortKey` and `distanceSortsBefore` in `sortKey.h`). An opaque mesh that should
  draw after the rest, a sky dome, takes a LOW bucket under MATERIALMESH.
- **Blending is NOT a shadow-caster rule.** A blended mesh casts solid depth unless it
  alpha-tests or dithers its shadow; turn `castShadows` off for one that should not (UI
  element visuals do).
- **A layer carries a sort mode per sublayer** (`Layer::opaqueSortMode` /
  `transparentSortMode`, upstream's SORTMODE_*), defaulting to MATERIALMESH and
  BACK2FRONT. The two pull in opposite
  directions on purpose: opaque wants the fewest state changes, transparent has to
  composite back to front. SORTMODE_CUSTOM with a null callback leaves the order
  ALONE rather than falling back to a mode nobody asked for.
- **A layer's depth clear happens INSIDE the forward pass when the layer is not the
  pass's first action.** Render actions of one camera and target share a
  `RenderPassForward` (ONE camera per pass: a camera change always ends the block, and the
  pass refuses another camera's action, so a second camera's own clears open its pass), whose
  load action clears only for its first action; a later layer
  with `clearDepthBuffer` (the gizmo layer, `layers`' front layer) is cleared mid-pass by
  `clearDepthInPass` (a depth-1 triangle under ALWAYS, colour writes off, current
  viewport), as upstream's in-pass `renderer.clear`. Without it such a layer is silently
  depth-tested against the scene — the transform gizmos' centre handles vanish inside the
  box. Only the LAYER's depth clear is done mid-pass (not colour, stencil or a second
  camera's clears).
- **Reordering opaque draws moves pixels, and that is the scene, not a bug.** Where
  two surfaces are coplanar, `LESS_EQUAL` lets whichever draws last win, so any
  change to the order flips those pixels. `depth-of-field` has about 0.5% of them:
  reversing the opaque comparator on ONE build moves 8,863 pixels at a max of 64
  counts, the same amplitude a sort-key change produces. Measure that reversal before
  calling such a difference a regression — neither order is correct for depth-equal
  geometry.
- **Transparent draws sort on SIGNED view-axis depth, not radial distance**
  (`scene/renderer/sortDistance.h`, upstream's `_calculateSortDistances`).
  Radial distance ranks an off-axis surface farther than a centred one at the
  same depth by up to 1/cos(fov/2), and cannot tell behind from in front.
  `MeshInstance::setCalculateSortDistance` overrides it per instance.
- **Generated levels of detail are INDEX buffers over the source's own vertices**
  (`generateMeshLods`, `scene/geometry/meshLod.h`, over meshoptimizer's simplifier; a render
  component's in one call with `generateRenderLods`, `framework/components/render/renderLods.h`;
  an original feature, no upstream counterpart). Each level is simplified from the source, keeps
  the simplifier's error, and is drawn through a visibility range from the distance where that
  error projects to `pixelError` pixels (`lodVisibilityRanges`), crossfading over a band beyond
  each switch. Five things bind. (1) Every level keeps the SOURCE's bounds: a visibility range
  measures to the bounds' centre, and two levels measuring different distances would leave
  their complementary dithers out of step. (2) The simplifier's error is how far the KEPT
  vertices lie from the replaced faces' planes, not a bound on the surface: between them a level
  can sink further than it, so the distances take it twice (`LodDistanceOptions::errorScale`),
  which `tests/meshLodTests.cpp` holds against a dense sphere. (3) The normals are weighted in
  the simplifier's error (`normalWeight` 0.5): at 0, a scan's vertices with outlier normals are
  kept and spread blotches over the triangles fanned onto them. (4) A level's instance SHARES its
  source's skin and morph instances (`MeshInstance::cloneWithMesh`), so what animates the source
  animates every level, an entity clone keeps them shared, and the level takes the source's
  lightmap, instancing buffer, GPU culling, clipping and render style. (5) A mesh instance with
  a limiting visibility range is never BATCHED (the batch manager excludes its entity as it does
  a clipped one): merged, every level would draw. The distances use each instance's NODE scale
  and its instance matrices' as they are at the call; after a rescale (or a new field of view,
  viewport or pixel error) `updateRenderLodDistances` recomputes them without simplifying again.
  The chain is made on the calling thread; a `MeshLodCache`, keyed on `Mesh::id` AND the
  options, shares the levels between the entities drawing a mesh and never holds the source
  (`chainFor` puts it back as [0]); `erase` a mesh's chains when it is unloaded.
  `graphics/mesh-lod` shows it, `tests/meshLodTests.cpp` holds the chain, the distances, the
  meshes, the cache and a render component.
- **The performance HUD is ONE draw on the UI layer, made by the FIRST camera that
  renders it** (`MeshInstance::setDrawOncePerFrame`, claimed in `collectDrawEntries` as
  the forward pass collects it). A new path that draws a forward layer's instances must
  claim them the same way, or the HUD draws once per camera. `ExampleApp` adds a
  UI-only camera, enabled while no camera of the example renders the UI layer over the
  whole window. Its quads and history texture follow the frames-in-flight rule (own
  arena, committed only on change; a ring of `maxFramesInFlight()` textures). Detail in
  ARCHITECTURE.md, examples harness.
- **Immediate lines last ONE frame and are uploaded once, after `prerender`.** `Engine::render`
  calls `Immediate::prepareFrame` after the `prerender` event and the UI sync, and `clear`
  after `postrender`: a line drawn from an update, a script or `ExampleApp::preRender` is
  drawn; one drawn during the render (a `postrender` handler) is thrown away. Each batch
  uploads into a ring of `maxFramesInFlight` vertex buffers, one slot a frame, so a buffer
  is rewritten only once the frame that drew it has finished (the frames-in-flight rule);
  `prepareFrame` must therefore run once a frame and no more. For a debugging overlay, use
  `WireRenderer` / `Scene::drawLine`, not WideLines: a wide line folds back across the screen
  where a segment crosses the near plane, and a WideLineRenderer re-uploads every segment it
  holds whenever one line changes. Detail in ARCHITECTURE.md, immediate lines.
- **An order-independent transparency layer's transparent sublayer is drawn by a
  `RenderPassOit`, never by a forward pass** (`Layer::setOrderIndependentTransparency`,
  `scene/renderer/renderPassOit.h`, weighted blended). The forward renderer splits a block at
  such an action (`isOrderIndependentAction`): the actions before it, the OIT pass (an
  accumulation into RGBA16F + RGBA8 cleared to 0, then a composite quad over the camera's
  target), the actions after it; a camera frame splits its post-grab pass the same way, at the
  FIRST such layer only (a later one draws as usual). The accumulation runs with
  `ProgramLibrary::setOitAccumulate` on: a variant (`VT_FEATURE_OIT_ACCUMULATE`, a frame switch
  in `forwardFrameBits`) whose fragment entry `forwardFragmentOit` writes the weighted colour and
  the coverage, while `renderForwardLayer` overrides every draw's blend and depth state
  (`RenderPassOit::accumulationBlendState`, `DepthState::noDepth`). The targets have NO depth
  attachment: occlusion is the entry's own compare against `sceneDepthGrab`, so the camera must
  have its scene depth map, which the renderer requests for every camera drawing such a layer
  (`CameraComponent::setOitDepthRequest`, synced each update and graph build) and gives back
  when it stops. Consequences: the layer must come AFTER the depth layer (World's transparent
  sublayer does), or it is tested against the previous frame's depth; every material in it is
  composited as NORMAL alpha blending (a premultiplied or additive material is not); and a new
  path drawing a forward layer's transparent sublayer must check `isOrderIndependentAction` or
  the layer is drawn twice. `RenderPassForward` is no longer `final`: the accumulation subclasses it.
- **A batch is one vertex layout, one primitive type, ONE pair of shadow flags, one light
  mask, one stencil state and one draw bucket** (a blended group also keeps its draw order:
  a candidate is never merged past an overlapping one it skipped), and the batch copies
  mask, stencil, bucket and draw order from its sources. A MIRRORED source is re-wound as
  it is merged (DEVIATION: upstream splits by scale sign and flips the batch's faces), so
  mirrored and plain sources share a batch. `BatchManager` merges by reinterpreting a source vertex buffer as the
  parsers' 56-byte packed vertex, so a mesh instance that is not exactly that
  layout may never enter a batch: a skinned mesh (88 bytes) or a point cloud (28)
  tagged into a batch group would merge as garbage geometry, read past the end
  of its own storage on the way, and say nothing.
  A component with ANY skinned or morphed mesh instance contributes NONE of them
  (`entityIsBatchable`, upstream's whole-entity rule): merging bakes each source's
  world transform into a shared buffer, so a deforming mesh loses the thing that
  deforms it. A skinned mesh is caught by its 88-byte stride anyway; a MORPHED one
  carries the ordinary packed layout with its deltas in a separate buffer, so nothing
  about its format says no — it would batch cleanly and then sit still.
  `framework/batching/batchSplit.h` is where the rules live —
  `splitBatchLists` divides a (group, material) bucket into one list per batch on
  the format's `batchingHash`, the primitive type, castShadows/receiveShadows and
  `BatchGroup::maxAabbSize`, and `formatIsPackedVertexLayout` is the predicate the
  merge paths owe their cast. Note the two hashes are not interchangeable:
  `batchingHash` ignores offsets and stride, which is what makes it the right key
  for GROUPING and the wrong one for a `reinterpret_cast`; the rendering hash pins
  the byte layout. A rejected list is not a failure — the originals stay visible
  and unbatched, which costs draw calls and nothing else. The split happens once,
  at `prepare()`, from the transforms in place THEN, so a dynamic batch whose
  instances wander apart later keeps the grouping it was built with.

  **A source leaving a group tears that group's batches down AT ONCE.** A batch keeps raw
  pointers to its source mesh instances (and a dynamic batch to their nodes, read every
  frame), so a render component that is disabled, destroyed, moved to another group or
  replacing its mesh instances calls `BatchManager::sourcesLeaving(groupId)` while those
  pointers are still good, and the group is rebuilt at the next `updateAll()`. Upstream
  only marks the group dirty; its garbage collector keeps the sources alive until the
  rebuild, which C++ does not. Joining a group (enable, a new mesh instance, a new id)
  only marks it dirty. The rebuild collects sources with `active()`, not `enabled()`, so
  a disabled entity's meshes stay out. `tests/batchLifetimeTests.cpp` builds an engine
  on a CPU-buffer stub device and holds all four cases.

  `prepare()` is `generate()` over every registered group; `generate(scene, ids)`
  rebuilds only those, and `markGroupDirty` queues one for `updateAll()` to pick up
  next frame. Regeneration does nothing until `prepare()` has run once — it needs a
  scene to register the batch mesh instances with the group's layers, and during
  setup the app has not tagged anything yet — which is why `addGroup` can mark dirty
  unconditionally without building a batch too early. NOTE a batch's layers come from
  the GROUP, not from its sources; upstream marks its own per-instance layer split
  "legacy" for that reason, so there is nothing to split on there.
- **Clipping planes ride in the mesh instance's copy of its material block, BOTH sets**
  (`MeshInstance::overriddenUniforms(material, cameraClip)`), so only a draw with a material
  of its own is clipped, and a pass that draws a clipped mesh must hand the device that copy
  (`setInstanceMaterialUniforms`) and bind the material: the forward loop does, and
  `drawDepthOnly` does for a clipped caster (which then needs a fragment stage: the shadow
  variant's `needsOpacity` includes the clip features). The camera's planes reach the depth
  prepass through `DepthOnlyShaders::cameraClip` and NEVER a shadow pass (null there), a
  screen-space draw or the sky. The variant comes from the draw flag `clipPlanes`
  (`ClipPlaneSets`, two bits of `forwardStateBits`), so a new path that resolves a forward or
  shadow variant for a mesh instance passes it or the draw is not clipped. Detail in
  ARCHITECTURE.md, material system.
- **A visibility range (`MeshInstance::setVisibilityRange`, `scene/visibilityRange.h`) is a
  level of detail, and its crossfade rides with the clipping planes.** The distance is from
  the camera to the centre of the instance's WORLD BOUNDS. The cull sweep drops an instance
  outside its range (a reused cull set keeps the answer, which holds because a camera that
  moved has a new frustum; `setVisibilityRange` bumps the `CullVersion`). Inside a fade band
  the draw takes `CLIP_LOD_FADE` (the third `ClipPlaneSets` bit, `VT_FEATURE_LOD_FADE`) and
  its signed fade in `MaterialUniforms::lodFadeParams.x` of the instance's copy of its block
  (`overriddenUniforms(material, cameraClip, &lodFadeDraw)`): f keeps the fragments whose
  blue-noise value is below f (fading out), -f those at or above 1 - f (fading in), so two
  levels meeting at one band split every pixel exactly once (`applyLodFade`, read without the
  opacity dither's gamma, offset by the camera's TAA dither jitter in `lodFadeParams.yz`, which
  both levels read alike, so TAA blends the crossfade; `Renderer::ditherJitterFor` gives the
  forward pass and the depth prepass the same offset, a shadow none). A draw drawn whole takes
  no fade variant, so a range costs an instance outside its bands nothing. A PER-INSTANCE range
  (`VisibilityRange::perInstance`, a hardware-instanced mesh) takes `CLIP_LOD_FADE_INSTANCED`:
  the instanced vertex entry measures each instance's origin from `lodViewerParams` (the pass's
  viewer) against `lodRangeParams` through `lodFadeAtDistance`, the shader twin of
  `VisibilityRange::fadeAt` (change both), collapses a hidden instance and hands the fade on as
  the flat `lodFade` varying; the CPU only culls or skips the variant for the whole mesh from its
  instances' bounds (`perInstanceVisibility`).
  Every depth-only pass applies it through `DepthOnlyShaders::lodViewer`: the prepass from
  its camera, a directional shadow from the camera it is fitted to, a local or bounded
  directional shadow from the frame's shadow-fit camera (`ShadowRenderer::lodViewer`, set in
  `cullDirectionalShadowsAndInstances`), so the shadow is that of the level the camera sees.
  A new path that draws a mesh instance owes the same cull and fade, or both levels draw
  whole. `tests/visibilityRangeTests.cpp` holds the coverage, the variants, the block, the
  cull and the shadow casters; `visibility-range` shows it.
