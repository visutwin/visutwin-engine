<p align="center">
  <img src="media/globe.jpg" alt="Topographic globe rendered with VisuTwin Engine" width="100%">
</p>

# VisuTwin Engine

[![CI](https://github.com/visutwin/visutwin-engine/actions/workflows/ci.yml/badge.svg)](https://github.com/visutwin/visutwin-engine/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/visutwin/visutwin-engine?include_prereleases&label=release)](https://github.com/visutwin/visutwin-engine/releases)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-blue.svg)](https://en.cppreference.com/w/cpp/23)
[![Backends](https://img.shields.io/badge/backends-Metal%20%7C%20Vulkan-orange.svg)](FEATURES.md)
[![Examples](https://img.shields.io/badge/examples-205-purple.svg)](examples/README.md)
[![Home](https://img.shields.io/badge/home-engine.visutwin.com-green.svg)](https://engine.visutwin.com/?utm_source=github&utm_medium=readme)

**A native C++23 port of the [PlayCanvas](https://github.com/playcanvas/engine)
engine, extended for digital twins, geospatial scenes and scientific
visualization.** It runs on Apple Metal and Vulkan 1.3, and every shader is
written once in [Slang](https://shader-slang.org/) for both. It is a library
you link into your application: no browser, editor or scripting VM.

<p align="center">
  <img src="media/volumetric-shafts.gif" alt="Volumetric light shafts through a perforated sphere, rendered in real time" width="480">
</p>

Beyond the PlayCanvas feature set it adds a Vulkan backend, single-source
shaders with bindless material textures on both backends, GPU-driven occlusion
culling and multi-mesh drawing, generated levels of detail, clustered decals,
motion blur, a physically based atmosphere with aerial perspective, HDR display
output, volumetric fog, lightmap baking with bounced light, instanced wide
lines, a Jolt physics backend and a C API for other languages. The geospatial,
scientific-visualization and robotics layers built on it have no PlayCanvas
equivalent.

> **Status: alpha.** The latest tagged release is
> [v0.2.0](https://github.com/visutwin/visutwin-engine/releases/tag/v0.2.0)
> (December 2026; see [what's new in v0.2.0](#whats-new-in-v020)). The engine renders
> everything shown on this page and ships 205 working examples, all but eight
> ported from PlayCanvas's own examples so the two can be compared side by side.
> The API is not stable and changes without notice. [FEATURES.md](FEATURES.md)
> lists what is implemented and the known gaps.

## Quick start

```bash
git clone https://github.com/visutwin/visutwin-engine.git && cd visutwin-engine
export VCPKG_ROOT=/path/to/vcpkg          # dependencies come from vcpkg
cmake --preset examples && cmake --build build-examples
open build-examples/examples/camera-frame/post-processing.app
```

The first configure builds the dependencies through vcpkg, so it takes a while.
You need CMake 3.28+, Ninja, [vcpkg](https://vcpkg.io/) and a C++23 compiler
(Apple Clang from a current Xcode, or GCC 14). Run any example with
`VISUTWIN_BACKEND=vulkan` to switch backends without rebuilding.

| Platform | Engine | Examples | CI |
|---|---|---|---|
| macOS, Apple silicon, Metal | Yes | Yes | Build with every example, unit tests, sanitizers |
| macOS, Apple silicon, Vulkan (MoltenVK) | Yes | Yes | Local validation and golden-image runs |
| Linux, Vulkan 1.3 | Yes | Not yet verified | Build, unit tests, C API, Vulkan validation and GPU tests on lavapipe (GCC 14) |
| Windows | Not yet | No | No |

Vulkan needs a system loader: the [Vulkan SDK](https://vulkan.lunarg.com/) on
macOS, `libvulkan-dev` on Ubuntu. On macOS the Vulkan backend prefers the
MoltenVK driver; `VISUTWIN_VULKAN_DRIVER` picks another (KosmicKrisp, for
example).

## Examples

A few of the 197 examples, each a small self-contained program
([the full list](examples/README.md)):

| | | | |
|:---:|:---:|:---:|:---:|
| <img src="media/examples/camera-frame/post-processing.jpg" width="200"><br>`camera-frame/post-processing` | <img src="media/examples/camera-frame/depth-of-field.jpg" width="200"><br>`camera-frame/depth-of-field` | <img src="media/examples/gaussian-splatting/simple-sh.jpg" width="200"><br>`gaussian-splatting/simple-sh` | <img src="media/examples/graphics/reflection-planar-blurred.jpg" width="200"><br>`graphics/reflection-planar-blurred` |
| <img src="media/examples/materials/material-refraction.jpg" width="200"><br>`materials/material-refraction` | <img src="media/examples/camera-frame/volumetric-fog-local-lights.jpg" width="200"><br>`camera-frame/volumetric-fog-local-lights` | <img src="media/examples/lights-and-shadows/clustered-lighting.jpg" width="200"><br>`lights-and-shadows/clustered-lighting` | <img src="media/examples/lights-and-shadows/lights-baked-a-o.jpg" width="200"><br>`lights-and-shadows/lights-baked-a-o` |
| <img src="media/examples/materials/clear-coat.jpg" width="200"><br>`materials/clear-coat` | <img src="media/examples/lights-and-shadows/shadow-cascades.jpg" width="200"><br>`lights-and-shadows/shadow-cascades` | <img src="media/examples/lights-and-shadows/area-lights.jpg" width="200"><br>`lights-and-shadows/area-lights` | <img src="media/examples/camera-frame/volumetric-fog-shafts.jpg" width="200"><br>`camera-frame/volumetric-fog-shafts` |

## Built on VisuTwin Engine

| | |
|---|---|
| <img src="media/flybody-fly.jpg" width="420"> | **Biomechanics.** A fruit fly model walking, taking off and flying a ring, with MuJoCo physics running inside the renderer and controllers in Julia over an in-situ link. Built with VisuTwin Robotics (`visutwin-robotics`). |
| <img src="media/isabel-storm.jpg" width="420"> | **Volumetric scientific visualization.** Marching-cubes isosurfaces of the Hurricane Isabel dataset (IEEE Visualization 2004 contest data). Built with VisuTwin SciViz (`visutwin-sciviz`). |
| <img src="media/pbr-rendering.jpg" width="420"> | **Physically based rendering.** Image-based lighting, soft shadows, and screen-space ambient occlusion — the `ambient-occlusion-davinci` example. |

The globe at the top is rendered with VisuTwin Geo (`visutwin-geo`)
(WGS84 ellipsoid, 3D Tiles, terrain tiling, atmosphere) on top of this engine.
Imagery © [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors
and [OpenTopoMap](https://opentopomap.org/) (CC-BY-SA).

## Why this exists

Most engines that render a planet do it in a browser, and most engines that
render a scientific volume are not real-time. VisuTwin Engine is aimed at the
overlap:

- **Native and embeddable** — a C++ library you link into an application, not a
  runtime you ship a project into or a browser you render inside.
- **Physically based, without a game engine attached** — modern PBR, shadows,
  and post-processing without an editor or a scripting VM. Scripts are C++
  classes, and assets load from glTF/GLB, OBJ, STL, PLY, KTX2 and DDS files
  directly.
- **Built for instrumented scenes** — screen- and world-space UI, a widget kit
  of tool panels and charts, 3D-anchored labels and immediate-mode debug
  rendering are first-class, because digital twins are mostly data drawn on top
  of geometry.
- **Deterministic time** — a fixed-timestep loop runs simulation substeps at a
  constant rate (`Script::fixedUpdate`), independent of the frame rate, and
  exposes an interpolation factor for smooth rendering in between. A coupled
  simulation and its visualization stay in step, and runs are reproducible.
- **Two backends, one shader source** — every engine shader is written once in
  Slang and compiled to Metal and SPIR-V, with shader features bound as
  function and specialization constants on both, and every material map read
  through one bindless texture table (a Metal argument buffer, a Vulkan
  update-after-bind set). Fifteen golden-image scenes are checked against
  reference images on each backend at two pixel densities. A few paths are
  still Metal-only; FEATURES.md lists them.
- **Scriptable from outside** — every editable setting of the scene, its
  components and its materials is described in one property table, read and
  written by name, saved to and loaded from JSON, and exposed through a C API
  that other languages (Julia today) build on.
- **Readable by design** — an established engine architecture ported
  deliberately, with deviations from PlayCanvas documented in the code.

## What's inside

- **Rendering:** forward PBR on a frame graph; StandardMaterial with clearcoat,
  sheen, iridescence, anisotropy, transmission and refraction with dispersion,
  diffuse transmission, parallax, detail normals, displacement and spec-gloss;
  per-instance material overrides and clipping planes; clustered decals;
  weighted blended order-independent transparency; image-based lighting, SH
  light probes, probe volumes and box-projected reflection probes; screen-space
  (Hi-Z traced) and planar reflections; MSAA with alpha to coverage, multiple
  render targets and dual-source blending; HDR output on displays with EDR
  headroom.
- **Scale:** GPU instancing with GPU frustum and two-phase Hi-Z occlusion
  culling (shadow casters culled per shadow face too), many meshes drawn as one
  indirect multi-draw from a shared geometry pool, dynamic batching, visibility
  ranges and generated levels of detail crossfaded by dithering, and draws
  whose shaders are still compiling deferred instead of stalling the frame.
- **Lighting and shadows:** clustered lighting with a shadow and cookie atlas
  (optionally sized per light by screen coverage), LTC area lights, cascaded
  directional shadows (PCF, EVSM and PCSS) or a shadow fitted to a subject's
  bounds, spot and omni shadows, screen-space contact shadows, light cookies,
  physical light units, volumetric fog lit by local lights, and two lightmap
  bakers (GPU UV-space and CPU ray-traced) with automatic lightmap UV unwrap,
  seam stitching and multi-bounce indirect light.
- **Post-processing:** TAA with temporal upscaling (through MetalFX where
  available), motion vectors and motion blur, SMAA, SSAO, bloom, multi-pass
  depth of field, auto exposure, lens flares, colour grading with a channel
  mixer and 3D LUTs, tone mapping (ACES, ACES2, AgX, Neutral and more), and
  camera frame effects: application passes or a few lines of Slang inserted
  into a camera's post-processing chain.
- **Environments:** a dynamic sky with a day and night cycle and clouds, a
  procedural sky, Nishita or Hillaire atmosphere (multiple scattering and aerial
  perspective on geometry), and water with reflections, refraction, waves, foam
  and caustics.
- **Compute and GPU-driven work:** compute passes placed between render passes,
  kernels that write indirect draw and dispatch arguments, storage textures and
  vertex buffers, a Hi-Z depth pyramid and scene depth and colour maps readable
  from a kernel; asynchronous texture and buffer readback; GPU-timed compute in
  the profiler.
- **Animation and simulation:** GPU skinning, morph targets, an animation state
  graph with blend trees and per-node layer blending, Gaussian splatting with
  spherical harmonics, shadows and GPU sorting, GPU particles, and rigid bodies
  with offset and compound shapes and joints through Jolt.
- **XR:** stereo and multi-view cameras, OpenXR sessions and a simulated
  headset for development without one.
- **UI, input and tools:** anchored elements, MSDF text with markup, buttons,
  masks, layout groups, scroll views and localization; a widget kit of tool
  panels, tables and charts built on them (the engine has no ImGui dependency);
  keyboard, mouse, touch and gamepad devices fed from the application's event
  loop; transform and overlay gizmos, a reference grid, id-buffer picking, 3D
  annotations, debug lines and shader debug views, and a GPU-timed performance
  HUD.
- **Scenes and shaders at run time:** a property table of every editable
  setting, scenes saved to and loaded from JSON, Slang shaders reloaded in place
  when their sources change, and shader pipelines precompiled in parallel.
- **Assets:** glTF/GLB with Draco, meshopt, KTX2/Basis, WebP textures and most
  material extensions; OBJ, STL, Assimp, 3DGS PLY and DDS.

## What's new in v0.2.0

Changes since [v0.1.0](https://github.com/visutwin/visutwin-engine/releases/tag/v0.1.0) (7 November 2026):

- **GPU-driven rendering:** a Hi-Z depth pyramid (one compute dispatch, quad
  passes as the fallback), GPU occlusion culling in two phases, shadow casters
  GPU-culled per cascade and cube face, `MultiMesh` drawing many meshes as one
  indirect multi-draw, and GPU cull and sort for Gaussian splats.
- **Levels of detail:** visibility ranges with dithered crossfades, and levels
  generated with meshoptimizer and switched by projected error.
- **New rendering features:** motion vectors (followed by TAA) and motion blur,
  Hi-Z traced screen-space reflections, screen-space contact shadows, clustered
  decals, an importance-sized shadow atlas, order-independent transparency,
  probe volumes with a GPU probe baker, the Hillaire atmosphere with aerial
  perspective, HDR display output, and TAA resolved through MetalFX.
- **Lightmapping:** lightmap UV unwrap, seam stitching and gutter fill on the
  GPU baker, and multi-bounce indirect light on both bakers, coloured by the
  surfaces' diffuse colour, maps and vertex colours.
- **XR:** multi-view cameras, depth-sliced views, OpenXR and simulated sessions.
- **Run-time tooling:** the property table, JSON scene save and load, the C API
  (now at 0.9, on macOS and Linux) and the VisuTwin.jl package on top of it,
  shader hot reload, parallel pipeline precompilation, deferred draws, vsync
  switchable at run time on both backends.
- **UI:** a widget kit with charts replaces ImGui, which left the engine.
- **Quality:** fifteen golden-image scenes at two densities on each backend,
  Vulkan validation and GPU tests on Linux CI, a zero-warning build enforced in
  every CI job, and fixes to GPU synchronisation, resource lifetimes and event
  re-entrancy.
- **Housekeeping:** the project was renamed from VisuTwin Canvas to VisuTwin
  Engine (repository `visutwin-engine`, CMake package `VisuTwinEngine`, targets
  `visutwin::engine` and `visutwin::engine-c`, `VISUTWIN_*` environment
  variables; the C++ namespace stays `visutwin::canvas`), examples are
  named and grouped exactly as upstream's (`<category>/<name>`), and the
  upstream sync point moved to December 2026.

[FEATURES.md](FEATURES.md) has the full inventory and the known gaps.

## Using the engine in your project

The engine installs as a CMake package. Build and install it once:

```bash
cmake --preset release -B build-release -DVISUTWIN_ENGINE_SHARED=ON
cmake --build build-release
cmake --install build-release --prefix /path/to/prefix
```

Then link `visutwin::engine` from your own project:

```cmake
find_package(VisuTwinEngine CONFIG REQUIRED)
target_link_libraries(my-app PRIVATE visutwin::engine)
```

Configure it with `-DCMAKE_PREFIX_PATH=/path/to/prefix`. The engine's
dependencies (SDL3, spdlog, assimp and the rest) must be findable too: use the
same vcpkg toolchain, or add the engine build's `vcpkg_installed/<triplet>`
directory to `CMAKE_PREFIX_PATH`.

A complete application, a lit box spinning on the Metal backend:

```cpp
#include <SDL3/SDL.h>

#include "framework/appOptions.h"
#include "framework/engine.h"
#include "framework/entity.h"
#include "framework/components/camera/cameraComponent.h"
#include "framework/components/camera/cameraComponentSystem.h"
#include "framework/components/light/lightComponent.h"
#include "framework/components/light/lightComponentSystem.h"
#include "framework/components/render/renderComponent.h"
#include "framework/components/render/renderComponentSystem.h"
#include "platform/graphics/graphicsDeviceCreate.h"
#include "scene/materials/standardMaterial.h"

using namespace visutwin::canvas;

int main()
{
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "metal");
    SDL_Init(SDL_INIT_VIDEO);
    SDL_Window* window = SDL_CreateWindow("Hello, VisuTwin", 1280, 720,
        SDL_WINDOW_METAL | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE);
    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);

    GraphicsDeviceOptions deviceOptions;
    deviceOptions.backend = Backend::Metal;
    deviceOptions.window = window;
    deviceOptions.swapChain = SDL_GetRenderMetalLayer(renderer);

    AppOptions options;
    options.graphicsDevice = createGraphicsDevice(deviceOptions);
    options.registerComponentSystem<RenderComponentSystem>();
    options.registerComponentSystem<CameraComponentSystem>();
    options.registerComponentSystem<LightComponentSystem>();

    auto engine = std::make_shared<Engine>(window);
    engine->init(options);
    engine->setCanvasFillMode(FillMode::FILLMODE_FILL_WINDOW);
    engine->setCanvasResolution(ResolutionMode::RESOLUTION_AUTO);
    engine->scene()->setAmbientLight(0.2f, 0.2f, 0.2f);

    auto material = std::make_shared<StandardMaterial>();
    material->setDiffuse(Color(0.8f, 0.3f, 0.2f, 1.0f));

    auto* box = new Entity();
    box->setEngine(engine.get());
    auto* render = static_cast<RenderComponent*>(box->addComponent<RenderComponent>());
    render->setMaterial(material.get());
    render->setType("box");
    engine->root()->addChild(box);

    auto* light = new Entity();
    light->setEngine(engine.get());
    light->addComponent<LightComponent>();  // directional, white, intensity 1
    light->setLocalEulerAngles(45.0f, 30.0f, 0.0f);
    engine->root()->addChild(light);

    auto* camera = new Entity();
    camera->setEngine(engine.get());
    camera->addComponent<CameraComponent>();
    camera->setLocalPosition(0.0f, 1.5f, 4.0f);
    camera->setLocalEulerAngles(-20.0f, 0.0f, 0.0f);
    engine->root()->addChild(camera);

    engine->start();

    Uint64 previous = SDL_GetTicksNS();
    for (bool running = true; running;) {
        engine->waitForNextFrame();  // before polling, so input is as fresh as it can be
        for (SDL_Event event; SDL_PollEvent(&event);) {
            running &= event.type != SDL_EVENT_QUIT;
        }
        const Uint64 now = SDL_GetTicksNS();
        const float dt = static_cast<float>(now - previous) * 1e-9f;
        previous = now;

        box->rotate(0.0f, 30.0f * dt, 0.0f);
        engine->update(dt);
        engine->render();
    }

    engine->destroy();   // frees the scene and lets go of the device
    engine.reset();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
}
```

The Vulkan backend creates its own swap chain from the window instead (an
`SDL_WINDOW_VULKAN` window, no SDL renderer); `examples/exampleApp.cpp` sets up
either backend, plus input devices and camera controls.

### From C, or any language that calls C

On macOS and Linux the build also produces `libvisutwin_engine_c`, a shared library with a C99 interface
(`capi/include/visutwin/visutwin.h`) for frontends in other languages: Julia through `ccall`,
Python through `ctypes`, Rust, C#. It names entities by id, reads and writes every property of
the engine's property table by name, and leaves the frame loop to the caller:

```c
vt_engine_desc desc = {sizeof(vt_engine_desc), "Hello", 900, 700, VT_BACKEND_DEFAULT, 0};
vt_engine* engine;
vt_entity box;
vt_property type;
int32_t quit = 0;

vt_engine_create(&desc, &engine);
vt_entity_create(engine, 0, "Box", &box);
vt_component_add(engine, box, "render");
vt_property_find("render.type", &type);
vt_set_string(engine, box, type, "box");
/* ... a light and a camera the same way ... */
while (!quit) {
    vt_frame(engine, 1.0f / 60.0f, &quit);
}
vt_engine_destroy(engine);
```

`capi/examples/hello.c` is the whole program. `vt_gltf_load` adds a glTF model to the scene,
`vt_scene_set_environment` lights it with an environment atlas, and a camera given the
`cameraControls` component orbits it with the mouse. Materials, meshes and textures are made from the
caller's own arrays (`vt_material_create`, `vt_mesh_create`, `vt_texture_create`). A camera given
an offscreen image (`vt_camera_set_offscreen`) renders into it, and `vt_camera_read_pixels`
copies the frame into the caller's buffer: with `VT_ENGINE_HIDDEN` that is headless rendering,
for notebooks and tests. `VT_BACKEND_NULL` runs the engine with no window and no GPU.
`vt_scene_save` and `vt_scene_load` write the scene to JSON and read it back. The Julia
package [VisuTwin.jl](#related-projects) is built on this interface.

## Building and testing

```bash
cmake --preset default
cmake --build --preset default
ctest --preset default
```

| Preset | Builds |
|---|---|
| `default` | Debug, Metal (`build/`) |
| `release` | Release |
| `examples` | Debug with every example (`build-examples/`), run from the build tree |
| `vulkan` | Debug, Vulkan (`build-vulkan/`) |
| `vulkan-examples` | Release, Vulkan, with every example (`build-vulkan-examples/`), run from the build tree |
| `sanitize` | Debug under AddressSanitizer and UndefinedBehaviorSanitizer (`build-sanitize/`) |

The presets compile through [ccache](https://ccache.dev/) when it is installed; add
`-DCMAKE_CXX_COMPILER_LAUNCHER=` to build without it.

The backends can also be chosen explicitly with `VISUTWIN_BACKEND_METAL=ON|OFF`
and `VISUTWIN_BACKEND_VULKAN=ON|OFF`; at least one must be on.

### Runtime environment variables

Any application built on the engine honours these, so it can be switched or
captured without recompiling:

| Variable | Effect |
|---|---|
| `VISUTWIN_BACKEND` | `metal` or `vulkan` |
| `VISUTWIN_VULKAN_DRIVER` | Vulkan driver to pick by (part of) its name; MoltenVK by default on macOS |
| `VISUTWIN_SCREENSHOT` | write a PNG of the back buffer; `VISUTWIN_SCREENSHOT_FRAME`, `_TIME` or `_COUNT` choose when and how many |
| `VISUTWIN_SHADER_WATCH` | reload Slang shaders in place when their sources change |
| `VISUTWIN_SHADER_CACHE` | `0` turns off the on-disk shader cache |

The examples add their own hooks — `VISUTWIN_FIXED_DT` for deterministic
animation, `VISUTWIN_NO_VSYNC`, `VISUTWIN_DISPLAY_HDR`, `VISUTWIN_MAX_PIXEL_RATIO`,
`VISUTWIN_CPU_STATS`, `VISUTWIN_SET_PROPERTY`, `VISUTWIN_GPU_CAPTURE` (an Xcode GPU
trace of one frame) and others — each read and commented where it is used in
[`examples/exampleApp.cpp`](examples/exampleApp.cpp).

### Tests

`ctest --preset default` runs the unit tests (also under the `sanitize` and
`vulkan` presets). Three GPU suites need a GPU and a window:
`ctest --preset vulkan-smoke` runs the Vulkan backend under the validation
layers, `ctest --preset gpu` (`vulkan-gpu` in a Vulkan build) runs kernels and
readbacks on the build's own device, and `ctest --preset golden` compares
fifteen deterministic examples against reference images on each backend, at 1x
and 2x pixel density. CI builds the Metal preset with every example, runs the
unit tests on macOS (also under the sanitizers) and on Linux with Vulkan, runs
the Vulkan validation and GPU tests on Linux through lavapipe, checks the SIMD
math on each backend, and treats every compiler warning as an error.

<details>
<summary>Sharing metal-cpp with other VisuTwin projects</summary>

The Metal backend uses Apple's header-only metal-cpp, carried in
`engine/lib/metal-cpp` and installed to
`<prefix>/include/visutwin/canvas-metal-cpp` for downstream consumers. This is
the authoritative copy for the VisuTwin projects; `visutwin-sim` keeps a
fallback so it builds on its own and is normally pointed here instead:

```bash
cmake -S . -B build -DVISUTWIN_SIM_ENABLE_METAL=ON \
  -DVISUTWIN_SIM_METAL_CPP_DIR=../visutwin-engine/engine/lib/metal-cpp
```

`VISUTWIN_ENGINE_METAL_CPP_DIR` does the same for this project, so the shared
copy can live anywhere. Keep the copies in step when upgrading; nothing checks
that automatically.

</details>

## Docs

- [FEATURES.md](FEATURES.md) — full feature inventory and per-module status
- [examples/](examples/README.md) — the examples, grouped and described
- [CONTRIBUTING.md](CONTRIBUTING.md) — layout, tests, and shader workflow
- [ARCHITECTURE.md](ARCHITECTURE.md) — how each subsystem works and where it deviates from upstream
- [AGENTS.md](AGENTS.md) — the rules, contracts and known traps for anyone changing the code
- [engine.visutwin.com](https://engine.visutwin.com/?utm_source=github&utm_medium=readme) — project home page
- [Releases](https://github.com/visutwin/visutwin-engine/releases) — tagged versions and release notes

## Getting help and contributing

Bugs and feature requests go in [issues](https://github.com/visutwin/visutwin-engine/issues/new/choose),
questions and ideas in [discussions](https://github.com/visutwin/visutwin-engine/discussions).
Security issues are reported privately, as described in [SECURITY.md](SECURITY.md).
Contributions are welcome: start with [CONTRIBUTING.md](CONTRIBUTING.md). Everyone
taking part is expected to follow the [Code of Conduct](CODE_OF_CONDUCT.md).

## Related projects

Separate CMake projects built on this engine, to be published soon:

- **VisuTwin Geo** (`visutwin-geo`) — WGS84 ellipsoid, 3D Tiles, terrain tiling, globe camera, atmosphere
- **VisuTwin SciViz** (`visutwin-sciviz`) — scientific and in-situ visualization: volume rendering,
  isosurfaces, streamlines, transfer functions, and the in-situ transport that couples a running
  simulation to the renderer
- **VisuTwin Robotics** (`visutwin-robotics`) — URDF and MuJoCo pipelines for robot and
  biomechanics visualization
- **VisuTwin.jl** — Julia bindings over the C API: scenes built and driven from the REPL, Julia
  arrays as meshes and textures, headless rendering into Julia arrays

## Attribution

VisuTwin Engine derives its architecture, class hierarchy, and core rendering
algorithms from the [PlayCanvas engine](https://github.com/playcanvas/engine),
used under the MIT License. Work built on that foundation — the Vulkan backend,
volumetric fog, the CPU lightmap baker, the physics integration, the C API, and
the geospatial and scientific-visualization layers — is original and licensed under
Apache-2.0. Deviations from upstream behaviour are marked with `DEVIATION:`
comments in the source. See [NOTICE](NOTICE) for full attribution.

## Citing

If you use VisuTwin Engine in research, please cite it. GitHub's "Cite this
repository" button gives the reference from [CITATION.cff](CITATION.cff).

## License

Licensed under the Apache License, Version 2.0. See [LICENSE](LICENSE).
