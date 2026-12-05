# Materials

StandardMaterial slots and factors, workflows, flags, colour spaces, tangent frames, two-sided lighting and the combine order.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **A material drawn in an OPAQUE layer must not blend, and `setTransparent(false)` does
  not turn blending off.** Upstream's examples take a glTF scene's alpha-BLEND materials
  into the opaque pass with `blendType = BLEND_NONE`; the port is
  `setBlendState(BlendState::noBlend())` (or `setAlphaMode(OPAQUE)`, which resets the depth
  state too). A blended draw defeats the tiler's hidden-surface removal, so every
  overlapping fragment is shaded: half of `ambient-occlusion`'s lab materials blended,
  and its Metal forward pass took 2.4 ms against 0.94 ms without, for 676 pixels of
  difference that moved the frame TOWARD upstream's. The image barely shows it; the
  GPU counters do (fragment occupancy and ALU a third of upstream's over three times the
  time). Removing a `discard` or forcing the uber-shader's functions inline measured nothing
  here; ablating the shader through `VISUTWIN_SLANG_RUNTIME` with a copied tree did locate
  the cost.
- **A StandardMaterial MAP setter writes through to the base slot, and its getter falls
  back to the base texture** — `setDiffuseMap`, `setNormalMap`, `setMetalnessMap`,
  `setEmissiveMap` and `setAoMap`. A glTF material binds the BASE slots, so a setter that
  only stored its own pointer would make `setDiffuseMap(nullptr)` on a loaded material
  clear nothing. Packing never writes back to the material either: StandardMaterial's UV
  transforms go straight into the block (`Material::packTextureTransform`), and both
  backends draw from the cached `Material::packedUniforms()`.
- **`StandardMaterial` overwrites the base-Material factors, ALWAYS.** Set surface
  properties with `setDiffuse` / `setOpacity` / `setMetalness` / `setGloss`
  (+ `setGlossInvert`) / `setBumpiness`; `setBaseColorFactor` / `setMetallicFactor`
  / `setRoughnessFactor` / `setNormalScale` on a StandardMaterial never reach the
  GPU. That holds with a base-colour texture bound too, so a GLB material — the parser
  binds its texture on the base Material — takes every later scalar edit. The parsers
  write both sets, and `tests/standardMaterialWorkflowTests.cpp`
  pins the scalars applying with a texture bound.
- **A default `StandardMaterial` is in upstream's SPECULAR workflow and renders NO
  specular.** `useMetalness` defaults to false, `metalness` to 1 (read only once
  `useMetalness` is on), `specular` to black. `StandardMaterial::rendersSpecular()`
  is upstream's `useSpecular` rule — metalness on, a non-black specular, a spec-gloss
  map or clearcoat — and when it is false the material compiles
  `VT_FEATURE_NO_SPECULAR`, which removes direct, area, clustered and reflected
  specular on both backends. A black F0 is NOT the same thing: the gloss-aware
  Fresnel still reflects at grazing angles. So a scene that wants reflections from a
  code-created material has to say `setUseMetalness(true)`, as upstream's examples do;
  the GLB parser does it for every metallic-roughness material, as upstream's
  `createMaterial` does. The specular workflow runs through `VT_FEATURE_SPEC_GLOSS`
  with `metallicFactor` packed 0 and F0 = the specular colour, authored sRGB and
  uploaded linear. There is no `setSpecularColor` / `setGlossiness` / `setUseSpecGloss`;
  a KHR spec-gloss asset uses `setSpecular` (gamma-encoded) and
  `setGloss`. There is no `(1 - max(specular))` diffuse scale on either backend.
- **Material flags bits 18 and 19 are `useSkybox` OFF and `hasOpacityMap`.** Bit 20
  is the only free bit. Bit 18 is stored inverted
  so a zero flags word keeps the scene environment, and it drops only the env atlas
  (SH probes and the flat ambient remain), as upstream's `useSceneEnv` does. The
  opacity map (material slot 34, a lane of the block, multiplied into the forward and shadow alpha
  on the base colour's UV SET under its OWN transform, `setOpacityMapTiling` / `Offset` /
  `Rotation`, reading the channel `setOpacityMapChannel` picks, alpha by default) is on both
  backends. The channel rides in `opacityTransform0.w`, which the transform never reads. It multiplies ON TOP of the
  base-colour map's alpha, so a material that sets ONE texture as both gets alpha
  squared, which thins every anti-aliased edge: set the opacity map only when it is a
  different texture, or leave the base colour without one (upstream's decal does).
  The spec-gloss map is on both backends (it reuses the metal-rough slot, 3); the clearcoat intensity/gloss/normal maps are on BOTH
  backends (Vulkan reads them as separate images through the shared material
  sampler, gated on flag bits 14/15/16 as Metal is). DEVIATIONS kept on purpose,
  marked at the code: `refractionIndex` and `iridescenceIOR` are IORs where upstream
  stores eta, and
  sheen is colour + roughness where upstream has `sheenGloss` + `useSheen`.
- **Ambient occlusion occludes the AMBIENT diffuse by default, the direct diffuse
  and a lightmap only under `occludeDirect`, and the specular through
  `occludeSpecular` mode and intensity.** That is upstream's split and both
  chunks follow it. `StandardMaterial::aoMap` and `Material::occlusionTexture`
  are one texture slot and one shader feature; the GLB parser fills the base
  property and `setAoMap` writes through to it, so clearing either one clears the AO.
- **`StandardMaterial::ambient` tints the AMBIENT diffuse and nothing else** (upstream
  `material_ambient`, which #9538 routes through `litArgs_ambient`): authored sRGB, packed
  linear into `MaterialUniforms::ambientTint`, multiplied right after the ambient is added
  and scaled by `(1 - specularity)` and before occlusion, on both backends. A lightmap
  replaces the tinted term, and a lightmap BAKE keeps its ambient untinted. White, the
  default, packs exactly 1, so a material that never sets it renders bit-identically.
  `lights`' ground uses it (upstream `Color.GRAY`). Its W lane is NOT ambient: it carries
  `alphaFade`, the factor the final alpha is multiplied by (1 unless
  `setOpacityFadesSpecular(false)`).
- **`opacityFadesSpecular` (default true) decides whether a blended surface's SPECULAR fades
  with its opacity.** Off, under normal or premultiplied blending, the material compiles
  `VT_FEATURE_OPACITY_KEEPS_SPECULAR`: the tail adds the specular's luminance (direct,
  reflected and clearcoat), raised to 2.2, to the alpha, so a clear glass still shows its
  highlights and reflections, and then multiplies the alpha by `alphaFade`. Other blend modes
  ignore it, as upstream.
- **A glTF material's gloss is 1 - roughness here, NOT upstream's roughness.** Upstream's loader
  sets `glossInvert` and stores the roughness in `gloss`, so an upstream example writing
  `material.gloss = x` on a glTF material sets the ROUGHNESS to x; a port writes `1 - x`. A
  material created in code with `setGlossInvert(true)` takes x as upstream's does.
- **Every gamma conversion is the EXACT sRGB transfer, written once per side**: `srgbToLinear` /
  `linearToSrgb` in the Slang module `vtsrgb` (the forward and shadow programs import it for every
  chunk; a chunk is pasted inside functions and may not import it itself) and `gammaToLinear` /
  `linearToGamma` in `core/math/color.h` (`Color::linear` / `gamma` go through them). A
  `pow(c, 2.2)` written beside them is a drift between the CPU, the shaders and an sRGB texture's
  hardware decode. Three 2.2 powers stay on purpose, none a colour conversion: the AgX curve, the
  opacity dither's noise, and a light's intensity below 1 (`lightRadiance`: the decoded colour
  times intensity^2.2, which the lightmapper's split copies rely on). Example shaders written in
  MSL or GLSL carry their own copy of the curve.
- **Material colours are authored in GAMMA space** and owe the shader a decode.
  The split is per-source, not per-material: `setDiffuse` stores raw, so the base
  colour FACTOR is decoded in the shader, while `setEmissive` is pre-linearised by
  `updateUniforms`, so the emissive factor is NOT. Every TEXTURE is authored in
  sRGB and is decoded, base colour and emissive alike. Getting one half wrong is
  invisible until a scene leans on it: a missing emissive-map decode shows only in a
  scene with large emissive surfaces, such as `depth-of-field`.
- **The combine order is sheen, then clearcoat, then EMISSION, then the planar
  reflection, on both backends.** Emission added before the layers is attenuated by the
  coat's Fresnel and the sheen's albedo scaling. `setUseLighting(false)` means NO DIRECT
  LIGHTS (`VT_FEATURE_NO_LIGHTS`: ambient, reflections, fog and the combine still run); the
  `base + emissive` path is `setUnlit(true)` (DEVIATION), which UI, MSDF text, outlines,
  the view cube and glTF unlit materials take.
- **Primitive tangents are DERIVED from the UVs, never written by hand, and the
  bitangent `cross(n, t) * w` points toward DECREASING v** — the image's top row,
  where a normal map's green channel points. `calculateTangents`
  (`scene/geometry/geometryUtils.h`) is upstream's Lengyel accumulation with that
  handedness, which is a DEVIATION from upstream's own `calculateTangents` (it
  points toward +v) but matches what upstream actually shades primitives with: its
  primitive cache builds them WITHOUT tangents, and its derivative TBN negates the
  dP/dv axis. A hand-written tangent fails two ways: (1, 0, 0) on every box face is
  parallel to the normal on +/-X and renders those faces black, and a reversed
  tangent AND bitangent is a 180-degree turn of the normal map that reads as light
  from the wrong side, not as an error. The sphere, capsule and cone emit NO
  triangle that collapses to a line at a pole or tip, and each pole or tip vertex has its u
  centred on the one triangle that uses it (upstream #9597); their caps index from
  the vertices made so far, so a zero height or a zero radius does not index past them.
  Change a primitive's UVs and
  the frame follows; the test checks every corner against its triangle's UV
  gradient. `DEBUGPASS_WORLDNORMAL` on a normal-mapped box beside a plane wall shows
  a wrong frame in one frame: matching faces must match in colour.
  A glTF's OWN `TANGENT` is taken as the file has it: its bitangent `cross(N, T) * w`
  already points toward the image's top row, as the engine's does. Negating its w (as
  the parser did since the V-flip days) inverted the green of every normal map that
  shipped with tangents: `taa`'s house shaded its baked bevels as rounded tubes. Only
  GENERATED tangents (`generateTangents`, bitangent toward +v) are negated;
  `tests/glbVertexAttributeTests.cpp` holds both.
  Anisotropy does NOT use this frame on a material without a normal, clearcoat-normal,
  height or anisotropy map: like upstream it takes an OBJECT-SPACE frame, B = N x objectUp,
  T = N x B (the `objectUp` varying, the normal matrix's +Y). On a UV frame the `materials/material-anisotropic`
  spheres stretch their reflections 90 degrees off upstream's. The exception is a mesh with
  tangents of its OWN, which upstream lays anisotropy on whenever the vertex format has them:
  a glTF primitive with `TANGENT` marks its StandardMaterial `setMeshTangents(true)`
  (`anisotropyParams.w`), and that material takes the tangent frame. The flag is on the
  MATERIAL, so a material shared by a primitive with tangents and one without takes the frame
  on both (and a variant material swapped in does not get it); `anisotropy-strength` and
  `-rotation` turn 90 degrees without it.
- **Only `StandardMaterial::twoSidedLighting` flips a back face's normal toward the viewer**
  (`VT_FEATURE_DOUBLE_SIDED`), as upstream; culling nothing (`CULLFACE_NONE`) alone draws a
  back face with its own normal, so a plane seen from behind takes its ambient from the
  side facing away (`light-physical-units`' and `lights-and-shadows/area-lights`'s markers, `opacity`). The
  glTF and Assimp parsers set BOTH for a double-sided material. A material that wants
  lit back faces says `setTwoSidedLighting(true)`; `tests/shaderCompositionTests.cpp` and
  `tests/glbMaterialPathsTests.cpp` hold both halves.
- **A back face's tangent frame takes its bitangent from the UNFLIPPED normal.** A
  two-sided-lighting material flips the normal of a back face toward the viewer, and only the
  frame's normal column flips with it: `cross(flipped N, T)` mirrors the v slope of every
  normal map, the anisotropy direction and the parallax march on back faces. Assets whose
  vertex normals oppose their winding hit this on the side you see (the
  `ambient-occlusion-davinci` floor, the `multi-view` chess board).
- **The metalness workflow's non-metal F0 is `f0(IOR) x specular colour x specularity
  factor`** (upstream `getSpecularModulate`), packed on the CPU into
  `MaterialUniforms::metalnessSpecular` and read by both surface chunks. It is computed
  in DOUBLE so the default IOR of 1.5 lands on exactly 0.04f and a frame without those
  inputs is bit-identical to a literal 0.04. The colour applies only under
  `setUseMetalnessSpecularColor(true)` (KHR_materials_specular sets it). A frame
  differs from a literal 0.04 wherever a metallic-rough material carries
  `KHR_materials_ior` or a black specular colour: `procedural-sky`'s sand
  (`specularColorFactor [0,0,0]` — no specular at all, as upstream), `materials/material-refraction`
  (IOR 1.33) and, until its removal on 2026-11-04 with the old `post-processing` scene, the
  mosquito amber (1.55).
- **Anisotropy has a DIRECTION** (`StandardMaterial::setAnisotropyRotation`, degrees,
  upstream `material_anisotropyRotation`): `T' = cos r * T + sin r * B` in both
  chunks, packed as `anisotropyParams`. The strength goes up as a magnitude; the
  deprecated negative strength is folded in as rotation + 90, with quarter turns
  written exactly, so a material that only ever used the sign picks the tangent or
  bitangent bit for bit.
