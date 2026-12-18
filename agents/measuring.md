# Measuring

GPU-time claims, comparing HUD figures, xctrace captures, frame counters and measuring a backend divergence.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Measuring a backend divergence

Whole-frame mean luminance is a BAD signal: scenes animate, content differs, and
the tonemap compresses whatever you are chasing. A mean over a symmetric REGION is
just as bad in a different way — it is invariant under a mirror, so a horizontally
flipped sky measures 0.9999 against the correct one. Split every region you measure
into halves, and when two
halves diverge in opposite directions, test the mirror before theorising. Instead:

1. Split the frame with `Camera::setDebugShaderPass` — `DEBUGPASS_ALBEDO` and
   `DEBUGPASS_LIGHTING` separate the material frontend from the lighting, and both
   are wired on both backends.
2. Strip the scene one term at a time (light off, no ambient, no env atlas) until
   the two backends agree, then add terms back.
3. A constant ratio across all three channels is a single scalar bug, not a colour
   or texture bug.
4. Screenshot capture is in-engine on both backends via the `VISUTWIN_SCREENSHOT`
   env var; drive examples with `run_example.py`.
5. `VISUTWIN_AMBIENT_SH=r,g,b` switches any example to the SH-probe variant with a
   uniform probe, so the probe path can be measured without a probe-setting scene.
6. `VISUTWIN_SCREENSHOT_COUNT=n` captures n CONSECUTIVE frames of one run
   (`<stem>_<frame><ext>`). A flicker is a difference between two frames of one run;
   two runs differ anyway (see the fly demo's 46k-pixel noise floor).
   `VISUTWIN_SCREENSHOT_TIME=s` arms by seconds since the first frame instead of by
   frame: an animated example's frame index is not a clock — the same frame can land
   1 s into one run's state and 2 s past it in the next run of the same binary.
7. `VISUTWIN_SSR_FLOOR=y,size[,ssr[,pole[,gloss]]]` lays a MIRROR plane under any example with
   screen-space reflections on it (third field 0 for the control) and requests the
   colour and depth grabs on every camera; a fourth field stands a magenta pillar on
   the floor at that x. A pillar on a mirror is the SSR oracle: its reflection must
   start at its base row, run its full height and stay collinear with it
   (`scratchpad`-style check: fit the pillar's centre line, measure the reflection's
   deviation from it). A test floor must be a real mirror — a metal's reflectance is
   its albedo, and a dark metal reflects at a tenth, which can "lose" the pillar. The
   fifth field lowers the floor's gloss to watch the roughness cone blur the
   reflection while the pillar stays sharp.
8. `VISUTWIN_FILL_LIGHT=pitch,yaw,intensity[,shadows]` adds a second, white
   directional light to any example. Aimed like the key light, the frame minus a run
   without it is the fill alone, and it must be as bright inside the key light's
   shadow as outside it. With `shadows` = 1 it takes the second directional shadow
   slot and copies the key light's shadow settings — without the key's distance the
   default 40 units leaves a large scene entirely past it, and unshadowed.
9. `VISUTWIN_FIXED_DT=seconds` replaces the measured frame time, so an animated
   example reaches the same state at the same frame in every run. With it, two runs
   of one binary are bit-identical and two builds CAN be screenshot-diffed. The step is
   taken once per frame that RENDERED (an iteration after one that ended no frame gets a
   zero step), because a capture counts rendered frames and a window slow to become
   drawable, as under several examples started at once, would otherwise run the scene ahead.
10. `VISUTWIN_LOCAL_LIGHT=x,y,z,intensity,range[,shadows[,spotAngle[,clustered]]]` adds a
    white omni light, which under the default clustered lighting goes through the CLUSTER
    loop. The frame minus a run without it is that light alone; compare it across backends.
    `shadows` 1 makes it cast, `spotAngle` > 0 makes it a spot aimed straight down with that
    outer half-angle, `clustered` 0 switches the scene to the non-clustered path: together
    the four local shadow paths (omni / spot, atlas / own map).

11. `VISUTWIN_BLOOM_THRESHOLD=t` sets the bloom threshold on every camera. No upstream
    example sets one; t=0 must reproduce the unset frame exactly.
12. `VISUTWIN_SHADOW_TYPE=n` sets `ShadowType` n on every shadow-casting directional
    light (0 PCF3, 2 VSM, 4 PCF5, 5 PCF1, 6 PCSS). `shadow-cascades` otherwise reaches VSM and
    PCSS only through a key press. `VISUTWIN_LOCAL_SHADOW_TYPE=n` does the same for every
    shadowed spot and omni light (`test/contact-hardening-shadows` with 2 drives the spot VSM path, which no
    upstream example uses).
13. `VISUTWIN_DEBUG_PASS=n` renders every camera with `DebugShaderPass` n (1 ALBEDO,
    2 WORLDNORMAL, 9 LIGHTING). Step 1 above without editing an example: frames that
    match in ALBEDO and WORLDNORMAL but not in LIGHTING put the divergence in lighting.
    A near-zero `VISUTWIN_FIXED_DT` (1e-7) freezes an animated scene; a gap that
    vanishes frozen is TIMING (something from another frame), not shading, and a large
    step (2.0) magnifies it until the wrong backend is obvious.

14. `VISUTWIN_CPU_STATS=first,last` prints, when frame `last` is reached, the MEDIAN over
    frames [first, last] of the engine's update, its render (less the display wait — the
    time the thread was NOT running inside the calls that can block on the display, so the
    figure equals the thread's own CPU time over `render()`, checked to 0.01 ms on both
    backends from an empty scene to 20k draws, vsync on and off), and
    the renderer's per-phase frame statistics (cull, sort, forward, shadow, skin and morph,
    clusters), and the GPU frame time from the device profiler, which the report switches
    on, and a second line, GPU_PASSES, with each pass's median GPU time (a pass run twice a
    frame is listed twice, the second as `name#2`; a `computeDispatch` call made inside a frame
    is listed too, by its label, while one made between frames, the particle simulation's from
    the update, is not timed). On Metal a compute encoder runs alongside the render pass after it
    when neither writes what the other reads, and the overlap rule then gives their shared span
    to the compute row and about 0 to the pass (`ambient-occlusion` under `VISUTWIN_HIZ=1`:
    HiZPyramid 0.40, RenderPassSsao 0.00): read the two together. `VISUTWIN_NO_VSYNC=1` turns vsync off for such a run (CPU figures only on
    Vulkan, see the vsync entry). The HUD costs about 0.01 ms a frame compact and 0.05 ms with
    graphs (`MiniStats::postRender`, timed directly); one HUD-on run against one HUD-off
    run says nothing. Trust the PHASE
    timers over the whole-render
    figure: a GPU-bound frame's render time swings 1.0-3.2 ms between identical runs
    (back-pressure outside the recorded display wait), while forward and shadow hold to a
    few hundredths. A CPU claim needs the before and after binaries run
    ALTERNATELY, three times each, as a GPU claim does, and a profile before a change:
    suspected "hot" items often measure under 0.1 ms, while `sample <pid> 5` finds the
    real costs in one minute. Sort its
    output by inclusive samples per engine function; a function that owns most of the
    main thread but sits in `nextDrawable` (Metal) is waiting on the display, not working.
    On Vulkan look one level deeper: `vkQueueSubmit2` under `onFrameEnd` is where MoltenVK
    ENCODES the frame into Metal (work) as well as where it takes the drawable (a wait).
    Recording the whole submit as display wait leaves the encode out of Vulkan's render
    time (40% of the main thread at 20k draws), so Metal/Vulkan CPU figures taken that
    way flatter Vulkan. `GraphicsDevice::DisplayWaitScope` records a call's wall time
    less the thread's CPU time inside it; any new call that can block on the display
    goes through it.

15. `VISUTWIN_MAX_PIXEL_RATIO=r` caps the back buffer at r pixels per point on any example
    (the examples default to 1, which already matches upstream's default browser density for
    GPU-time comparisons, and on Retina exercises the scaled swapchain on Vulkan; 2 renders
    Retina at full density). An example that sets its own ratio (`screen-scaling`'s toggle)
    overrides it. `VISUTWIN_ANTIALIAS=0/1` turns the back buffer's MSAA off or on whatever
    the example asks (`ExampleOptions::antialias`), for a parity or cost comparison.
16. `VISUTWIN_CLIP_PLANE=nx,ny,nz,d[,camera]` clips any example by one world-space plane
    (`dot(n, p) + d < 0` is discarded): through every render component's mesh instances, or
    with `camera` 1 through every camera. Mesh planes clip the shadows too, camera planes do
    not; the two backends must agree on both frames.
17. `VISUTWIN_TONE_MAPPING=n` sets `Tonemap` n on the scene and every camera, so the forward
    tail and a camera frame's compose both take it (an example that sets its tone mapping
    again later wins). `sky` drives the forward tail, `hdr` the compose.
18. `VISUTWIN_SET_PROPERTY="path:type.property=value[;...]"` sets any registered property of an
    example's entity once after `create()` ("Light:light.intensity=2;Ground:render.castShadows=false";
    the path is `Entity::path`, the text what `formatPropertyValue` writes), and
    `VISUTWIN_DUMP_PROPERTIES=1` (or a path, for one subtree) logs every entity's properties
    after it: the way to find an example's entity names and to change a value without editing
    the example.
19. `VISUTWIN_GPU_CAPTURE=<file.gputrace>` writes ONE frame's GPU work, frame
    `VISUTWIN_GPU_CAPTURE_FRAME` (60 by default), to a GPU trace document for Xcode, whose
    shader profiler times every pipeline and every line of its shaders: the per-line cost
    no command-line tool reports (`xctrace` stops at encoders and limiters). Metal only
    (`GraphicsDevice::beginGpuCapture` / `endGpuCapture`; the harness sets
    `MTL_CAPTURE_ENABLED=1` before SDL's renderer makes the first Metal device, which Metal
    requires). Use a Release build, `VISUTWIN_FIXED_DT` for a repeatable frame, and a path
    under the gitignored `docs/`: a capture is hundreds of MB (anti-aliasing: 459 MB), and the
    file must not exist yet.
20. `VISUTWIN_DISPLAY=<n>` opens the window centred on display n instead of the main one, and
    logs every display with its pixel density: the golden 2x set on a Retina display while the
    main display is a 1x monitor, or the reverse.
21. `VISUTWIN_PRECOMPILE=1` precompiles any example's first frame (`Engine::precompile`), and
    every example logs "First frame rendered N ms after start": the wall time from `start()` to
    the first frame that renders, the cold-start figure (CPU_STATS frame 0 misses the frame
    `start()` renders, and with a precompile the frames that only build). Cold on Metal means
    the example's `$(getconf DARWIN_USER_CACHE_DIR)com.visutwin.<category>.<name>` moved aside
    for the run; on Vulkan, `VISUTWIN_SHADER_CACHE=0`. `VISUTWIN_PRECOMPILE_PROGRAMS=0` turns the
    precompile's program phase off (the programs then compile serially in the frame-graph
    phase): the A/B of it in one binary. Compare frames of the two with a near-zero step
    (`VISUTWIN_FIXED_DT=1e-12`): the program phase runs hundreds of update frames, and at 1e-7 s
    those still move a settling camera by a few counts.

22. `VISUTWIN_MOTION_BLUR=<shutter>[,samples]` gives every camera a `MotionBlurEffect` (0.5 is
    a 180-degree shutter; 4 makes a slow motion plain), and `VISUTWIN_TAA=1` turns TAA on for
    every camera, `=2` with upscaling from half resolution. Run them under `VISUTWIN_FIXED_DT`:
    the blur's length is the motion per frame.

23. `VISUTWIN_CONTACT_SHADOWS=<length>[,thickness[,steps]]` turns screen-space contact shadows
    on for every camera (world units; 0.00001 is the same pipeline with nothing found, the
    baseline to diff against).

24. `VISUTWIN_ATLAS_IMPORTANCE=1` sizes the clustered shadow atlas's slots by each light's
    coverage of the view on any example, dropping a split the example gave.

25. `VISUTWIN_GSPLAT_GPU_SORT=1` sorts and culls every gaussian splat component on the GPU.

26. `VISUTWIN_SSR_HIZ=1` traces every camera's screen-space reflections through its Hi-Z
    pyramid; with `VISUTWIN_SSR_FLOOR`, and a camera frame (an example that has one, or
    `VISUTWIN_CONTACT_SHADOWS=0.00001` to give it one).

27. `VISUTWIN_TAA_PLATFORM=1` resolves every camera's TAA through the platform's temporal scaler
    (MetalFX), `=0` through the engine's; with `VISUTWIN_TAA=1` or `=2` for a camera without TAA.

28. `VISUTWIN_DISPLAY_HDR=1` asks any example for an HDR back buffer (`=0` keeps SDR, which the
    golden script forces); an HDR screenshot logs how many pixels were above SDR white.

29. `VISUTWIN_DEFER_DRAWS=0/1` turns draw deferral off or on (off by default under
    `VISUTWIN_SCREENSHOT`); the HUD's frame statistics count the draws it left out.

30. `VISUTWIN_ATMOSPHERE=<nishita|hillaire>[,metresPerUnit[,altitude]]` draws any example's sky with
    an atmosphere model, the camera `altitude` metres up and the sun along the first directional
    light; Hillaire adds aerial perspective at metresPerUnit metres a world unit.

Animated examples cannot be screenshot-diffed across shader changes unless they run
under `VISUTWIN_FIXED_DT`.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **A GPU-time claim needs both builds in ONE session, run interleaved.** This
  machine's GPU clock state moves ambient-occlusion's frame by a millisecond
  between days and by half of one between consecutive runs, which is the whole
  size of most effects worth chasing. Single-run ablations "find" a millisecond that
  measures 0.0 once the previous commit is copied out as a second binary and the two
  are alternated three times each. Keep the old binary, alternate, take medians.
  Better still, alternate INSIDE ONE PROCESS: a setting that can change at runtime
  (MSAA sample count through `setRendering`, a shader option) toggled every 120
  frames shares one clock state by construction, and the passes the setting
  cannot touch are the control that says the windows are aligned (measured that way,
  4x MSAA costs the forward pass about 0.05 ms at 900x700, with the same limiter mix
  at both counts). A pass the setting cannot touch reading slower between separate
  recordings — SSAO under MSAA, say — is the signature of a clock-state difference.
  Two more traps, both met while comparing shader versions: an animated example run on REAL
  time reaches a different view in each run (its frame rate decides where the camera is at
  frame N), and the forward cost follows the view, so freeze it
  (`VISUTWIN_FIXED_DT=0.0000001`) or fix the step; and a sleeping display changes every
  timing, so hold it awake (`caffeinate -d -u`) for unattended runs. Two shader versions
  alternated every 60 frames inside one process, per-pass medians from
  `GpuProfiler::passTimings`, with compose as the control that must read 0 +/- 1%, resolve
  1-2%; across processes the same pass moved 2x.
- **Our HUD's GPU figure and upstream's are not comparable as read, for three reasons
  that are not the profiler** (both profilers reproduce `xctrace` per-encoder intervals
  within 10%). (1) PIXELS: since 2026-10-06 both render 900x700 pixels for a 900x700
  window (`ExampleApp` at one pixel per point, upstream's `GraphicsDevice` capping
  `maxPixelRatio` at 1); measurements before that date ran ours at a 1800x1400 drawable
  on Retina, four times the pixels. Both multisample the back buffer 4x unless the example
  turns it off, as upstream's do. (2) CLOCK: the
  `gpu-performance-state-intervals` table shows the GPU in its MINIMUM state 55-88% of the
  time under either engine, and every pass costs 2-3x more there than at Maximum; bucket
  per-frame costs by state, or run both engines at once so they share one clock. (3) A
  pass interval is a WALL interval on a shared GPU, and other processes' work lands inside
  it. A long, near-idle TAIL in a pass is not that, though: `ambient-occlusion`'s forward
  pass once read ~1 ms of shading then ~1.4 ms near zero utilization, taken for a stall,
  and it was overdraw the GPU could not reject (blended opaque materials, the next entry).
  Compare a pass with upstream's in the SAME trace, as utilization x time: equal work at a
  third of the occupancy is the signature. Upstream in the in-app browser renders only
  while its pane is active; drive it with `app.tick(performance.now())` on a timer. Two traps in
  the measurement itself: `xctrace record --launch` leaves a SECOND instance of the example
  running after its time limit (start the binary yourself and record `--all-processes`;
  `pgrep -fl build-examples/examples` before every recording), and a browser's frames must be
  grouped by command buffer with 5+ encoders, not by Metal's `frame-number`. Upstream can be
  ABLATED the same way ours is, in the page: a chunk set per MATERIAL
  (`material.getShaderChunks(pc.SHADERLANGUAGE_WGSL).set(name, src)`, `shaderChunksVersion`,
  `clearVariants()`, `update()`) reaches its shaders; one set on the global
  `ShaderChunks.get(device, 'wgsl')` after the materials compiled does not (the program cache
  is not keyed on it). Check the frame changed before believing the timing. That is how
  `ambient-occlusion`'s forward gap was placed OUTSIDE the cluster loop: upstream's loop
  costs 0.55 of its 0.71 ms, ours 0.38 of 0.96 ms.
- **`xctrace` gives a GPU capture without the Xcode GUI.** `xcrun xctrace record
  --template 'Metal System Trace' --time-limit 8s --env VISUTWIN_BACKEND=metal
  --launch -- <binary>`, then `xctrace export --xpath '/trace-toc/run[@number="1"]/
  data/table[@schema="metal-gpu-intervals"]'` for per-encoder vertex and fragment
  intervals (values are id/ref compressed; resolve refs), and
  `--instrument 'Metal GPU Counters'` adds `gpu-counter-value` (ALU, texture,
  imageblock, interpolation limiters, occupancy, partial renders, sampled every 10
  us — join to the intervals by time). The trace holds EVERY process's GPU work,
  and the process name sits at the end of each interval's label, "(name (pid))" —
  filter on it FIRST. This engine submits a frame as ONE command buffer with an encoder
  per pass, in pass order (`ambient-occlusion`: prepass, SSAO, blur H, blur V, forward,
  compose, overlay), split in two or three where a pass with many draws committed early
  (see the open command buffer in `backends.md`); an encoder's fragment work is split into several
  rows (depth 1, 2) when another process's work preempts it, so SUM the rows per
  encoder. A browser running upstream's example shows one seven-encoder buffer per frame
  as well, so the process name is the only thing that tells the two apart. Encoder labels and debug groups set on the encoder do NOT
  reach the export's labels; only Xcode's own capture shows them (`VISUTWIN_GPU_CAPTURE` writes
  one, with per-line shader costs). Before recording,
  `pgrep -fl build-examples/examples` — a stray instance of the example inflates every duration in
  the trace with its overlapping passes.
- **Frame statistics are counted into `GraphicsDevice::frameCounters()`, and
  `Engine::render()` zeroes them as it starts.** The writers are whoever does the work
  — the forward pass (draws, material switches, sort and forward time), the culler
  (cameras, cull time), the three shadow passes and `drawDepthOnly` (shadow draws and
  time, skin and morph time wherever the palette is actually updated), the cluster pool
  — and every one of them already holds the device. Each backend's `draw()` calls
  `recordDraw(primitive, instances)`, which is what `stats.triangles` and
  `otherPrimitives` come from, and `setShader` counts a switch when the shader
  changes. A second reset site (in the fills, say) would let `start()`'s tick followed
  by the examples' manual update/render count two renders into the first frame. The
  COMPUTE counters are the exception (`FrameCounters::compute`, written by each backend's
  `computeDispatch` through `recordComputePass(dispatches)`: one pass a call): they are
  zeroed when `Engine::update` begins and kept through the render's reset, because the
  particle systems dispatch from the update, so `stats.frame.computeDispatches` /
  `computePasses` span the update and the render (the HUD's "compute" preset shows them, on a
  device with compute only). A new counter needs a writer
  AND a line in `tests/frameStatsTests.cpp`, which renders a known scene through the
  real engine on a stub device — nothing on screen reads these, so nothing else will
  notice a dead one.
