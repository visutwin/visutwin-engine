# Agent Guidelines for VisuTwin Engine

Rules, contracts and known traps for AI agents and developers working on this
codebase. Tool-neutral by design: Claude Code reaches it through `CLAUDE.md`,
which imports this file, and any other agent that reads `AGENTS.md` gets the same
instructions.

C++23 real-time rendering engine for digital twins, geospatial scenes, and
scientific visualization. Architecture originally derived from the PlayCanvas
engine (referred to as **upstream** throughout the code and docs — never by
name), rebuilt in C++ and substantially extended. Runs on Apple Metal and
Vulkan 1.3.

The project is VisuTwin Engine (repo, CMake package `VisuTwinEngine`, targets
`visutwin::engine` / `visutwin::engine-c`), but its C++ namespace is `visutwin::canvas` and
its installed headers sit under `include/visutwin/canvas`, beside the sibling layers'
`visutwin::geo` and `visutwin::robotics`. That split is deliberate: do not "fix" either half.

## Where things are written down

- **This file (`AGENTS.md`)** — the rules that bind during ANY work, and the index
  of the topic files. It is loaded in full at the start of every session, so keep it
  short: subsystem rules go in a topic file, a completed-work narrative goes nowhere
  here.
- **`agents/<topic>.md`** — the rules, contracts, traps and open items of one
  subsystem (shaders, shadows, glTF, the camera frame, ...), listed under "Topic
  files" below. Read the one for the area you are about to change. A code comment
  that cites "AGENTS.md, <topic>" means the entry of that name in these files.
- **`CLAUDE.md`** — a stub that imports this file. Do not put content in it.
- **`ARCHITECTURE.md`** — per-subsystem reference: how each feature works, the
  call that turns it on, and its deviations from upstream. Consult when you are
  about to touch a subsystem.
- **`ENGINEERING-LOG.md`** — postmortems, migration accounting and verification
  numbers for work already finished. NOT tracked in the repository: it is a local
  working record, so a fresh clone will not have it and nothing here may depend
  on it. Every rule that still binds is in this file or `agents/`; the log only says how a
  thing was measured and what was already ruled out. Keep appending to it where
  it exists.
- **`FEATURES.md`** — user-facing inventory of what the engine implements.
- **`CONTRIBUTING.md`**, **`README.md`** — the usual.
- `docs/` is **gitignored**. Do not put tracked documentation there.

## Project Structure

```
visutwin-engine/
  engine/          # Core 3D engine (C++ only, no Objective-C++)
    src/core/      # Math (Vector2/3/4, Matrix4, Quaternion, SIMD multi-backend), shapes, events, tags
    src/platform/  # Graphics abstraction + Metal and Vulkan backends, input
    src/scene/     # Scene graph, renderer, materials, shader-lib, lighting, shadows
    src/framework/ # ECS (Engine, Entity, Components), asset loading, parsers, gizmos, input
    shaders/slang/  # every engine shader, once, in Slang: programs/, modules/, forward/ (the forward chunks)
  agents/          # Topic files of the agent guidelines (indexed in AGENTS.md)
  capi/            # The C API: include/visutwin/visutwin.h (C99), the visutwin_engine_c shared library, a C example
  examples/        # 202 example applications derived from ExampleApp, in src/<category>/<name>.cpp named as upstream's: upstream ports + five original scenes (camera-frame/ambient-occlusion-davinci, graphics/order-independent-transparency, graphics/visibility-range, graphics/mesh-lod, graphics/clustered-decals)
  tests/           # Unit tests + Vulkan validation smoke test
  assets/          # Shared assets (models, textures, HDR environments)
  tools/           # Build/utility scripts
```

Sibling repositories (separate CMake projects, same parent dir):
- `visutwin-geo/` - Geospatial: WGS84 ellipsoid, 3D Tiles, terrain tiling, globe camera, atmosphere
- `visutwin-viz/` - Scientific visualization: volume loading, marching cubes, streamlines, transfer functions
- `VisuTwin.jl/` - Julia package over the C API (`capi/`): loads `libvisutwin_engine_c` from a sibling
  build or `VISUTWIN_LIB`; a change to the C header that removes or reorders anything breaks it

## Build

- **C++23**, CMake 3.28+, vcpkg manifest mode
- `vcpkg.json` + `CMakePresets.json` at project root
- Presets: `default` (Debug, Metal), `release`, `examples` (→ `build-examples/`), `vulkan` (→ `build-vulkan/`)
- Backends selected explicitly with `VISUTWIN_BACKEND_METAL=ON|OFF` and
  `VISUTWIN_BACKEND_VULKAN=ON|OFF`; at least one must be enabled
- `VISUTWIN_BUILD_EXAMPLES` defaults to OFF — the `examples` preset turns it on
- CLion: use "default" preset, ensure `/opt/homebrew/bin` in PATH for Ninja
- `CMAKE_IGNORE_PATH=/usr/local/include;/usr/local/lib` to exclude stale system SDL3
- Runtime backend override: `VISUTWIN_BACKEND=metal|vulkan` (lower case)
- **The Vulkan backend picks its DRIVER by ID, preferring MoltenVK.** The macOS Vulkan SDK
  (1.4.363 on) registers Mesa's KosmicKrisp beside MoltenVK for the same GPU, with the same
  device name, so the first suitable device was whichever ICD the loader listed first.
  Everything here is written and measured against MoltenVK; `VISUTWIN_VULKAN_DRIVER=kosmickrisp`
  (any case-insensitive part of the driver name) selects another, and the "Vulkan device"
  log line names the driver it got. Compare backends on MoltenVK unless you mean otherwise.

```bash
cmake --preset default
cmake --build --preset default
ctest --preset default
```

- **Test presets exclude the `vulkan`, `golden` and `gpu` labels.** `vulkan-validation-smoke`,
  `golden-images` and `gpu-instance-cull` need a GPU and a window, so `ctest --preset default`,
  `vulkan` and `sanitize` run the unit tests only, `ctest --preset vulkan-smoke` runs the smoke
  test, `ctest --preset golden` the golden images and `ctest --preset gpu` the tests that
  run kernels on this build's real device (`ctest -L gpu` in a Vulkan build). Every preset errors when it
  matches no tests, so a broken filter fails rather than passing on nothing.
- **The tree builds with ZERO warnings under `-Wall -Wextra`** (`VISUTWIN_WARNINGS`, on
  by default; `-Wmissing-field-initializers` is off because `Desc{name}` partial
  aggregate init is an idiom here). Every CI job that builds the tree adds
  `-DVISUTWIN_WARNINGS_AS_ERRORS=ON` (the Linux GCC 14 one since 2026-11-11), so a new
  warning fails the build. GCC warns where Apple clang does not: `cond ? ENUM_VALUE : 0u`
  mixes an enum and an unsigned (`-Wextra`), so cast the enumerator (`uint32_t{VT_X}`). Keep a
  parameter a virtual default ignores by commenting its NAME out, not by `(void)`; a
  variable only an `assert` reads needs `[[maybe_unused]]` or an `#ifndef NDEBUG`,
  because Release drops the assert and a Release build warns where Debug does not.
- **CI's macOS compiler is OLDER than the local one** (Xcode 16.4's Apple clang 17 on the
  `macos-15` runners; Apple clang 21 here), and the local one accepts code it rejects. The
  one that broke CI for three days: a member of a REFERENCE parameter in a constant
  expression (`constexpr auto n = std::size(block.lights)` with `block` a parameter), legal
  only under P2280, which clang implements from 20. Take such a size from the TYPE
  (`std::extent_v<decltype(T::member)>`). GCC 14 on the Linux job accepts it too, so only
  the macOS jobs catch it, and since the build stops at the first error, a broken CI run
  hides whatever comes after it.
- **Apple's libc++ hides missing standard includes; GCC's libstdc++ does not.**
  libc++ pulls `<cmath>`, `<cstdint>` and `<array>` in transitively, so a header
  that uses `std::sqrt`, `uint32_t` or `std::array` without including them builds
  on macOS and fails on Linux, and one such header can cascade into dozens of failed
  files. Include what you use; the Linux CI job is what catches it.
- **The engine's only UI is its own: no ImGui or ImPlot.** They left the engine (2026-11-10):
  its UI is the element system (screens, text, images, layout groups, scroll views) and the
  small widget kit built from it in `framework/ui` (panels, labels, buttons, checkboxes, radio
  groups, sliders, tables; ARCHITECTURE.md, Widget kit), which tool panels are meant to use.
  The ImGui HUD the sibling repositories still draw is `visutwin::viz-overlay` in visutwin-viz
  (`viz/overlay/imguiOverlay.h`), installed with viz and linked by robotics and geo; it stays
  until those three move to the widget kit. It
  reaches the frame through two backend hooks the engine keeps for code outside it, which
  must survive any refactor of the frame end: Metal's `openCommandBuffer()` with
  `frameDrawable()`, and Vulkan's `beginOverlayRendering()` / `endOverlayRendering()`,
  both used from the `postrender` event. A port qualified to one platform in a vcpkg
  manifest (`"platform": "osx"`) is how a macOS-only feature stays out of the Linux
  resolution.

## Graphics Backends

Metal (primary) and Vulkan 1.3 behind one `GraphicsDevice`; WebGPU is the planned third, so keep
backend-specific code behind `GraphicsDevice`. Each device is split into component files: add new
code to the matching one. Detail: `agents/backends.md`.

Standard [0,1] depth (clear 1.0, `LESS_EQUAL` compare) — NOT reverse-Z. Vulkan is
natively [0,1]; every engine vertex stage remaps clip.z from GL [-1,1] (`forwardClip` and its
twins), so both backends share the convention. A custom user shader that skips the remap
wins every depth test on Vulkan.

## Input

The engine owns the input DEVICES; the application owns the event loop.

    appOptions.keyboard = std::make_shared<Keyboard>();
    appOptions.mouse    = std::make_shared<Mouse>();
    appOptions.touch    = std::make_shared<TouchDevice>();
    appOptions.gamepads = std::make_shared<GamePads>();
    // then, for every event the application polls:
    engine->handleInputEvent(event);

- **A device with no events fed to it reports nothing and breaks nothing.** Every
  accessor is safe on an absent device, which is what lets a script read
  `entity()->engine()->keyboard()` without the application having supplied one.
- **`Engine::inputUpdate` ends each device's frame**, after the app's update and the
  script phases. That is what makes `wasPressed` / `wasReleased` mean "during the
  frame that just ran", so nothing else may call `update()` on a device.
- **The edges record TRANSITIONS, not a snapshot comparison.** DEVIATION from
  upstream, which diffs this frame's key map against last frame's and therefore
  cannot see a key pressed AND released inside one frame. Auto-repeat is not a new
  press; the edge is recorded only when the key was actually up, and a RELEASE edge
  only when it was actually held (a key-up whose key-down was withheld by the UI, or
  one arriving after a focus loss already released it, is not a second release).
- **Losing window focus releases everything held.** A key or button held while
  focus moves away never sends its release, and would otherwise read as held for
  the rest of the process. The release EDGE is recorded too, so a caller watching
  for it is not left waiting. No `keyup` / `mouseup` EVENT fires for them: the keyboard and
  the mouse fire `blur` instead, after the release, so a listener that keeps its own state
  from the events (KeyboardMouseSource's keys, a gizmo's drag) clears it there.
- **Every MouseEvent carries a `serial`** no other mouse event of the process has, so
  several listeners can tell they are handling the same event (the first gizmo hit claims a
  press, the ones after it leave it).
- **`Key` enumerators ARE SDL scancodes**, so a key the list does not name still
  works through a cast, and the list needs no translation table to get wrong. They
  are POSITIONAL: `Key::W` is the key left of `Key::S` whatever it types.
- **Touch positions need the window size.** SDL reports normalized coordinates;
  `TouchDevice::setWindowSize` converts to window POINTS (the space `Mouse` and
  `ElementInput` use) and Engine keeps it current from `canvasSize()` on resize. Without it
  every touch lands in the top-left corner. Only a touch SCREEN's (direct) fingers are
  touches (`isDirectTouchDevice`): a trackpad's contacts arrive as finger events too.
- **SDL's gamepad subsystem has to be initialised by the application**
  (`SDL_InitSubSystem(SDL_INIT_GAMEPAD)`; `ExampleApp` does it after the video one). Without
  it SDL delivers no gamepad events and `GamePads` reports none connected, with nothing logged.
- Examples must not poll SDL for input. `CameraControls` reads the engine's
  keyboard and mouse; there is no `platform/input.h` key sink.

## Examples

**Shared example and test code.** Examples build UI elements through `examples/uiElements.h`
(each example passes its own defaults), screens and UI systems through `ExampleApp::createScreen`
/ `registerUi`, read assets through `Asset::resourceAs<T>()`, and share
`transformGizmoExample.h`, `ssaoKeys.h` and `texturePreview.h` (upstream's TextureRenderer: a
float texture gamma-encoded, an 8-bit one as stored). Unit tests use `tests/support/`: `check.h`
(`check`, `near` / `nearStrict` with an explicit epsilon, `finish`), `stubDevice.h` (one
configurable stub device), `testEngine.h` and `gltfModel.h`, and register through
`visutwin_add_unit_test` in `tests/CMakeLists.txt`. Do not paste a local copy of any of them.

**Port an upstream example; do not invent one.** Upstream's example set is the
reference for what a feature demo should show, and a scene invented here cannot be
compared against anything. The upstream sources are at
`~/sources/visualization/playcanvas-engine/examples/src/examples/<category>/`;
read the `.mjs` and match its scene, poses, materials and parameters, then record
any DEVIATION in the file header where the port could not follow. Only where
upstream genuinely has no counterpart is a new scene the right answer, and that
should be said out loud in the header.

**An example is named exactly as upstream's tree names it: `<category>/<name>`.** The source
is `examples/src/<category>/<name>.cpp`, registered as `visutwin_add_example(<category> <name>)`,
built to `<build>/examples/<category>/<name>(.app)` (target `visutwin-<category>-<name>`), and
the window title is derived from the two in upstream's example-browser spelling
(`ExampleApp::title`, "Lights and Shadows › Lights Baked AO"), so an example sets no title of
its own. When upstream moves or renames an example, move ours with it (the golden references
under `tests/golden/<backend>/<density>x/<category>/<name>.png` and their manifests follow the
same ids). An original scene goes in the category nearest to what it shows. Two categories may
hold the same name (`test/text-markup`, `user-interface/text-markup`), so anything keyed on an
example — the Vulkan pipeline cache, the bundle id `com.visutwin.<category>.<name>` — carries the
category too.

## Topic files (`agents/`)

Subsystem rules and traps live in `agents/<topic>.md`, moved there word for word from this
file. Read the matching file BEFORE changing code in that area; each entry stands alone.

- **[`agents/build-and-ci.md`](agents/build-and-ci.md)** — Build options, CI jobs, sanitizers, golden images, toolchain and vcpkg traps.
- **[`agents/shaders.md`](agents/shaders.md)** — Slang single-source shaders, the shader system, shader creation and caches, and the contracts for material uniforms, shader features, texture slots and Metal buffer slots.
- **[`agents/backends.md`](agents/backends.md)** — Metal and Vulkan behind `GraphicsDevice`, per-draw uniform rings, encoder state, command buffers and offline scopes.
- **[`agents/frame-and-device.md`](agents/frame-and-device.md)** — Frame pacing, vsync, the back buffer (MSAA, stencil, HDR, pixel ratio), device and engine lifetime, device capabilities.
- **[`agents/textures-and-buffers.md`](agents/textures-and-buffers.md)** — Texture and buffer upload, read-back, copies, mips, formats, array and volume textures, multisampled textures, DDS and image decoding.
- **[`agents/camera-frame.md`](agents/camera-frame.md)** — The rendering pipeline's post-processing order, camera frame passes, quad passes, depth taps, TAA, depth of field, motion vectors and blur, contact shadows, SSR, grab passes and refraction.
- **[`agents/materials.md`](agents/materials.md)** — StandardMaterial slots and factors, workflows, flags, colour spaces, tangent frames, two-sided lighting and the combine order.
- **[`agents/lights-and-shadows.md`](agents/lights-and-shadows.md)** — Clustered lighting, the shadow atlas, spot, omni and directional shadows, cascades, PCF, PCSS, VSM, biasing, cookies and decals in the cluster grid.
- **[`agents/environment.md`](agents/environment.md)** — Probe volumes, environment atlases, skybox reflection, planar reflections, sky haze, reflection probes, SH probes, the Hillaire atmosphere tables and lightmaps.
- **[`agents/compute-and-culling.md`](agents/compute-and-culling.md)** — Compute parameter binding, indirect arguments, multi-draw and MultiMesh, dispatch sizing, CPU and GPU instance culling and light culling.
- **[`agents/forward-rendering.md`](agents/forward-rendering.md)** — Sort keys, buckets, layers and sublayers, depth clears, batching, the picker, generated LODs, immediate lines, the HUD, OIT, clipping planes and visibility ranges.
- **[`agents/gltf-and-assets.md`](agents/gltf-and-assets.md)** — The glTF pipeline (attributes, materials, extensions, images, nodes, cameras, lights, instancing), OBJ/STL normals and container lifetime.
- **[`agents/animation-and-particles.md`](agents/animation-and-particles.md)** — Animation layers, the anim controller clock, curves, visibility, morph bounds and the particle clock.
- **[`agents/ecs-and-scripts.md`](agents/ecs-and-scripts.md)** — Component lifecycle and lists, systems, entity destroy and clone, events, tags, scripts, the property table and saved scenes.
- **[`agents/math-and-geometry.md`](agents/math-and-geometry.md)** — SIMD backends and kernels, FMA, quaternions, Matrix4 element order, winding, normal transforms, mirroring and ray tests.
- **[`agents/gaussian-splats.md`](agents/gaussian-splats.md)** — GPU sorting and culling, bounds, footprints, clip depth, colour space and shadow casting of splats.
- **[`agents/ui-elements.md`](agents/ui-elements.md)** — Element transforms, layout group reflow, shared UI visuals, element corners and text defaults.
- **[`agents/examples-and-porting.md`](agents/examples-and-porting.md)** — Matching upstream's example assets and porting numeric generators.
- **[`agents/measuring.md`](agents/measuring.md)** — GPU-time claims, comparing HUD figures, xctrace captures, frame counters and measuring a backend divergence.
- **[`agents/physics.md`](agents/physics.md)** — The physics world, rigid bodies, joints and Jolt.
- **[`agents/xr.md`](agents/xr.md)** — OpenXR and simulated sessions, multi-view cameras.
- **[`agents/open-items.md`](agents/open-items.md)** — Known gaps, deferred parity work and queued items.

Must-read triggers: adding a `MaterialUniforms` field, a shader feature, a texture slot or a
Metal buffer slot → `agents/shaders.md` ("Contracts you must not break"); any rendering change
→ the golden-image rules in `agents/build-and-ci.md`; any GPU-time claim → `agents/measuring.md`.
A new trap goes in the topic file it belongs to; only a rule that bites during UNRELATED work
belongs here.

## Feature notes

Per-subsystem detail lives in `ARCHITECTURE.md`: how each feature works, the call
that turns it on, its deviations from upstream, and — under its own "Live gotchas"
— the traps that bite while working ON that subsystem: MSAA and render targets,
the shadow pass's opacity frontend, shadow-map invalidation and the bias
convention, the SSAO/prepass pairing, camera priority, PCSS, lightmaps and probes,
wide lines, parallax, opacity dither, the scalar maps, normal-map
scaling and the Nishita atmosphere. Read that file before touching any of them.

What stays in this file is only what bites during UNRELATED work; the rest is in `agents/`.

## Reference kept elsewhere

`ARCHITECTURE.md` holds the per-subsystem detail: the examples harness and its two
backend rules, layers and depth state, the ECS, the graphics abstraction, and the
asset pipeline. The rules from those sections that bind while working on them are
in the topic files (`agents/`).

## SIMD Math

Multi-backend: scalar, SSE, Apple SIMD, NEON. Controlled via `USE_SIMD_MATH` /
`USE_SIMD_PREFER_NEON` in `defines.h`. `USE_SIMD_MATH` **is** set, so on Apple
Silicon the Apple SIMD backend is the active path and scalar is the fallback.

## Coding Conventions

- `shared_ptr` for ownership (replaces JS GC), raw pointers for non-owning references
- `_camelCase` for private members
- `camelCase()` for getters, `setCamelCase()` for setters
- **Comments say what the code cannot, briefly.** A comment states a non-obvious
  constraint, a reason, or a trap at the line it guards, in one or two sentences. No
  history, incident stories, measurements or "until <date> this did X" (that is the
  engineering log); no restating the code, the signature or the field list a function
  copies; a contract already in this file or `ARCHITECTURE.md` is named in a few words,
  not explained again. A doc comment says what a declaration does and what the caller
  must know, not how it is implemented. An obvious getter, setter or member gets no
  comment. A comment that no longer matches the code is deleted or fixed in the same
  change that makes it stale.
- `DEVIATION:` comments where diverging from upstream behaviour or algorithms: the
  deviation and its reason, a sentence or two. Put it at the code it describes; this
  file records only the ones that would change a design decision before you open a file.
- In-code comments refer to PlayCanvas as **upstream** (never by name — the source
  is clean of the name apart from the `playcanvas-grey` / `playcanvas-cube` asset
  filenames; attribution lives in `NOTICE` and the README, which is where the MIT
  obligation is discharged)
- Code comments mention upstream ONLY where the reader needs it: a `DEVIATION:`
  note, an example's file header naming the upstream example it ports, a
  deliberately reproduced upstream quirk that would otherwise look like a bug, and a
  test whose oracle is upstream's own code or cases. No "as upstream", no upstream
  function or file names as attribution, no upstream issue or commit numbers —
  describe what the code does and why. Port history belongs in the engineering log.
- Every header and source file opens with the same block, before any descriptive
  comment: `// SPDX-License-Identifier: Apache-2.0`, `// Copyright 2025-2026 Arnis
  Lektauers`, `//`, `// Created by Arnis Lektauers on DD.MM.YYYY` (the day the file
  is created, no trailing period), `//`.
- Shader features: `VT_FEATURE_*` prefix (not upstream `PC_*`), declared once in
  `platform/graphics/shaderFeatures.h`
