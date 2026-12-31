# Lights and shadows

Clustered lighting, the shadow atlas, spot, omni and directional shadows, cascades, PCF, PCSS, VSM, biasing, cookies and decals in the cluster grid.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **`cascadeBlend` is a FRACTION, as upstream, and 0 turns off both of its jobs.**
  It dithers the cascade pick from `cascadeBlend x` each cascade's end distance to
  that end (upstream's `ditherShadowCascadeIndex`, its hash included), and fades the
  shadow to lit by `smoothstep(cascadeBlend x distance, distance, depth)`; beyond
  the shadow distance nothing is sampled. It is not a WIDTH in world units (read that
  way, `shadow-cascades`' 0.1 is a 0.1-unit cross-fade, i.e. none). Note upstream's own
  JSDoc says 0.1 fades "the last 10%" while its
  shader, which the port follows, fades from 10% of the distance on. A dithered
  cascade pick must look the same whichever cascade a pixel lands in; if it shows
  as noise, force the pick to always and never switch and compare the three.
- **Under clustered lighting NO local light enters the main light array.** Every
  spot and omni is in the cluster grid and its shadow comes from the
  LightTextureAtlas; the main-array allocation clears `castShadows` when its two
  slots run out, so a clustered light routed through the array would lose its shadow
  past `ShadowParams::kMaxLocalShadows`. Only lights VISIBLE this frame take clustered
  atlas slots (the split follows their count), and `resetLightVisibility` clears every
  light's allocation each frame, so a culled light never keeps a rect another light now
  owns. A light enters the grid only with a dynamic or
  lightmapped mask (`clusterAdmitsLight`: a bake-only light must not light at runtime), and
  each draw accepts a clustered light only when the light's bits (`areaHalfHeight.w`) meet
  the one its mesh mask selects (`clusterParams2.y`: dynamic if the mesh has it, otherwise
  lightmapped). Clustered lighting is ON by default, as upstream,
  so a scene that needs the non-clustered path (PCSS local shadows) has to say
  `setClusteredLightingEnabled(false)`. A LAYER whose clustered light list is empty draws without
  the cluster loop: `renderForwardLayer` sets the `VT_FEATURE_LIGHT_CLUSTERING` frame switch from
  that list after building it (the shader preparation guesses it from any active spot or omni light
  rendering the layer), since the loop compiled in costs every fragment its registers with no light
  to find (`anti-aliasing`'s forward pass 0.41 -> 0.376 ms, frames bit-identical;
  `tests/clusterVariantTests.cpp`). Which area-light SHAPES clustered lighting supports is
  `LightingParams::areaLightRectEnabled` / `DiskEnabled` / `SphereEnabled` (all on): a light of a
  disabled shape is packed as PUNCTUAL (`buildClusterLightInput`, from `areaLightShapes()`), and the
  forward variants leave that shape's code out of the cluster loop (`VT_FEATURE_CLUSTER_AREA_*`,
  frame switches), so the packing is what keeps a disabled shape from reaching code that is not
  there. Clustered COOKIES come from a cookie atlas laid
  out like the shadow atlas (same slot rects, `RenderPassCookieRenderer` copies each
  cookie in when its light gets a slot AND whenever the cookie's content changed since
  the last copy: `Texture::uploadVersion` against `Light::cookieRenderVersion`, so a
  procedural or video cookie animates — `clustered-light-cookies`), and only while
  `LightingParams::cookiesEnabled` is set (off by default, as upstream).
  `LightingParams::shadowsEnabled = false` stops the atlas rendering AND the clustered
  lights sampling it (`buildClusterLightInput`); stopping only the rendering left every
  receiver on the last shadows drawn. A light of intensity 0 that casts a shadow stays in
  the forward light list (the cluster grid still drops it), so a shadow catcher catches
  the shadow of a light that lights nothing — upstream's documented shadow-only use. A cookie light takes an atlas slot whether or
  not it casts a shadow; a cookie-only spot gets its projection from
  `LightCamera::evalSpotCookieMatrix(light, viewport)`. As upstream, a clustered omni
  cookie ignores the light's rotation (the faces are world-aligned).
- **`LightingParams::atlasImportanceSizing` (off; DEVIATION, no upstream counterpart) sizes
  each clustered light's atlas slot by how much of the view the light covers.** Slots are
  LEVELS, power-of-two fractions of the atlas side (level 0 the whole atlas, never under 64
  pixels). A light asks for the level of its `maxScreenSize` (1 the whole atlas, one level
  per halving, an omni one level larger), kept until the coverage is three quarters of a
  level away (`Light::atlasWantedLevel`); when the requests exceed the atlas every light
  gives up a level at a time, and the area left goes back to the lights asking for most,
  those already holding the larger slot first (`LightTextureAtlas::importanceLevels`).
  Placement keeps a light where it is while its level stands (`placeLevels`) and lays
  everything out again only when the kept slots are in the way. Three things to know.
  (1) A light given a new slot is flagged `atlasSlotUpdated` (re-armed if one-shot, its
  cookie copied again) and `atlasSlotNeedsClear`: the clustered shadow pass then clears the
  WHOLE slot, since slots of other sizes left depth where this light's faces do not clear.
  Equal slots never move within a layout and are not cleared, which keeps their frames as
  they were. (2) Uniform levels reproduce the equal layout to a count, so a difference
  between the two modes is resolution: judge a shadow at NATIVE pixels, where a sharper one
  read as "missing" in a downscaled crop and cost an hour. (3) An authored `atlasSplit`
  wins over it. `VISUTWIN_ATLAS_IMPORTANCE=1` drives any example;
  `tests/lightTextureAtlasTests.cpp` holds the levels and the placement.
- **The clustered shadow atlas follows `LightingParams::shadowAtlasResolution` LIVE.**
  `LightTextureAtlas::configure` only records the values and runs every frame, right
  before `update()` in `ForwardRenderer::buildFrameGraph`; a changed resolution
  RESIZES the atlas texture and target in place (the ShadowMap wrapper the lights
  hold and the raw pointer the device binds stay valid, and each backend retires the
  old GPU image itself), bumps the version so every light is re-slotted, and re-arms
  the one-shot shadows for one render. Resizing is safe: toggling 512 and 2048 every
  five frames hangs neither backend. Configure it where it updates, not
  later in the frame: the first update creates the texture from whatever was
  recorded, and a configure that runs afterwards costs a 2048 allocation on frame
  one and a resize on frame two. `configure` CLAMPS the resolution to 64 (the smallest
  importance level) and the device's `maxTextureSize`, the cookie atlas to 4 and the same
  limit: a value from the property table or the C API is not range-checked on the way in.
- **The shadow atlas is cleared per RECT, never by the pass.** It holds one-shot
  shadows of static lights beside realtime ones, so a load-action clear would erase
  the former every frame; each face clears its own viewport with a depth-1 triangle
  under the depth test at ALWAYS (`clearDepthRect`). Its rects are top-left origin
  like every texture here, and an omni face is rendered 3 px wider than 90 degrees
  with the shader UV inset to match — port both halves or the tile edges bleed.
- **A local light's shadow camera has near = range / 1000** (`Light::localShadowNearClip`,
  upstream's), for spots and omni faces, clustered and not, and every lookup that
  reconstructs that depth takes the same value — the forward chunks AND the volumetric
  fog's local march (`RenderPassVolumetricFog`'s `omniDepth`), which kept 0.01 at first
  and read every omni light's fog as shadowed. A fixed 0.01 crushed an omni face's depth
  so close to 1 that the 0.2% relative bias came to a few float ulps; the Metal and Vulkan
  compiles rounded the compare differently and Vulkan speckled the walls nearest
  `clustered-omni-shadows`' lights (365 px off, now 22). The atlas contents were
  identical; read them back (`Texture::read`) before blaming the filter.
- **A PCF spot shadow takes NO depth bias in the shader, clustered or not.** Its perspective
  depth is crushed against 1 (near a thousandth of the range), so the whole scene spans a few
  thousandths of depth; upstream's uniform spot bias (`shadowBias * 20`, so 0.01 at an
  authoring value of 0.05) is many times that span and lights every fragment. Upstream biases
  these with hardware polygon offset (`shadowBias * -1000`, constant and slope), which the atlas
  pass and `drawLocalShadowFace` set; the uniform is read only by PCSS (and VSM has its own).
  What the shader applies is the receiver NORMAL offset (`ClusterLightData::shadowNormalBias`
  on the clustered path). With the uniform subtracted as well, `lights-non-clustered`' statue
  cast no spot shadow at all; `test/contact-hardening-shadows` matched throughout, being PCSS.
- **A spot COOKIE is an image, so its UV is NOT the shadow map's.** A shadow map is rendered
  top-origin and every spot shadow projection flips Y (`viewportProjectionBias`); a cookie
  sampled directly takes `LightCamera::evalSpotCookieTextureMatrix`, which undoes the flip, for
  a shadowed spot too (its shadow matrix drew the heart cookie upside down). The clustered path
  samples the cookie ATLAS, which its copy pass lays out in the shadow convention, and keeps the
  shadow matrix; `lights` (clustered) and `lights-non-clustered` both match upstream's heart.
- **A clustered OMNI receiver's normal offset is scaled by (1 - NdotL) and by the
  DISTANCE to the light** — upstream's `normalOffsetPointShadow`, on the GEOMETRIC
  normal; a clustered spot keeps the flat `N * normalBias`
  (`getShadowCoordPerspZbufferNormalOffset`). A torch mounted on its own wall lights
  that wall
  at ~90 degrees from tens of units away, where the flat 0.2 units is ~30x short of
  upstream's; the non-clustered omni path still applies NO receiver offset.
- **The X of dark wedges around each `ambient-occlusion` torch is the torch mesh's
  OWN shadow, not an atlas seam.** The light sits at the mesh's aabb centre, as
  upstream places it, and a live upstream frame shows the same four sectors.
  Diagnose a suspected seam by making the shader REPORT it — force the visibility
  to 1, then to 0, within a fraction of the face edge and see whether the artefact
  follows the zone (this X does not: its sectors extend to ~20% of the face) — and a
  suspected caster by turning off `castShadows` on that mesh alone (the X vanishes).
  The
  omni shadow term of a frame is the ratio of a capture with omni shadows on to one
  with them off, the same trick that recovers the raw SSAO texture.
- **One cluster grid per DISTINCT LIGHT SET, not one for the frame.** The local
  light list is per (camera, layer) — the gather filters on
  `LightComponent::rendersLayer` — so the grid has to be too.
  `Renderer::clustersForLightSet` keys pooled grids on an order-independent hash of
  the set, so two layers seeing the same lights still share one and it is still built
  once; `resetClusters()` drops the assignments each frame while the pool survives,
  because the cell buffers are too big to reallocate per frame. EVERY layer binds its
  own grid and params.

  ONE grid built from whichever layer renders first, with the whole block — BINDING
  INCLUDED — skipped for every layer after, lights a layer with a different light set
  by another layer's cells, and leaves a layer with NO clustered lights (which never
  reaches the branch that zeroes the params) lit by the previous layer's buffers. Both
  `clustered-lighting` and `clustered-spot-shadows` have exactly that shape: two
  distinct sets per frame, one of them empty.
  `Renderer::lightSetHash` is the key and `bindLayerClusters` the per-layer bind;
  `tests/clusterGridSharingTests.cpp` holds sharing, the pool and the zeroing, and fails
  with the grid shared frame-wide.
- **The cluster grid is sized from the LIGHTS alone, and a spot is bounded by its
  CONE.** `WorldClusters::update` takes no camera: the bounds are the union of the
  light AABBs, as upstream's `evaluateBounds` does. Bounds started from the camera
  (padded on every axis) make the grid a cube around the viewer wherever the lights
  actually are, with coarse cells and most of them empty. Bounding by the lights loses
  no lighting — the shader ignores any fragment outside the
  grid, and a fragment outside the union of every light's bound is outside every
  light's range by construction, which is exactly what `lightBounds.h`'s containment
  property guarantees.

  `spotConeAabb` is the exact bound of the spherical sector, from its support
  function, and is a DEVIATION in the tighter direction from upstream's transformed
  box. A range-sphere bound is about thirty times the volume at a 20-degree cone.
  `tests/lightBoundsTests.cpp` holds containment, tightness and monotonicity —
  a bound that is too small drops lighting and reads as a falloff, one that is too
  large reads as nothing at all, so neither is visible in a render.
- **Spot cone falloff is a SMOOTHSTEP between the two cone cosines**, and local
  inverse-squared falloff is `16 / (d^2 + 1)`, not `1 / d^2`. Upstream's `spot.js`
  and `getFalloffInvSquared` define both and both backends follow them. A squared
  linear ramp for the cone gives half the light at the middle of the penumbra,
  agreeing only at the two ends, and a bare inverse square makes a light at four units
  read a fifteenth of upstream. `getSpotEffect` lives beside `distanceAttenuation` in
  `common-material-flags` and both Vulkan call sites (non-clustered and clustered) use
  it; do not spell the cone a second time.
- **Spot cone angles are HALF-angles** (upstream: `cos(outerConeAngle * DEG_TO_RAD)`,
  shadow and cookie cameras use `fov = outerConeAngle * 2`). Do not halve them
  again in `rendererForwardLights.cpp` or `worldClusters.cpp`.
- **An omni light's shadow casters are classified ONCE for all six faces**, in
  `omniShadowCasterClassification.cpp`, before the frame graph runs; each face pass
  then draws `LightRenderData::visibleCasters` with no culling of its own. The
  classification relies on the face cameras looking down +X, -X, +Y, -Y, +Z, -Z in
  that order. Nothing in `LightCamera::pointLightRotations` announces that — it is
  six Euler triples — and reordering them would still render six shadow maps, just
  with casters on the wrong faces. `tests/omniFaceAxisTests.cpp` is what holds the
  order; if it fails, fix the table or rewrite the classification, do not adjust
  the test.
- **A caster can be for one light only** (`MeshInstance::setOnlyLight`): a stand-in whose
  shape depends on where the light is, such as a volume's. Every caster list, and the
  passes' own collection, asks `castsFor(light)`. The pointer is only compared.
- **Every shadowed local light culls from ONE caster list a frame, and its passes draw
  the lists that cull prepared.** `ShadowRendererLocal::cullLocalLights` collects the
  scene's casters once (`collectLightIndependentShadowCasters`: the collector, then
  `visible()` and the caster rules that depend on no light, with each caster's bounds
  copied beside it), and per light keeps what its faces see — an omni through the
  six-face classification, a spot through its cone's frustum — in
  `LightRenderData::visibleCasters`, stamped with the frame's `renderVersion`, as the
  directional cascades are. Collecting or filtering per light is a sweep of the whole
  scene per light for the same list every time (64 shadowed omnis over 5,000 casters
  spend more than half the frame there). Only a light whose shadow renders this frame
  (`needsShadowRendering`) is culled; `drawLocalShadowFace` draws a list stamped for its
  frame and otherwise collects and culls for itself, so a list is never used stale (it
  holds raw pointers). The per-light test must stay the one the pass would make, on the
  same frustum: `tests/localShadowCasterTests.cpp` holds a spot's list against that
  reference in both lighting modes. The work is counted in `cullTime`.
- **A non-clustered omni shadow cube holds its faces UPSIDE DOWN, and every read of it
  reflects the lookup to match** (`omniShadowCubeDir` in `forward/forward-fragment-head.slang`,
  inside every cube `shadowDepthRead` / `shadowCompare`). The face cameras
  (`LightCamera::pointLightRotations`) roll the faces 180 degrees for a target with its origin at
  the BOTTOM (upstream's WebGL); with row 0 at the top here, each face's rows run against the
  hardware's t axis, and read as they were the cube answered with the direction mirrored across
  the face's horizontal centre line: every non-clustered omni shadow landed mirrored (a caster
  beside the light threw its shadow toward the wrong side), on both backends, while the
  clustered path, which maps the faces itself, was right. A vertical mirror is not a rotation,
  so the table cannot fix it; the reflection (y on the X and Z faces, z on the Y faces) keeps
  the face. `tests/omniFaceAxisTests.cpp` holds the rendered layout against the hardware's and
  the reflection against both: change the table and the reflection together. Check with
  `VISUTWIN_LOCAL_LIGHT=...,1,0,0` against `...,1` on an asymmetric caster: the two paths'
  shadows must land in the same place. The mirror also hid a second bug: the PCSS omni blocker
  search compared a face's AXIS distance with the receiver's RADIAL one
  (`pcssCubeStoredToLinear` now takes the direction), which shadowed the ground everywhere but a
  disc under each face's centre.
- **Omni shadow bias is applied to the receiver's DISTANCE, before the perspective
  projection** — a fixed post-projection offset erases omni shadows entirely at
  ordinary light ranges, since cubemap shadow depth is crushed against 1.0. The cubemap
  (non-clustered) path pulls the receiver in by 0.2% of its own distance
  (`omniShadowParams[2]`); a CLUSTERED omni, and the volumetric fog's local march over the
  same atlas, by the light's shadow bias as a fraction of the RANGE (`-Light::shadowBias()`
  x range, 0.0005 x range at the default), upstream's distance-over-range bias. Taken as a
  fraction of the receiver's distance instead, it was 20-100x too small near a long-range
  light and ground seen at a grazing angle in a side face shadowed itself in concentric
  square bands (`render-to-texture`, range 200 at 2 m).
- **A projected decal is an ENTRY of the cluster grid, not a draw** (`DecalComponent`, an
  original feature; register `DecalComponentSystem`). `renderForwardLayer` gathers the layer's
  decals (`gatherClusterDecals`: active, on the layer, in the view frustum, by `priority` then
  creation) into the layer's grid AFTER its lights (`WorldClusters::update(lights, decals)`), and
  the surface chunk lays them on the albedo and the normal right after normal mapping
  (`applyClusterDecals`, `forward/common-decals.slang`), under `VT_FEATURE_CLUSTER_DECALS`, a frame
  switch set per layer (`ProgramLibrary::setClusterDecalsEnabled`, in `forwardFrameBits`) and
  dropped for a material with `StandardMaterial::setReceiveDecals(false)`. Five things bind.
  (1) A decal entry has a NEGATIVE range and mask bits 0: the light loop skips it by the mask,
  the decal loop skips everything with a range of 0 or more. A new reader of the cluster entries
  owes the same test, or it lights the scene with a decal's packing (layout in
  `WorldClusters::ClusterDecalData`). (2) Lights and decals share the 255 entries a cell's byte
  indices can name, lights first. (3) The images are read with EXPLICIT gradients taken before
  the cell loop (`SampleGrad`): an implicit-LOD read inside it takes undefined derivatives. (4) A
  decal is applied only under clustered lighting, and only where a grid is bound: a layer with
  decals and no clustered light binds one for them, with the light loop compiled out. (5) The
  shader preparation guesses the switch from `layerMayHaveDecals`, as it does the cluster loop's.
  The textures are borrowed (raw, through their bindless lanes): keep them alive while the decal
  draws, and clamp their addressing, or an image wraps in from its opposite edge.
  `graphics/clustered-decals` shows it, `tests/clusterDecalTests.cpp` holds the packing, the
  cells, the variants and the order.
- **Every caster sweep goes through `collectShadowCasters`, and it takes the
  CAMERA.** Batch mesh instances belong to no `RenderComponent` — `BatchManager`
  registers them straight with the scene layers — so a hand-written sweep of the
  engine's render components misses them. A directional FIT and PASS with their own
  sweeps disagree about exactly that: the fit sizes the shadow map's depth range to the
  unbatched scene while the pass draws batches into it, so a batch outside that range
  is clipped out of the map and its shadow is simply absent (`graphics/batching-dynamic` shows
  it). The camera argument filters components by layer, and a caller that fits or
  draws for one camera must pass it. Two sweeps of the same thing drift; use the
  collector.

  **A directional cascade's pass draws the list its fit prepared**
  (`LightRenderData::visibleCasters`, stamped with the frame's `renderVersion`).
  `ShadowRendererDirectional::cull` collects the scene's casters ONCE per (light,
  camera), applies the camera-independent caster rules once, takes each caster's bounds
  once beside it (`ShadowCasterBounds`), and per cascade tests them against the FITTED
  frustum. It must be the fitted frustum, not the wide one the
  fit sweeps with: that camera sits a million units back and its side planes are good
  to about a tenth of a unit, which on a large frame disagrees about a few casters on a
  cascade edge (reusing the wide-frustum list is faster and draws casters too few). A
  list stamped with another frame is not used (it holds raw pointers); the pass then
  collects for itself. `ShadowCasterComponentFilter` resolves the camera's component
  once per sweep rather than searching every camera for every render component
  (`shouldRenderShadowRenderComponent`).
- **A depth-only draw sets the caster's cull mode itself** (`drawDepthOnly` →
  `resolveCullMode`, the material's cull with the node's scale flip, upstream's
  `setupCullModeAndFrontFace` in `submitCasters`). Otherwise shadow and prepass draws
  inherit whatever the previous draw left on the device: the default on the very first
  frame, the last full-screen quad's CULLFACE_NONE on every frame after. That is
  invisible with realtime shadows (every frame is the "after" case) and freezes the odd
  frame into every one-shot shadow. The tell for this class
  of bug is "the first frame differs from every later one" — re-arm the one-shot at
  frame 2 (`setShadowUpdateMode(THISFRAME)`) and compare; and read the shadow map
  back (`Texture::read` on the atlas) rather than the lit frame, converting the
  crushed perspective depth to distance before looking at it.
- **Two directional lights per layer can be shadowed, and a light may only be
  shadowed through its OWN slot.** DEVIATION: upstream samples every directional
  caster's map; here `ShadowParams::directional[kMaxDirectionalShadows = 2]` holds
  each shadowed light's map, cascade palette, distances and biases, the renderer
  gives the first two directional casters slots 0 and 1 (`shadowMapIndex`, which the
  shader reads from the light's `coneParams.w`), and clears
  `castShadows` on any further one with a one-time warning. The FILTER is chosen
  per shader variant (`VT_FEATURE_VSM_SHADOWS` / `PCSS_SHADOWS`), so a light whose
  shadow type differs from slot 0's is refused the same way. Slot 0 has the base
  uniforms; slot 1 is an appended block of the same layout (`dirShadow1*`) and one function
  evaluates either (`sampleDirectionalShadow(slot, ...)` in `forward/common-shadow-vsm.slang`,
  called with a LITERAL slot, see the single-source section). Metal binds slot 1's map at
  texture 35 (and both maps again at 39 / 40 as VSM moments); on Vulkan BOTH maps are
  separate images (scene set
  bindings 1 and 22) read through the shared samplers at 12 (linear, for EVSM) and
  13 (nearest, for depth), which costs no combined sampler. Check it with
  `VISUTWIN_FILL_LIGHT=35,30,1.5,1` on `ambient-occlusion`: the fill's own shadow term
  (about -2.48 counts mean) agrees between Metal and Vulkan, with the building's shadow
  the same shape on both. Expected noise: PCSS on `shadow-cascades` on Vulkan has about
  fifty isolated pixels of 3.3M off by up to 48 counts — a blocker-search threshold
  flipped by the SPIR-V compiling differently, NOT the sampler (anisotropy and LOD clamp
  are ruled out). A test light needs a valid shadowMapIndex (not -1) and nonzero
  cascade distances, as `vulkanSmoke`'s shadow-catcher step sets.
- **A depth-only Vulkan pipeline honours the bound `DepthState`'s compare function.**
  Forcing `LESS_OR_EQUAL` in `vulkanRenderPipeline.cpp` whenever the pass has no colour
  attachment silently turns the clustered atlas's per-rect clear (`clearDepthRect`: a
  depth-1 triangle under ALWAYS) into a no-op wherever a caster has written before, so
  shadows from every past position of a moving spot light accumulate, while every
  static scene renders identically either way. The golden set includes
  `clustered-spot-shadows` to catch it. When a pipeline ignores a state the engine set,
  the bug is invisible until something depends on the non-default value.
- **Vulkan PCF is Metal's comparison sampler done by hand, and must stay so.** Metal reads
  every depth shadow map through a LINEAR comparison sampler (four texels compared, the
  results bilinearly blended), and upstream's PCF1/3/5 are one, four and nine such taps.
  Vulkan binds no comparison sampler (MoltenVK's sampler limit), so `shadowTap` /
  `directionalShadowTap` GATHER the four texels at the corner they share and blend the
  comparisons by a fraction computed in the shader, and `pcf3x3Taps` / `pcf5x5Taps` are
  upstream's kernels, shared by the directional, local and clustered-atlas paths. Vulkan
  once compared 9 or 25 texels with uniform weights: every shadow edge a
  staircase of whole texels, invisible at small texels and plain where a texel covers
  several pixels (`graphics/batching-dynamic`'s 150 m shadow distance: 14k pixels off by up to 107
  counts; now none above 6, and every golden case agrees across backends to a few
  counts). Gather at the shared CORNER, not at the tap point: there the hardware's
  sub-texel rounding cannot pick a different 2x2 block from the one the weights assume.
  PCSS keeps its point taps on both backends.
- **Directional PCSS never filters narrower than 1.5 texels** (DEVIATION, in
  `getShadowPCSSDirectional`), the footprint of the default PCF3 kernel. Contact hardening
  shrinks the radius with the caster-receiver gap, and its taps are nearest-filtered steps,
  so a caster millimetres above its receiver drew its shadow-map texels as hard-edged
  squares (bristles and a dithered wing membrane over a fly's body, visutwin-robotics'
  fly demo). A scene that relies on the floor also needs a normal offset of a couple of
  texels on curved receivers lit at a grazing angle, or those taps shadow the surface with
  itself in contour rings. No golden case reaches directional PCSS by default.
- **A directional VSM bias is `vsmBias / (cascade-0 fitted far / 7)`**, the spot rule over
  the fitted depth span; passed raw, it is a variance floor several times too large.
- **A VSM SPOT stores distance / range, not depth, and an omni light asking for VSM
  gets PCF3** (upstream both). `Light::resolveShadowType` falls back with a one-time
  warning and `Light::setType` re-resolves the kept request. A spot's VSM pass (its own
  map, non-clustered only; the clustered atlas is depth-only) writes EVSM moments of
  `distance(light, p) / range`, which the shadow fragment recovers from the pass's own
  VIEW-PROJECTION (`shadowDistanceRatio`: the light is where clip x, y and w vanish, the
  far plane comes from row 2) — perspective depth at near 0.01 is crushed against 1 and
  the exponential warp has no precision left there. So Metal binds the scene block to
  the FRAGMENT stage too (buffer 1) and Vulkan's push constants are visible to it. The
  receiver compares its own distance / range less 0.0002 with the variance bias
  `vsmBias / (range / 7)` and NO normal offset (`localShadowPcss.w` flags the slot). On
  Metal the moments map cannot sit in a `depth2d` slot: it binds at 37 / 38 and 11 / 12
  stay empty; Vulkan reads it through bindings 2 / 3 with the linear sampler.
- **A shadow pass must not take its variant from a scene-wide switch set by the
  FORWARD pass.** `renderForwardLayer` sets ProgramLibrary's feature switches (VSM,
  PCSS, cookies, local shadows ...) when the forward pass executes, which is AFTER
  that frame's shadow passes. Were `getShadowShader` to read the VSM switch, the first
  VSM shadow any light renders would use the depth-only variant and write no moments; a
  realtime shadow is right one frame later, a ONE-SHOT one stays blank for good —
  zeros on Vulkan, uninitialised private memory on Metal, so the backends disagree. The
  caller passes `vsm` from the light it renders (`DepthOnlyShaders::vsm`). Anything a
  shadow or depth pass compiles must
  come from its own light or pass, never from state the forward pass leaves behind.
  Diagnose this class by reading the map back (`Texture::read`) on frame 1 and after a
  one-shot re-arm at frame 2: a map that is only right the SECOND time is a first-use
  bug, and realtime updates hide it.
- **A light's cascade RECTS come from its cascade COUNT, set in the constructor as well as
  the setter** (`Light::directionalCascadeLayout`). `setNumCascades(1)` returns early on
  an unchanged count, so with the count defaulting to one, a rect member initialised
  with the four-cascade 2x2 grid renders every directional shadow that never sets a
  count into ONE QUADRANT of its map: half upstream's resolution.
  `input-events`' ground acne is the scene (a 200 m caster ground), and a LIVE upstream
  frame at the same size has it too, matching ours number for number (ground mean
  93.63, std 3.45, range 86-99); a halved map breaks that match. Compare against a LIVE
  upstream frame
  at matched size before calling a thumbnail difference a bug: a 320 px thumbnail averages
  stripes a few pixels wide to nothing. `tests/shadowMapInvalidationTests.cpp` holds the
  default rect.
  The general rule: a setter that returns early on an unchanged value NEVER RUNS for the
  default, so anything it derives must also be derived at construction, from the same
  function; a dirty flag that starts false is the same trap.
- **A directional light with SHADOW BOUNDS is fitted once a frame under the NULL camera**
  (`Light::setShadowBounds`, `Renderer::cullBoundedShadowmaps`, `_cameraDirShadowLights[nullptr]`),
  and every per-camera lookup of its fit (`directionalFitCamera`, `shadowMatrixPalette(camera)`,
  `shadowCascadeDistances(camera)`) redirects there while the bounds are set. Its pass runs
  before the frame's FIRST camera draws, and its face's viewport is an inset rect, not
  `cascadeViewports()`: anything that reads a directional face's rect takes
  `LightRenderData::shadowViewport`. Code that sizes or loops over a directional shadow's
  cascades reads `shadowCascadeCount()` / `usesCascadeBlend()`, never `numCascades()` /
  `cascadeBlend()` alone (one map, no blend, no distance under bounds). Detail in
  ARCHITECTURE.md, directional shadows.
- **A REALTIME directional shadow is fitted and rendered PER CAMERA; a one-shot or
  static one has ONE fit.** Each light has one shadow atlas and one live palette, so
  `Renderer::cullShadowmaps` keeps every camera's palette and cascade distances in that
  camera's `LightRenderData` (`Light::storeDirectionalFit`), `ForwardRenderer` adds a
  camera's directional shadow passes right before its FIRST render action
  (`addDirectionalShadowPasses`), and lighting and volumetric fog read the drawing
  camera's fit (`Light::shadowMatrixPalette(camera)`, `directionalFitCamera`). The atlas
  is reused camera after camera, in frame order. The designated camera
  (`selectShadowFitCamera`: the presentation camera, or a lightmap bake's) fits every
  directional shadow; other cameras fit only REALTIME lights that light one of their
  layers, because a one-shot or static shadow is rendered once and every camera must
  sample the fit it was rendered with. With one fit for all, every camera but one
  sampled the map with another camera's matrices: `graphics/reflection-cubemap`'s six
  capture faces saw the whole floor in shadow.
- **The default is ONE shadow cascade, as upstream.** A one-shot directional shadow
  is unusable with more than one: the receiver picks its cascade by VIEW depth, so
  moving the camera carries the scene into cascades whose maps were fitted once to the
  near slices of the original view — zooming into a multi-cascade `ambient-occlusion`
  loses every directional shadow and zooming out brings them back. A scene that wants
  cascades sets them, and then must not use one-shot
  directional shadows with a moving camera (upstream has the same limit).
- **`shadowDistance` sets the shadow TEXEL, and a smeared or popping character
  shadow is a texel problem before it is a bias problem.** The one default cascade
  spans the camera frustum out to the shadow distance, so the ortho radius is about
  the distance and the texel is `2 * radius / resolution`: 100 m at 2048 is a 10 cm
  texel, and a 1.8 m character's legs are one texel wide and pop as it moves.
  `animation/locomotion` follows upstream's `locomotion` at 16; max(radius * 4, 100) makes
  its shadow a faint smear. Ablate before blaming the engine — that scene's big white
  zigzag survives a receive-only floor, a 16 m distance and a maximal bias, because it
  is the logo in `playcanvas-grey.png` stretched over the floor exactly as upstream
  shows it. Keep the distance a few
  multiples of the camera distance to the subject, or scale it with the camera as
  the fly demo does.
  A second cascade is not a free sharpening: the atlas splits into 2x2 quadrants,
  so every cascade renders at HALF the resolution, and the subject has to fall in
  the near one to gain anything: two cascades at distribution 0.5 split
  `animation/locomotion` at 4 m and put its 5 m character in the far cascade, with a softer
  shadow (3 cm texel vs 1.7). Reach for a cascade when the far one must cover far
  more floor than the subject needs, not to fix the subject.
- **A directional receiver's shadow depth is SATURATED, never range-tested.** The
  shadow camera's near and far are fitted to the CASTERS every frame, so a
  receiver that is not a caster — a ground plane, or any surface further along the
  light than the last caster — projects to z > 1. Rejecting that z and lighting the
  fragment (a) leaves a receiver-only ground with no shadow at all, and (b) where the
  fit ends INSIDE a shadow, cuts it off along a straight line that moves with the
  casters' bounds — a hard edge that flickers as an animated caster moves (the fly
  demo's body shadow). Clamping z to [0, 1]
  is upstream's `getShadowSampleCoord` for an ortho light: 1 compares lit against
  the cleared map and shadowed against any caster in front, and EVSM's cleared
  texels already synthesise lit moments. Keep the UV test. A ground plane may
  be receiver-only, which it should be: a huge caster inflates the fitted range
  into whole-plane acne (PCF) or blown-up penumbras (PCSS). Diagnose a suspected
  recurrence by the shape — a shadow with a STRAIGHT edge that is not any
  caster's silhouette is the far plane.
  `setShadowNormalBias` is in WORLD units: 0.1 on a 0.3 m subject lifts every floor
  receiver 6 cm and starts the leg shadows away from the feet. Size it to about one shadow
  texel of the scene.
