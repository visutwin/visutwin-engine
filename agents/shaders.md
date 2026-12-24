# Shaders

Slang single-source shaders, the shader system, shader creation and caches, and the contracts for material uniforms, shader features, texture slots and Metal buffer slots.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Single-source shaders (Slang)

Every engine shader is written once, in Slang, under `engine/shaders/slang/`: the forward and
shadow programs, the effect passes, compute kernels, gizmo, outline, HUD, wide lines,
particles and splats (the twin MSL / GLSL trees they replaced are gone; history in the local
`docs/slang-shader-migration-plan.md`). Outside the tree: marching cubes
(Metal only: its API hands raw Metal buffers to visutwin-sciviz) and CUSTOM shaders, which are
still source in the device's own language (`createShader`, `ShaderMaterial` with a
`ShaderSourceSet`, `RenderPassShaderQuad::useCachedShader`; MSL on Metal, GLSL through shaderc
on Vulkan), as are visutwin-geo's globe surface and visutwin-sciviz's volume shaders. A custom
shader may instead be Slang handed over as a string (`getOrCreateSlangShaderFromSource`,
`RenderPassShaderQuad::useSlangSource`), compiled at run time against the engine's modules and
bindings like a program of the tree, so it needs the source tree at run time. What binds:

- **A Slang program is `engine/shaders/slang/programs/<name>.slang`**, its shared code in
  `engine/shaders/slang/modules/` (`import vtquad;` — a module may not be called `quad`, the
  name collides with Slang's own), its bindings from the generated `bindings.slang`
  (`#include "bindings.slang"`, then the `VT_DECLARE_*` macros below). Entry points are found
  from `[shader("vertex" | "fragment" | "compute")]`, further attributes such as
  `[numthreads]` allowed before the function. A pass gets its shader with
  `getOrCreateSlangShader(device, "<name>", variant)` (`scene/shader-lib/slangShaders.h`),
  cached on the device as `slang:<name>[@variant]`; a quad pass calls
  `useSlangShader(program, variant)`, a mesh shader wraps it in
  `ShaderMaterial(name, shader)` and reads its transforms through the `vtdraw` module.
- **Variants are declared in the source**: one `// @variant <name>: DEFINE=value ...` line per
  variant, each compiled with those defines by the bundle and by the runtime path. Test them
  with `#if defined(X)`; `#if X` on an undefined name is a Slang warning (E15205). Entry
  points are found in the source TEXT, before the preprocessor: give the variants ONE entry per
  stage that dispatches on the define (`smaa.slang`), never same-named entries in `#if`
  branches, which all get emitted and collide on Vulkan while Metal still builds. A program
  that declares ANY variant has no unnamed one: `getOrCreateSlangShader(device, "<name>")`
  then fails ("declares no variant ''"), so adding the first variant to a program means naming
  the old build too (`instance-cull` became `frustum` and `occlusion`) and updating every
  caller, the tests' lists of programs included. An `import` may sit inside `#if`.
- **The build compiles every program** (`tools/generate_slang_bundle.py`, the vcpkg port's
  `slangc`) into `<build>/engine/generated/slang/slang_shader_bundle.h`: MSL source AND a
  precompiled metallib for Metal, SPIR-V per entry point for Vulkan, plus the
  `bindings.slang` text. Every `.slang` under the tree is a dependency. `slangc -target metal`
  does NOT validate what it emits; the metallib step (Apple's compiler) is what rejects a bad
  binding, so check a new program by building, not by its MSL alone. The metallib is built by
  `xcrun metal -fmetal-math-mode=relaxed` from that MSL, NOT by slangc's metallib target: slangc
  passes the compiler options of its own, and its library rounded differently from the runtime
  compile of the same MSL, so the bundle and an override disagreed. The math mode is RELAXED on
  BOTH sides (`MetalShader::newCompileOptions` sets `MTL::MathModeRelaxed`), and with it a
  program compiled at run time is bit-identical to its bundled twin. It was `-ffast-math` offline
  against the deprecated `fastMathEnabled` at run time, which macOS 27 ignores: the fast mode's
  lossy optimisations drew `car-showcase`'s blended glass (the opacity-keeps-specular variant) up
  to 30% darker than the relaxed compile of the SAME MSL, which MoltenVK agreed with, 8k pixels
  of the frame, and every runtime-compiled override disagreed with the bundle by rounding. Two
  diagnostics tell a difference in the MSL from one in the compile: `VISUTWIN_METAL_BUNDLE_SOURCE=1`
  leaves the bundle's metallib aside so Metal compiles the bundle's own MSL at run time, and
  `VISUTWIN_METAL_DUMP_MSL=<dir>` writes every source `MetalShader` compiles to `<dir>/<name>.metal`
  (the bundle's are under `<build>/engine/generated/slang/work/`). A probe of a NaN or Inf has to
  test the exponent bits (`(asuint(x) & 0x7f800000u) == 0x7f800000u`): `isnan()` folds to false
  under a fast-math compile, and three probes read "no NaN" before that was noticed.
- **A read-only buffer is `const device` in the MSL, by a pass over slangc's output.** slangc emits
  every `StructuredBuffer` / `ByteAddressBuffer` as `device T*`, and Apple's compiler (Metal 27 on)
  warns "writable resources in non-void vertex function" wherever a vertex entry sees one, which
  with Slang putting every global on every entry is every forward, splat, particle and wide-line
  vertex stage. The bundle generator (`const_read_only_buffers`, names from slangc's reflection
  JSON) and the run-time compile (`SlangCompiler::constReadOnlyBuffers`, names from the linked
  layout) const-qualify each read-only buffer's declarations (`name_N`) and the local pointers
  Slang copies it into: two twins of one rule, change both; `tests/slangCompilerTests.cpp`
  holds the C++ one. The C++ twins of both MSL passes (this one and `dualSourceOutputs`) are
  hand-written SCANNERS, not `std::regex`: a regex over a whole program, some 440 KB of MSL for
  the forward program, took 1.5 s a pass in a Debug build (5 of `car-showcase`'s 8 s first
  frame), and running it per candidate line still cost most of a second. They match exactly
  what the expressions matched (ECMAScript `\s`, `\w`, `\b`), which `tests/slangCompilerTests.cpp`
  holds against the expressions themselves, kept there as the oracle; the 81 run-time compiles
  of 13 examples came out byte-identical when they replaced them. Do not reintroduce `std::regex`
  over generated code or whole source files on a compile path: `scanSource` (slangShaders.cpp)
  runs its include and entry expressions anchored only where they can match (a line holding
  "include", each `[shader("`) for the same reason. A RW buffer stays `device`, so a program
  whose vertex entry sees one still warns.
- **Slang compiles may run on several threads at once, each on a global session of its own.**
  Slang documents a global session, and the sessions made from it, as unsafe to share between
  threads, so `SlangCompiler` keeps a POOL of global sessions: a compile borrows a free one for
  its whole duration (`GlobalSessionLease`, declared before the session so the session goes
  first) and another is created only while every one is in use. Serial use holds one, as
  before. Nothing else in a compile may be shared mutable state: the source scan's regexes are
  `const` statics, `ShaderDiskCache::store` writes unique temporaries. `tests/slangConcurrencyTests.cpp`
  compiles distinct modules 144 times at once per target and requires the serial bytes. On
  Metal, shaders with the SAME MSL share one library compile (`MetalShader::Compile`, found in a
  process-wide table by device and exact source): every variant of a run-time program is the
  program's whole MSL, its features bound later as function constants.
- **`VT_TARGET_METAL` is defined for the Metal targets** (`SlangCompiler` adds it, the bundle
  passes it), and `bindings.slang` declares some inputs per target under it. Prefer
  `__target_switch` inside a function; use the define only where the DECLARATIONS must differ.
- **Every Metal combined sampler owns a sampler slot**: Metal rejects two `[[sampler(n)]]`
  arguments at one index, so the quad macros give input n the post sampler at 3 + n
  (`VT_DECLARE_QUAD_INPUTn`, `_CUBE_INPUTn`) or the nearest sampler at 11 + n
  (`_DEPTH_INPUTn`, `_POINT_INPUTn`, n < 5), and `MetalGraphicsDevice::bindDrawSampler` binds
  both ranges for every quad draw, with the nearest sampler at 1 and the comparison sampler
  at 2 (`VT_DECLARE_QUAD_COMPARE_SAMPLER`). The constants live in
  `generate_shader_bindings.py` and `MetalTextureBinder` (`kQuadLinearSamplerBase` ...);
  change both. A material row's sampler keeps its own slot (1-6).
- **Two inputs differ per target.** `VT_DECLARE_QUAD_SHADOW_INPUTn` + `VT_SHADOW_COMPARE(name,
  uv, ref, size)`: Metal compares in hardware (a bilinear PCF of four texels), Vulkan, whose
  fragment stage has no comparison sampler to spare, gathers the four texels at their shared
  corner and blends the comparisons itself (`vtShadowCompareGather`, the forward taps'
  scheme), so it needs the map's `size`. A point compare there left every shadow edge inside
  `volumetric-fog-shafts`' light shafts a whole texel apart between backends (8.4k px, now 63).
  `VT_DECLARE_QUAD_TEXEL_INPUTn` is an input read only with `Load`: a plain image on Metal,
  where `Load` through a combined sampler emits code Apple's compiler rejects.
- **`VISUTWIN_SLANG_RUNTIME=1` compiles from the source tree instead** (found through
  `shaderSourceRoots()`, so `VISUTWIN_ENGINE_SHADERS=<dir>` points at another tree: `<dir>` is a
  PROJECT ROOT holding `engine/shaders/slang`, not the slang directory itself, which is silently
  passed over for the repository's own tree), through
  `SlangCompiler` with `bindings.slang` served from memory; Vulkan keeps that SPIR-V in its
  persistent shader cache (`slang-vert` / `slang-frag` / `slang-comp`, keyed on the Slang
  version, target, program, every module and the bindings). This is the hot-reload and
  override path; it also runs when the bundle lacks a program.
- **`VISUTWIN_SHADER_WATCH=1` reloads a shader IN PLACE when its sources change** (implies
  `VISUTWIN_SLANG_RUNTIME`). `Engine::render` polls the tree's `.slang` time stamps
  (`ShaderSourceWatcher`, every 250 ms) and on a change recompiles every live shader whose
  source fingerprint moved (`slangSourceFingerprint`: the program, its includes, every module,
  the bindings), through two halves: `reloadChangedSlangShaders` for the shaders the three
  `getOrCreateSlangShader*` functions made, `ProgramLibrary::reloadChangedPrograms` for the
  forward and shadow programs and every cached variant built from them. The new code goes INTO
  the existing `Shader` (`GraphicsDevice::replaceShaderCode` -> `Shader::adoptCode`), which takes
  a new id, so every holder keeps its pointer and every pipeline cache keyed on the id builds
  again. So a new backend shader class overrides `swapBackendCode` (every member holding compiled
  code) or a reload swaps nothing, and a cache keyed on a shader's POINTER instead of its id
  serves the old pipeline after a reload. A fingerprint is taken BEFORE its compile, or an edit
  landing during a slow compile (the forward program takes seconds) is missed. A failed compile,
  a refused Metal compile (`waitUntilCompiled`) or changed entry-point names keep the old code
  with a warning. Custom MSL / GLSL shaders and the chunk registry's default texts are not
  watched; the superseded pipelines stay in their caches until the device goes.
- **Prove a migrated program with a stimulus, not only a match**: a copy of the tree with
  the program's output changed, run through `VISUTWIN_SLANG_RUNTIME` and
  `VISUTWIN_ENGINE_SHADERS`, must change the frame on both backends. A pass that never runs
  matches its reference perfectly too.
- **Write `mul(v, M)`, never `mul(M, v)`.** Under the row-major reading that spelling is what
  both targets emit natively — MSL `M * v`, SPIR-V `OpMatrixTimesVector` — exactly what the
  hand-written shaders compiled to. Column-major with `mul(M, v)` is the same maths, but Slang
  emits it on Metal as a row vector times a rebuilt transposed matrix, which ROUNDS
  differently: TAA history amplified that to 34 counts at the fog example's silhouettes.
  `float2x2(a, b, c, d)` is ROW-wise and `*` on matrices is component-wise; a Metal-only
  buffer still needs a `[[vk::binding]]` (one SPIR-V never references) or Slang warns (E39029).
- **The forward program is chunks, not modules**: `programs/forward.slang` `#include`s
  `forward/<chunk>.slang`, and `programs/shadow.slang` the head, the vertex chunk and
  `shadow-fragment.slang`; `ShaderChunks` reads the same files as its defaults, and
  `tests/shaderCompositionTests.cpp` holds the two equal (a chunk in the registry that no
  program includes would take an override silently). ONE library per program serves every
  variant: the features are the `vtFeatureMaskN` constants, bound per variant as Metal
  FUNCTION constants and Vulkan specialization constants, the shadow program's included
  (Metal refuses a pipeline from an unspecialised function that reads them). The vertex
  stage is a family of entries (`forwardVertex`, `forwardInstancedVertex`, `...SkyVertex`,
  `...ColorVertex`, `...PointVertex`, `...DynamicBatchVertex`, `...SkinnedVertex`,
  `...MorphedVertex`, `...SkinnedMorphedVertex`, Metal's `...InstancedColorVertex`):
  `ProgramLibrary::forwardVertexEntry` names Metal's from the variant, Vulkan's pipeline
  picks its module per draw. A chunk override (`ShaderChunks::set`, `Material::setShaderChunk`,
  material over registry) is Slang source replacing `forward/<name>.slang` wherever a program
  includes it, compiled at run time from the source tree (installed with the library, under
  the data directory), and its fingerprint keys the variant. Override the SMALLEST chunk that
  does the job: `forward-vertex-local` is a hook every mesh entry calls in the mesh's own space
  (`forwardLocalVertex(position, normal, tangent, uv0, uv1)`, a no-op by default), which a
  deforming material replaces instead of the whole vertex chunk (visutwin-sciviz's Navier-Stokes
  tubes do); the shadow program shares it, so the shadow follows. The fragment twin is
  `forward-fragment-user`: `forwardUserLitColor` (the lit colour from the albedo and normal,
  before fog and tone mapping: a shading model of its own, `instancing-gooch`'s Gooch),
  `forwardUserFogFactor` (after the fog curve) and `forwardUserFragmentEnd` (the colour as
  written), all the identity by default, and an override defines ALL THREE, reading the
  application's scene-wide values through `Scene::setUserShaderData` (`lighting.userData[0..3]`
  and the scene texture `userMap`); the Water script's underwater fog and caustics are such an
  override. What a fragment WRITES is the third hook, `forward-fragment-output`
  (`forwardFragmentOutput(inout color, inout ForwardFragmentOutputs)`): the forward body is
  `forwardShade`, and the entries in `forward-fragment-entries` hand its colour to the hook and
  write what their variant has room for: `forwardFragment` one colour, `forwardFragmentMrt2/3/4`
  one per attachment of the pass's target (the frame switch `setColorOutputCount`, from the
  target the forward pass draws into, `VT_FEATURE_COLOR_OUTPUTS_n`), `forwardFragmentDualSource`
  the colour and the second source for a material whose blend reads `BLENDMODE_SRC1_*` on a device
  that supports it (`VT_FEATURE_DUAL_SOURCE_OUTPUT`). By default every attachment gets the colour.
  The override may read `vtOutputNormal` / `vtOutputGloss`, which the lit path leaves behind.
  Slang emits the second source at `[[color(1)]]`; a pass over the MSL puts the member named
  `dualSourceSecondary` at `[[color(0), index(1)]]`, in the bundle generator
  (`dual_source_outputs`) and the run-time compile (`SlangCompiler::dualSourceOutputs`): two
  twins of one rule, change both. Declare `linearClampSampler` / `nearestClampSampler` in a program of your own at
  `register(s7)` / `register(s8)`, as the forward head does: the macros leave the Metal slot
  to Slang, which picks one nothing binds.
- **A stage that MAY discard must not exist in a variant that never does.** On Apple GPUs a
  fragment function containing a `discard` loses early depth testing whether or not the
  branch runs, so a discard gated only by a RUNTIME material flag costs every draw of the
  variant: gate it on the feature (`VT_FEATURE_ALPHA_TEST`, `_SHADOW_DITHER`,
  `_OPACITY_DITHER`), which specialisation removes. Likewise the shadow program defines
  `VT_SHADOW_PROGRAM`, and `forwardFinish` then writes only what a shadow fragment reads, so
  the shared vertex stage drops the normal frame there; its vertex entries return
  `ForwardVertexOut`, which in the shadow program carries only the position, the world
  position and the two UVs (`forwardVertexOut`, the identity in the forward program), so no
  shadow pipeline has an output its fragment does not read. A shadow fragment that needs
  another varying adds it there, at its forward location. Together these took the Slang shadow
  pass on `post-processing` from 35% over the hand-written MSL to level.
- **A forward vertex entry hands on `ditherId` (location 11, flat) beside `lodFade`**: the
  per-mesh offset of the opacity dither, `drawDitherId()` in `forwardFinish` (the mesh's fixed
  offset, packed into the model's `[0].w` by `setTransformUniforms`), only under the dither
  features. An entry drawing several members (instanced, dynamic batch) sets it again with
  `forwardMemberDitherId` from the member's index, or every instance dithers the same pixels. A
  draw of a mesh passes `MeshInstance::ditherId` to `setTransformUniforms` in EVERY pass, or the
  depth prepass and the shadow disagree with the forward draw. A matrix read straight from the
  per-draw block or a compacted instance record is not the model: go through `drawModel()`, and
  clear an instance record's `[0].w`. The shadow program's `ForwardVertexOut` carries it too.
- **A path gated only by a RUNTIME value is paid for by every draw of the variant, even when
  it never runs.** A uniform branch is cheap; the registers the dead path keeps live are not
  (lower occupancy, more ALU over more time). Where upstream compiles a path under a define,
  gate it on a feature (or a program's own specialisation word, below), keeping the uniform
  test inside. Measured on `ambient-occlusion` (Metal, 900x700): the compose program's
  stages on uniforms alone cost the pass 0.109 ms against 0.051 specialised (its switches are
  feature word 0, `compose_shaders::composeSwitches`, mirrored in `compose.slang`); the
  forward program's gloss and opacity map reads (`VT_FEATURE_GLOSS_MAP` / `_OPACITY_MAP`),
  the scene atlas's 4-way decode (`VT_FEATURE_ENV_ATLAS_RGBP` / `_RGBM`, a frame switch from
  `envAtlasEncodingOf`, which the binders' `envParams.z` also comes from) and the cluster
  loop's cookie path (gated on the cookie variants), with the loop's N.L early-out, took its
  forward pass's fragment time from 0.96 to 0.75 ms. A quad program may give the bits of a
  feature word its own meaning (`ShaderFeatureSet::setWord`,
  `useSlangShader(program, variant, features)`).
  Measure a candidate with `VISUTWIN_SLANG_RUNTIME` and a copied tree before porting it:
  the skybox rotation (`cubeMapRotate`) measured 0.03 ms and was left alone.
- **Call a slot-indexed helper with a LITERAL slot, one call per slot.** The shadow helpers
  take a slot (0 / 1) and pick the slot's map and parameters from it. Called with the light's
  slot as a runtime value, every inlined copy keeps both slots' lookups and selects between
  them; that made Metal `post-processing`'s main forward pass 20% slower than the
  hand-written MSL (which passed each slot's map as an argument), and passing the slot as a
  literal in an `if`/`else` brought it to within 1.5%. Arithmetic counts did not show it: the
  GPU counters read LESS ALU work over MORE time. Write any new per-slot helper call the same
  way, and an `if`/`else` rather than a ternary over two calls.
- **Inputs a variant may not read are read per variant, not per texture size.** Metal's
  `get_width() > 0` gate does not exist in Slang: a binder FLAG says what is bound
  (`reflectionDepthParams.zw` the planar reflection and its depth, `cameraNearFar.zw` the
  colour and depth grabs), and BOTH binders write it. A directional slot is a `depth2d` at 6
  / 35 or, under VSM, moments at 39 / 40: one of each pair per variant, chosen by
  `VT_FEATURE_VSM_SHADOWS`. A lane only one backend writes is a frame that is right on one.
- **A program whose vertex entry is named `...InstancedVertex` is its own instanced stage on
  Vulkan** (`createShaderFromCode`): a Vulkan pipeline adds the per-instance binding only for
  a shader with an instanced vertex module, which the forward program names
  `forwardInstancedVertex`. Read the instance vectors at Metal attributes 6-9 and Vulkan
  locations 5-8 from the 64-byte instancing format (Vulkan's instance layout carries no
  colour); `gizmo-line` is the example.
- **Write `SV_VulkanVertexID` / `SV_VulkanInstanceID`, not `SV_VertexID` / `SV_InstanceID`.**
  The latter subtract the base vertex and instance (D3D's meaning), which on Vulkan declares
  the DrawParameters capability the device does not enable (a validation error), and differs
  from what every storage draw and the morph stage index by. The Vulkan forms are
  `gl_VertexIndex` / `gl_InstanceIndex` and Metal's `[[vertex_id]]` / `[[instance_id]]`.
- **The sky's view ray is the PRE-TRANSFORM vertex position** (carried in `worldNormal`,
  Metal's choice, which survives globe scale), not the world position minus the camera as the
  hand-written GLSL had it; the two agree for any sky mesh centred on the camera.
- **The bundle carries each SPIR-V entry's reflected layout** (`SlangBundledProgram::Entry::
  bindings` / `pushConstantBytes`: every descriptor the entry's module uses, from slangc's
  reflection JSON joined to the module's own decorations). Vulkan's `validateForwardLayout`
  refuses a forward or shadow entry that leaves the descriptor contract, and
  `tests/slangBundleTests.cpp` holds the material, lighting, particle and splat blocks against
  their C++ structs and the 128-byte draw push block. A new block shared with C++ gets a line
  there. Every compute entry also carries its `[numthreads]` (`Entry::threadGroupSize`, from
  the same reflection on each target built; the generator stops if the targets disagree or a
  compute entry has none), and a runtime compile reports it too
  (`SlangCompileResult::entryPointThreadGroupSizes`): an MSL kernel declares no workgroup
  size, so Metal's dispatch takes it from there (`ShaderCode::computeThreadGroupSize`), while
  Vulkan reads the SPIR-V's own LocalSize (`spirvComputeLocalSize`, in `VulkanShader`).
- **Never put a scalar after a 3-vector in a block C++ fills.** In a Slang constant block a
  `uint3` / `float3` is 16 bytes on Metal and 12 under Vulkan's std140, so the scalar after it
  lands at offset 16 on one and 12 on the other, and one backend reads it out of the wrong
  bytes (the dispatch-threads GPU test counted every row of threads twice on Metal). Pack the
  pair as one `uint4` / `float4`, as every engine block does.
- **Known per-backend differences kept in one source**: the point size (3 on Metal, 1 on
  Vulkan, DEVIATION marked at `forwardPointVertex`), Vulkan's instancing has no instance
  colour (the material's base colour), and the rounding of
  compose's ACES2, the particle spawn sphere and the wide-line dash modulo, which follow the
  MSL they were ported from.

## Shader System

`ProgramLibrary` resolves the forward and shadow variants: options from the material, the
draw and the frame switches, an exact `VariantKey`, then the variant cache, building a variant
on a miss from the Slang program's one library (see the single-source section). **ShaderChunks**
(`shader-lib/shaderChunks.h`) is the forward chunk registry: the files under
`engine/shaders/slang/forward`, overridable globally via
`getProgramLibrary(device)->chunks().set(name, src)` and per material via
`Material::setShaderChunk(name, src)`, as Slang; resolution is material > registry > default,
and both override sets' content hashes fold into the variant key.

- **Fog has a TYPE** (`FogParams::type`, `Scene::setFogType`): NONE/LINEAR/EXP/
  EXP2, uploaded in `fogStartEndType.z`, where 0 also means off. Fog depth is
  the LINEAR VIEW DEPTH (`fragViewDepth`, clip.w from the vertex stage), not the radial
  distance to the camera. No example uses fog, so a change
  here has to be driven deliberately to be seen at all.
- **A pass that samples the depth it has attached must call
  `RenderPass::setDepthReadOnly(true)`.** Sampling an attachment is legal only
  when it is bound read-only, and a combined image sampler can never be given
  `DEPTH_STENCIL_ATTACHMENT_OPTIMAL`; the Vulkan backend uses the flag for the
  attachment, its transition and the descriptor alike.
  `RenderPassVolumetricFogCombine` is the one that does this today. The flag
  cannot be inferred: the depth ops set `storeDepth` to PRESERVE depth for later
  passes, which is indistinguishable from writing it, and the quad texture
  bindings are not known at `startRenderPass` because passes set them in
  `execute()`.
- **Verify the measurement before believing the finding.** A bad experiment, not bad
  code, can produce a "bug" that does not exist. Three rules, each of which catches
  one: capture the reference and the change from ONE source state (a
  screenshot taken before an example was instrumented reads every unrelated
  difference as a regression); check the STIMULUS actually reached the code (a
  test hook placed above the example's own setter was overwritten every run); and
  prefer a one-line `spdlog` of what the binder receives over a shader probe,
  which puts a transfer curve and a bundle rebuild between you and the answer.
  A fourth: when a change moves a LOT of pixels by very LITTLE (a few percent of the
  frame at one count, with a thin tail at silhouettes), suspect something that moved the
  CAMERA or the geometry, not the shading — and when two targeted reverts each change the
  count by nothing, stop guessing and BISECT. Revert every changed file in a scratch
  clone, confirm that build reproduces the reference EXACTLY (0 pixels; without that
  check the bisection proves nothing), then add the files back in halves. For example, a
  camera forward vector rebuilt through a quaternion that agrees with the trig it
  replaced only to 3.6e-7 is enough to shift every pixel by a count.
- **`forward/common-brdf.slang` owns the BRDF terms**: `directSpecularLobe` (a light's
  `D * Vis`), `distributionGGX`, `getVisibilitySmithGGX` (a VISIBILITY term — the
  `1/(4 NdotL NdotV)` is folded in, so call sites write `D * Vis * F` with no division),
  `getFresnel` (gloss-aware, DIRECTIONAL lights only — punctual lights take bare
  specularity) and `getFresnelCC`.
- **A light's specular lobe is normalised BLINN-PHONG by default, GGX only on request**
  (`StandardMaterial::setEnableGGXSpecular`, `VT_FEATURE_GGX_SPECULAR`, variant bit 36 for
  another material), as upstream, whose `enableGGXSpecular` defaults off and is set by its
  glTF anisotropy extension alone. Exponent `2^(11 gloss)`, scaled by `(n + 2) / 8`, times
  the Fresnel, the radiance and NdotL, in both light loops, the clearcoat included (its
  lobe at the coat normal and gloss, weighted by the SURFACE's NdotL, `getFresnelCC`).
  Anisotropy is a GGX lobe and needs the flag. GGX everywhere made a rough metal's
  highlight about half as strong as upstream's (`opacity`'s gloss-0.4 ground: 83-147
  across the frame upstream, 91-126 here; with Blinn-Phong the five points measured match
  upstream's live frame exactly). The environment reflections are not affected. A private copy of a BRDF term in another chunk is a divergence
  between the two light loops waiting to happen.
- Keep each chunk a self-contained override target. The material-flag constants and
  `applyUvTransform` live in `common-material-flags`, not in `common-tonemap`, so a minimal
  tonemap override does not drop them.

**Fullscreen effects use `QuadRender`** (`scene/graphics/quadRender.h`), not
device virtuals. Every engine quad pass is a Slang program
(`RenderPassShaderQuad::useSlangShader(program, variant)`, the vertex stage and
`QuadVarying` from the `vtquad` module). A custom quad pass written as MSL + GLSL goes
through `getOrCreateQuadShader` (`quadShader.h`) with the prelude and vertex stage from
`quadShaderSource.h` (`useCachedShader`); nothing in the engine uses that route. A quad pass is otherwise a shader,
up to 12 input textures, and one uniform block. Inputs 0-7 are the first eight material rows;
inputs 8-11 (`VT_QUAD_EXTRA_INPUTS` in `shaderBindings.h`, `kQuadTextureInputs`) are separate
images on both backends, Metal texture 8-11 and the Vulkan bindings of the material rows named
there, read through `quadSampler`; `VT_DECLARE_QUAD_ARRAY_INPUTn` declares any input as a
texture array. **On Vulkan a quad draw's shared sampler (set 1 binding 24) is a clamp, linear-mip,
non-anisotropic one (`_quadExtraSampler`), Metal's post sampler**; a material draw keeps the
repeating, anisotropic material sampler there. Read through the material one, a quad input
wrapped at the screen edge on Vulkan alone (a lens flare leaving one side came back on the
other). A quad input that must REPEAT (tiling noise) asks for its texture's own sampler
(`setQuadTextureOwnSampler`): Metal then binds it at the input's linear slot instead of the post
sampler. A quad pass may draw a vertex buffer of its own instead of the fullscreen triangle
(`RenderPassShaderQuad::setGeometry`, a triangle list in the standard 56-byte layout, written
per frame into a ring of `maxFramesInFlight` buffers). The block rides the per-draw MATERIAL slot (Metal buffer 3 / Vulkan
set 0 binding 0) via `GraphicsDevice::setQuadUniformData`; `kPerDrawUniformCapacity`
(1104; `MaterialUniforms` itself is 1104 bytes and is asserted to fit) sizes that slot, the Vulkan material descriptor's range, and the padded
allocation behind it. A smaller block is copied into the front of a full-size
allocation, so never shorten the allocation. Quad passes draw an oversized
fullscreen TRIANGLE and, on Metal, bind `_postSampler` (linear, clamp, no anisotropy),
not the scene sampler, at slot 0 and at every input's own linear slot (see the
single-source section); Vulkan samples a quad input through the texture's own sampler.
**Both must reach a texture's MIPS**: Metal's post sampler has a linear mip filter because
Metal's default ("not mipmapped") samples level 0 whatever `level()` asks for. Without it the
env bake's Lambert convolution (LOD 4.5 and up) read the full-resolution cube, and an atlas
baked from one HDR had an ambient rect matching Vulkan's at a correlation of 0.35 (now
0.9999, and 1.0 for the reflection levels). Single-mip render targets cannot tell the
difference; the golden images stayed bit-identical.

Migrated: VSM blur, volumetric fog, CoC, DOF blur, depth-aware blur, compose,
SSAO, TAA, the whole env family (equirect-to-cube, reproject, convolve, atlas —
see `scene/graphics/envBake.h`), and the GPU particle simulation, which runs
over the generic `Compute` seam (the Slang program `particle-sim`).
**The effect-pass migration is DONE.**

What is still virtual is not debt. `copyRenderTarget` and `generateMipmaps` are
generic device operations. `setParticleState`, `setGSplatState` and `setMorphState`
bind per-draw resources at fixed slots — the same job as `setVertexBuffer` — and
stay three named calls rather than one tagged call because they differ in arity and
own different slots (particle and gsplat share 7/11, morph uses 9/10).

A compute effect goes through `Compute` + `GraphicsDevice::computeDispatch`, not a
new virtual. Parameters bind by NAME in sorted order, at per-backend indices for
which the table in `compute.h` is the contract; when the parameters are a struct
rather than a few scalars, use `Compute::setUniformBlock` to supply the block
verbatim instead of naming 44 floats whose order would then depend on their
spelling.

**Offline (out-of-frame) work** goes through `GraphicsDevice::beginOfflineWork` /
`endOfflineWork`. Between them the ordinary render-pass and draw API is usable, so
a bake is written once over QuadRender. The two backends differ deliberately:
Metal encodes the bake into its open command buffer like any other pass and never
WAITS (inside a frame it is submitted with the frame, outside one it is committed
when the scope ends; `graphics/reflection-cubemap` re-bakes every frame, where a stall
would serialise CPU and GPU); Vulkan records into a one-shot buffer and WAITS, because that is what
makes reusing the frame-scoped uniform ring and descriptor pools safe. A bake must
also set its own blend, depth and cull state — nothing outside the frame graph
has — and `beginOfflineWork` flushes pending uploads first, because a texture
created without host data marks its tracker SHADER_READ_ONLY while the actual
transition is still sitting in the deferred upload queue. `endOfflineWork` flushes
AGAIN before submitting, as the frame path does before its own submit: building
the first `RenderTarget` over such a texture RECREATES its image
(`Texture::setRenderTargetUse`), which for a bake happens inside the scope, and the
new image's queued transition must land ahead of the barriers recorded against its
tracker; landing after them, every env bake renders, mips and samples a cube the GPU
still has UNDEFINED (VUID-vkCmdDraw-None-09600 in the smoke test). Any new one-shot or
offline submit owes the
same flush immediately before `vkQueueSubmit`.

## Contracts you must not break

### Adding a `MaterialUniforms` field

`MaterialUniforms` is declared ONCE, in `scene/materials/materialUniformFields.h`,
as an X-macro field list (`X(shaderType, name, default...)` — variadic so a braced
initialiser's commas stay in one argument). Everything else is emitted from it: the C++
struct in `material.h` and the Slang `MaterialData` that `generate_shader_bindings.py` writes
into `bindings.slang` (`VT_DECLARE_MATERIAL_DATA`, the one declaration every program and
stage includes). **Adding a field is one line.** The bundle's reflected block size is held
against `sizeof(MaterialUniforms)` (`tests/slangBundleTests.cpp`, and Vulkan's
`validateForwardLayout`); the struct asserts that its size is a multiple of 16. The struct is
a plain aggregate so `alignof` is 4, not 16 — the layout works because every `vec4` in the
list lands 16-aligned by construction. An array of eight `vec4` is the type `vec4x8`
(`float[8][4]` in C++, `float4 name[8]` in Slang, stride 16 in std140 and Metal alike); the
clipping planes are the two today.

**The LIGHTING block is ONE layout on both backends** (`platform/graphics/lightingBlock.h`,
`LightingBlock` / `GpuLightBlock`, 3360 bytes, asserted there and in `vulkanRenderPipeline.cpp`,
and held against the bundle's reflection by `tests/slangBundleTests.cpp`): Metal binds it at
buffer 4, Vulkan at set 2 binding 0, and the Slang `LightingData`
(`forward/forward-fragment-head.slang`) declares it field for field under the SAME names. The
atmosphere rides inside it. `packLightingBlock` lays
`deriveLighting`'s result out ONCE; each backend's `setLightingUniforms` calls it and keeps
only what it owns (Vulkan's grab flags and reflection blur, each binder's cluster, probe,
environment, sky-rotation, dither and debug-pass setters, all writing the same named
fields). A new lighting value is decided in `deriveLighting`, laid out in
`packLightingBlock`, and declared in the Slang struct at the same position; the size asserts
catch a struct that drifted, the goldens catch a lane that did. A value only one binder writes
is a frame that is right on one backend (Metal once never wrote the grab and reflection flags).

What IS single-sourced is the block's CONTENT: `deriveLighting`
(`platform/graphics/lightingDerivation.h`) decides every value both layouts carry — the
sRGB decode of ambient, light and fog colours, the SH and view-projection packing, the
area-light up axis, the local shadow slots (spot matrix, omni near / far / RELATIVE bias,
the unused-slot defaults), the cookie slots, when a directional slot counts as active,
each light's colour / intensity split and which clustered lights the draw accepts — and
each backend's `setLightingUniforms` only lays the result out. The split is
`lightRadiance` (`platform/graphics/lightRadiance.h`), a reproduced quirk: at intensity 1
or more the colour is decoded and then scaled, below 1 the decoded colour is scaled by
intensity^2.2 (0.5 shades at about 0.22, not 0.5). Binders pack `DerivedLight::intensity`, never
`GpuLightData::intensity`, and anything else that shades a light (clusters, volumetric
fog, the GPU lightmapper's split sun copies) goes through the same function. A new
lighting value is decided there, then copied by both binders; a value derived inside
one binder lets the two backends drift apart.

### Adding a shader feature

`platform/graphics/shaderFeatures.h` defines the `VT_SHADER_FEATURES` entries used
by both backends. Add the `X(Symbol, "VT_FEATURE_NAME")` line and nothing else:
indices are assigned automatically from declaration order, `ShaderFeatureSet`
stores them as `kShaderFeatureWordCount` 32-bit words and widens by one word
every 32 features, `vulkanRenderPipeline` binds one
specialization constant per word, and the bundle generator emits matching
`vtFeatureMask<N>` constants plus `vtFeatureEnabled(bit)`. Nothing persists an
index across builds, so the list may be reordered freely.

Shader variants are cached on an exact `ProgramLibrary::VariantKey` (program-name
hash + the feature set itself + chunk-override hashes), compared in full rather
than folded into one integer, so no two variants can alias.

**A material remembers the forward shader it resolved to, and three things key that
memo.** `getForwardShader` rebuilds the options, the program name and the variant key
only when the material's `uniformsVersion()` moved, the draw's flags differ, the
library's frame switches differ (`forwardFrameBits`) or the chunk registry changed;
otherwise it returns `Material::forwardShaderMemo()` (two entries, held weakly). So:
a material mutator that changes a FEATURE without `markUniformsDirty()` keeps the old
shader, and a new frame switch on `ProgramLibrary` must be added to
`forwardFrameBits()` or it changes no variant for a material already drawn. Debug
builds resolve in full on every memo hit and assert the two agree;
`tests/forwardShaderMemoTests.cpp` moves each input.

### Adding a texture slot

**A material map is a LANE of the draw's lanes block, not a row of the binding table**
(`scene/materials/materialMapLanes.h`, ARCHITECTURE.md "Phase 1 design" and "Phase 2 design"):
EVERY program that reads a material's map reads it through the bindless table
(`platform/graphics/bindlessTable.h`, Metal buffer 13 / Vulkan set 7, one argument buffer or
update-after-bind set per in-flight frame, synced from the process-wide registry in
`bindlessResidency.h` at frame start AND before a draw when the registry moved since, so a
texture that joins or is recreated mid-frame, such as a render target resized in the update, is
seen by that frame's draws (synced at frame start alone, the dynamic sky's cloud buffer read a
freed texture for its first frame on Metal; the draw's lanes are packed BEFORE that sync, because
packing is what gives a new texture its index: the other way round its first draw read white, and
a texture replaced every frame never showed); 2D textures, texture ARRAYS and VOLUMES each in an
index space of their own, a cube map in none), by the lane the device uploads per draw at Metal buffer 14 /
Vulkan set 0 binding 1 (`MaterialMapLanes`, 112 bytes: `GraphicsDevice::drawMapLanes`, the
bound material's `packedMapLanes()` from `getTextureSlots` with the instance's own lightmap
written over the lightmap lane). So a material with a block of its own (the water, the HUD,
the gizmos, the particles, the dynamic sky, the examples' shader materials) packs lanes like
any other, and its program declares `VT_DECLARE_BINDLESS_TABLE` and `VT_DECLARE_MAP_LANES` and
reads `VT_MAP_SAMPLE(VT_MAP_LANE_<name>, uv)` (`_LEVEL`, `VT_MAP_ARRAY_SAMPLE`,
`VT_MAP_VOLUME_SAMPLE_LEVEL`), on BOTH backends: a fixed sampler in one backend's branch drops
the texture's addressing and mips there, and the two then draw the map differently. A QUAD pass has no material, so its lanes are zero and a lane
read there returns the white 1x1: a program serving a material draw AND quad passes (the
dynamic sky) declares one reader per map PER PASS, over the lanes in the material pass and over
the quad inputs in the others (its clouds read white, "no clouds", with the lane readers shared).
Adding a map is one line in `materialMapLanes.h` (its slot
number, which stays the material-facing name) plus a `VT_MAP_FUNCTIONS` line in the forward head
and the read; no row, no binder case. Every map reads through its TEXTURE's own sampler state
(wrap, filter; sampler 0 is the default state), whatever lane it is on: formerly only
the six former combined rows (0, 1, 3, 4, 5, 19) did and every other map read the default
state, so a clamped planar reflection map or material env atlas wrapped at its edges. The capacities
(`kBindlessTableTextureCapacity` 16384 on both backends: a globe's ground view draws ~1,800 tile
images; 64 arrays, 16 volumes, 64 samplers; past them an index reads white, with one error) are
bounded on Vulkan by the UPDATE-AFTER-BIND limits (per stage and per set: a million images and
1024 samplers on MoltenVK 1.4.2), which the device checks at creation, and set 7 is the last
set MoltenVK allows. `maxPerSetDescriptors` is NOT one of them: it is a size every layout up to
it is guaranteed, and MoltenVK's 1212 (with `vkGetDescriptorSetLayoutSupport` answering false
above it) counts against its non-argument-buffer limits, while it creates, allocates and reads
a 16k-image argument-buffer set correctly; `tests/bindlessGpuTests.cpp` reads the last entry.
The validation layer turns that answer into VUID-vkCreateDescriptorSetLayout-support-09582,
which the device's validation callback ignores BY NAME (on every driver: no other layout comes
near the limit), so a NEW set past `maxPerSetDescriptors` is not reported either. Vulkan writes a frame slot's 2D entries only up to the highest index registered so far. A
Vulkan device without descriptor indexing and update-after-bind sets has no forward rendering
and says so at creation. `tests/bindlessResidencyTests.cpp` holds the registry, the kinds and the lanes,
`tests/bindlessGpuTests.cpp` (`gpu`) the table on the real device.

**The binding table is `platform/graphics/shaderBindings.h`, and a slot is ONE ROW there**
(`VT_MATERIAL_TEXTURE_BINDINGS` for Vulkan set 1: the QUAD inputs, the shared sampler and the
quad extra rows, and nothing a material binds; `VT_SCENE_TEXTURE_BINDINGS` for set 3, the
per-pass scene textures). Each row names the
Metal fragment texture slot, the Vulkan binding, the descriptor kind and whether the map
keeps its own sampler, and everything else is derived from it with its previous literal
pinned by a `static_assert` beside it: `MetalTextureBinder::kMaxTextureSlots`, the material
slots Metal clears, `kMaterialSamplerTextureSlots`, `kMaterialTextureBindings`,
`vulkanMaterialBindingIsSeparateImage`, `kMaterialExtraSamplerBinding`,
`kSceneTextureBindingCount`, `vulkanSceneDescriptorType` and the generated `bindings.slang`
(`tools/generate_shader_bindings.py` through `tools/shader_bindings.py`, one `VT_DECLARE_*`
macro per row with both `register()` and `[[vk::binding]]`), which is what the shaders declare
their bindings with. Adding a row needs the macro in the program that reads it and the binder
code that fills it; Vulkan's `validateForwardLayout` refuses a forward or shadow entry whose
reflected bindings fall outside the table. The rules the rows encode:

- Metal fragment SAMPLER slots: 0 the draw's general sampler, 7-10 the forward program's
  scene samplers, 3-15 the quad inputs' (next entry); a material's maps bring their samplers
  from the table, so no slot is a material's. The rows with `ownSampler` are the quad inputs
  Vulkan binds as combined samplers (the texture's own state). The material rows' Metal slots
  are 0-5, 17, 19, 23 and 7 / 13 / 14 (the quad inputs 0-11); the scene
  slots 2, 6, 8-12, 15-16, 18, 20-22 and 24-30, 35-40 and 46 (35 the second directional shadow
  map, 36 the clustered cookie atlas, 37-38 the VSM spot moments and 39-40 the two
  directional maps AGAIN as VSM moments: the Slang forward program reads a directional slot
  as a `depth2d` at 6 / 35 or as moments at 39 / 40, one of the pair per variant by the VSM
  feature, since a colour map in a depth argument is a type mismatch; 46 the scene's user
  map, Vulkan set 3 binding 24, `Scene::setUserShaderData`). No row is a vertex-stage
  texture any more (the displacement map was vertex texture 41; a lane now): were one added,
  its Metal slot must be clear of every fragment slot, because Slang declares every global on
  every Metal entry point and two resources at one index fail Apple's compiler even across
  stages. Slot 7 is a quad input row (a scene depth bound there
  overwrote it on every draw and Metal rendered every clearcoat map as absent), so a scene
  row must not reuse a material row's Metal slot: the table is where that collision is now
  visible in one place.
- On Vulkan, MoltenVK inherits a 16-SAMPLER-per-stage limit across the ordinary sets and the
  fragment stage is at it, so a new ROW is a SEPARATE image (`SeparateImage`: `texture2D`
  read through the shared sampler at set-1 binding 24), the treatment the parallax height
  row, the detail normal, the displacement row and the three clearcoat rows (7/13/14) get;
  the light cookies do the same on set 3. The bindless set is an update-after-bind set,
  which MoltenVK backs with a Metal argument buffer and bounds at 1024 samplers instead.
- **A material names a texture by its SLOT** (`TextureSlot::slot`, what `getTextureSlots`
  returns: the Metal fragment slot the map once bound at, `kDisplacementMapMetalSlot` 141
  for the displacement map), the number the lane table is keyed on
  (`materialMapLaneForSlot`). A slot without a lane packs nothing, silently: add the lane.
- APPEND a material row, never insert it in numeric order: a quad pass's texture slot i is
  the i-th material row, so an insertion moves every quad input after it. The layout, the
  descriptor writes and the draw binding all read `kMaterialTextureBindings`; do not copy
  the list anywhere: with copies, adding a slot to two of the three writes every binding to
  the wrong index.
- Set 3 is sized by `kSceneTextureBindingCount` and typed by `vulkanSceneDescriptorType`, both
  from the scene rows; the pipeline's reflection check compares each scene binding's KIND,
  not just its number.

### Metal buffer slots

0=vertex, 1=index (the scene block, vertex AND fragment), 2=model, 3=material,
4=lighting (fragment, and vertex for a program reading the camera from it: the grid), 5=scene, 6=palette (dynamic batch + skinning, **mutually exclusive**),
7-8=clustered (fragment) / gsplat data and order, particle pool and sort order (vertex),
9=morph deltas / a mesh emitter's vertices (vertex only; the atmosphere the fragment stage
once took there is inside the lighting block), 10=morph params, 11=gsplat / particle params
(particle params reach the fragment stage too), 12=gsplat SH (vertex), 13=the bindless
table's argument buffer and 14=the draw's map lanes (both stages;
`platform/graphics/bindlessTable.h`; the Vulkan twins are descriptor set 7, the eighth and
last MoltenVK allows, and set 0 binding 1: the draw layout has eight sets when descriptor
indexing is on).

Vulkan does NOT mirror these numerically — it binds through descriptor sets
(`vulkanUniformLayouts.h`). Keep the two mappings in sync conceptually, not by
index.

The particle, gsplat and storage-draw paths SHARE slots 7 and 11. One mesh
instance is a storage draw, a particle draw, or a splat draw, never two at once.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **The Slang bundle depends on EVERY file under `engine/shaders/slang/`**
  (`file(GLOB_RECURSE ... CONFIGURE_DEPENDS)` in `engine/CMakeLists.txt`), so a
  chunk or module edit regenerates it in any build that reaches the engine target,
  and a new chunk file joins without a reconfigure. Do not go back to a hand list:
  one that names only the programs leaves a chunk edit unregenerated even in a full
  build, so you measure the previous binary.
- **A custom shader written in MSL AND GLSL (`ShaderSourceSet`) is shared only by
  CONVENTION**: the two bodies can drift and one language carry an older stage unnoticed.
  Every engine shader is single-source for exactly this reason; before blaming a backend
  for a gap in a custom shader's pixels, read its two bodies side by side.
- **Screen-space derivatives are undefined inside the per-light loop**, which sits
  behind fragment-varying `continue`s. An undefined mip LOD reads a fully averaged
  mip — a cookie becomes a flat wash of its own average. Sample with an explicit
  LOD 0 (`level(0)` / `textureLod`). That includes EVERY shadow tap, on both
  backends: the cascade dither puts neighbouring pixels in different atlas
  quadrants, and an implicit-LOD `texture()` under an anisotropic sampler (Vulkan)
  then averages other cascades into the tap, so each dithered pixel comes out darker
  than either cascade alone.
- **Initialize every `static` global in Slang that a branch may skip writing.** GLSL zeroes an
  initialized global; Slang's `static float3 x;` is undefined on both targets, and garbage times
  zero is still NaN or Inf. The dynamic sky's sun disc, written only by the day model, was read at
  night: random blown-out pixels in different places on Metal and Vulkan, bloomed into blobs.
- **`Engine::precompile` builds a frame's render pipelines in parallel before the frame renders,
  and a pass takes part only through `RenderPass::precompile`.** The next `render()` builds and
  culls the frame (`Renderer::setPrecompileFrame`: no frustum or visibility-range test unless
  `PrecompileOptions::frustumCulling`, no one-shot shadow consumed, cull sets dropped after) and
  calls `FrameGraph::precompile`, which calls `precompile()` on every pass that would execute; no
  device frame is begun, so `renderVersion()` does not advance and nothing is presented. A pass
  that overrides it runs its draws between `GraphicsDevice::beginPrecompilePass(this)` and
  `endPrecompilePass` (`runPrecompileDraws`), where each backend's `draw()` / `multiDraw()`
  computes the pipeline it would bind and hands a new one to its cache's `request()`, built on a
  `PipelineCompileQueue` thread; the frames after it render nothing (the update runs) until
  `precompilePendingCount()` is 0, firing "precompile:start" / "progress" / "end". The forward
  pass, the three shadow passes, every quad pass and the Gaussian mipmap pass override it; a pass
  that does not builds its pipelines when it first renders, as before. Four rules: (1) a
  precompile override fires no event and consumes nothing the next frame relies on; (2) a pass
  that returns early when an input a rendered frame publishes is missing (the fog passes and the
  scene depth map) lets a precompile pass through, since the draw binds nothing; (3) a backend
  setter that takes FRAME memory (a ring allocation: palettes, morph parameters, cluster
  buffers) returns early under `precompilePass()`, as no frame is open; (4) a pipeline build
  reads nothing the render thread may change: Metal's attachment formats are captured first
  (`MetalPipelineTargetFormats`), Vulkan's states are copied into the job, `MetalShader::
  getLibrary` is locked, and `replaceShaderCode` and Vulkan's pipeline-cache save wait for the
  queue (`waitPrecompileIdle`). A `get()` of an entry still building waits for it. The
  frame-graph phase OVERLAPS a PROGRAM phase: the first frame asks the program library for
  the run-time Slang programs the scene's materials need (`ProgramLibrary::requestSlangPrograms`:
  a material with chunk overrides, its shadow program only when `shadowNeedsMaterial`, every
  program under `VISUTWIN_SLANG_RUNTIME`), which compile on the library's own compile threads,
  and builds the frame graph in the same frame with `setSkipCompilingPrograms(true)`: a variant
  of a program still compiling resolves to null and is not cached, and a draw whose variant is
  null clears the bound shader in a precompile pass (`bindMaterial`, the depth-only draw), so it
  requests no pipeline instead of one for the previous shader. If anything was skipped, the frame
  graph is built again in the first frame no program is compiling; pipelines already requested
  are found in the caches. A frame state the scene changes in its first frames (`car-showcase`
  switches its headlights on) can make the first pass build a variant the frames then never use:
  two background builds, not a stall. Overlapping the phases measured (`car-showcase`, medians of
  three alternated runs) Metal warm 708 -> 649 ms, cold 2534 -> 2505 ms, Vulkan cold 3263 -> 3091
  ms: small, because its two run-time programs are where most of its pipelines come from, and
  those cannot start before their program. Outside a precompile `slangProgram()` waits for a program
  still compiling rather than compiling it again. A new path that resolves forward or
  shadow variants with a material's overrides owes the same choice in `requestSlangPrograms`, or
  its programs compile serially in the frame-graph phase. Measured cold first frames (Metal
  Debug / Vulkan Release): `post-processing` 648 -> 214 ms and 2200 -> 191 ms, `clear-coat` 649
  -> 61 ms on Metal; `car-showcase` with the program phase against without it (medians of three
  alternated runs): Metal warm 3098 -> 1870 ms, cold 5244 -> 3841 ms, Vulkan cold 5431 -> 3367
  ms; with the MSL scanners too, Metal warm 1040 -> 680 ms and Vulkan cold 5270 -> 3380 ms.
  `graphics/shader-precompile` makes every shader new each run, so its 3.5-6.5 s is the GPU
  compiler's, not the engine's. A static scene renders bit-identically with it. `tests/precompileTests.cpp` holds the frame
  flow, `tests/slangConcurrencyTests.cpp` the concurrent compiles; `VISUTWIN_PRECOMPILE=1` drives
  any example.
- **After the first rendered frame a draw whose program or pipeline is still building is LEFT
  OUT, not waited for** (`Engine::setDeferUnreadyDraws`, on by default; the engine sets
  `GraphicsDevice::setDeferUnreadyDraws` from the second frame). A pipeline the cache lacks is
  requested on a compile thread (Metal `MetalRenderPipeline::tryGet`, Vulkan
  `VulkanRenderPipeline::tryGet`) and the draw, and every draw continuing its sequence
  (`_skippingDrawSequence`), is skipped; a run-time Slang program (chunk overrides,
  `VISUTWIN_SLANG_RUNTIME`) is requested on the library's compile threads and its variant resolves
  to null, uncached, until it is built (`skipsCompilingProgram`). Who may skip is a SCOPE the draw
  site sets (`GraphicsDevice::DrawDeferralScope`): the forward, prepass and motion-vector draws of
  a camera with `Camera::deferUnreadyDraws` (default true; false on every bake and probe capture
  camera), the shadow draws of a REALTIME light only. A quad pass sets none (`Auto`: programs may
  compile off the frame, but its draws wait), and a precompile pass or an offline scope never
  skips. So a new draw site sets a scope or waits, a capture that is read as it renders opts its
  camera out, and a null variant is skipped through `nullVariantSkipsDraw()`, never by keeping the
  previous shader bound. The frame statistics count the draws left out (`deferredDraws`). Off,
  every changed path is the blocking one it replaced. A screenshot run of the examples turns it off
  (`VISUTWIN_DEFER_DRAWS=0/1` overrides), the golden script strips the override, and the C API
  turns it on only with `VT_ENGINE_DEFER_DRAWS` (0.9; VisuTwin.jl `deferdraws=true`), since a
  frame read back must hold everything. `tests/drawDeferralTests.cpp` holds who may skip.
- **A shader is CREATED before the frame's first pass draws, and on Metal creating it is
  what starts its compile.** `MetalShader` compiles its library asynchronously from its
  constructor and `getLibrary` waits for it. Compiling MSL source is the whole cost of a
  shader the system has not cached (about 0.4 s each; the back-end pipeline step is a
  twentieth of that), so shaders compiled on first use make a frame that needs sixteen
  new ones wait for them in a row — a 7 s first frame on `post-processing` with a cold
  system cache, 1.5 s with them compiling side by side. Three pieces keep the creations
  ahead of the uses: `FrameGraph::render` calls `RenderPass::prepareShaders()` on every
  pass (and its before/after passes) before the first executes; the forward pass
  resolves its render actions' variants there (`Renderer::prepareForwardShaders`, due on
  the first frame and the frame after one that built a variant); and
  `renderForwardLayer` resolves once more right before its draw loop, with the frame
  switches as they then are (one of them, the lighting-mode SSAO texture, is published
  by a pass of the same frame). A NEW PASS creates its shaders in `prepareShaders()`
  (a quad pass: `useCachedShader`; a depth-only pass: `prepareDepthOnlyShaders`) and
  calls it from `execute()` too; one that creates a shader in `execute()` alone still
  renders, and waits alone for its compile the first time. An override must cost nothing
  once its shaders exist. Measure a change here COLD: move
  `$(getconf DARWIN_USER_CACHE_DIR)/com.visutwin.<category>.<name>` aside for the run and put
  it back (a warm first frame is ~40 ms whatever the code does).
- **Vulkan keeps its compiled shaders between runs itself** (`ShaderDiskCache`, in
  `~/Library/Caches/visutwin-engine` or `$XDG_CACHE_HOME/visutwin-engine`;
  `GraphicsDeviceOptions::persistentShaderCache` / `shaderCacheDirectory`;
  `VISUTWIN_SHADER_CACHE_DIR=<dir>` and `VISUTWIN_SHADER_CACHE=0` override both). Two
  things go there: the SPIR-V `vulkanCompileGlsl` compiles at run time (every quad pass
  and custom shader), keyed on the stage, the defines and the WHOLE source — an entry is
  found by a hash and accepted only when the stored key matches byte for byte — and the
  device's `VkPipelineCache`, which every graphics and compute pipeline is created
  through (`pipelineCache()`, then `notePipelineCreated()`) and which is written back
  120 frames after the last new pipeline and when the device goes away. Without them
  every run reconverts each pipeline's SPIR-V (on MoltenVK most of a pipeline's
  creation) and reruns shaderc: a warm first frame of 300 ms instead of 70. A compile
  setting changed in `vulkanCompileGlsl` must change the tag at the top of its cache
  key, or old entries are served. The PIPELINE cache is one file per APPLICATION
  (`GraphicsDeviceOptions::pipelineCacheName`, the executable's name by default): a
  `VkPipelineCache` never sheds an entry, and MoltenVK compiles every library in one when it
  is created, so a cache shared by every program grew to 85 MB and each example's start
  paid for all of them (176 ms warm against 9 ms for its own 1 MB, and long enough cold to
  time captures out). A cache over 32 MB is not loaded (the next save writes only that
  run's pipelines), and a save whose size has not moved is skipped (MoltenVK writes the
  same entries in a new ORDER each time, so compare sizes, not bytes). Once a process,
  `ShaderDiskCache::prune` removes temporaries older than an hour (a writer killed
  mid-store), entries not modified for 14 days (a hit refreshes the time once a day, the
  access time being unreliable) and the oldest past 256 MB, touching only files named as
  the cache names them. `vulkanSmoke` points the cache at a directory of its own;
  `tests/shaderDiskCacheTests.cpp` holds the format, every miss and the pruning.
