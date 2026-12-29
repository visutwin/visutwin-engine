# Camera frame and post-processing

The rendering pipeline's post-processing order, camera frame passes, quad passes, depth taps, TAA, depth of field, motion vectors and blur, contact shadows, SSR, grab passes and refraction.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Rendering Pipeline

Forward PBR renderer with frame graph:
`Engine::render()` -> `ForwardRenderer::buildFrameGraph()` -> `FrameGraph::compile()` -> `FrameGraph::render()`

**Compose pass effect chain** (upstream's order): **fringing** → CAS → DOF → SSAO →
bloom → **color enhance** → **color grading** → tonemap → **3D color LUT** →
vignette → gamma. Configured via
`CameraComponent::RenderingSettings` → CameraFrameOptions → RenderPassCompose →
ComposePassParams. The colour settings (vignette, fringing, grading with its CHANNEL MIXER,
enhance, LUTs) are
ONE struct, `ComposeColorSettings` (`scene/graphics/composeColorSettings.h`), which both
settings structs derive from and the compose pass takes whole: a new one is a field
there plus its line in `RenderPassCompose::packUniforms`, not a copy at every hop. A new
STAGE also gets a switch bit (`composeSwitches` in `composeShaders.h` and the matching
`kComposeSwitch*` in `compose.slang`): the compose program is specialised per combination of
stages, and a stage gated on its uniform alone costs every frame its registers.

- Grading's channel mixer (`gradingMixerRed` / `Green` / `Blue`, each output channel's weights
  of the three input channels, the identity by default) runs FIRST inside the grading, in linear
  HDR, with the tint folded into its rows by `RenderPassCompose` (so the shader carries nine
  weights and no tint); being linear its result does not depend on the exposure, so it works the
  same under auto exposure. The identity mixer with a white tint packs exactly the former frame.
  `post-processing`'s N key steps through upstream's presets.
- DOF runs BEFORE SSAO. Occlusion multiplies the already-defocused colour and is
  not itself blurred, so it keeps full strength out of focus; the other way round
  the defocus washes it out with everything else. Where DOF is not blurring the
  order cannot matter, which is the check that says a change here landed: the
  in-focus part of the frame must come back bit-identical.
- **The CAS uniform is NEGATIVE.** `RenderPassCompose` remaps the user
  sharpness to upstream's `lerp(-0.125, -0.2, s)` and the shaders gate on `< 0`;
  a positive weight turns the same kernel into a 5-tap blur. Verify a sharpness change
  with gradient energy over
  a static crop, not by eye.
- Fringing (chromatic aberration, user intensity /1024) **runs FIRST, on the scene
  image**: it overwrites R and B with fresh samples of the scene texture, so whatever
  ran before it survives in green only. After CAS it kept the sharpening in green
  only; after bloom it kept bloom in green; after SSAO and DOF (the order until upstream moved it) it painted magenta
  over every occluded pixel and undid the blur in two channels.
- **Bloom has a THRESHOLD** (`RenderingSettings::bloomThreshold`, upstream
  `CameraFrame.bloom.threshold`, 192121560): a soft-knee high pass (knee = half the
  threshold) compiled into the FIRST bloom downsample only while the threshold is
  above zero, applied to the Karis-filtered result rather than per tap. It is in
  scene-referred units, before exposure. Crossing zero rebuilds the bloom chain; at 0
  no variant exists and the frame is bit-identical to a build without it (check it
  on `post-processing`, both backends, driven by `VISUTWIN_BLOOM_THRESHOLD`).
  `RenderingSettings::bloomHighQuality` (off by default) blooms from the FULL-resolution
  scene after TAA instead of its half-resolution copy, with one more level so the blur
  keeps its size on screen; the first downsample's read texture follows the alternating
  TAA history every frame (`RenderPassBloom::setSourceTexture`) while the stable scene
  texture sizes the chain. `VISUTWIN_BLOOM_HIGH_QUALITY=1` drives it; off is bit-identical.
- The 3D LUT is a 256x16 Unreal strip with dual-LUT blend; the port loads it
  non-sRGB so the sample is sRGB-decoded in-shader. Test asset:
  `assets/textures/lut-teal-orange.tga`.

**Frame graph store propagation.** `FrameGraph::compile` walks the passes and,
whenever a later pass reads a target WITHOUT clearing it, marks the earlier pass
on that target as having to STORE. The back buffer is included (`nullptr` render
target), and `_renderTargetMap` is per-frame state. Grab passes carry no color ops
of their own and must not displace the real draw pass in that map. **The graph's edits
to a pass last ONE frame**: passes persist while the graph is rebuilt every frame, so
`compile()` records each store it raises and each cubemap mip generation it drops
(`RenderPass::setAttachmentFlagByGraph`) and undoes them at the next compile before
deriving them afresh, restoring only a flag that still holds the graph's value; a
one-way edit would let one frame's adjacency stick to a pass for good. A pass that must
keep its target for a LATER frame (history, persistent accumulation) sets its own store:
the graph only sees one frame. **Adjacent passes on one target MERGE** (the second loading
everything) into one device pass, the BACK BUFFER included: only a pass with no target at all
(`!hasRenderTarget()`: a grab, an orchestrator) never merges. Refusing every null target kept
a camera frame's compose and its after pass (the UI layer) as two back-buffer passes, the
second loading and re-resolving the 4x MSAA surface the first stored (0.06 ms a frame on
`ambient-occlusion`, an empty UI layer). A merged pass is BEGUN with its first pass's ops and
both backends fix the end of the pass at begin, so the graph gives the first pass the LAST
pass's stores and resolves (a DEVIATION: upstream keeps the store it raised for the absorbed
load and writes the whole MSAA surface out). `before()` / `after()` of merged passes run with
the device pass open, so they may not encode GPU work of their own (the engine-level
`prerender` / `postrender` events run outside the passes). Work an OWNER runs around a pass goes
in its callbacks instead (`RenderPass::setOnBefore` / `setOnAfter`, handed the pass): onBefore
right after `before()`, onAfter right after `after()`, both while execute() is disabled too and
neither while the pass is; the graph merges no pair with a callback between them (the first's
onAfter, the second's onBefore), nor a pass that does not execute (`setExecuteEnabled(false)`),
so a callback always runs outside a device pass and a readback queued in onAfter copies what
the pass rendered (the auto exposure's histogram, the lens flare's last shape copy). A private
`setOnAfter` on a pass subclass is the pattern this replaced. `tests/frameGraphTests.cpp` holds
propagation, merging, before-pass order, the callbacks and the undo; `tests/shaderCompositionTests.cpp` holds the forward chunk
registry against the files the programs include, override precedence and variant keys.

**Tone mapping.** Modes dispatched in `forward/common-tonemap.slang :: toneMapByMode`: LINEAR (0),
FILMIC (1), HEJL (2), ACES (3), ACES2 (4, Stephen Hill RRT+ODT fit), NEUTRAL (5), NONE (6), AGX (7)
and AGX_PUNCHY (8). The compose pass keeps its own copy of each curve and specialises on the mode
(4 bits of `composeSwitches`); AgX alone is one module (`vttonemapagx`) both import, imported from
inside the tonemap chunk, which works: a chunk may import a module. The forward tail dispatches the
mode at run time, so its AgX branch is gated on a frame switch (`VT_FEATURE_TONEMAP_AGX`,
`ProgramLibrary::setToneMapAgxEnabled`, from the camera's resolved mode): kept in every variant it
cost every forward draw 3-4% (`ambient-occlusion`, `sky`). The particle, splat and sky programs keep
it unconditionally (`VT_TONEMAP_OPERATORS_ONLY`), being outside the forward variants.
Set scene-wide with `Scene::setToneMapping` or per camera with
`CameraComponent::setToneMapping` (defaults to `TONEMAP_INHERIT` = -1), which a camera
frame's compose uses too. There is no separate camera-frame tone mapping: the
`RenderingSettings::toneMapping` field that looked like one was never read and is gone
(`depth-of-field` set ACES there and rendered LINEAR, darker and over-saturated).

**The forward tail tone-maps the lit colour UNCLAMPED on both backends**; only the gamma
encode clamps at 0. A channel driven negative (an albedo above 1 under metalness: the
ambient is scaled by 1 - F0) comes back from ACES through its own formula and clamp, as
upstream's does; clamping before the curve turned it black on one backend (`materials/material-refraction`'s
blue ring objects were yellow on Metal).

**Tone mapping NONE applies NEITHER curve NOR exposure**, as upstream's
`tonemappingNone`: exposure is applied inside the dispatch (`toneMapExposed` in
`forward/common-tonemap.slang`), so a caller that multiplies by exposure first exposes NONE.
The compose pass, the particles and the splats call the same function.

**Under CameraFrame the forward pass must output LINEAR HDR** and leave exposure,
tonemap and gamma to compose. The gate is bit 5 of `LightingData::flagsAndPad[0]`,
kept in step with `hdrPass()`. Every shader path that returns early — the tail,
all three sky paths and the unlit path — has to check it, or compose applies gamma a
second time. The UNLIT return is the easy one to miss: without the check an unlit HDR
emissive under a camera frame (`post-processing`'s World-layer label) renders grey and
does not bloom. The unlit path also sRGB-decodes its emissive map, as the lit path does,
on both backends (`area-picker` shows a missing decode).

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **A fullscreen quad's v runs DOWN the screen** (row 0 at the top, as every texture
  here), so a pass that rebuilds a view ray from its uv takes NDC y = 1 - 2v, not
  2v - 1. Upstream writes `uv * 2 - 1` because WebGL's uv0 runs up; copied as is, the
  volumetric fog marched every ray mirrored top to bottom, burying the top of the frame
  in the dense low fog and hiding a mountain peak behind it, with nothing else wrong to
  see. `volumetric-fog-local-lights` shows the peak.
- **Depth of field is the MULTI-PASS pipeline, and a Vulkan quad slot is an INDEX
  into the material binding list.** `RenderPassCameraFrame::setupDofPass` builds
  upstream's FramePassDof — a CoC pass from the scene depth, a far pass that box-
  downsamples the scene premultiplied by the far CoC, a bokeh blur over upstream's
  concentric kernel (generated in the shader; the radius is a fraction of a 540-row
  reference frame), and `applyDof` in compose mixing by the CoC sum, with a 3x3
  CoC-weighted upsample at low quality. It relies on the frame graph's handling of a
  targetless orchestrator pass (`RenderPass::render` skips an uninitialised target and
  the graph recurses into its before-passes). The compose keeps `applyDofSinglePass`
  only as the fallback when no CoC texture is bound; it has no near blur. The box
  downsample implements `premultiplyTexture` as a variant keyed on the channel. On
  Vulkan quad slot i is `kMaterialTextureBindings[i]`: 0-5 are bindings 0-5, slot 6 is
  binding 17 (a SEPARATE image — declare `texture2D` and sample through the extra
  sampler at 24) and slot 7 is binding 19 (`sampler2D`). Mapping a quad slot to the
  set-1 binding of the SAME NUMBER leaves slots 6 and 7 with no binding, and a quad
  shader declaring `(set = 1, binding = 6)` makes MoltenVK's translation drop the
  samplers of OTHER textures ("undeclared identifier _NSmplr" on bloom). Also:
  `textureSize()` on a combined sampler does not survive the MSL translation either;
  pass sizes as uniforms.
  Under TAA the blur must read the TAA OUTPUT, which alternates between two history
  textures: the camera frame retargets the half-resolution copy and (upstream #9591) the
  high-quality far pass (`RenderPassDof::setSceneTexture`) every frame; a far pass that
  blurs the raw jittered frame shimmers with a static camera.
- **A camera's exposure has a per-frame SCALE** (`Camera::exposureScale`, applied by
  `Scene::exposureFor`): the camera frame sets it every frame to the product of its active
  effects' `cameraExposureScale()` (the auto exposure) and re-resolves compose and TAA's
  exposure when it changed; the renderer puts it back to 1 when the camera leaves its frame
  (`applyFrameEffectJitter`). Read the camera's exposure through `exposureFor`, never
  `Scene::exposure()` / `physicalExposure()` alone, or a pass misses the adaptation.
- **Depth taps in a quad pass must be POINT sampled, and neither backend does it
  for free.** A quad pass reconstructs view-space positions from depth, and a
  bilinear tap straddling a silhouette returns a depth belonging to neither
  surface — a position in mid-air the kernel then treats as an occluder. Whether
  hardware filters a depth format at all is a per-format capability, so leaving it
  to the texture's own sampler gives linear taps on Metal and part-nearest taps on
  Vulkan. Vulkan binds `_shadowSampler` (nearest, clamp, mip-less) for any depth
  texture in the quad path and Metal reads every depth input of a Slang quad program
  through the nearest sampler at its point slot (`VT_DECLARE_QUAD_DEPTH_INPUTn`; the forward
  chunks' SSR declares its own) — SSAO, the depth-aware blur, SSR, TAA, CoC, volumetric fog
  (march and combine) and compose's single-pass DOF fallback; none reads depth through
  the pass's LINEAR sampler. A tap that lands on a depth texel centre barely notices;
  it matters where a tap does not, as in the fog upsample's offset taps, which no
  example drives. Establish this kind of thing by making the shader REPORT it: sample at
  a texel centre, one texel across, and exactly halfway, then check whether the
  halfway tap is the average. Reading the sampler-creation code is not enough.
- **A pass that reconstructs a position from a depth tap must SNAP the tap's UV to
  the centre of the texel it reads** (`snapToDepthTexelCenter` in both SSAO
  bodies). Point sampling returns the texel's depth, but an unsnapped UV places
  the reconstructed point up to half a texel away from where that depth was
  rendered — a plane comes back as a staircase and the SSAO kernel occludes a flat
  surface with ITSELF (upstream #9112). Unsnapped, the raw factor on a flat wall or
  floor falls well below 1.0 and carries a dither that the depth-aware blur turns into
  3-4 px stripes across every flat surface. Read the RAW factor, not the frame: divide
  a combine-mode capture with blur off by one with SSAO off over a flat region — a
  plane must return 1.0 with zero variance, while the stripes in the finished image
  are under one count and read as shadow acne.
- **TAA clamps and mixes in PREMULTIPLIED space and writes the CURRENT alpha**
  (upstream `taaResolve.js`), not the history alpha. The reprojection removes BOTH jitters
  (the current one before unprojecting, the previous one after projecting into the last
  frame: the history holds the image without it), and the history is at least RGBA16F
  whatever the scene format: at a 5% weight, a lower precision rounds the steps away and
  the history stops converging (`taa` 3.89 -> 2.39 against upstream). The mix is taken under
  the reversible tone mapping `c / (1 + max(c))` (`vttonemapreversible`, which compose's
  sharpening shares) of the colours at the DISPLAY exposure — `TaaEffect::
  setDisplayExposure`, 1 under tone mapping NONE, which applies none — so a bright surface
  partly covering a pixel does not dominate it, and the weight rises from 5% toward 50% over
  32 history pixels of reprojection distance. The camera frame resolves tone mapping and
  exposure EVERY frame (`applyDisplaySettings`), for compose and TAA alike. TAA is the
  camera's built-in effect at the camera frame's RESOLVE stage (`TaaEffect`, ARCHITECTURE.md,
  camera frame effects): a pass that reads the scene after TAA must take the RESOLVED texture
  the frame hands on each frame, never the scene target's colour or a history texture kept
  from setup. Under TAA UPSCALING that texture is the OUTPUT size, larger than the scene
  target: size a pass after the resolve from the resolved scene's size
  (`CameraFrameEffectContext::sceneWidth/Height`), never `renderWidth/Height` or the scene
  target's, and scale anything measured in scene pixels (the DOF radius) by the ratio.
- **Screen-space reflections may trace the camera's Hi-Z pyramid instead of marching the
  depth** (`CameraComponent::setSsrHiZ`, off by default; `VT_FEATURE_SSR_HIZ`, a frame switch
  in `forwardFrameBits`). The ray is a straight line in (uv, depth buffer value), walked
  through the pyramid's nearest-depth channel: a cell the ray's piece stays in front of is
  skipped and a coarser level tried, otherwise the ray descends, and at the finest level
  (two depth texels) the depth GRAB decides at three points with the linear march's
  thickness. It replaces only the march in `forward-fragment-ambient`: the colour fetch, the
  roughness cone and the fades are shared. What binds: (1) the pyramid must be of THIS
  frame's depth, which only a camera frame builds (after its prepass); a camera without a
  frame has last frame's and keeps the linear march, silently. (2) The pyramid reaches the
  shader as a bindless lane in `LightingBlock::flagsAndPad[3]`, set per layer in
  `configureForwardShaderFeatures` (`GraphicsDevice::setHiZForwardMap`) and written by BOTH
  binders beside the contact shadow lane. (3) Its cells are indexed from DEPTH texels
  (`int2(uv * depthSize) / 2^(level + 1)`), the pyramid's levels being floor-halved from
  the depth map. (4) It is not a speed-up by itself: on a small mirror
  (`clustered-lighting` with `VISUTWIN_SSR_FLOOR`) the forward pass went from 0.51 to 0.72
  ms and the frame, with the pyramid build, up 0.69 ms. It buys exact crossings and thin
  objects, not time. `VISUTWIN_SSR_HIZ=1` drives it (with `VISUTWIN_SSR_FLOOR`, on a camera
  with a frame).
- **A camera frame's depth prepass RENDERS only where something reads the depth before
  the scene pass, or under MSAA** (`RenderPassCameraFrame::prepassRenders`).
  `prepassEnabled` means "there is a depth consumer" (TAA, SSAO, DOF, fog, a requested
  scene depth map, as upstream's `sceneDepthMap` asks for a prepass). Under MSAA
  the prepass is the only sampleable depth, so any consumer renders it; single-sampled
  the scene pass clears and rewrites the shared depth texture, so only lighting-mode
  SSAO, which samples the depth BEFORE the scene pass, needs one. Rendered for every
  consumer at any sample count, it spends draws (a third of `taa`'s) on depth erased
  before anything samples it. The split is upstream's.
  A new consumer that reads scene depth inside or before the scene pass has to be added
  to that predicate; `tests/cameraFrameStopTests.cpp` holds the table. The prepass draws
  with the frame's TAA jitter (`Camera::jitterOffset`, which the forward view uses too),
  because under MSAA TAA reprojects from ITS depth, and only depth-WRITING materials from the
  camera's sublayers before the Depth layer, taken from the frame's cull sets. A material with a
  shader of its own (`Material::shaderOverride`) needs a `Material::depthShader` beside it, whose
  fragment stage writes no colour: the depth-only program would put its vertices elsewhere and
  ignore its `discard`, and Vulkan drops a colour-writing fragment stage from a depth-only pass.
- **The motion-vector pass draws only what moved, with the `motion` program, and three
  things have to line up for a new vertex path.** `RenderingSettings::motionVectors` (off)
  gives a camera frame a `RenderPassMotionVectors` after its scene passes: an RGBA16F map,
  xy = uv - historyUv of the surface a mesh instance that moved or deformed since the previous
  frame shows at a texel, alpha 1 there and 0 where nothing wrote (static surfaces keep the
  depth reprojection), read through `Camera::motionVectorMap(renderVersion)`. (1) Every vertex
  entry of `forward-vertex.slang` calls `forwardMotion(o, previousLocal)` with the vertex as it
  stood a frame ago, in the space palette entry 0 takes to the previous clip space; a new entry
  that does not writes zero motion. (2) Under `VT_MOTION_PROGRAM` the palette is a layout of its
  own for EVERY draw (entry 0 the previous clip-from-local, entry 1 the previous morph weights,
  matrices as (current, previous) pairs from entry 2: `kPaletteBase` / `kPaletteStride`), built
  by `buildMotionPalette`; a palette read that skips the two constants reads the wrong matrix
  in the motion program alone. (3) A history (`MeshInstance::motionHistory`) is the previous
  frame only if it was updated in the frame right before, so the pass visits every instance
  the prepass would draw, moved or not (`forEachPrepassMeshInstance`); an instance placed
  somewhere new rather than moved calls `resetMotionHistory()`. The pass tests the scene depth
  with a small bias and never writes it. `tests/motionVectorTests.cpp`,
  `tests/motionVectorsGpuTests.cpp` (`gpu`); `VISUTWIN_MOTION_VECTORS=1` (2 shows the map).
  TAA reads it (`taa`'s `resolve-motion` / `upscale-motion` variants, picked per frame by
  `RenderPassTAA` when the camera has a map of the source's size): the history of a pixel
  whose nearest surface in its 3x3 moved is found at `uv - motion`, every other pixel by the
  depth as before. TAA asks for the map by DEFAULT (`TaaSettings::motionVectors`, a DEVIATION:
  upstream reprojects by depth alone; `VISUTWIN_MOTION_VECTORS=0` turns every camera's off for a
  comparison with it), and a frame in which the pass drew nothing (`Camera::motionVectorDraws`)
  resolves with the plain variant, bit-identically to the setting off, so a new producer of the
  map must publish its draw count or TAA never reads it. `VISUTWIN_TAA=1` turns TAA on for any
  example. Design and what
  is not built: ARCHITECTURE.md, design directions, item 5.
- **TAA may resolve through the platform's temporal scaler, and three conventions decide whether
  it is right** (`TaaSettings::platformScaler`, off; `GraphicsDevice::createTemporalUpscaler`,
  MetalFX on Metal, none on Vulkan; `RenderPassTemporalUpscale`). A device without one, or one
  refusing the scene's formats or scale (a depth with stencil, a scale out of its range), keeps the
  engine's TAA with one warning: `TaaEffect::createPasses` asks at the frame's scale before adding
  any pass. The conventions, each checked by flipping it: (1) the JITTER is handed over in render
  pixels as the image moved, `-jitters[0] * width / 2` right and `+jitters[1] * height / 2` down
  (the projection's offset moves NDC x by minus itself); the other sign blurs the frame and nothing
  else. (2) The MOTION texture (`upscale-motion`, RG32F at the render size) holds every pixel's
  previous position minus its current one in UV, v down, with no jitter: the motion-vector map
  NEGATED where it marks a surface, the camera's motion from the depth elsewhere, and the scaler
  scales it by the render size. (3) The scaler is recorded OUTSIDE any device pass, into the open
  command buffer, from a pass with no target, so it stays in order with the frame; the frame
  profiler counts its time in the NEXT timed pass. A scaler is built for fixed formats and sizes,
  so `prepare` makes a new one, and a new output texture, when either changes (resetting the
  history). Measured on `taa` at half resolution: MetalFX with its motion pass 0.18 ms against the
  engine's upscale 0.27 ms, sharper (gradient energy 388 against 262, native 487).
- **Motion blur is a resolve-stage effect reading two sources of motion, and a frame in which
  nothing moved is a copy.** `MotionBlurEffect` (`scene/graphics/motionBlurEffect.h`, opt-in
  through `addFrameEffect`, the program `motion-blur`, five passes) requires
  `FrameResource::MotionVectors`, which turns the motion-vector pass on for the frame as TAA's
  setting does. A pixel the map marks takes the map's motion; every other one the camera's,
  from the depth and `previousClipFromClip` (the previous view-projection with both jitters
  out, times this frame's inverse). So anything the map does not hold (transparents,
  particles, splats, hardware instances moving in their buffer) blurs as the opaque surface
  behind it. The first pass decides once the camera has rendered whether anything moved
  (`beginFrame`: no map draws, and the de-jittered previous view-projection equal to this
  frame's); if not, the velocity passes draw nothing and the gather returns the scene texel,
  bit-identical to the effect off. The gather takes its taps at PIXEL CENTRES: a tap between
  two pixels mixes them, and the taps nearest the centre then soften every still surface in a
  tile next to a mover (92k pixels of `animation/tween` changed, 7k once snapped). Its output
  takes the format of the scene it READS, not the scene target's: TAA's history is a half
  float over an RG11B10F scene, and a narrower copy rounds the whole frame. A new resolving
  effect after TAA owes the same. `VISUTWIN_MOTION_BLUR=<shutter>[,samples]` drives any
  example; `VISUTWIN_TAA=2` adds TAA upscaling from half resolution, where the velocities are
  smaller than the scene. `tests/cameraFrameEffectTests.cpp` holds the passes and the still
  frame. Its four velocity targets are NEAREST-filtered textures: Vulkan reads a quad input
  through the texture's own sampler, so a `VT_DECLARE_QUAD_POINT_INPUT` is a point read on
  Metal only, and with linear targets the two backends were 9.5k pixels apart under upscaling,
  where taps fall between velocity texels. Any texture a program reads by point owes the same.
- **Screen-space contact shadows are a MASK a camera frame renders before its scene pass, read
  by the opaque forward draws through the bindless table.** `CameraComponent::contactShadows()`
  (off; `length` and `thickness` in WORLD units, so they are set to the scene's scale: 0.3 on a
  1.8-unit character, 5 in `ambient-occlusion`'s lab) gives the camera a frame, forces its depth
  prepass (`prepassRenders`) and adds `RenderPassContactShadows` (the program
  `contact-shadows`) after it: an RG8 mask, one channel per light, of a march of the depth
  toward the first two active, shadow-casting directional lights that light one of the camera's
  layers. Four things carry it to the shader, and a new path owes each. (1) The pass gives the
  camera its lights every frame (`Camera::setContactShadowLights`, compared by address only),
  and the renderer names each directional light's channel from them
  (`GpuLightData::contactShadowChannel`, packed as 1 + channel in the light's
  `areaUpHalfHeight.w`). (2) The pass sets the device's mask as it EXECUTES
  (`GraphicsDevice::setContactShadowMask`), not in a frame update: the frame updates of every
  camera frame run before any pass, so a second frame would take the first one's mask away.
  (3) BOTH binders write the mask's bindless lane to `LightingBlock::flagsAndPad[2]` per draw,
  beside the HDR flag. (4) The read is under `VT_FEATURE_CONTACT_SHADOWS`, a frame switch
  (`ProgramLibrary::setContactShadowsEnabled`, in `forwardFrameBits`) set only for the camera
  whose frame has lights, and never in a transparent pass: the mask holds the opaque surfaces
  the prepass drew. The pass takes the prepass's own view-projection (`prepassViewProjection`),
  since the camera's stored matrices are the previous frame's until its forward pass runs.
  Compare a capture with one at `VISUTWIN_CONTACT_SHADOWS=0.00001`, not with the setting unset:
  the setting gives a camera a frame, which alone moves most pixels by a count. A step counts as
  occluded when it lies behind the depth by more than the depth's error (0.002 x its depth) and
  by less than the thickness BEYOND that error, and the pass never takes a thickness under one
  step (length / steps). Measured from the surface instead, a window narrower than the error
  closes far from the camera, and a thinner one than a step is jumped over: either way the mask
  stays 1 with nothing logged (length 5 in `ambient-occlusion` found nothing at the default
  thickness, and longer marches found less).
  `tests/cameraFrameEffectTests.cpp` holds the pass, the lights and the teardown.
- **A fragment loop is serial: many taps in FEW fragments is slow whatever the tap count per
  frame.** The motion blur's tile maximum as one pass (a 21 x 21 loop in each of 1,462
  fragments, 645k taps) took 3.86 ms on Metal at 900x700; as a row pass and a column pass of
  21 taps each, 0.08 ms for the same bytes. A reduction over a large footprint into a small
  target goes in separable or pyramid steps.
- **A camera frame OWNS the scene-colour grab, and three things have to line up
  for it.** `CameraComponent::requestSceneColorMap` is the request on both paths;
  `RenderPassCameraFrame::applyCameraSettings` copies it into
  `CameraFrameOptions::sceneColorMap` (upstream reads the same flag off
  `CameraFrame.rendering`), and `ForwardRenderer` must NOT end a block of render
  actions at the depth layer for a camera that has post-processing — a camera frame
  is built from one such block, and splitting it hands the frame only the actions
  after the grab while the opaque world and the sky go to the back buffer for
  compose to overwrite. That is a black frame, not a missing reflection. Outside a
  camera frame the standalone grab pass copies the back buffer.
- **A camera frame composes into its CAMERA's render target, and its output alpha is the
  scene's.** `ForwardRenderer::addCameraFramePass` hands the frame the render action's target
  (null for the back buffer), and the frame sizes its scene targets from that target
  (`RenderPassCameraFrame::outputSize`), not from the window. Built with a null target, a
  camera rendering into a texture through post-processing (`taa-alpha`) composed onto the BACK
  BUFFER, and its texture was never written. Compose writes the scene's alpha after the scene
  slot, so a texture cleared transparent stays transparent where nothing drew; nothing reads
  the back buffer's alpha (the swapchain composites opaque, screenshots write 255).
- **A camera frame's scene is RG11B10F by default, which has NO ALPHA and NO NEGATIVES.**
  `RenderingSettings::renderFormats` (`[RG11B10F, RGBA16F, RGBA32F]`, upstream's default) is
  tried in order through `GraphicsDevice::renderableHdrFormat` (each asked of its capability:
  `textureRG11B10Renderable` and the two float flags; RGBA8, which turns bloom off, when none
  answers). So a frame whose ALPHA matters (a
  camera rendering into a transparent texture) lists RGBA16F or RGBA8 (`taa-alpha`: RGBA8, as
  upstream; linear and clamped to [0, 1], with no bloom), and one that needs precision or
  negative values RGBA16F, as upstream's ports do (`ambient-occlusion`, `procedural-sky`,
  `outlines-colored`, `wide-lines-dynamic`; `alpha-to-coverage` and `scene-maps` switch formats
  by key 4); the sampled alpha is 1 everywhere otherwise. The format rounds toward zero with 6-bit (red,
  green) and 5-bit (blue) mantissas: `anti-aliasing` comes out 1.4 / 1.4 / 2.75 counts darker
  on average than through RGBA16F, which is the format, not a bug (upstream renders the same
  Metal format). It halves the scene's bytes; on `anti-aliasing`'s TAA upscale the bloom chain
  took 0.017 ms less and the forward pass nothing measurable (its cost is ALU, not stores).
- **A camera frame is BUILT as the engine update begins** (`ForwardRenderer::
  createMissingCameraFrames`, from `Engine::update`, and again in the graph build for a camera
  that began rendering since), with its effects applied once (`update()`), as an application's
  `CameraFrame.update()` builds it before its first frame. Built only when the graph adds its
  block, after the cull, its first frame missed what the effects add to the scene and what the
  update reads: the dynamic sky's mesh and environment atlas, which the Water script's switches
  and the auto exposure's first measurement (which it snaps to) then lacked.
- **A camera frame effect's passes are built once per REBUILD, and the rebuild key is
  `CameraFrameOptions::effectsKey`** (the serial, required resources and `buildKey()` of
  every active effect that owns passes or requires a resource; a compose-only effect
  rebuilds nothing). An effect setting that changes what its passes are built from belongs in
  `buildKey()`; one a pass reads each frame is applied in `update()`, which runs every
  frame. A `postOpaque` pass splits the scene pass at the grab layer, so effect passes are
  created BEFORE the scene passes (`setupEffectPasses`). Single-sampled, the `SceneTarget`
  an effect gets is a colour-only alias of the scene texture (the depth it samples is the
  scene target's attachment), which `frameUpdate` rebuilds when the shared texture's size
  moves (`RenderTarget::refreshAttachments`): a target over a texture another target
  resized cannot resize itself. A COMPOSE effect's chunk reaches the compose pass through
  `compose/compose-effects.slang`, whose tree copy makes every hook the identity: keep it
  so, since it is what the bundle builds and what every frame without a compose effect
  runs; a change to the hooks or to `ComposeUniforms` (effectData at offset 224, asserted)
  is a change to every camera frame. Detail in ARCHITECTURE.md, camera frame effects.
- **The grabbed scene colour is LINEAR HDR under a camera frame and GAMMA-encoded
  otherwise**, so every consumer gates its decode on bit 5 of
  `LightingData::flagsAndPad[0]`, the same bit the sky and the tail check. There are
  four such consumers — refraction and SSR, in each language — and a decode applied
  unconditionally darkens whatever samples it by roughly a stop.
- **Dynamic refraction has three traps on BOTH backends, and each can hide the
  next; all three make the surface read dark and opaque.** (1) The fragment-stage
  `lighting.viewProjection` must not be uploaded TRANSPOSED (`getElement(row, col)`
  in a binder): every refracting fragment then projects to a negative w and its grab
  UV clamps into a corner — one flat colour over the whole surface, which reads as
  "opaque", not as "wrong offset". SSR reads the same matrix. (2) The camera frame's
  scene pass stops at `lastGrabLayerId` (the skybox), and render actions exist only
  for ENABLED layers, so `RenderPassCameraFrame::findActionIndex` places the stop by
  composition position, as upstream's `addCameraLayers` does (held by
  `tests/cameraFrameStopTests.cpp`); searching render actions alone, a disabled Skybox
  layer (usual for an env-atlas-only scene) matches nothing, the pass takes every
  action, the grab runs AFTER the transparent layers, and the surface refracts itself
  from last frame. (3) The diffuse albedo applies ONCE, as upstream (the refraction
  mixes into `dDiffuseLight`, which `combineColor` multiplies by albedo), not as a
  `baseColor^(thickness + 1)` tint. (4) The refracted colour is weighted by
  `1 - getFresnel(NdotV, gloss, specularity)` (gloss-aware, iridescence included) and
  mixed by `transmission` alone, and Beer-Lambert absorbs over the length of the refracted
  vector, which carries the model scale; a Schlick weight on the whole mix turns a glass
  rim opaque. A transposed matrix hides a wrong stop completely.
  Probe it this way — output the grab at a FIXED uv (valid texture?), the flags
  `uv in range` / `w > 0` (valid projection?), and the raw sample + 0.05 (a feedback
  loop runs away to white within 120 frames).

  Compare refraction brightness against upstream only when it is pinned to the same
  pose; an unpinned capture or a differently-posed thumbnail reads as "dimmer than
  upstream" when it is not (pinned, the old `post-processing` scene's amber matched, ours a touch
  brighter, BEFORE the Fresnel weight moved to the refracted colour — re-measure). The refraction offset is scaled by the model's
  per-axis world scale, as upstream's refractionDynamic (x60 on the amber), passed from
  the vertex stage on both backends as a flat `modelScale` varying. The amber does NOT project
  larger than upstream's (an old note said so): at the time-matched frame the silhouettes match
  under the albedo debug pass, and the refracted image inside fits best at scale 1.00
  (correlation 0.986, 0.89 at +/-5%). That claim came from a COLOUR-MASK coverage count, which a
  few counts of brightness moved: measure a shape on a debug pass, never through a colour mask.
  Numbers in `ENGINEERING-LOG.md`.
- **A grab pass OWNS the texture it publishes, and the device only borrows a raw
  pointer to it.** So a grab pass is persisted across frames rather than rebuilt
  (the next frame's scene pass binds the pointer before the grab re-runs), and its
  destructor clears `setSceneColorMap` / `setSceneDepthGrabMap` when the device
  still points at it — `requestSceneColorMap(false)` and any camera-frame option
  change that rebuilds render targets both destroy one. Its camera's scene-map handle
  holds the texture weakly and needs no such withdrawal.
