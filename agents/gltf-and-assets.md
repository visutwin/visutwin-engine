# glTF and asset parsing

The glTF pipeline (attributes, materials, extensions, images, nodes, cameras, lights, instancing), OBJ/STL normals and container lifetime.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **A glTF attribute is not always float, and refusing a quantised one drops the
  whole primitive in silence.** `TEXCOORD_n` and `COLOR_n` may be normalized
  byte/short in CORE glTF, and `KHR_mesh_quantization` extends that to `POSITION`,
  `NORMAL` and `TANGENT`. One `decodeComponent` in `glbParserAccessors.cpp` does the spec's
  de-quantisation for every reader, sparse overrides included, so a new reader
  should go through `AccessorReader` (built once per accessor, sparse substitution
  resolved up front, a base-less accessor reading as zeros plus its overrides) rather than
  casting to `const float*` or reading the base view alone. Never gate a
  primitive on `componentType != FLOAT`: a guard that `continue`s drops the mesh with
  nothing logged. Verify a change here by rendering the quantised asset
  against the same geometry written as floats — they must agree to rounding.
- **A glTF triangle primitive without NORMAL is UNWELDED into a flat-shaded triangle
  list** (`applyFlatNormals`): its vertex count grows and its index buffer goes. Any new
  per-vertex stream must be remapped through the source list it returns, and tangents are
  derived after it, from the final normals. DEVIATION: upstream keeps smooth normals and
  flat-shades through a material flag this port does not have.
- **glTF `COLOR_0` on a static triangle primitive uses the 72-byte coloured layout and a
  copy of its material with variant bit 21**, stored LINEAR as the file has it (alpha
  written 1: it tints diffuse, not opacity). **Vertex colours are linear unless the
  material says otherwise**: the vertex stages sRGB-decode them only under
  `StandardMaterial::setVertexColorGamma(true)` / `VT_FEATURE_VERTEX_COLOR_GAMMA` (variant
  bit 35 for a material that is not a StandardMaterial), off by default. A mesh authored
  with gamma-space colours must set it (`mesh-decals` does); one that does not is drawn
  brighter in the mid-tones. An all-white stream is dropped (it would only cost the batchable
  layout); a skinned or morphed primitive drops its colour with a warning, since no
  skinned or morphed vertex stage reads one.
- **A glTF node's identity is its name or `node_<index>`, and an animation target
  is a PATH of those names.** `glbNodeName` in `glbParserAccessors.cpp` is the one spelling,
  used by the node payload the container instantiates, the animation channels and
  the skin's bone list; a new site that names a node must call it, or an unnamed
  node exists under one name and is animated under another. Channels carry
  `Root/Arm/Wheel`, upstream's `constructNodePath`, and `DefaultAnimBinder` walks
  the path from the bound entity (as its children, as itself, or anchored deeper)
  before falling back to the leaf name, so two "Wheel"s in different branches
  animate their own entity. Skipping a channel whose node has no name, or binding by
  bare `findByName`, silently loses the animation of an exporter that names only
  meshes and bones, and drives the first of two duplicate names twice.
  Same-named SIBLINGS are made unique in their parent's child order (`Wheel`, `Wheel1`,
  `Wheel2`; roots keep their names) by `glbNodeNames`, the one table the node payload, the
  channels and the skin bones read. `tests/glbAnimationBindingTests.cpp` builds the models in
  memory and holds all of it. Hand-authored tracks keep working with bare names.
- **`KHR_texture_transform` is converted exactly as upstream converts it** (offset y
  `1 - scale y - offset y`, rotation negated), which holds only because glTF UVs and
  images are both taken as the file has them (the row-0 rule in `textures-and-buffers.md`); a parser that flips V
  owes a different conversion. A sign error in the V term is INVISIBLE under a pure scale (the two
  spellings differ by a whole number of tiles, which REPEAT wrapping hides) and
  that `toy_car.glb`, the only shipped asset with the extension, puts it on a
  black fabric where it cannot be seen either. Test it by rendering a transform
  against the same transform baked into the mesh UVs, with a rotation AND an
  offset, not just a scale.
- **A glTF material property must be written to the STANDARDMATERIAL slot, not the
  base Material one.** `StandardMaterial::updateUniforms` pushes its own per-map
  tiling/offset/rotation into `Material`'s `TextureTransform` fields on every pack,
  so `setBaseColorTransform` from the parser is overwritten before it ever reaches
  the GPU — the same trap as `setDiffuse` versus `setBaseColorFactor`, one field
  further out. The parser writes `setDiffuseMapTiling` and its four siblings.
- **A glTF file loads through ONE pipeline, whatever the entry point.** `parse()` and
  `parseFromMemory()` load the model and call `createFromModel()`, which is
  `prepareFromModel()` + `createFromPrepared()` on the calling thread; `loadAsync` runs
  the same two halves with the first on a worker. Materials come from
  `createGltfMaterial`, textures from `createPreparedTexture`, vertices from
  `extractTrianglePrimitive`, point clouds from `appendPointVertices`. A per-entry-point
  copy drifts, and no example loads asynchronously, so a drifted async path goes
  unseen. `tests/glbMaterialPathsTests.cpp` and
  `tests/glbPointCloudTests.cpp` build models in memory and check both halves. A new
  glTF feature goes into the shared step, never into one entry point. READING the file is
  shared too: every entry point (and the background container loader) goes through
  `GlbParser::loadModel`, never tinygltf's `Load*` directly, because a meshopt FALLBACK
  buffer (`EXT_` / `KHR_meshopt_compression`, `fallback: true`) must be swapped for an
  empty one in the JSON before tinygltf reads it: in a GLB it has no data and tinygltf
  refuses the file when its size exceeds the binary chunk, in a glTF it names a file that
  need not exist. `prepareFromModel` then decodes every compressed view (meshoptimizer) into
  a buffer of its own before anything reads a view; `tests/glbMeshoptTests.cpp`.
- **A glTF's images are decoded in `prepareFromModel`, all at once, one per thread; the
  tinygltf callback decodes nothing.** `GlbParser::loadImageData` keeps each image's
  encoded bytes and marks it `as_is` (KTX2 payloads are recognised by their magic);
  `prepareFromModel` decodes or transcodes every image in a `parallelFor`, straight to
  RGBA8, top row first (`StbVerticalFlipScope(false)`, per thread): a WebP payload (RIFF /
  WEBP magic, `EXT_texture_webp`) through libwebp (`parsers/texture/webpDecoder.h`, the one
  decoder texture assets and the async texture loader share), every other format through stb, which
  cannot read WebP (the extension was accepted as required while every such image came out a
  magenta placeholder, until `car-showcase`'s car and showroom, all WebP, were ported); an AVIF
  still falls to the placeholder. Decoding inside the
  callback decodes a model's images one after another on the loading thread — three
  quarters of what a textured model takes to load. An image that is NOT `as_is` holds
  pixels someone else decoded (a model built in memory) and only gets widened to RGBA.
  The body of that loop may touch nothing shared: each image fills its own slot.
  `tests/glbImageDecodeTests.cpp` holds every channel count, the row order and 48 images
  staying in their own slots.
- **A glTF primitive naming no material draws with the glTF DEFAULT**: an empty glTF
  material through `createGltfMaterial`, so white, metallic 1, roughness 1 (a rough
  white metal reflecting the environment), as upstream's `createDefaultMaterial`. It is
  never the file's first material, which an invalid index used to fall back to
  (`loaders/glb`'s cube took the plane's material; `instancing-glb`'s boxes were a grey
  dielectric). Point clouds keep their own fallback. `tests/glbMaterialPathsTests.cpp`.
- **glTF cameras and `KHR_lights_punctual` lights are imported DISABLED**, as upstream's
  `createCamera` / `createLight` build them; an app enables the ones it wants
  (`findComponents<CameraComponent>()`). A camera sits on its node (glTF and this engine
  both look down -Z). A light sits on an extra CHILD entity named after the node and
  turned 90 degrees about X, because a glTF light shines down -Z and a light here down
  -Y; code that walks a glTF hierarchy by name will meet that extra node. The file's
  intensity is photometric, so it is stored twice: as `LightComponent::luminance`
  (times upstream's `getLightUnitConversion`), which a scene shines with under
  `Scene::setPhysicalUnits(true)`, and clamped to [0, 2] as the intensity every other
  scene uses. Under physical units the CAMERA's aperture, shutter and sensitivity
  (`Camera::setAperture` / `setShutter` in seconds / `setSensitivity`) give the exposure
  (`Camera::physicalExposure`, read through `Scene::exposureFor`) in place of
  `Scene::setExposure`; `light-physical-units` drives them. There is no skybox or ambient
  LUMINANCE on the scene yet: that example applies its numbers by hand. Anything that reads a light's strength for rendering goes
  through `LightComponent::renderIntensity(physicalUnits)`, not `intensity()`.
  `tests/glbCameraLightTests.cpp` checks both load paths.
- **One glTF extension is FACTORS-ONLY where it touches materials.**
  `KHR_materials_sheen` applies its factors (`applySheen` in `glbParserMaterials.cpp`, beside
  `applyClearcoat`) and IGNORES its textures with one warning — there are no sheen maps.
  `KHR_materials_iridescence` reads both of its textures (`setIridescenceMap` /
  `setIridescenceThicknessMap`, SEPARATE images at Metal 47 / 48, Vulkan 39 / 40, each on the
  UV set the file names, `iridescenceMapParams.xy`, no transform of their own): the intensity
  map's r scales the factor and the thickness map's g blends from `iridescenceThicknessMinimum`
  to the maximum (without one the film is the maximum everywhere), each under its own feature
  (`VT_FEATURE_IRIDESCENCE_MAP` / `_THICKNESS_MAP`) on an iridescent variant only. `KHR_materials_specular` reads both
  of its textures (`setSpecularColorMap` / `setSpecularityFactorMap`, SEPARATE images at Metal
  43 / 44, Vulkan 36 / 37, each on the UV set the file names): the colour map's rgb (sRGB) and
  the factor map's ALPHA scale the metalness workflow's non-metal F0; the colour map applies
  only under `useMetalnessSpecularColor`, as the colour factor does. The two UV-set bits ride
  in `metalnessSpecular.w`.
  `KHR_materials_anisotropy` reads its texture too (`StandardMaterial::setAnisotropyMap`,
  a SEPARATE image at Metal slot 42 / Vulkan set-1 binding 35, `VT_FEATURE_ANISOTROPY_MAP`
  only on an anisotropic variant, on the UV set the file names): rg is a tangent-space
  direction in [-1, 1] turned by the material's rotation, b scales the strength. An absent `sheenColorFactor` is the spec's black.
  `EXT_mesh_gpu_instancing` builds one 64-byte TRS matrix
  per instance in the node's space and shares the buffer across instantiations.
  `KHR_materials_variants` is upstream's container API (`getMaterialVariants`,
  `applyMaterialVariant(entity, name)`, `applyMaterialVariantInstances`); the swapped-in
  material is CO-OWNED (`MeshInstance::setMaterial(shared_ptr)`), an unmapped primitive
  keeps its material, and an empty name puts each primitive's OWN material back
  (DEVIATION: upstream assigns the engine default). `KHR_gaussian_splatting` primitives
  never reach the point-cloud path: their ACTIVATED values (linear scale, post-sigmoid
  opacity, xyzw rotation) go through `GSplatData::fromActivated`, which shares the PLY
  loader's packing and extent-carrying bounds, and the node gets a `GSplatComponent`
  (further splat sets on children named `<node>_gsplat_<n>`). `tests/glbExtensionsTests.cpp`
  checks all of it through both load paths.
- **An instance matrix places the instance in its NODE's space, as upstream
  (`matrix_model * instance`).** The renderer uploads the node's world matrix for every
  instanced draw — forward, GPU-culled and depth-only — and both vertex stages compose
  it; uploading identity would make instances WORLD transforms that ignore their entity,
  which no shipped example shows because every one keeps it at the origin. Two things
  follow the same rule: the instancing bounds are a
  LOCAL union (`_instancingLocalAabb` behind `_customAabb`) that `aabb()` carries through
  the node each time, and the GPU culler gets the frustum planes carried INTO the node's
  space (`M^T * plane`, which keeps world distances, with the sphere radius scaled by
  the node's largest axis), so its kernel is unchanged.
- **`extensionsRequired` is consulted, and the list of what the parser supports
  lives in `warnUnsupportedRequiredExtensions`.** Add an extension there when you
  implement it, or a file that needs it keeps warning; leave it out when you only
  half-implement one, or the warning that would have named the cause goes quiet.
  DEVIATION from upstream, which does not read the field at all.
- **A normal the OBJ or STL parser DERIVES follows the winding it emits.** With
  `flipWinding`, a normal computed from the file's winding is turned with the
  triangles; a file's own OBJ normals are left as the file says. Smoothing weights each
  face by its CORNER ANGLE, so a quad smooths the same whichever diagonal it was split
  on. And an OBJ corner's dedup key carries the generated normal: without it a flat
  (`s off`) cube with no normals welds to 8 vertices and lights two faces of every
  corner with the third's normal. Nothing in the examples loads OBJ or STL, so
  `tests/objStlRoundTripTests.cpp` is the only thing that sees these.
- **An entity built from a container outlives the Asset's `unload()`.** A mesh instance
  co-owns its mesh and material, and every material a `GlbContainerResource` hands out
  keeps the container's texture list alive (`Material::retainResource`), because a
  material holds its textures as RAW pointers. All four parsers (glb, obj, stl, assimp)
  build that container. Without it, unloading the asset would free the textures under a
  live entity's materials. Still borrowed: a `Texture*` from a TEXTURE asset set on a
  material by hand — that asset must outlive the material.
