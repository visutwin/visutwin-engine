# Animation, morphs and particles

Animation layers, the anim controller clock, curves, visibility, morph bounds and the particle clock.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **An animation layer's weight is a CONTRIBUTION, composed per node across layers;
  nothing but the component writes an animated node.** Each layer's `AnimEvaluator`
  has a pose sink (`setPoseSink`) that hands its per-node result to the
  `AnimComponent`, which blends the layers in order — OVERWRITE lerps toward the
  layer by its weight, ADDITIVE adds the layer's offset from the node's REST value
  (captured the first time a layer drives that property) scaled by it, a mask
  restricts a layer to listed node paths (`mask`) and whole subtrees (`maskSubtrees`,
  upstream's `{children: true}`: the path and everything beneath it, matched on whole path
  segments), and `setNormalizeWeights` divides by the
  total and drops the layers beneath the topmost OVERWRITE one, all as upstream's
  `AnimTargetValue`; a layer that wrote the nodes itself would make a 0.25 layer a
  full overwrite whenever it ran last. Two consequences
  for new code: an evaluator used OUTSIDE a component (no sink) still writes nodes
  directly, and a zero-weight layer keeps advancing its clocks (upstream does), it
  just contributes nothing. A layer added at run time (`AnimComponent::addLayer`) starts
  in START with no transition and contributes nothing until a state is transitioned to,
  as upstream's; a port whose upstream sets that state from its controls' initial values
  must transition itself (`layer-masks`: upstream's panel starts the upper body in Eager,
  and without it the arms hang halfway to the T-pose rest). `tests/animLayerBlendTests.cpp`
  holds the closed-form cases.
- **The anim controller's clock runs at the CLIP's playback speed, and START and END have no
  clock.** `AnimController::update` advances the time in state by the state's first clip's speed
  (not the state's: a blend tree's children play at their own), the progress is that time over
  the clip's duration (a reversed clip runs toward negative time), and a non-looping state's
  last frame is shortened in REAL time (divided back by the speed). Measured with the speed
  applied twice, a state at speed 2 left on an exit time of 1 after half its clip and reported a
  progress of 2 at its end. A transition out of START or END ignores its exit time (one warning
  at construction): measured against a progress that never moves, only an exit time of exactly 1
  ever passed and any other left the controller in START for good. `tests/animControllerTests.cpp`
  holds the cases at speeds 0.5, 1, 2 and -2, looping and not, a blend tree and an assigned speed.
- **A negative `AnimComponent::speed` reverses the CLIPS, not the clock.** Its sign becomes the
  controller's playback direction, which multiplies every clip speed where a clip is created or
  re-synced; layers update with `|speed|`, so transitions and weight blends still run forwards.
  Flipping the sign remaps the time in state to the same clip position measured from the other end
  and resumes a finished non-looping clip, so `speed = -1` closes a door that has opened. Any new
  place that sets a clip's speed must multiply by `playbackDirection()` too.
- **An anim component is VISIBLE when a skinned or morphed draw marked its root that frame.**
  The forward and depth-only draws of a skinned or morphed mesh instance call
  `GraphNode::markDeformedRendered(device.renderVersion())` on the instance's node and the skin's
  root bone (the walk goes up to the root and stops at a node already marked this frame), and
  `AnimComponent::update` compares its entity's `deformedRenderVersion()` with the device's render
  version, still the drawn frame's at update time. Under `setOffscreenUpdate(STATE)` an unseen
  component advances its state graph and evaluates nothing, under `NONE` it does not update; an
  `evaluationInterval` above 1 evaluates every Nth update by a phase per component against the
  system's shared `updateIndex()`, and evaluates at once a component seen again. So a NEW path
  that draws a skinned or morphed mesh owes the mark, or a character drawn only there freezes.
  `AnimUpdateOptimizer` (`extras/script`) sets both from a frustum prediction and the distance;
  `tests/animOffscreenUpdateTests.cpp`; `animation/crowd` shows it.
- **A curve can drive a COMPONENT property, and its target is its own.** `AnimCurve::component`
  ("light", "camera"; empty or "entity" is the node itself) keys the target as the node path, the
  `kAnimComponentTargetSeparator` and "component.property" (`splitAnimComponentTarget`), with
  `AnimProperty::Value`: up to four floats, lerped, layer-blended against the base value captured
  on first drive, and read and written through the ONE table in
  `framework/anim/binder/animComponentProperties.cpp` (light colour / intensity / range / cone
  angles, camera fov). A property the table does not know drives nothing, silently: add the row.
  `localEulerAngles` (`AnimProperty::EulerAngles`) interpolates the ANGLES, then builds the
  rotation, so 0 to 180 degrees turns through 90; slerping the two rotations would not.
  `tests/animComponentPropertyTests.cpp`; `component-properties` shows both.
- **Animation evaluation hashes no string per frame.** `AnimTrack::addCurve` gives each
  curve a `targetIndex` (one per distinct `nodeName`, first-seen order, `targets()`) and
  a `property` enum, replacing whatever the caller wrote in those two fields; a track
  evaluates into an array indexed by target. `AnimEvaluator` keeps a persistent SLOT per
  node path (the blend accumulates there, counters reset on the first contribution of
  each update) and maps each track's targets onto its slots once, keyed by
  `AnimTrack::serial()` (a copy gets a new one). The pose sink receives `(slot, path,
  value)`; `AnimComponent` maps a layer's slot to its target once, caches the binder's
  node and morph answers per target, and a layer's `drives()` per target against
  `AnimComponentLayer::maskVersion()`. Both caches are keyed on
  `AnimBinder::version()`: a binder whose answers can change (an `unresolve`) MUST bump
  it, or animation keeps writing the node it resolved first. Do not reintroduce
  path-keyed maps on the per-frame path. Only a value's flagged fields (`hasPosition`
  ...) carry an update's result;
  the unflagged ones are left over from earlier updates.
- **A particle's clock is upstream's, and `rate` is the seconds between births, so 0 is a
  BURST.** Particle i starts at life `-i * rate`; a life <= 0 is unborn and re-spawned every
  step; reaching the lifetime wraps the life back by `max(lifetime, numParticles * rate)`,
  showing the particle again when the emitter loops and HIDING it (flag in `rotSeedSize.w`)
  when it does not; `stop()` clears the loop and hides the unborn, and `play()` restores it,
  bringing hidden particles back at their next wrap. `rate` 0 does not mean "auto,
  lifetime / numParticles", and `stop()` neither freezes nor clears the pool.
  `scaleGraph` is a half-extent, as upstream's +/-1 quad times scale; read as a full
  extent, every quad is HALF upstream's size. A
  screen-space emitter (`screenSpace`, a child of a screen-space element) takes the node's
  world transform as CLIP space with no view or projection, sizes in viewport heights with
  the quad's x scaled by height / width (upstream #9570), and a screen puts it in the UI draw
  order beside its elements (`ScreenComponent::processDrawOrderSync`).
  A particle's colour is LINEAR and owes the target upstream's output stage (particle_end):
  the colour map AND the colour graph are decoded from gamma space (the graph's rgb on the
  CPU when its LUT is built, clamped to [0, 1]; alpha is never decoded), multiplied, fogged
  with the camera's fog at the view depth (`ParticleEmitter::setFog`, filled per draw like the
  output stage; an ADDITIVE emitter fades to black rather than to the fog colour, and a
  screen-space one and dynamic-sky haze take none), then tone-mapped with the scene's exposure
  and gamma-encoded, or left linear on a camera
  frame's HDR scene (`ParticleEmitter::setOutput`, filled per draw by the renderer like the
  splats' tail). A ramp left undecoded draws every mid-tone of a colour graph BRIGHTER than
  upstream's (a 0.5 grey at about 0.73). The kernel's randomness is an INTEGER hash (PCG of the particle
  index and a step counter), one source for both backends, and ONE random vector per life
  both places a particle and picks its point between each graph and its graph2 (upstream's
  `rndFactor`): drawn independently, `particles/mesh`' cloud loses its central column; `fract(sin(x) * 43758)` is not
  uniform on the GPU (a spark fountain 10% narrower than upstream) and not the same on
  the two backends. An unset graph is a CurveSet whose curves have NO KEYS — a default
  `CurveSet` still holds one empty curve, and treating that as a zero graph2 halves
  every velocity graph on average. The option defaults are upstream's: scale 1, opaque,
  white, BLEND_NORMAL, rate 1, and `initialVelocity` 1 — a SCALAR speed along the spawn
  direction: outward from the centre for a sphere emitter, the emitter's local -Z for a box,
  before the velocity graphs. An animated sheet picks one of `animNumAnimations` rows per
  emitter (`animIndex`), or one per particle under `randomizeAnimIndex`.
- **A morphed mesh's bounds grow by how far its targets REACH.** `Morph::aabb` is the
  union of every target's position-DELTA bounds and the origin (upstream `Morph.aabb`),
  and `MeshInstance::aabb` adds its min to the rest-pose min and its max to the max
  (upstream `_expand`); a skinned, morphed glTF's bone boxes take each vertex's reach
  under all its targets at once, negative deltas summed toward the min and positive
  toward the max (upstream `_initBoneAabbs`, in the GLB parser here). Without either,
  culling, light culling and the shadow fit read rest-pose bounds and a mesh morphed
  outward can be culled on screen. Like upstream this is the one-target-at-a-time case,
  not every
  target stacked at full weight. No render shows it unless a morph carries a mesh across
  a frustum edge (`mesh-morph` is bit-identical); `tests/morphBoundsTests.cpp` holds the
  numbers.
