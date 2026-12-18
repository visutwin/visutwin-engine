# Environment, probes and lightmaps

Probe volumes, environment atlases, skybox reflection, planar reflections, sky haze, reflection probes, SH probes, the Hillaire atmosphere tables and lightmaps.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **A probe volume reaches the shaders through the lighting block, PER CAMERA, and its textures
  through the bindless table.** `ProbeVolume` (`extras/probeVolume/`) fills a `ProbeVolumeBlock`
  (`platform/graphics/probeVolumeBlock.h`, the tail of `LightingBlock`, the Slang `ProbeVolumeData`)
  and hands the device two of them (`GraphicsDevice::setProbeVolumeBlocks`): what every camera
  shows, and what a camera capturing for a bake reads (`Camera::probeVolumeCapture`: the probes of
  the bake's previous bounce). The renderer sets the block for each layer's camera
  (`setProbeVolumeData`), as upstream swaps its global uniforms on `EVENT_PRERENDER`; a NEW path
  that draws forward layers owes the same call, or its materials read the last layer's probes.
  One volume is active at a time (the last created or changed), and a volume freed clears only
  its own blocks. Only a material with `Material::setProbeVolume` (`VT_FEATURE_PROBE_VOLUME`)
  reads them, in `forward/forward-fragment-ambient-modifier.slang`: the ambient DIFFUSE is
  replaced (the SH light-probe and atlas split above stands) and the environment reflections are
  scaled down where the probes are darker than the environment. The volume's textures are LANES
  in the block (`packBindlessLane`), not binding rows, so the block is all a backend copies. A
  bake's capture cameras clear nothing themselves (a camera's clear is the whole atlas's):
  `ProbeVolumeBaker` clears their tiles with a quad in an offline scope first. ARCHITECTURE.md,
  probe volumes.
- **A material with an environment atlas of its own (`StandardMaterial::setEnvAtlas`) reflects
  and takes its ambient and env refraction from it, not the scene's**, without the scene's
  skybox intensity and rotation, and keeps it when it turns the scene environment off (bit 18).
  Every material-facing atlas read goes through the helpers in `forward/common-utils.slang`
  (`envAvailable`, `envFetch`, `envRotate`, `envIntensity`): a new lookup that samples
  `envAtlas` directly ignores a material's atlas. Box projection (`setCubeMapProjection(
  CUBEPROJ_BOX)` with a world box) bends every REFLECTION lookup (`envProject`), not the
  ambient. `reflectivity` (default 1) scales the environment reflection; the atlas encoding,
  the box and the reflectivity ride in `envBoxMin` / `envBoxMax`. `reflection-box` shows it.
- **A scene with a skybox and NO atlas reflects the skybox cube itself** (`VT_FEATURE_SKYBOX_REFLECTION`,
  a frame switch set by the renderer): one lookup along the reflection, not prefiltered by gloss,
  with the skybox intensity, rotation and X negation, for the base and the clearcoat, as
  upstream's `REFLECTIONSRC_CUBEMAP`; the ambient stays flat. Its decode is the SKYBOX's encoding
  (`sceneEnvEncodingOf`: the atlas's, or the skybox's without one), which the frame switch and
  both binders' `envParams.z` share. Read by the atlas switch alone, the RGBP cube `generateSkyboxCubemap`
  makes was decoded as sRGB, and the sky drew 10% dark (`wide-lines-dynamic`).
- **A material's planar reflection map replaces its ENVIRONMENT REFLECTIONS, not the ambient**
  (`StandardMaterial::setPlanarReflectionMap` + `setPlanarReflectionMatrix`,
  `VT_FEATURE_PLANAR_REFLECTION_MAP`): the point 0.2 along the reflected ray is projected by the
  mirrored camera's view-projection (`PlanarRenderer::viewProjectionMatrix`, the texture's UV the
  `* (0.5, -0.5) + 0.5` of every projection here), read at mip `(1 - gloss) * log2(width)`,
  clamped to the map's LAST level (`planarReflectionParams.z`, read off the map at each pack, 0
  without mipmaps), the top level bilinearly and the blurred levels by a bicubic B-spline of four
  bilinear taps (`samplePlanarBicubic`: a small level covering many pixels shows its texels
  bilinearly), decoded unless the map is a float format, and weighted as the atlas reflection is
  (gloss-aware Fresnel, reflectivity, no environment intensity); the clearcoat samples it too, and
  env-atlas refraction is off under it. It is NOT `VT_FEATURE_PLANAR_REFLECTION`, the blurred
  planar reflection that replaces the whole output colour. A `PlanarRenderer` with `setHdr(true)`
  renders RGBA16F through `Camera::setLinearOutput` (no exposure, tone mapping or gamma: the
  forward pass takes its HDR path), with `setMipmaps(true)` its pass regenerates the mips, with
  the GAUSSIAN filter by default (`setMipmapFilter`, next entry), and it gives its camera the
  scene camera's jitter, so TAA antialiases the reflection (the material samples the map with the
  projection without the jitter).
- **A dynamic sky's haze is a FOG TYPE a camera is given, not a scene setting.**
  `DynamicSkyEffect::haze` gives its camera `FOG_DYNAMIC_SKY_HAZE` (`Camera::setFog`, which
  `Scene::fogFor` prefers to the scene's fog) carrying the sky it is coloured by
  (`FogParams::skyHaze`, the lighting block's `haze*` lanes), and gives the previous fog back when
  turned off or removed (`CameraFrameEffect::detached`), unless the camera was given another fog
  since. The forward tail evaluates it under `VT_FEATURE_SKY_HAZE`, a frame switch from the
  camera's fog (`ProgramLibrary::setSkyHazeEnabled`, in `forwardFrameBits`), only for a fogged
  material, through the `vtdynamicsky` module the sky program shares; splats and particles take
  no fog under it. The haze uses the RADIAL distance, unlike the other fog types' view depth.
  `DynamicSkyEffect::getSkyColor` is the CPU twin of `dynamicSkyRadiance`: change both.
- **A ReflectionProbe's mips are averaged in LINEAR space.** The face cameras render into a
  one-level capture cube and `update()` fills the sampled cube from it (`bakeCubeMipsLinear`:
  decode, box-average, encode), as upstream's sRGB-format capture cube is mipmapped. A blit
  mip chain over the gamma-encoded faces darkens a bright feature on a dark surround at every
  level, and an atlas prefiltered from it reflected it 1.2x too dark per bounce
  (`reflection-box`, whose walls reflect each other, read 7.4 against upstream; now 4.4). The
  atlas bake's own bilinear taps still filter the gamma values before decoding. The levels
  past the fourth are averaged from a linear float copy of that level, not from the capture:
  a texel of level L averages 4^L capture texels inside ONE fragment, and the last two levels
  of a 256 cube alone cost a probe updated every frame about 90 ms of GPU time. An HDR probe
  (`ReflectionProbe(engine, size, true)`: RGBA16F, face cameras with `Camera::setLinearOutput`)
  holds LINEAR colours: its mips average them as they are (the `linear` variant), an atlas bake
  from it passes `decodeSrgb = false`, and the scene probe lookup skips its decode by
  `reflectionProbeParams.w`, which both binders write from the cube's format.
- **SH light probes replace the ambient DIFFUSE only; the environment atlas
  still supplies the SPECULAR.** That is upstream's split (ambient and reflections
  are separate decisions), on both backends. Probes and atlas in one `if / else if`
  would make a scene carrying both lose every environment reflection the moment its
  probes are enabled. No example in the tree sets probes, so drive them:
  `VISUTWIN_AMBIENT_SH=r,g,b` in the examples
  harness puts a UNIFORM probe on any example's scene, whose diffuse is known
  exactly (a flat ambient of r,g,b), so the probes-on frame isolates everything
  else the probe path changes. Verify a change here with probes OFF bit-identical
  and the probes-on delta matching Metal's.
- **A baked lightmap belongs to the MESH INSTANCE, not the material.**
  `MeshInstance::setLightMap` owns it (a `shared_ptr`); the renderer hands it to the
  device per draw (`GraphicsDevice::setInstanceLightMap`, cleared after the draw loop),
  which switches the lightmap variant on and writes it over the lightmap lane of the draw's
  lanes block (`GraphicsDevice::drawMapLanes`), so no material is touched.
  Upstream 0cd268478. Written into a SHARED material, meshes sharing it show whichever bake
  was applied last, and an unbaked mesh sharing it carries the bake — `lightmap-sources`
  shows all of it. One more rule: a bake variant never samples a lightmap (otherwise a
  previous bake still attached is written back into the new one as its indirect light).
  A lightmap is sampled through UV1, and the built-in box, cylinder, cone and capsule
  carry upstream's UV1 unwrap: every face or part in its own cell, padded by 8/64 of
  it (`PrimitiveGeometry::uvs1`; the plane and sphere use UV0, as upstream). Copying
  UV0 into UV1 would write all six faces of a baked box into one square and show
  their blend; `tests/primitiveGeometryTests.cpp` holds the cells disjoint.
  **Only a light whose mask HAS `MASK_BAKE` is baked** (`GpuLightmapper`: every other light
  is switched off for the bake frames, and a bake light is put on `MASK_AFFECT_LIGHTMAPPED`
  while it bakes so it reaches the bake meshes and casts). A runtime light that reaches
  lightmapped geometry (`MASK_AFFECT_LIGHTMAPPED` without the bake bit) is NOT in the
  lightmap; baked as well, it lit those meshes twice. `light-masks` holds the four cases.
- **The CPU lightmapper's BVH stores BOTH children of a node.** Children are built
  depth-first, so `left + 1` is the right sibling only when the left child is a
  leaf; a walk of `left` and `left + 1` skips most of the tree and answers rays that
  should hit as misses (no shadows, no AO). `LightmapperBvh` stores both children,
  and `tests/lightmapperBvhTests.cpp` checks any-hit against brute force over every
  triangle — the only oracle that cannot share a tree bug. `lights-and-shadows/lights-baked-a-o` starts
  with the GPU bake; the CPU bake runs only when C is pressed, so a default
  screenshot proves nothing about the CPU path.
- **The Hillaire atmosphere's tables are built at the top of the graph build, and the forward
  program reads them by lane** (`HillaireAtmosphere`, ARCHITECTURE.md, atmosphere). The renderer
  hands the device a camera's tables per layer (`HillaireAtmosphere::bind`, beside the atmosphere
  block), and both binders copy `GraphicsDevice::atmosphereLutBinding()` into the lighting block's
  appended `atmosphereLanes` / `atmosphereAerial`. So a new path that draws forward layers owes the
  same per-layer call, or its sky reads another camera's volume. An aerial volume is built only for
  a camera with a `firstCameraUse` render action this frame: a camera drawn from elsewhere takes no
  aerial perspective. The tables' sizes are constants in `vtatmosphere.slang` and in
  `HillaireAtmosphere`: change both. A test target with no depth buffer
  (`RenderTargetOptions::depth` is off by default) gets the sky drawn over its geometry.
