# UI screens and elements

Element transforms, layout group reflow, shared UI visuals, element corners and text defaults.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **A UI element on a screen OWNS its entity's transform** (upstream's patched `_sync`,
  here `GraphNodeTransformHook`, which `ElementComponent` installs on its entity):
  `GraphNode::sync`, `setPosition` and `setLocalPosition` go through the hook, the world
  transform is built from the anchors, the parent element's model transform and the
  screen matrix, and setting the position RE-DERIVES THE MARGINS. So an element's
  position is a function of its anchors, pivot, margins and screen: set them with the
  setters (upstream semantics) or once with `setup(ElementDesc)` (upstream's
  `addComponent('element', data)` order, #9525 included — a position set BEFORE setup
  survives it). On a SPLIT axis (two anchors differ) the anchors and margins set the
  size and the authored width or height is ignored; the default margins can make such a
  box INVERTED, which upstream's text alignment handles and ours does too
  (`setVerticalAlign`, default 0.5 as upstream).
  A screen-space element's world transform is CLIP SPACE: its visuals set
  `MeshInstance::setScreenSpace`, which compiles `VT_FEATURE_SCREEN_SPACE` (vertex clip =
  world xy, z 0.5), skips culling, shadows and depth-only passes, and lets ANY camera draw
  it on whatever layer the element names — no separate orthographic UI camera. A
  screen-space screen's resolution is
  `Engine::canvasSize()`, window POINTS (the space mouse events arrive in), polled by the
  screen system each update since nothing fires upstream's `resizecanvas`.
  `tests/elementLayoutTests.cpp` ports upstream's element tests.
  UI INPUT is engine-driven: `Engine::handleInputEvent` passes every SDL event to
  `ElementInput`, which delivers upstream's element events as `ElementInputEvent*` (a
  POINTER, so `stopPropagation` is shared along the bubble — a handler typed on a base or
  a value is skipped silently by `EventHandler`), in canvas POINTS; an example forwards
  nothing itself. An element needs `useInput` AND a camera drawing its layer to be hit.
  ElementInput sees mouse and finger events BEFORE the devices, and a press an element
  handler stops (`stopPropagation`) is WITHHELD from the mouse and touch devices — upstream's
  `stopImmediatePropagation` — so game code reading the devices does not act on a UI click
  (`input-events` demonstrates it). Keys and gamepads always get everything.
  An element on a screen of EITHER kind defaults to LAYERID_UI (manual draw-order sort, as
  upstream); one on no screen to WORLD. On WORLD a world-space screen's coplanar elements
  sort by distance and a panel covers its own buttons.
  Text is laid out per CODE POINT (`decodeUtf8` in `textLayout.h`); the fonts' glyph ids
  are code points, so "…" is one glyph. `markupTags()` is indexed by code point.
  A component's `onEnable` does NOT run when it is added to a live entity here, only on a
  later enable — a component that must subscribe at once does it in
  `initializeComponentData` (ButtonComponent does). `tests/elementInputTests.cpp`.
  Text and image elements are DRAWN by `ElementInput::syncElements`, which
  `Engine::render` calls before the frame (no example calls it). The visual's material is
  upstream's: EMISSIVE-only, colour times the image texture, alpha from the texture, black
  diffuse, and NOT tone mapped (`StandardMaterial::setUseTonemap(false)` compiles
  `VT_FEATURE_NO_TONEMAP`: mode NONE, no exposure, gamma still applied; a feature that changes
  tone mapping has to reach every return path, the unlit one included). Setting the colour as diffuse AND emissive makes the unlit path's
  `base + emissive` draw every glyph at twice its linear colour (white clips and hides
  it; an HDR label such as `post-processing`'s blooms twice as hard). A screen assigns its
  elements' `drawOrder` depth-first (priority in the top 8 bits) on the update after a
  hierarchy change, and the UI layer sorts its transparent sublayer MANUALLY by it, as
  upstream; a new UI visual must copy `drawOrder` onto its mesh instance or it draws in
  collection order. A 9-sliced sprite's grid is built on the CPU
  (`imageElementGeometry.h`), where upstream slices in the vertex shader;
  `tests/imageElementGeometryTests.cpp` holds it against a literal port of that shader.
  Atlas frame rects are measured from the image BOTTOM; with v = 0 at the top row a
  frame's bottom samples v = 1 - y / height (upstream's fragment stage flips its sliced v
  to the same result).
  Every shipped font is MSDF (a glyph `range`), and `StandardMaterial::setMsdfMap` puts
  the atlas page in the BASE COLOUR slot under `VT_FEATURE_MSDF`: the base-colour multiply
  skips it and the unlit path reads it as distances (median of RGB, upstream's
  `applyMsdf`, outline and shadow composited in linear). Using that slot is deliberate —
  Vulkan's fragment stage is at MoltenVK's sampler limit. A font's pages are separate
  textures, so text is one mesh instance and material PER PAGE. A page is kept raw and
  sampled bilinearly; baking the field into alpha at a fixed ramp with nearest filtering
  blurs text up close and aliases it small.
  `tests/msdfTextTests.cpp` holds the pages, the per-page split, kerning, the glyph-bounds
  extent and upstream's outline (x 0.2) and shadow (x 0.005, y by MINUS the page aspect,
  upstream's uniform as is) scaling. Upstream's own thumbnail puts the shadow below the
  text; a sign "derived" from upstream's v-up glyph UVs flips it above. Settle a
  direction on upstream's pixels — count which side of the glyph the rim
  falls on — not on a reading of its UV code, and not on a centroid of the visible rim,
  which the glyph covers.
  Text layout lives in `textLayout.h` (pure: measure, then place) and runs SYNCHRONOUSLY
  in the element's text setters, as upstream's does: `autoWidth` / `autoHeight` are ON by
  default and the element takes the text's size at once, so a caller can stack lines by
  `height()` right after `setText`. A text that wraps must turn autoWidth off, and BEFORE
  its text is set, or the element has already grown to the unwrapped width. Markup
  (`markup.h`, upstream's scanner and parser) resolves to a style per symbol; each (page,
  style) run is its own mesh instance and material (DEVIATION: upstream uses vertex
  attributes and one mesh per page). Text with tags takes the SAME shadow offset as text
  without: upstream's per-vertex path packs -width / height into y as well, so both come to
  `(0.005 x, -aspect x 0.005 y)` per page (a sign flip read off its shader alone, without the
  packing, puts a tagged run's shadow on the wrong side).
  Text is laid out on upstream's METRICS: glyphs scale by fontSize / 32 (the fonts' em),
  lines step by fontSize, and the block is aligned by the glyph `bounds` extent with
  vertical alignment 0.5 by default. Scaling by fontSize over the 64-pixel atlas cell
  draws EVERY text at half its size. Compare text size with upstream's thumbnail as a
  ratio to a
  neighbouring element (a name to its bar), which survives the thumbnail's other aspect.
- **A layout group reflows when its INPUTS differ, not on events** (DEVIATION from upstream's
  dozen reflow-triggering events, several of which this port does not fire —
  `enableelement`, `element:add`, `layoutchild:add`). After every update the layout group
  system compares each active group's inputs — its options and size, and each child's
  serial, enabled state, width, height, pivot, anchors and layout-child settings, as raw bits
  — with those of its last reflow, reflows the ones that differ outermost first (by graph
  depth), and repeats until none does, giving up after upstream's 100 passes. The calculator
  (`layoutCalculator.h`) is a pure function, so the layouts are upstream's;
  `tests/layoutCalculatorTests.cpp` ports all 36 of upstream's cases. Two things the
  comparison gets right: the inputs are RECORDED AFTER the layout is applied and before
  `reflow` fires, so the anchors a reflow resets do not reflow it again (upstream's
  `_isPerformingReflow`) while a size a `reflow` handler sets does (the scroll view's content
  sizes itself that way); and a child is identified by `ElementComponent::serial()`, never its
  address, which a new element can reuse after a freed one and would then never be placed.
  It costs a few floats per child per frame and nothing more while nothing changes: the
  inputs are gathered into a buffer the group keeps (`_currentInputs`, swapped with
  `_lastInputs` when they differ), so the comparison allocates nothing.
- **UI visuals SHARE their buffers and their materials; nothing reached through an
  element's mesh instance is that element's alone.** `ElementInput::syncElements` builds
  each element's visual, and three things about it are shared. (1) GEOMETRY lives in
  `UiGeometryArena` (`framework/input/uiGeometryArena.h`): a few large vertex and index
  buffers in which each visual part has a run, indices stored absolute. A part's `Mesh`
  is its own object, but its buffers are the arena's and its primitive's `base` is the
  run's first index — add `part.geometry->firstIndex()` to anything that narrows the
  range (the text draw range does). A resize takes a NEW run and gives the old one back;
  the arena keeps a returned run out of use for `maxFramesInFlight` frames
  (`beginFrame`, once a sync), because on Metal a frame in flight still reads it. A
  buffer pair per element costs a vertex and index rebind and two driver resource-list
  entries per draw, and a resized element a pair of GPU buffers per frame. (2) The
  MATERIAL is found by value: `MaterialKey` (kind, space, texture, colour, opacity, and
  for MSDF the font range, outline and shadow) names everything the material is built
  from, and parts with equal keys draw with one material, as upstream shares its element
  materials. A part whose key changes takes the material another part already has for
  the new key, restyles its own in place when nothing shares it (`use_count() == 1`,
  re-keyed), or builds one. So never mutate a material taken from a UI mesh instance: it
  is every equal element's. A custom `element->material()` is outside all of this.
  (3) `VertexBuffer::writeRange` / `IndexBuffer::writeRange` overwrite a byte range and
  leave the rest: Metal copies into the shared storage, Vulkan stages just the range. The
  per-frame pass is kept cheap by three more things: each element holds its visual's
  record (`ElementComponent::drawRecord`, tagged with the drawer, never cloned), so there
  is no map lookup per element; the layers are compared in place rather than copied; and
  the mask walk (`syncMasks`, every element tree) runs only while some element is a mask,
  plus ONCE after the last one goes, to clear the stencil state and `maskedBy` it left.
  A change of SIZE alone gives the existing parts new geometry — the mesh instances and
  materials stay — while a change of text, image, sprite or mask rebuilds the parts. The
  visual's entity is `setExcludedFromClone(true)`: `Entity::clone` copying it would leave
  the clone drawing the SOURCE's geometry beside the visual its own sync then makes. A
  stale record under a reused element address is discarded when the new element is first
  seen. `tests/uiVisualSharingTests.cpp` holds the allocator, the arena's reuse delay,
  sharing and restyling, the resize path, the mask skip and the clone.
- **An element's corners are only as current as its entity's world transform, which is
  LAZY here.** Upstream syncs the whole hierarchy every frame; this engine computes a world
  transform when something asks for it, and that sync is what marks the corners dirty. So
  `screenCorners` / `canvasCorners` / `worldCorners` sync the entity FIRST; testing the
  dirty flag first hits an element moved since the last render where it was before. No
  example shows it — every example renders between a move and the next press — so the
  drag helper's test is what holds it.
- **A text element's default font size is 32, as upstream** (`text-element.js`); a
  default of 16 draws every text that sets no size at half upstream's (`layout-group`'s
  and `scroll-view`'s titles). A scroll view, scrollbar and button look for their elements and
  scrollbars after each update (`refreshBindings`), since nothing fires `element:add` or
  `scrollbar:add` here; the mouse wheel reaches the scroll view as a browser's pixel deltas,
  100 a notch (`ElementInputEvent::wheelPixelsX/Y`). SDL's wheel deltas already follow the
  system's natural-scrolling setting (FLIPPED only reports it), so the flag must not be
  undone, or a scroll view moves against the user's preference.
