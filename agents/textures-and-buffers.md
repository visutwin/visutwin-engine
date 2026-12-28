# Textures and buffers

Texture and buffer upload, read-back, copies, mips, formats, array and volume textures, multisampled textures, DDS and image decoding.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **A buffer the GPU wrote is read back through `VertexBuffer::read`**, the buffer's twin
  of `Texture::read` below: it blocks, Metal flushes and fences then copies from shared
  storage, Vulkan stages through a one-shot copy and refuses while recording. `storage()`
  is the CPU copy the buffer was made from, never what a kernel wrote since.
- **Reading a texture back goes through `Texture::read`, and reading one the GPU
  wrote means reading it through STAGING.** The seam is `Texture::read` →
  `gpu::HardwareTexture::read`: Metal blits into a shared-storage texture, Vulkan
  copies into a host-visible buffer on a one-shot command buffer, and both BLOCK.
  Reaching past it for the native handle is the trap, because neither backend
  reports the mistake — `MTL::Texture::getBytes` on a device-private render target
  does not fail, it answers with whatever is mapped, and what comes back is
  plausible rather than blank. Round-trip a known pattern to tell
  a working readback from a convincing one; `tests/vulkanSmoke.cpp` does, under
  validation, which also checks that the read hands the subresource back in the
  layout it borrowed. The Vulkan path refuses outright while a frame or an offline
  scope is recording: that work is not submitted, so a one-shot read would run
  ahead of the very commands whose output is being asked for.
- **A read that must not stall goes through `Texture::readAsync(callback, region)`**: the
  backend records the copy into staging at the END of the frame it is queued in (Metal blits
  into a shared buffer in the frame's last command buffer, Vulkan records into the frame's
  command buffer before submit) and calls back on the device's thread at a later frame START,
  once that frame has finished (Metal: the buffer's completion; Vulkan: the frame slot's fence,
  just waited on). It may be queued from anywhere in a frame, a pass's `after()` included,
  because nothing is encoded then. A texture destroyed before its frame ends cancels the read on
  Vulkan and still delivers on Metal (it retains the GPU texture); pending reads die uncalled
  with the device. A callback owner that can go away first guards itself (the auto exposure
  captures a `weak_ptr` token). `tests/textureCopyTests.cpp` (`gpu`) round-trips a level and a
  sub-rectangle through it.
- **A texture-to-texture copy goes through `Texture::copy(source, CopyOptions)`** (mip levels,
  one cube face, a source rectangle and where it lands; one format, uncompressed, two
  different textures), the GPU twin of `Texture::read`. Metal encodes the blit into the OPEN
  command buffer, so it stays in order with the frame and is refused inside a render pass;
  Vulkan submits a one-shot copy and waits, so it is refused while a frame or offline scope
  records, as a read is, and hands both subresources back in the layout it found them (a
  destination never written is left ready to sample). `tests/textureCopyTests.cpp` (`gpu`)
  round-trips a whole level, a mip, a sub-rectangle over existing data and a cube face.
- **Part of a texture is rewritten through `Texture::write(regions)`** (blocks of host data, any
  mip, face or box of a volume; uncompressed, not RGB8), the cheap way to stream into an atlas:
  one submission for all blocks and no wait on either backend. Metal blits from a staging buffer
  in the queue's order (`replaceRegion` would change texels under a frame in flight), Vulkan
  queues a staged upload that keeps the image's contents. Host levels are left as they are, so
  `upload()` afterwards undoes it. `tests/textureCopyTests.cpp` (`gpu`).
- **stb_image's vertical-flip flag is set ONLY through `StbVerticalFlipScope`**
  (`framework/assets/stbImageFlip.h`). stb keeps a global flag and a thread-local
  one, and once the thread-local flag is set on a thread it overrides the global
  one there for good — stb cannot unset it. No loader flips today (see the row-0
  rule below), but every decode still states its flag through the scope: once
  anything on a thread has set the thread-local flag, a loader that only clears the
  GLOBAL one is ignored there, and an environment atlas comes out upside down or a
  bitmap font's glyphs flip. The scope sets the thread-local flag
  and restores the enclosing value on exit, so a flip cannot leak into the next
  decode. Never call `stbi_set_flip_vertically_on_load*` directly, and never
  include `stb_image.h` from a header: stb guards its declarations but not its
  implementation, which `asset.cpp` compiles. `tests/stbImageFlipTests.cpp` loads
  an asymmetric atlas through the font path after a leaked flip.
- **An 8-bit 2D texture's mips are built on the CPU, exactly, and in linear light when it is sRGB
  colour** (`platform/graphics/textureMips.h`, from `Texture::upload`): an RGBA8 / RG8 / R8
  texture asking for mipmaps with only level 0 on the CPU gets a 2x2 box chain (halves to even),
  rebuilt at every upload so new level 0 data never leaves it stale, and never over levels the
  caller supplied. `Texture::srgb` (`TextureOptions::srgb`) makes the colour average in linear
  light as an sRGB format's hardware mips do; the format stays linear, shaders decode colour maps
  themselves. The glTF parser builds its images' chains on their decoding threads
  (`prepareFromModel`, `ImageData::mipLevels`), a colour map's in linear light
  (`gltfColourTextures`: base colour, emissive, sheen colour, specular colour, spec-gloss diffuse
  and specular, transmission colour); at upload on the main thread they cost a textured model
  ~60 ms of load. A texture asset is sRGB only with `AssetData::srgb`, as upstream's. Floats, cubes, arrays, volumes, render targets
  and block-compressed textures keep the GPU's chain. The GPU generators drift: Metal's
  `generateMipmaps` blit (and MoltenVK's) moved a 2048 texture's mean two counts by 1 x 1,
  darkening every distant surface, which a probe bake's 8 x 8 faces read as 2-3% less albedo.
- **A texture ASSET is mipmapped unless it says otherwise** (`AssetData::mipmaps`,
  true, as upstream's textures). A map seen at a distance aliases into noise without
  mips, and a shimmering floor reads as a shading bug. Anything sampled at EXPLICIT
  levels must pass false: an environment atlas (its rects are the levels) and an HDR
  equirect handed to the env bake.
- **A Metal texture is SHARED unless it is a render target created without host
  data, which is PRIVATE.** Shared storage is what `replaceRegion` uploads need; a
  render target in shared storage forgoes lossless framebuffer compression on Apple
  GPUs. `RenderTarget`'s
  constructor marks its attachments (`Texture::renderTargetUse`); the GPU object
  already exists by then (the texture constructor creates it), so the mark
  RECREATES one that holds no host data, and a later CPU write into a private
  texture stages through a blit (`MetalTexture::writeRegion`). Two traps:
  `Texture::hasLevels()` is true for EVERY texture (the constructor sizes the level
  table) — `hasHostData()` is the "created empty" test; and `replaceRegion` on a
  private texture is a Metal assertion, not an error.
- **An unbound Metal texture reports nonzero `get_width()` but samples zero** on
  Apple GPUs. Every optional texture sample must be gated on its flags bit or its
  runtime enable (`setEnvAtlasEnabled`, `hasSpecGlossMap` bit 21).
- **A pass that renders a LEVEL of a mipmapped texture must turn the pass's `genMipmaps` off**
  (`colorOps()->genMipmaps = false` after `init`) unless it wants the chain rebuilt: both
  backends regenerate a mipmapped colour buffer's chain by blits from its top level at the end
  of a pass that rendered it (Metal after a pass at ANY level, Vulkan after a level-0 pass),
  overwriting levels a generator rendered itself. The Hi-Z pyramid's passes turn it off; the
  Gaussian chain is skipped by `Texture::gaussianMipmaps()` in the backends instead.
- **A texture's mips are regenerated by the BOX filter (a blit) unless the texture asks for the
  Gaussian one** (`MipmapFilter`, `Texture::setMipmapFilter` / `TextureOptions::mipmapFilter`,
  `Texture::gaussianMipmaps()`: a mipmapped 2D texture, no cube, array or volume). The Gaussian
  chain is RENDERED, level by level, by `GaussianMipmapGenerator`
  (`scene/graphics/gaussianMipmaps.h`, the Slang program `mipmap-gaussian`: 13 bilinear taps over
  about 6x6 texels of the level above, each tap CLAMPED to the level's edge texels, since a
  quad input on Vulkan is read through the texture's own sampler, which wrapped the taps and
  crept the wrap inward level by level, 8k pixels of `grab-pass` apart between backends until it
  was clamped), and both backends' end-of-pass generation skips such a texture. A texture cannot
  be sampled while one of its levels is the attachment, so each level is rendered into a
  SCRATCH texture of the format (half size, one per format, grown to the largest served) and
  copied back by a second quad: two small passes per level, between device passes. A level fills
  only the scratch's CORNER (every level from 2 on, and level 1 too once a larger texture grew
  the scratch), so the copy scales its uv by the level's size over the scratch's
  (`MipmapUniforms::scale`); reading the whole scratch, as it once did, stretched
  each level and showed the level above around it (a doubled image in `grab-pass`'s frosted
  panel and in `car-showcase`'s floor reflection, identical on both backends, so no backend
  comparison saw it). `tests/gaussianMipmapsGpuTests.cpp` (`gpu`) holds every level of a linear
  ramp, which a symmetric blur leaves unchanged, in both scratch cases. Two owners:
  the forward renderer adds `RenderPassGaussianMipmaps` after each block rendering a target whose
  colour buffer asks for it (a `PlanarRenderer` with mipmaps, Gaussian by default), and the colour
  grab runs the generator in its execute, under the camera's `setSceneColorMapMipmapFilter`
  (`setSceneColorMapMipmaps(false)` drops the chain for a sharp refraction, reallocating the
  grab). RULE: the generator's render targets exist BEFORE anything is copied into the texture
  (`GaussianMipmapGenerator::prepare`, which the grab calls before its copy): the first render
  target over a texture created empty RECREATES its GPU image, and a copy made before that is
  lost with the image. Check a change with `VISUTWIN_MIPMAP_FILTER=box` on `grab-pass` and
  `reflection-planar`: the two filters must differ on both backends and the backends agree on
  each (51 pixels of `grab-pass` above 8 counts, as the box chains do).
- **A texture's row 0 is the TOP of the image, and v = 0 samples it — for loaded
  images AND render targets, on both backends.** That is upstream's
  RENDERTARGET_ORIGIN_TOP, and it is the only origin here, so there is no `flipY`
  on `RenderTargetOptions`. Every built-in primitive writes upstream's `(u, 1 - v)`,
  putting v = 0 at the TOP: +Y on the box sides, sphere and cone bodies, -Z on the
  plane. A flipped plane hides well: a lying plane with a checkerboard or a rock
  texture does not look wrong either way, and only render-to-texture's tv shows it
  (its sky at the bottom).
  A LOADER flips V at most ONCE, and never the image: glTF's UV origin is the top-left
  corner already, so its UVs and images are both taken as the file has them; OBJ's is
  the bottom-left, so `cornerUv` writes `1 - v` and the image is decoded top row first;
  Assimp flips through `aiProcess_FlipUVs`. Flipping V AND the image cancels for a PNG
  or JPEG and mirrors anything that is not decoded through stb — a KTX2 / Basis texture
  is transcoded as stored, so `annotations`' jet wore its camouflage upside down while
  every PNG model looked right. `tests/primitiveGeometryTests.cpp` pins the primitives,
  `tests/glbImageDecodeTests.cpp` and `tests/objStlRoundTripTests.cpp` the loaders' row
  order; test anything new here with an ASYMMETRIC image, never a checker.
- **A block-compressed format must be asked for, not assumed, and there are
  FOUR KTX2 call sites.** `GraphicsDevice::preferredCompressedRgbaFormat()`
  picks ASTC → BC7 → DXT5 → RGBA8 from `supportsCompressedFormat()`; ASTC is
  Apple-only and BC is desktop-only, and the image creation fails rather than
  degrades. The target is chosen on the MAIN thread and passed to the worker
  (`asset.cpp` — the path examples use, `resourceLoader.cpp`, and two in
  `glbParser.cpp` for `KHR_texture_basisu`). Changing one changes nothing.
  `tests/ktx2TargetTests.cpp` drives each site with a device that can create exactly
  one format and checks the texture comes out in it; a hard-coded ASTC fails it.
- **`pixelFormatInfo` is a map the `PixelFormat` enum does not enforce.** An
  enumerator with no entry makes `pixelFormatBytesPerPixel()` return 0, which
  the Vulkan upload path uses to size its staging copy.
  `tests/pixelFormatTests.cpp` lists every enumerator by hand — add a format
  there when you add one to the enum.
- **An integer pixel format (`PIXELFORMAT_R8I` .. `RGBA32U`) is read by TEXEL, never filtered,
  blended or resolved.** A texture of one is forced to nearest filtering (`Texture`'s
  constructor), Vulkan's sampler for any format without linear filtering takes nearest mips and
  no anisotropy (a linear mip mode on it is a validation error even with one level), and both
  pipelines turn blending off on an integer attachment whatever the blend state says. A clear
  colour's components are the RAW integer values (Vulkan writes them as uint32 / int32 by
  `vulkanFormatIntegerKind`; a float holds integers exactly up to 2^24). A shader declares one
  with `VT_DECLARE_QUAD_UINT_INPUTn` / `_INT_INPUTn` (n < 8 on a combined row; the n-th
  material row, so a material draw may use it too) and reads it with `Load`: on Vulkan the
  image's format is declared UNKNOWN, since Slang types it by its element (`Rgba32ui`), which an
  R8_UINT view does not match. MoltenVK 1.4.2 warns "Blending is enabled for attachment with
  format ..." for EVERY integer attachment, blend on or off (its check lacks `blendEnable`;
  fixed upstream of it): that line is noise. `integer-textures`, `independent-blending`'s
  indicator and `tests/textureCopyTests.cpp` (`gpu`) exercise them.
- **A Vulkan texture re-uploaded at an UNCHANGED shape writes into its image**, behind a barrier
  waiting for every earlier command; a changed shape (size, format, levels, layers) still
  replaces it. A render target over the texture holds views of the image, which a replacement
  left dangling: an invalid view, a layout mismatch, then a crash, on the first upload into a
  texture after its target was made.
- **An array texture's layers are host data per FACE index** (`Texture::setLevelData(mip, data,
  size, layer)`, as a cubemap's faces): both backends upload each layer to its own slice. The
  setter once forced face 0 for anything but a cubemap and Metal uploaded level 0 into
  every layer, so a CPU-filled array (the dynamic sky's 3D cloud noise) came out as one layer
  repeated, with nothing logged. The same `face` names a LAYER everywhere else: `Texture::read`
  / `readAsync` / `copy` take one up to `layerCount()` (6 for a cube, the array length for an
  array), and `RenderTargetOptions::face` renders into one. A pass on an array layer that
  generates mips regenerates THAT layer's chain (Vulkan a per-layer blit, Metal through a slice
  view), not the whole array's: 64 layer targets would otherwise rebuild 64 x 64 chains, as
  upstream's WebGL does. `tests/textureCopyTests.cpp` (`gpu`) holds all of it.
- **A VOLUME's depth slices are its Z RANGE, not layers, and `face` names the first one.**
  `Texture::read` / `readAsync` / `copy` take `face` as the first slice and a slice count (1 by
  default, 0 through the level's last; a DEVIATION, upstream reads every slice when none is
  named), packed slice after slice; `levelDepth(mip)` is a level's slice count, and
  `layerCount()` stays 1. In the backends a volume is one layer with a z extent
  (`TextureReadRegion::depth`): Metal copies at slice 0 with origin z, Vulkan at layer 0 with
  imageOffset z, and a Vulkan BARRIER on a volume names `VK_REMAINING_ARRAY_LAYERS` (its image is
  2D-array compatible, where a count of 1 changes meaning under maintenance9). A render target
  over a volume (`face` = the slice) attaches a 2D view of that slice (Vulkan: needs the
  portability subset's `imageView2DOn3DImage`, chained at device creation since vk-bootstrap
  enables the extension without its features; Metal: the depth plane), is never multisampled,
  and generating mips rebuilds the whole volume. **MoltenVK (1.4.2) places a 3D blit's source z
  by the DESTINATION level's depth**, so a mip blit halving a volume read its slices from twice
  their depth (mip 1's slice 0 = source slices 1 and 2): on MoltenVK only
  (`volumeBlitSourceZByDestinationDepth`) the source z range is given in destination units.
  KosmicKrisp blits by the spec. The sampler's W address mode is the volume's own
  (`TextureSamplerState::addressW`). `tests/textureCopyTests.cpp` (`gpu`) holds every piece, the
  mips exactly enough to fail if the MoltenVK compensation stops being right.
- **A texture asset may be DDS** (`framework/parsers/texture/ddsParser.h`, by extension in
  `asset.cpp`'s texture path): DXT1/3/5, half and float RGBA, 24/32-bit RGB(A) or BGR(A) (widened /
  reordered to RGBA8), mips and cubemaps; DX10 headers, ETC1 and PVRTC are refused. A block format
  the device cannot sample (`supportsCompressedFormat`) is decoded to RGBA8 as it loads
  (`DdsParser::decodeBlocks`). Rows are taken top first, as every loader here.
  `tests/ddsParserTests.cpp` builds the files in memory; `texture-formats` shows PNG, DDS and KTX2
  of one image alike.
- **`SceneDepthReader` reads a camera's scene depth back over a grid of samples** (normalized
  region from the viewport's BOTTOM-left, rows from the bottom up, linear depth in world units,
  infinity at the far clip), through a compute pass among the camera's after passes (the Slang
  program `scene-depth-read` over `vtscenemaps`, one R32F storage texture per read) and
  `Texture::readAsync`, delivering to a callback at a later frame. `read` refuses after a frame in
  which the camera rendered no depth (that frame's queued reads come back all infinity), so the
  camera must request a depth or have a camera frame with a depth consumer. `scene-depth-read`
  runs it against the depth grab, a camera frame's scene pass and its MSAA prepass.
- **A Texture may itself be MULTISAMPLED (`TextureOptions::samples`), and a render target over one
  renders into it directly.** Such a texture has one level, no host data and no filtering (Metal
  `Texture2DMultisample`, private; Vulkan an image of N samples). A target whose colour or depth
  buffer is one (`RenderTarget::multisampledTextures`) takes its sample count from it, creates no
  multisampled twins of its own, STORES the samples (the pass ops say so: `allocateAttachments`)
  and resolves the colour only into `RenderTargetOptions::resolveBuffer`, by the hardware; its
  depth is never hardware-resolved. Both backends keep the samples and the resolve target apart
  in their attachments (Metal `multisampledBuffer` borrowed, `texture` the resolve buffer — so
  `MetalRenderTarget::ensureAttachments` must not refresh `texture` from the colour buffer; Vulkan
  `texture` the samples, `resolveTexture` / `resolveView` the resolve buffer). A
  `depthResolveBuffer` (R32F) is filled after every block that renders the target by
  `RenderPassDepthResolve` (the Slang program `depth-resolve`), which the forward renderer adds,
  by the target's `DepthResolveMode` (sample 0, min, max; changeable at any time). A shader reads
  one with `VT_DECLARE_QUAD_MS_INPUTn` / `_DEPTH_MS_INPUTn` and `VT_LOAD_MS(name, coord, sample)`:
  on Metal Slang emits a multisampled read with an int2 coordinate and `get_width(0)`, both of
  which Apple's compiler refuses, so the read is written out and the size and sample count go in
  a uniform. `custom-msaa-resolve` and `msaa-depth-fog` show both; `tests/textureCopyTests.cpp`
  (`gpu`) holds the resolve.
- **A multisampled render target resolves by DEFAULT** (`RenderTargetOptions::autoResolve`,
  true as upstream's). It defaulted to false, and every MSAA target in the tree set it by hand;
  one that did not (a 4x bake into texture-array layers) left its texture uninitialised with
  nothing logged.
- **`Texture::resize` reallocates the GPU image LAZILY**, at the texture's next upload or bind
  through the engine (a render target resizes its attachments itself). A texture handed to native
  code directly (the MetalFX output, written as storage) keeps its old image after a resize, so
  such a texture is created anew at the new size.
