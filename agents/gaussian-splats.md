# Gaussian splats

GPU sorting and culling, bounds, footprints, clip depth, colour space and shadow casting of splats.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **The CPU sorters share ONE bounded thread pool** (`GSplatSortPool` in
  `scene/gsplat/gsplatSorter.cpp`, at most `GSplatSorter::maxThreads()` threads, made for the
  first sorter and destroyed with the last). A sorter is in the queue at most once and its
  latest camera replaces an unsorted one; after a sort it goes to the BACK of the queue if
  another camera came in, so one moving view cannot starve the rest. Lock order is the
  sorter's mutex, then the pool's. A sorter's destructor takes it out of the queue or waits
  out the one sort a thread has it for, so the pool never holds a dead pointer. The sort's
  scratch is the pool thread's (`thread_local`), not the sorter's; the centres are read in
  place from the resource the sorter keeps alive, so nothing may write them while a sorter
  lives. An instance makes its sorter on the first threaded sort, never for a GPU-sorted one.
  With more CPU-sorted instances than threads the sorts take turns: an order arrives later,
  it is never wrong (`tests/gsplatSortTests.cpp`).
- **A gaussian splat may be sorted and culled on the GPU, per camera and per frame**
  (`GSplatComponent::setGpuSort`, off by default; `scene/gsplat/gsplatGpuSorter.h`, the
  program `gsplat-sort`). Before any pass draws, `Renderer::dispatchGSplatSorts` runs six
  kernels for each camera whose render actions draw the splat's layer: a counting sort over
  65,536 depth bins (clear, keys, block sums, offsets, scatter, per-bin tidy) into that
  camera's order buffer, with the kept count written as the instance count of a device
  indirect draw slot; `submitGSplatDraw` then draws that camera's order through the slot
  (`GSplatGpuSorter::viewFor(camera, renderVersion)`) and leaves the sorting thread alone. A
  camera with no result of the frame (a multi-view camera, a path that draws without the
  dispatch, a device without compute) takes the thread's order as before. What binds:
  (1) the scatter takes its places by an atomic add, so the order inside a bin is whichever
  thread ran first; the last kernel puts every bin of up to 128 splats in index order, which
  is what makes two frames of one view identical. A bin longer than that is left as scattered.
  (2) Every kernel binds ALL seven buffers: compute parameters bind in name order, so a
  kernel given a subset would number them differently from the declarations.
  (3) The kernel culls only what the vertex stage would drop anyway (a centre behind the
  camera or more than 3 NDC units out, a footprint being capped at 2): the cull changes the
  count, never the picture. (4) The order buffer needs no ring: the kernels write it in the
  frame's command stream ahead of the draw that reads it, on both backends. (5) The frame
  statistics count every splat of a GPU-sorted draw, the kept count living only on the GPU.
  `tests/gsplatGpuSortTests.cpp` (`gpu`) reads the order and the arguments back against a
  stable CPU sort; `VISUTWIN_GSPLAT_GPU_SORT=1` drives any example.
- **A splat cloud's bounds carry each splat's EXTENT, taken from the covariance
  DIAGONAL.** A splat is an ellipsoid, so the cloud reaches past the hull of its
  centres by the size of whatever sits on its rim; bounding the centres alone culls
  the whole thing while part of it is still on screen, and a one-splat cloud gets a
  zero-size box. `Sigma = R S^2 R^T` is what `GSplatData` stores (rotation and scale
  are discarded at load), and `Sigma_dd` IS the variance along model axis d — so
  `2 * sqrt(Sigma_dd)` is the exact 2-sigma bound per axis, upstream's convention by
  a tighter route than either bound upstream computes. Use the diagonal, not the
  scales, and never pad axis d by one scale component: a rotated splat's extent on x
  comes from whichever scale the rotation points along x, which is the half that
  looks right in every render and is wrong in the numbers.
  `tests/gsplatAabbTests.cpp` pins it by writing PLYs whose answer is closed-form.
  The default gsplat example pose cannot see a bounds change at all — the cloud is
  wholly in view, so culling never fires and the frame must come back bit-identical.
- **A splat's footprint takes its focal length PER AXIS and keeps the SIGNS**
  (`viewport.xy * (P[0][0], P[1][1])`, upstream #9486/#9490, both backends). One focal
  from the width for both axes squashes every splat whenever the viewport's pixel
  aspect differs from the projection's (a manual camera aspect, a side-by-side stereo
  target); with square pixels the two agree. Under an ORTHOGRAPHIC camera the spherical
  harmonics are
  evaluated along the camera forward, not from the camera position to the splat
  (`GpuGSplatParams::cameraOrtho`, upstream #9531): ortho rays all run parallel, and a
  direction from the camera position changes a splat's colour as the camera pans while
  the image stays put. Under ortho the footprint's Jacobian is also evaluated at view
  position (0, 0, 1), and splat fog takes the view depth `-view.z`, not `clip.w` (1 for
  every splat under ortho).
  Only `gaussian-splatting/simple-sh` (the skull, three SH bands) has view-dependent colour,
  and it uses a perspective camera, so the ortho rule is still shown by no render.
- **A splat's clip z is CLAMPED to the depth range, and that only works because
  its screen-space kernel is clamped too.** A gaussian splat is a quad built around
  ONE projected centre, so the whole quad carries that centre's depth: an unclamped
  centre crossing the near plane clips the entire splat away while its footprint
  still covers visible pixels, and the surface nearest the camera pops out whole as
  you walk into a cloud. Upstream's `gsplatCenter.js` clamps, and both backends do
  (to `[0, clip.w]`, after the GL-to-[0,1] remap). The catch is that the same
  near-plane splats are the ones whose perspective Jacobian — it divides by view.z —
  blows their footprint up without bound, and the z clip silently hides that: clamp z
  without `gsplatCorner.js`'s `vmin = min(1024, viewport)` kernel clamp and the
  frustum x/y cull, and ONE splat covers the screen. Both backends have all three. Do
  not port one of these without the others.
  The default gsplat example pose cannot see any of it — nothing there straddles a
  plane, and the frame must come back bit-identical, which is the control that says
  a change here is confined to the splats that actually cross.
- **A splat's colour is GAMMA space, and it owes the target an output stage.**
  Upstream's `gsplatOutput` (`prepareOutputFromGamma`): decode when tone mapping, fog or
  a linear target needs linear, fog at the view depth, tone map with exposure, and
  encode back for a gamma target. The renderer fills the tail of `GpuGSplatParams`
  (fog, exposure, tone-mapping mode, linear-HDR target from `GraphicsDevice::hdrPass()`)
  per draw, and both splat vertex shaders apply it (`gsplatPrepareOutput`). Decoding to
  linear and stopping is right only under a camera frame: on a gamma target the splats
  would be written linear, untonemapped and unfogged beside tonemapped meshes. The
  tone-mapping curves are the forward
  pass's own, not a copy: the Slang program `gsplat-render` (and `particle-render`) includes
  `forward/common-tonemap.slang` under `VT_TONEMAP_OPERATORS_ONLY` and calls
  `toneMapExposed`. Growing `GpuGSplatParams` means the program's `GSplatParams` and both
  backends' staging arrays too (the C++ size is asserted in `gsplatInstance.h`).
- **A gaussian splat casts through the depth-only draw, which needs the pass's CAMERA and a
  set VIEWPORT** (`drawDepthOnly(..., camera)`): its footprints are built from the view and
  the projection apart and sized in the viewport's pixels, so a pass that gives no camera draws
  no splats and one that never set its viewport would size them to nothing (the non-clustered
  local shadow pass now sets its own). Two things the shadow variants depend on, each of which
  silently changed every splat shadow's size on one backend: Metal binds the splat parameter
  block to the VERTEX stage alone, so a value the fragment needs rides in the varying; and a
  depth-only Vulkan pipeline drops the fragment stage unless the shader says it writes no
  colour (`ShaderCode::depthOnlyFragment`, which every Slang shader now takes from its own
  SPIR-V, `spirvFragmentWritesNoOutput`), so without it every splat cast its whole quad. Prove
  a change here with the alpha clip as the stimulus (0.0001 against 0.9 must move the same
  pixels on both backends); `gsplat-shadow-orientation` and `gaussian-splatting/simple-sh`
  compare with upstream.
