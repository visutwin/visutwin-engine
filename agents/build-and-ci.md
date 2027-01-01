# Build, CI and dependencies

Build options, CI jobs, sanitizers, golden images, toolchain and vcpkg traps.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Build details

- **The `default`, `examples` and `vulkan-examples` presets link the engine SHARED and turn
  vcpkg's applocal step off** (`VISUTWIN_ENGINE_SHARED=ON`, `VCPKG_APPLOCAL_DEPS=OFF`), as does a standalone
  `examples/` tree. Linked statically every Debug example carries its own engine (80 MB), and
  applocal copies Slang's 30 MB dylib into every `.app` and never removes the version before
  it. The apps therefore run only from their build tree; for one to move elsewhere, configure
  a fresh tree with `-DVISUTWIN_ENGINE_SHARED=OFF -DVCPKG_APPLOCAL_DEPS=ON`. `release`,
  `vulkan` and `sanitize` keep the static engine.
- **`VISUTWIN_XR_OPENXR` (ON) builds the OpenXR backend when the loader is found**: the
  `openxr` vcpkg feature (`openxr-loader`), which the `default` preset and the presets
  inheriting it turn on. The `vulkan` preset does not (its feature list replaces the
  default's, and the port is unverified on the Linux CI image), so a Vulkan tree configures
  with a status line and `createOpenXrBackend()` returns null there; add `openxr` to its
  `VCPKG_MANIFEST_FEATURES` to build it (`cmake -S . -B build-vulkan
  -DVCPKG_MANIFEST_FEATURES="vulkan;jolt;openxr"`; on Linux the port also needs
  `libxxf86vm-dev`, checked with GCC 14 on arm64 Ubuntu 24.04, warnings as errors).
- **`VISUTWIN_BUILD_C_API` (ON on macOS and Linux, OFF on Windows) builds `capi/`**: the shared
  library `visutwin_engine_c` over the static engine, exporting ONLY the `vt_*` functions of
  `capi/include/visutwin/visutwin.h` (`capi/exports.txt` for ld64, `exports.map` for GNU ld), and
  turns on `CMAKE_POSITION_INDEPENDENT_CODE` for the tree. The library is its own binary, so it
  carries the metal-cpp implementation unit (`capi/src/metalCppImplementation.cpp`). The header
  is C99 and stays so (`tests/capiTests.c` compiles it as C99 and drives the API on the null
  backend, ctest `capi`; `capi-gpu`, label `gpu`, renders headless on the build's device and
  reads the pixels back); a struct in it is only ever APPENDED to, since callers built against an
  older header pass smaller ones (every struct begins with its `size`). A RESOURCE id (scene,
  material, mesh, texture) has its top bit set (`VT_RESOURCE_BIT`), so the property calls take it
  where they take an entity id; the engine's resource table holds only the CALLER's reference,
  and anything the scene uses must be co-owned by what uses it (a mesh instance owns its mesh
  and material, a material retains its textures), so a release never frees what is still drawn.
  The window's input the C API reports (`vt_input_get`, `vt_key_get`) is recorded by
  `vt_poll_events` from the SDL events, because the engine's input devices end their press edges
  inside the update. On Linux (checked with GCC 14, x86-64 in the `linux-vulkan` CI job
  and aarch64 in an arm64 Ubuntu container, where the whole suite runs on the NEON maths)
  the version script exports exactly the macOS list's `vt_*` symbols (78 then) and nothing else
  (`nm -D --defined-only`); a Debug `.so` is ~500 MB because ELF keeps its DWARF in the
  library (Release: 45 MB). `capi-gpu` runs on a headless Linux box under `xvfb-run` (SDL's
  `offscreen` video driver cannot make a Vulkan surface) and needs a RELEASE build there unless
  the Vulkan validation layer is installed: a Debug device asks for it and fails without it.
  Every test executable links the whole static Debug engine: six links at once were killed by
  the out-of-memory killer in 8 GB (an arm64 Docker VM; an 8 GB Orin is the same), `-j2` links.
- **CI is `.github/workflows/ci.yml`**, four jobs: `simd-backends` compiles the
  header-only SIMD contract test for the two backends no full build selects (scalar on
  Linux x86, NEON on Linux arm64) with no vcpkg, while the full builds assert their own
  (SSE on Linux, Apple on macOS) through `VISUTWIN_EXPECT_SIMD_BACKEND`; `macos-metal` builds the `default`
  preset WITH every example (`-DVISUTWIN_BUILD_EXAMPLES=ON`, built not run) and runs
  its tests; `macos-sanitize` builds the `sanitize` preset and runs the unit tests
  under AddressSanitizer and UndefinedBehaviorSanitizer; `linux-vulkan` builds the
  `vulkan` preset with GCC 14 and runs its unit tests. All are gating. The examples
  are built on macOS only — building them on Linux wants verifying on a Linux machine
  with the same presets and packages first.
- **`VISUTWIN_SANITIZE` (the `sanitize` preset: `address;undefined`) instruments this
  project's own targets, not vcpkg's**, and undefined behaviour aborts rather than
  printing and carrying on. A lifetime bug rarely changes a test's RESULT — a freed
  joint or batch source read back still looks plausible, which is how the tests for
  those were written to check the contract instead — so the sanitizer build is what
  catches the rest.
- **Golden images are LOCAL ONLY** (`tools/golden_images.py`, `ctest --preset golden`
  on the `examples` build for Metal; the script with `--backend vulkan` on a Release
  Vulkan examples build — a Debug one runs the validation layer and is far slower). Fifteen
  deterministic cases render under `VISUTWIN_FIXED_DT`, are downscaled 4x and
  compared with `tests/golden/<backend>/<density>x/`: one reference set PER DISPLAY DENSITY
  (2x Retina, 1x a standard monitor), picked from the "Display pixel density" line the
  example harness logs. The examples render the SAME frame on both (one pixel per point,
  the same MSAA), so the two sets hold the same images; they stay separate so that a change
  that does depend on density is caught. The display is the one the window opens on (an
  external 1x monitor, or a sleeping display that comes back at 1x); `VISUTWIN_DISPLAY=<n>`
  opens the examples on display n instead (SDL's order, logged with each display's density),
  so both sets are captured on one machine without rearranging its displays. The script strips
  `VISUTWIN_ANTIALIAS` and `VISUTWIN_MAX_PIXEL_RATIO` from the examples' environment and forces
  SDR. A case may reuse an example with harness switches (`"env"`) under its own reference
  name (`"id"`), which is how the opt-in features are held (decals, mesh LOD, contact shadows,
  motion blur, importance-sized atlas slots); such a case is only worth having if the frame
  WITHOUT the switch fails it, so check that before adding one (contact shadows needed a
  20-unit march to clear the limits). A density with no set
  SKIPS its cases. There is NO `examples` BUILD preset: `ctest --preset golden` only runs the
  script, so build the tree first with `cmake --build build-examples` (the shaders are
  compiled into the engine, so a stale examples tree renders the OLD shaders and says nothing). `--update` writes the set for the density it runs at, so a rendering change
  that is intended needs re-capturing at BOTH densities, on two displays, and on BOTH
  backends: a change re-captured for Metal alone leaves the Vulkan set failing for a
  reason nobody remembers, and the next real Vulkan difference hides behind it (skybox
  rotation did this to four Vulkan cases, which then masked a Metal-only clearcoat bug).
  Before re-capturing either set, compare its capture with the OTHER backend's: they agree
  to a fraction of a count, so a disagreement is a bug, not a new reference.
  A capture ignores the person at the machine: while `VISUTWIN_SCREENSHOT` is set the
  example harness drops every keyboard, mouse, touch, pen and gamepad event before anything
  sees it (window and quit events still arrive; `VISUTWIN_ISOLATE_INPUT=0/1` overrides), so a
  drag across the window no longer orbits the camera and fails a case for nothing. Both backends reproduce every reference bit for bit run to run, and
  a 1.03 factor on every lit colour fails all eight original cases, so a failure is
  real. When a
  rendering change is intended, look at the images it writes to
  `<examples-dir>/golden-failures`, then re-capture with `--update` and commit the new
  references with the change. The script needs numpy and Pillow: CMake checks
  `VISUTWIN_GOLDEN_PYTHON` at configure time (Homebrew's Python has neither;
  `/usr/bin/python3` does here).
- **`VISUTWIN_EXPECT_SIMD_BACKEND=sse|neon|apple|scalar` makes the SIMD test FAIL
  unless that backend is the one `defines.h` selected.** Only one backend compiles
  per build, and a missing flag falls through to another backend silently and
  still passes — testing the wrong code. Two traps it catches: Apple's
  x86-64 default baseline includes SSE4.1, so an x86 build meant to be scalar is
  SSE on macOS; and any x86 build on macOS without SSE4.1 selects the APPLE
  backend, so a scalar build cannot be produced on macOS at all.
- **Linking Jolt makes the whole engine an AVX2 build on x86.** vcpkg's
  `JoltConfig.cmake` exports `-mavx2 -mbmi -mpopcnt -mlzcnt -mf16c -mfma` as
  INTERFACE compile options, so every target linking the engine — tests included —
  compiles the SSE backend and needs an AVX2 CPU, whatever the compiler's default
  baseline is. The `linux-vulkan` job therefore tests SSE, and only the
  `simd-backends` matrix builds scalar. A pre-Haswell x86 machine would SIGILL.
- **A system package a dependency only RECOMMENDS is not reliably there on CI.**
  vcpkg's `libxcrypt` port (pulled in transitively on Linux) refuses to configure
  without `libltdl-dev`. On a clean Ubuntu 24.04, `apt-get install libtool` brings
  it in as a Recommends, so a container reproduction passes; GitHub's runner image
  ships `libtool` preinstalled, the install is a no-op, and the job fails in
  configure. Name every package a port asks for explicitly in `ci.yml`. The
  failure log is only visible when signed in to GitHub (`gh run view <id>
  --log-failed`); the public API gives step names and an exit code, nothing more.
- **The `vulkan` preset needs a SYSTEM Vulkan loader.** vcpkg's `vulkan-headers`
  port supplies headers only, and `find_package(Vulkan)` wants the unversioned
  library: `libvulkan-dev` on Ubuntu (the runtime package ships only
  `libvulkan.so.1`), the Vulkan SDK's `libvulkan.dylib` on macOS. `slangc` comes from
  vcpkg's `shader-slang` port; `shaderc` only compiles CUSTOM GLSL at run time.
  imgui's `vulkan-binding` feature once also pulled in vcpkg's `vulkan` loader,
  and a Vulkan tree configured then cached THAT library (`Vulkan_LIBRARY` under
  `vcpkg_installed/`), which the next manifest install deletes ("libvulkan.dylib ...
  missing and no known rule to make it"): reconfigure it with `cmake -U 'Vulkan_*' <dir>`.
- **`ci.yml`'s `VCPKG_COMMIT` must equal `vcpkg.json`'s `builtin-baseline`.** CI checks
  vcpkg out at that commit and keys its binary cache on it; bump the two together. A
  local vcpkg must have that commit CHECKED OUT (or be newer): the baseline is read from
  git history, but each port's version entries from the working tree, so a clone that is
  only fetched fails with "no version database entry".
- **tinygltf comes from the baseline (3.0.0), through its v2 header `tiny_gltf.h`.** 3.0.0
  ships the v2 C++ API unchanged beside a new v3 header (`tiny_gltf_v3.h`), which the
  parser does not use. The overlay that pinned 2.9.7 over a regenerated archive's hash is
  gone; `vcpkg-overlays/ports/` holds only the `visutwin-engine` port for consumers.
- **Linux stamps files from a COARSE clock** (one kernel tick, a few milliseconds), so two
  files written in quick succession can share a modification time; APFS's are fine-grained. A
  test that finds "the file just written" as the newest one passes on macOS and fails on Linux
  by directory order (`shaderDiskCacheTests.cpp` did): diff the listing instead.
- **The Metal compiler's path changes when the system remounts its toolchain.** It lives
  under `/var/run/com.apple.security.cryptexd/mnt/...MetalToolchain-<ver>.<random>/`, and
  the random suffix can change with the version unchanged; every configured tree then
  fails to regenerate ("not a full path to an existing compiler tool"), because
  `enable_language(Metal)` records the compiler once in
  `CMakeFiles/<cmake version>/CMakeMetalCompiler.cmake`. `engine/CMakeLists.txt` deletes
  that record when the path it names is gone, so detection runs again. A worktree checked
  out at an older commit lacks the guard: delete the file by hand. If the default build's
  cache comes back without the vcpkg toolchain's variables (spdlog "not found" with the
  package installed), `cmake --preset default --fresh` rebuilds it. After an Xcode update `xcrun metal`
  can fail with "missing Metal Toolchain" although `xcodebuild -showComponent MetalToolchain`
  says it is installed (Metal 27.0 / 27A266a: the default lookup no longer matched
  the registered toolchain), while naming it (`TOOLCHAINS=<its Toolchain Identifier>`) works.
  `engine/CMakeLists.txt` handles it at configure time: when `xcrun metal` fails and
  `TOOLCHAINS` is unset, it reads the identifier from `-showComponent`, configures with it
  (so the real compiler is recorded, not Xcode's shim, and a recorded shim is forgotten), and
  runs the shader bundle's xcrun steps with it (`VISUTWIN_METAL_TOOLCHAIN`). A tree whose
  configure failed before the fix recovers on the next configure.
## Dependencies (vcpkg)

**Core:** SDL3 (3.4+), spdlog (1.17+, `default-features: false` with the `fmt` feature: external fmt, which cesium-native needs, so geo links; without it the port formats through `std::format` and the two builds of spdlog do not link into one program. Keep viz and robotics on the same features), tinyobjloader, tinygltf (header-only, use `find_path`), draco, meshoptimizer (glTF meshopt decoding only), nlohmann-json (saved scenes), libwebp (`default-features: false`, the decoder only: a glTF's `EXT_texture_webp` images), assimp, basisu (`basisu::basisu_encoder` — transcoder + encoder + CLI tool), boost-core

**Vendored:** metal-cpp, stb

**XR (`openxr` feature):** openxr-loader (with jsoncpp). `VISUTWIN_XR_OPENXR` (ON by
default) degrades to a status line when the package is missing; the XR manager and the
simulated backend are always built.

**Physics (`jolt` feature):** joltphysics. `VISUTWIN_PHYSICS_JOLT` (ON by default)
decides whether the Jolt-backed `PhysicsWorld` is compiled in; the seam itself is
always there, and the option degrades to a warning if the package is missing.

**Vulkan (`vulkan` feature):** vulkan-headers, vulkan-memory-allocator, vk-bootstrap, shaderc
(optional: the run-time compiler for custom GLSL, `VISUTWIN_HAS_SHADERC`; no engine shader
needs it)

**Shader compiler:** shader-slang (a prebuilt DYNAMIC library whatever the triplet; its
standard module sits beside it in `lib/`). `VISUTWIN_SHADER_SLANG` (ON) finds it; without it
the engine has NO shaders (every program is Slang), so treat it as required. It is the
single-source shader toolchain (history in the local `docs/slang-shader-migration-plan.md`): one Slang module compiled to MSL for Metal and SPIR-V for Vulkan by
`SlangCompiler`
(`platform/graphics/slangCompiler.h`), handed to a backend through
`GraphicsDevice::createShaderFromCode(ShaderDefinition, ShaderCode)`. Rules that bind
already: a module declares every binding with BOTH `register(bN/tN/sN)`, which is the METAL
slot (Metal ignores `vk::binding`, and a sampler index above 15 fails Apple's compiler), and
`[[vk::binding(binding, set)]]`, which is the Vulkan and WGSL one; a vertex input's
`[[vk::location(n)]]` is its Metal attribute index as well; the feature words are
`[[vk::constant_id(N)]] const uint vtFeatureMaskN`, bound from `ShaderDefinition::features`
as Vulkan specialization constants and Metal FUNCTION constants (`MetalShader::newFunction`,
on when `ShaderCode::specializeFeatures`), so one compiled library serves every variant;
matrices are read ROW-major (the compiler and the bundle set it), so the engine's
column-major `M * v` is written `mul(v, M)` and `A * B` is `mul(B, A)`, and `M[i]` is the
engine's COLUMN i (`M[3].xyz` a transform's translation).
`tests/slangCompilerTests.cpp` holds the targets, `tests/slangGpuTests.cpp` (`gpu`) draws
one module on this build's device and pins the variant, the layout and the bindings.
