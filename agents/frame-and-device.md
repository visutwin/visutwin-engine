# Frame loop and device

Frame pacing, vsync, the back buffer (MSAA, stencil, HDR, pixel ratio), device and engine lifetime, device capabilities.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **On macOS a wait for the display or the GPU must keep the main run loop serviced**
  (`waitServicingRunLoop`, `platform/graphics/runLoopWait.h`). When the pointer is pressed
  over a window, macOS holds the SYSTEM pointer until the app's main thread services its run
  loop; a main thread blocked instead (the frame gate, `nextDrawable`, `vkWaitForFences`,
  `vkAcquireNextImageKHR`: most of a vsynced frame) is given up on only after ~200-250 ms,
  and the press arrives with the movement made meanwhile folded into one jump: every
  click-and-drag hangs, then lurches. Both backends' frame waits go through it (the wait runs
  on a serial queue while the main thread sits in `CFRunLoopRunInMode`). Proven with bare
  SDL probes: sleeping between frames reproduces it in a window with no renderer at all,
  idling in SDL's own wait does not, and a plain Cocoa window never shows it. A new blocking
  wait on the main thread owes the same treatment.
- **A loop waits for the next frame BEFORE it polls input** (`Engine::waitForNextFrame`):
  Metal takes the frame-gate slot and the drawable there, Vulkan the frame fence. Waited
  for inside `render()` instead (where the drawable used to be taken, at the first
  back-buffer pass), every frame shows input one display interval older than it need be:
  input sampled to frame complete measured 18 ms at 120 Hz, 7 ms with the wait moved, at an
  unchanged 120 fps. `ExampleApp` does it; an application with its own loop owes the call.
  It is optional and idempotent. The camera's own smoothing is separate: rotate, move and
  zoom damping default to 0.9 (DEVIATION from upstream's 0.98, which trails a drag by ~75 ms
  and settles in ~0.25 s; 0.9 settles in ~45 ms; the focus glide keeps 0.98). UI interaction
  is UNDAMPED while the pointer is down: a dragged element or scroll content follows the
  pointer exactly from its first movement, and the annotation tooltip shows and hides at
  once (`setTooltipFadeSeconds`, DEVIATION from upstream's 0.2 s fade). A scroll view's
  friction and bounce act only after release.
- **A Texture, RenderTarget, VertexBuffer or IndexBuffer may outlive its GraphicsDevice.**
  The device keeps a registry of each (`_liveTextures` and siblings, one mutex) and detaches
  them in `releaseGpuReferences` (both backends call it first thing in their destructors) and
  again in `~GraphicsDevice` (`detachResources`): targets first, then buffers, then textures
  (a target's attachments are textures). Each releases its GPU objects while the device can
  still free them (a target through `destroyFrameBuffers`, a buffer through the backend's
  `releaseGpuBuffer`; Vulkan defers the frees and drains them right after), gives back its
  VRAM share and forgets the device; after that upload, resize and read are no-ops and the
  CPU copy stays. Without it, a resource held by a global (a mesh or asset destroyed after
  `main` returns) wrote the freed device's VRAM counters, and a backend target asked the
  freed device for its native handles. A new subclass that owns GPU memory overrides the
  release hook, and its upload and read paths must check for the detached state.
  `tests/textureOutlivesDeviceTests.cpp` and `tests/resourcesOutliveDeviceTests.cpp` fail
  under ASan with the detach disabled. Shaders are not registered and need not be: Metal's
  objects are reference counted, and a Vulkan shader skips its frees once the device's alive
  token has expired. They are only COUNTED (the HUD's Shaders row), through a counter each
  `Shader` co-owns with its device, so the count survives the device too.
- **Metal frame pacing is display sync ON with THREE drawables.** Display sync
  is what gives an even dt (SDL's renderer, whose layer the device borrows, may
  have switched it off); the drawable count does not affect pacing once sync is
  on. Two drawables halve the frame rate in a fullscreen space, where the display
  holds a drawable through the next flip, and input lags with it, while windowed
  mode never shows it. Measure pacing as the
  frame-dt distribution (median, p5, p95, counts under 10 and over 25 ms), and
  measure it in fullscreen as well as windowed before touching either setting.
- **vsync is a device switch, changeable at run time** (`GraphicsDeviceOptions::vsync`,
  `GraphicsDevice::setVsync`, outside a frame): Metal turns the layer's display sync, Vulkan
  rebuilds the swapchain in FIFO (on) or IMMEDIATE, else MAILBOX (off; FIFO with a warning where
  the surface offers neither; `VulkanGraphicsDevice::presentMode`). On macOS in a WINDOW neither
  backend runs faster than the display with it off: the compositor still returns drawables at its
  refresh. On MoltenVK the wait then moves onto the GPU timeline, inside the first back-buffer
  pass's GPU time (16 ms against 0.07 on `hello-world`), while the CPU render figure is
  unchanged; so a GPU-time run on Vulkan keeps vsync ON.
- **The scissor is clamped to the pass's attachments on BOTH backends** (Vulkan in
  `applyScissor`). Unclamped on Metal, a camera rect reaching past the target wraps a
  negative x to a huge `NS::UInteger` or leaves the attachment, which Metal forbids
  (upstream #9516 fixed the same on WebGPU).
- **Do not draw to the back buffer after `Engine::render()`** — `frameEnd`
  presents the drawable and a stale `_frameDrawable` reuse is a pointer-auth
  SIGSEGV. Use `Renderer::addAppendPass` to append app passes to the frame graph, and
  `Renderer::addPrependPass` for a pass producing a texture this frame's cameras sample (it
  runs first; gate it with `setEnabled` before the frame is built). Never render a pass from the
  engine's "prerender" event: it fires before `frameStart`, where Vulkan has no command buffer
  recording. A camera's own passes (`CameraComponent::setRenderPasses`) replace its rendering;
  a `RenderPassForward` among them takes its layers with `addLayer` (actions the pass owns).
- **A device capability is ASKED FOR, and the answer has a home on
  `GraphicsDevice`.** `maxTextureSize` / `maxCubeMapSize` / `maxVolumeSize`, `maxAnisotropy`,
  `textureHalfFloatRenderable` / `textureFloatRenderable`, `textureFloatFilterable`,
  `textureNorm16Filterable`, `maxSamples`,
  `maxFramesInFlight`, `supportsCompressedFormat`, `supportsDualSourceBlending`,
  `supportsIndependentBlending`,
  `supportsCompute`, `maxComputeWorkgroupsPerDimension`, `supportsGpuInstanceCulling`,
  `supportsMultiDrawIndirect` and `supportsTimestampQuery` are the whole list; a new one goes there rather than into a backend header, or only
  one backend can be asked. Two failure shapes this prevents, both silent: a LITERAL
  standing in for a limit (a clamp to 4096 is a quarter of what either backend
  actually allows) and the SAME limit spelled differently per backend (a hard-coded
  16x anisotropy on one, a queried one on the other). The float-renderable pair
  defaults to FALSE and the dimensions to 4096, so a backend that answers nothing
  degrades instead of
  allocating a target the driver refuses. `supportsTimestampQuery` is derived from
  `gpuProfiler()` rather than stored, since both backends build the profiler only
  after finding timestamp support and a second flag could only disagree with it.
- **An engine is freed only after `Engine::destroy()`.** Its script registry, element input and
  tick callback hold the engine itself, so dropping the last outside `shared_ptr` frees nothing
  and `~Engine` never runs. `destroy()` breaks those cycles and releases the device's program
  library and default material (`releaseProgramLibrary` / `releaseDefaultMaterial`): the library
  HOLDS its device and sits in a static per-device cache, so until then the device lived to
  process exit, where its shaders were freed after the driver (an abort at exit on Vulkan from
  the C API's shared library). The C API and the examples harness (`ExampleApp::shutdown`) call
  it and warn if the device still outlives its engine; most unit tests do not. An application
  with its own loop owes the call too. An EXAMPLE member holding something that holds the device
  (a camera frame effect, a render pass, a reader, a wide-line renderer) is released in the
  example's `destroy()` hook, which runs while the engine is alive; left to the example's
  destructor it outlives the window and SDL, and the harness logs "the graphics device outlived
  the engine". All 197 examples exit 0 on both backends without that line. A new static cache keyed on a device
  must not hold the device (or anything that does) beyond the engine's `destroy()`:
  `tests/engineLifetimeTests.cpp` builds and destroys an engine three times and fails if the
  device survives.
- **A device that draws nothing by design says so** (`GraphicsDevice::reportsUnsupportedFeatures`,
  false for the `NullGraphicsDevice` in `platform/graphics/null/`), and the empty optional entry
  points then log nothing (`VT_DEVICE_FEATURE_UNSUPPORTED` asks first). The null device keeps
  buffer bytes on the CPU, counts draws and builds targets without frame buffers: the engine runs
  in full with nothing drawn (the C API's `VT_BACKEND_NULL`). Its `shaderLanguage()` is the one
  this build's bundle carries (MSL where Metal is built, otherwise GLSL / SPIR-V); claiming MSL in
  a Vulkan-only build compiled every program from the source tree at run time. The test stub (`tests/support/
  stubDevice.h`) stays the configurable device for tests of the null paths.
- **`ResourceLoader::shutdown` delivers every undelivered completion as an ERROR, and a
  `load()` after it fails at once** — otherwise an `Asset` stays `_loading` forever and a
  later `loadAsync` coalesces onto a load that will never finish.
- **An HDR back buffer holds gamma-encoded EXTENDED sRGB, so nothing on the way to it may clamp
  at 1** (`GraphicsDeviceOptions::displayFormat = DisplayFormat::HDR`, upstream's
  DISPLAYFORMAT_HDR; `GraphicsDevice::isHdr` says whether it is used). The back buffer is then
  RGBA16F: Metal's layer in `kCGColorSpaceExtendedSRGB` with `wantsExtendedDynamicRangeContent`,
  Vulkan's swapchain in `VK_COLOR_SPACE_EXTENDED_SRGB_NONLINEAR_EXT` (instance extension
  `VK_EXT_swapchain_colorspace`; MoltenVK switches its layer to EDR itself). Only on a display
  with headroom (`displayHdrHeadroom`, the NSScreen's potential EDR value; elsewhere the
  surface's formats decide), and fixed for the device's life: a swapchain rebuild keeps the
  choice, since pipelines are built for the format. Every pass writes what it wrote before, gamma
  encoded, and values above 1 show brighter than SDR white; what produces them is tone mapping
  NONE (upstream's examples pick it under `isHdr`), so a new output path must not `saturate` its
  colour (the gamma encode clamps at 0 only). Screenshots convert to 8 bits clamped at SDR white
  (`screenshotFromHalfFloat`). The six upstream examples that ask for it (`sky`, `mesh-decals`,
  `clustered-lighting`, `shadow-catcher`, `clustered-area-lights`, `shader-burn`) do here too
  (`ExampleOptions::hdrDisplay`); `clustered-lighting` is a golden case, held SDR by the script.
- **The BACK BUFFER is MULTISAMPLED by default (`GraphicsDeviceOptions::antialias`, 4x), as
  upstream's device.** `GraphicsDevice::samples()` is its count, fixed for the device's life,
  and a pass on the back buffer takes its default ops from it (`RenderPass::init`): the colour
  RESOLVES into the drawable / swapchain image at the end of every pass, and the multisampled
  surface is stored only when a later pass loads it (the frame graph's store marking, as for
  any target). The depth is resolved (sample 0) into a single-sample depth WHENEVER a pass
  stores it — Metal `_backBufferDepthResolve`, Vulkan `_depthImage` — and that is what
  `copyRenderTarget` reads for the back buffer's depth, so a depth grab between two passes sees
  what the first drew (the pass after the grab loads depth, which is what makes the first
  store it). A pipeline drawn into the back buffer has to carry the sample count: Metal's
  back-buffer branch sets `rasterSampleCount`, Vulkan's draw takes `_activeRasterSamples`
  from the open pass (1 for the overlay, which draws single-sampled onto the resolved image,
  as the Metal overlay does). A scene that antialiases a target of its own (a camera
  frame) or draws gaussian splats turns it off, as upstream's examples do
  (`ExampleOptions::antialias`). Check a change here with `VISUTWIN_ANTIALIAS=0/1` on a
  scene using both grabs (`VISUTWIN_SSR_FLOOR` on `clustered-lighting`: SSR moves ~5,000
  pixels either way on both backends, which agree).
- **The BACK BUFFER's depth attachment carries STENCIL, on both backends, and the
  stencil follows the depth.** UI masks write it (ARCHITECTURE.md, UI masks). Metal's is
  `Depth32Float_Stencil8` (`metal::kBackBufferDepthFormat`, which every back-buffer pipeline
  names as BOTH its depth and stencil format — a pipeline that names one and not the other
  fails validation against the pass); Vulkan's is `D32_SFLOAT_S8_UINT` where the device
  supports it and falls back to the depth-only format. The stencil is cleared whenever the
  pass clears stencil OR depth and stored whenever it stores either, so no pass needs to know
  it exists. On Vulkan a layout barrier on that image must name BOTH aspects
  (`depthImageAspect()`), a SAMPLED view must name depth alone, a render-target attachment
  view both, and a depth copy stays depth-only in its region; `backBufferDepthFormat()`
  reports `PIXELFORMAT_DEPTHSTENCIL` so the depth-grab copy's target matches. Stencil state
  is PER DRAW from the mesh instance (`MeshInstance::setStencil`); the renderer resets it
  after each layer's loop, so a draw that sets none tests nothing. A camera frame's scene target
  has stencil only under `RenderingSettings::stencil` (single-sampled, its scene depth texture
  is then `PIXELFORMAT_DEPTHSTENCIL`); without it a stencil-testing draw under post-processing
  tests nothing (`portal` with C). Note also that
  `Material::setAlphaMode` RESETS the blend, the depth state and the transparent flag —
  set it first and the rest after, or they are silently lost.
- **The back buffer is the canvas in POINTS times `GraphicsDevice::pixelRatio()`** =
  min(`maxPixelRatio`, the window's pixel density), upstream's `maxPixelRatio`.
  `resizeCanvas` takes points, as upstream's takes CSS pixels. The default is uncapped (a
  DEVIATION from upstream's browser default of 1), and `ExampleApp` caps it at 1, the density
  upstream's examples render at in a browser. Metal shrinks the layer's `drawableSize` and Core Animation scales it to the
  window. Vulkan builds its swapchain ITSELF (`initSwapchain`, not vk-bootstrap, which
  always
  takes the surface's current extent) at an extent clamped into
  the surface's [min, max]: MoltenVK allows 1..16384 and scales, and where min = max = current
  (X11, Windows) the clamp falls back to the window. A SUBOPTIMAL present rebuilds the swapchain
  only when the target size changed (`swapchainExtentStale`), since a deliberately small swapchain
  may be reported suboptimal on every present.
  `vulkanSmoke` caps and uncaps mid-run under validation.
