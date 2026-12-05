# Open items

Known gaps, deferred parity work and queued items.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Open items

- **The VRAM figure is a LOWER BOUND, and a storage buffer is counted as `sb`, not `vb`.**
  All five buckets (`tex`, `vb`, `ib`, `ub`, `sb`) are live. `ub` is the uniform memory
  a backend
  owns — its per-frame rings, every frame in flight included — which each backend reports at
  frame start (`GraphicsDevice::setBackendBufferVram`), since a ring only grows there. `sb`
  is every `VertexBuffer` once it is bound as STORAGE (`VertexBuffer::markStorageUse`: a
  `Compute` buffer parameter, a particle, splat or storage draw, and the splat buffers at
  creation; its bytes move out of `vb`), plus Metal's cluster light and cell buffers. The
  HUD's compact VRAM is upstream's `vram.totalUsed`, all five summed. The texture
  figure is CONTENT size from `TextureUtils::calcGpuSize`, fixed at construction, so
  it counts no driver padding and under-counts any texture whose mips are generated
  on the GPU afterwards (`setMipmaps` does not move `_numLevels`). That is a stable
  under-count, not a drift — the same figure is added and subtracted — but nothing
  may present this as an exact allocation total. The HUD's compact view labels
  the sum `VRAM`, as upstream labels its `vram.totalUsed`, and it is that same
  lower bound; the detailed sizes split it into textures, geometry (vb + ib) and
  buffers (ub + sb).

  The `texShadow` / `texAsset` / `texLightmap` SPLIT is live too, and the three
  sub-buckets DELIBERATELY DO NOT SUM to `tex`. A texture joins one
  only where its creation site sets `TextureOptions::profilerHint`: the parsers
  (glb/obj/assimp), the four texture-asset paths in `asset.cpp` and the font atlas
  are ASSET; `ShadowMap::create` (depth map and VSM blur temp) and the clustered
  shadow atlas are SHADOWMAP; both lightmap bakes are LIGHTMAP. Everything else —
  render targets, the post-processing chain, env atlases, area-light LUTs,
  reflection probes, scene grab — stays `TEXHINT_NONE` on purpose, because it is
  none of those things. Nothing on screen shows the split today; anything that does
  must show the remainder as "other" rather than let a subtraction that does not
  balance read as a bug. **Add the hint when you add a texture creation site**, or its
  bytes land only in the undifferentiated total.
- **Under MSAA the sampleable scene depth is the PREPASS's texture, not an
  attachment of the scene target, so a resize has to resize it by hand.**
  `RenderPassCameraFrame::frameUpdate` resizes the scene target from the device
  size and must resize `_sceneDepthTexture` with it: left at the original window size
  while the prepass target is rebuilt around it, SSAO samples a small depth at
  full-window coordinates and the whole frame turns dark and streaked once the window
  grows wide enough. A window STARTED at the large size is always right; that
  difference is the test for any resize bug: resize at frame 30 and diff against a run
  started at
  that size, expecting zero differing pixels. Log the sizes every pass sees
  (target, source texture, device) rather than reasoning about which object a
  resize reaches.
- **The SSR march samples the colour grab at LOD 0, point-samples the depth,
  bisects to the crossing and reaches 0.4 of the camera range.** All four in both
  chunks. The colour grab is MIPMAPPED and the fetch sits behind a data-dependent
  loop, so an implicit LOD takes undefined derivatives and reads the coarsest mips:
  every reflection becomes the scene's average, boxes turn into blobs and a thin
  pillar vanishes (the light-cookie trap again). The depth tap is a silhouette test
  and must be nearest (Vulkan's head binds `nearestClampSampler`). A hit accepted at
  the coarse sample sits up to a step past the intersection, so the crossing is
  bisected six times and the thickness judged at the refined point, with a rejected
  silhouette jump continuing the march instead of ending it. A fixed reach in world
  units cuts a tall pillar's reflection short and reflects nothing across a large
  hall; the reach is 0.4 x (far - near) in 48 steps, thickness 1.25 steps. With the
  pillar oracle the reflection runs the pillar's full height on both backends,
  contiguous at the base, mean sideways deviation under a pixel. A ROUGHNESS CONE picks
  the colour mip: the GGX lobe's half-angle is taken
  as roughness^2, its footprint at the hit is tan(cone) x hit distance, converted to
  grab pixels by the focal length (the view-projection's clip-y row length x half the
  grab height, since V's rows are unit) over the hit's depth, and log2 of that is the
  LOD — so a rough floor blurs its reflection instead of fading it, and only
  roughness above 0.7 fades. Reference, the pillar on the mirror floor at gloss
  0.98 / 0.8 / 0.6: floor high-pass energy about 4.4 / 3.4 / 2.4 while the pillar's
  own stays put, Metal and Vulkan within 3%. Still true: objects thinner than a step
  can be skipped.
- **A camera frame owns BOTH grabs.** `CameraFrameOptions::sceneDepthMap` (from
  `CameraComponent::requestSceneDepthMap`) gives the frame a `RenderPassDepthGrab`
  with an explicit source, its offscreen scene target, placed beside the colour
  grab; either request splits the scene pass at the grab layer. Under MSAA the scene
  target's depth is an internal multisampled buffer no copy can read, so the frame
  publishes its PREPASS depth texture as the grab map instead; the depth request is a
  depth consumer itself, so it renders the prepass (until 2026-10-21 it did not, and a
  depth request under MSAA with no other consumer warned and left SSR with no depth).
  Without a depth grab in the frame, SSR under any post-processing does nothing on
  either backend. The standalone `RenderPassDepthGrab` publishes the scene depth in
  `before()` for the depth-layer flow; with a source set it only copies. Check with
  `VISUTWIN_SSR_FLOOR` under a camera frame: on the old `post-processing` scene (before its
  2026-11-04 redesign into the area-lights room) the floor's SSR on/off difference was ~10.8k
  pixels on both backends and both paths, Metal and Vulkan agreeing on the floor mean to 0.1;
  re-measure on the new scene.
- **UI not ported yet**: right-to-left text, XR select events and grapheme clusters (emoji
  sequences are several symbols). The twenty-two UI examples
  (`user-interface/text`, `user-interface/text-markup`, `world-to-screen`, `user-interface/buttons`, `world-ui`, `input-events`,
  `screen-scaling`, `user-interface/panel`, `text-justify`, `text-typewriter`, `masking`, `layout-group`,
  `scroll-view`, `common-widgets`, `anchors`, `image-fit`, `drag-and-drop`, `render-to-image`,
  `text-auto-font-size`, `user-interface/custom-shader` — upstream's user-interface/custom-shader — and
  `user-interface/particle-system` — user-interface/particle-system — and `text-localization`) port
  upstream's CURRENT versions; `text-emojis` is not ported yet (it draws with upstream's
  `CanvasFont`, a system-font rasteriser this port does not have).
- **Example coverage gaps.** Nothing exercises: SH light probes (drive them with
  `VISUTWIN_AMBIENT_SH`), SSR (drive it with `VISUTWIN_SSR_FLOOR`), detail
  normals (upstream's `test/detail-map` cannot be ported faithfully — it toggles
  diffuse, normal and AO detail maps and only NORMAL exists here), fog of any
  type, or sheen. The last two mean a change to those paths has to be driven
  deliberately to be seen at all. Iridescence is driven:
  `reflection-planar-blurred`'s lenses (`SunglassesKhronos.glb`) carry it, and match
  upstream's thumbnail.
- **The cluster loop owes every material term the main light loop has.** With clustered
  lighting the default, every spot and omni light is shaded in
  `forward/forward-fragment-clustered.slang`, not the main loop. Direct clearcoat uses
  `ccNormalW` and the gloss-mapped `ccAlpha2`, not the base normal and the
  material's flat coat roughness. `ccNormalW` is the FACE normal (or the coat's own
  normal map in the geometric frame), never the base normal map: the coat is a layer of
  its own, so a coat over a bumpy base reflects smoothly (`materials/clear-coat`'s "Base normal
  map" row). Check with `VISUTWIN_LOCAL_LIGHT=6,2,1,3,15` on
  `materials/clear-coat`: the light's contribution matches between backends to 0.00 counts on
  average. Sheen, iridescence and Oren-Nayar
  under a local light are ported line for line from the main loop but no example drives
  them. When a term lands in one light loop, add it to the other (main, cluster). An area
  light's LTC terms are helpers in `common-ltc`, which both loops call.
- **Clearcoat composes as upstream's energy-conserving
  `lit * (1 - Fc * cc) + (ccDirect + ccReflection) * cc`, with a clearcoat IBL
  reflection, on both backends**, and the three clearcoat maps are on both. A glTF coat's
  strength is a QUARTER of its `clearcoatFactor` (`applyClearcoat`, a reproduced upstream
  workaround); passed through whole, ClearCoatTest's coated column read ~10 counts brighter
  than live upstream's while the base and coat inputs each matched. A SEPARATE
  image read through a shared sampler must be filtered EXACTLY as the per-texture
  sampler would filter it — check anisotropy, not just filter and wrap — or every
  oblique surface diverges by backend (a smooth map such as the parallax height map
  hides it; a ribbed coat normal map shows it). Reference: `materials/clear-coat` on Vulkan reads
  a mean absolute difference of 0.002 counts against Metal on the whole 900x700 frame,
  with 12 pixels above 8 counts — isolated specular glints.
- **Parity gaps porting met, deferred:** (1) a UI image or sprite whose texture is NOT
  flagged sRGB is drawn undecoded upstream (its elements share a material compiled for an sRGB
  default texture and swap the real one in per draw, so neither the hardware nor the shader
  decodes it); here every colour texture is decoded with the exact sRGB curve, which is what
  upstream's MATERIALS do with an unflagged 8-bit map, and what its sRGB-flagged textures come out
  as (measured under the old pow 2.2 decode, the UI sweeps matched at image-fit 0.30; re-measure
  since the switch to the exact curve on 2026-11-04). Audited 2026-10-13: of the ported examples only `texture-copy` shows an unflagged
  texture in an image element (its thumbnails read lighter upstream, by exactly one decode);
  every UI atlas is flagged (`uiAtlasData.srgb`), and no port uses an unflagged colour map in a
  material. A BASE COLOUR or EMISSIVE map in a float format (half, float, BC6H) is linear, as
  upstream's: it compiles `VT_FEATURE_BASE_COLOR_MAP_LINEAR` / `_EMISSIVE_MAP_LINEAR` and skips the
  decode (`render-pass-procedural-texture`, `render-pass-shader-quad`); the other colour maps
  (sheen, specular colour ...) still decode any format. (2) No `CanvasFont` (`text-emojis`, `element-colors`,
  `element-states`). (3) `.basis` files do not load (libktx reads KTX2 only; `texture-basis`
  ships KTX2 re-encodes). (4) A custom shader material gets no skin or morph variant
  (`shaders/shader-hatch`). (5) `test/texture-copy-read-layered` is not an example: its checks are
  `tests/textureCopyTests.cpp` (`gpu`), except its sRGB mip filtering (no sRGB formats here) and its
  float32 mip exactness at odd sizes.
- **Queued — none a correctness bug:** the
  binding footprint exceeds WebGPU's defaults (Metal 47 texture slots, Vulkan 8 sets). The
  parsers derive tangents through one `generateTangents` / `tangentFromNormal`
  (`packedVertex.h`), whose sign rule is opposite to `calculateTangents`; glTF animation
  tracks keep file order (`AnimTrackList`). Measured
  and dropped (`VISUTWIN_CPU_STATS` plus `sample`): the per-(camera, layer)
  culling sweep is at most 0.1 ms a frame even at 2,173 draws; `renderForwardLayer`'s own
  per-sublayer work is under 2% of the main thread; the graph build and its allocations
  do not register; Vulkan's set 4 per skinned draw and a variant-sorted caster list
  have nothing to act on in any shipped scene. A radix sort of the opaque draws (upstream's
  for its comparator sort) is SLOWER here: draws arrive in creation order, nearly grouped,
  where `std::stable_sort` takes 0.025 ms at 5,461 draws (0.6% of render) and a radix sort
  about 6x that; it wins only on shuffled lists. Revisit them only with a scene that shows
  them in a profile. GPU, measured and dropped on `anti-aliasing`'s forward pass (2026-11-12,
  alternated runs, whose noise is about +/-0.02 ms): reading a material map through the
  bindless table against binding it directly (no difference); reading a glTF ORM texture once
  for occlusion and metal-rough instead of through two lanes (no difference: the second read
  is a cache hit); compiling out the runtime-gated fog, non-directional light code, second
  directional shadow slot, tone-mapping tail and in-shader sRGB decode (under 0.02 ms
  together). The 16x anisotropy costs about 0.02-0.03 ms over upstream's 1x. What is left of
  the gap to upstream's forward pass (~0.07 ms there) is spread thinly over the shader.
- **The ambient diffuse is scaled by `(1 - specularity)` on both backends**, right
  where upstream's `litForwardBackend` does it after `addAmbient`: per channel, F0 in
  either workflow, only when the material renders specular, and only on the ambient
  irradiance (a lightmap that replaces it is not scaled, nor is direct light).
