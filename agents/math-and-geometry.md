# Math and geometry

SIMD backends and kernels, FMA, quaternions, Matrix4 element order, winding, normal transforms, mirroring and ray tests.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **`atan2(0, 0)` is undefined, and a normal of exactly +/-Y hits it** — which is
  every fragment of an unrotated ground plane, the most common surface there is.
  Metal returns an out-of-range azimuth, so `mapAmbientUv` maps outside its rect
  and the plane reads its irradiance from the ROUGHNESS column instead: a ground
  plane lit by a blue sky comes back dark navy. Both `toSphericalUv` and
  `dirToEquirect` pick azimuth 0 at the pole. Any new direction-to-equirect
  code owes the same guard. An atlas baked FROM a cube samples it along d with NO X flip;
  only the shading lookups negate X (as the sky does with its cube). A flip in the bake
  mirrors every reflection and the ambient against the sky drawn from the same HDR, which
  no single image shows wrong; `tests/envAtlasOrientationTests.cpp` (label `gpu`) bakes an
  asymmetric equirect and holds it.
- **Only ONE SIMD backend compiles per target, so a defect in another one is
  invisible here.** Apple silicon selects the Apple backend; the SSE path is gated
  on `__SSE4_1__` (it uses `_mm_dp_ps` / `_mm_insert_ps`, so `__SSE__` alone could
  not compile) and x86 without SSE4.1 falls through to scalar. A wrong SSE
  horizontal sum (in `Vector2::dot`, say, or `Vector4::planeNormalize`) passes every
  test on an Apple build. When you touch one
  backend, check the same function in the other three, and add the contract to
  `tests/simdMathTests.cpp` — which only covers the backend the build selected,
  so an x86 CI build is what would actually guard the SSE path.
- **GCC and clang both fuse `a * b + c` into FMA by default**, and GCC does it even
  in strict C++ mode once `-mfma` is on — which Jolt's exported flags turn on for
  every x86 engine target (objdump shows it on Apple clang arm64 and GCC 14 x86). A
  fused scalar expression rounds differently from the same arithmetic in
  SIMD intrinsics, so a scalar path can silently stop matching its SIMD twin. The
  engine's FMA-fused scalar code is not a bug; comparing it bit for bit against
  anything is.
- **Quaternion blending lives in `Quaternion` — `dot`, `slerp`, `nlerp`, `operator+` —
  and nowhere else.** Each is written once per backend in `quaternion.inl` (SSE
  `_mm_dp_ps`, Apple `simd_dot`, NEON pairwise sum, scalar), so a caller that spells
  `ax*bx + ay*by + ...` out of `getX()..getW()` leaves the backend and can round
  differently from `lengthSquared()`, which is `dot(*this)`. No private scalar
  `slerpQuat` or `lerpVec3` belongs anywhere (`AnimEvaluator`, `AnimTrack` and
  `Skeleton` included). `Vector3::lerp` is the vector twin. Contracts for all of them are in
  `tests/simdMathTests.cpp`, which is per-backend by construction.
- **The same rule holds for component-wise vector work: use the core, not
  `getX()..getZ()`.** `Vector3` and `Vector4` carry `min`, `max`,
  `abs`, component-wise divide and multiply, `floor`, `clamp`, `minComponent` /
  `maxComponent`, `operator[]`, `lerp`, exact `==`, `perspectiveDivide` (a true
  division, so it rounds as `x / w` does) and `load` / `store` to raw floats;
  `Matrix4` has `load` / `store` (sixteen column-major floats), `normalMatrix`,
  `determinant3x3`, `translation(Vector3)` and a SIMD `mulAffine`. AABB accumulation
  and 16-element `getElement` copies into uniform blocks are where hand-spelled
  versions turn up. `min` / `max` answer
  EXACTLY `std::min` / `std::max` per lane on every backend, NaN included — `(b < a)
  ? b : a` — because the native instructions disagree (NEON's `vminq` propagates a
  NaN, Apple's `simd_min` drops it) and an AABB grown over a NaN position must not
  depend on the backend; each backend therefore selects on a comparison rather than
  calling its min instruction. `Matrix4` is trivially copyable, so a `memcpy` of one
  is well-defined; prefer `store`. `Vector2` is two plain floats and its operators
  are scalar on purpose.
  To check all four backends of `tests/simdMathTests.cpp` from a Mac: Apple and NEON
  (`-DUSE_SIMD_PREFER_NEON`) build natively, scalar builds if the standard headers
  are included first and `__APPLE__` / `__ARM_NEON` are then undefined, and SSE
  only COMPILES (`-arch x86_64 -msse4.1 -fsyntax-only`) — running it needs an x86
  machine or Rosetta, which is not installed here.
- **A SIMD kernel ships with its scalar reference and a bit-exact test.** Today:
  `scene/gsplat/gsplatSortKeys` (splat depth and sort key) and
  `framework/lightmapper/lightmapperBvh` (4-box slab test). Each exposes the scalar
  form publicly, its test compares the two exactly, the kernel file is built with
  `-ffp-contract=off` where a multiply-add could fuse (`engine/CMakeLists.txt`: only
  `gsplatSortKeys.cpp` — the slab test is `(box - origin) * inv`, a subtract then a
  multiply, which cannot contract into an FMA), and
  `VISUTWIN_KERNELS_FORCE_SCALAR` builds the scalar path for measurement. These
  kernels gate on `__SSE2__` and `__ARM_NEON && __aarch64__` DIRECTLY, not on
  `USE_SIMD_*`, so on Apple silicon the maths classes use the Apple backend while
  the kernels use NEON; `VISUTWIN_EXPECT_KERNEL_BACKEND` makes their tests fail on a
  silent fall-through, as `VISUTWIN_EXPECT_SIMD_BACKEND` does for the maths. Two
  traps: a zero direction component in the slab test gives
  `0 * inf = NaN`, which `std::min` / `std::max` IGNORE and NEON's `vminq` /
  `vmaxq` PROPAGATE, so the SIMD form selects on comparisons instead; and splat
  depths must be clamped to the bin range before any integer conversion, because
  the unclamped negative-to-`uint32_t` cast is undefined — x86 wraps a splat
  nearer than the nearest bound corner to the FARTHEST key.
- **A ray starting INSIDE a bounding sphere or box intersects it, and the point is where it
  LEAVES.** `BoundingSphere::intersectsRay` took the absolute value of the entry distance (a
  point outside the sphere); `OrientedBox::intersectsLocalAabbRay` answered false with a point
  requested and true without one, and a ray lying in a MIN face plane, parallel to it, counted
  as outside (the max face counted as inside). `tests/shapeRayTests.cpp`.
- **`Matrix4::getElement` takes (col, row)**, not (row, col). Reading an AXIS with it is
  where this bites: `getElement(0,0), getElement(1,0), getElement(2,0)` is ROW 0 — the X
  components of all three axes — not the X axis, and the two agree only for an unrotated
  node. That spelling puts a rotated rect or disk light's LTC quad outside its own plane
  (`makeGpuLight` reads `getColumn(0)`). Use `getColumn`. It is also a full
  16-byte store and reload per call on the SSE and NEON backends (free only on
  Apple's), so a loop of them is the slow way to read a matrix: use `getColumn`,
  `store`, or a whole-matrix operation.
- **A hand-built sphere's triangle winding has to be counter-clockwise seen from
  OUTSIDE**, or its normals face inward. A mirror ball HIDES this — it still
  reflects something — and the same sphere with a diffuse material comes out black.
  `DEBUGPASS_WORLDNORMAL` says it in one frame: a
  correct sphere is blue in the middle, an inverted one is not.
- **A normal is carried by the INVERSE TRANSPOSE of the model matrix, and both
  backends compute it.** Under non-uniform scale the bare 3x3 and the inverse
  transpose differ, and lighting reads the difference directly: a flattened sphere
  shades as if it were still round. Metal uploads the matrix per draw, built by
  `Matrix4::normalMatrix()`: column i is the cross product of the other two model
  columns — the 3x3 cofactor matrix, cheaper than a 4x4 inverse — divided by the
  SIGNED determinant (their triple product); Vulkan computes the cofactor
  matrix per vertex (`cofactorNormalMatrix` in the `vtdraw` module, behind
  `drawNormalMatrix()`), and applies the determinant's sign explicitly. The two are
  equal by construction — a cofactor matrix is the inverse transpose times the
  determinant, and the shader normalizes, so the magnitude cancels and the sign is
  all that has to be put back. Do not "simplify" either side to `mat3(model)`:
  that defect is invisible in any scene whose scales
  are uniform or whose surfaces are axis-aligned (a scaled plane or box keeps its
  normals either way — only curved or rotated surfaces show it). The INSTANCED
  path builds the cofactor matrix per vertex on both backends from the instance's
  matrix times the node's (DEVIATION: upstream keeps the bare 3x3 there), so
  instances scaled unevenly are lit by their own shape. The DYNAMIC BATCH path
  deliberately keeps the bare 3x3 on both backends, as upstream does: its model
  matrix arrives per member and upstream does not pay for an inverse there. A skinned draw composes the two — the node's inverse transpose
  applied after the skin matrix's bare 3x3.
- **A mirrored mesh flips BOTH its winding and its normals, and the two halves
  only make sense together.** `Renderer::applyNodeScaleFlip` swaps which face is
  culled when `GraphNode::worldScaleSign()` is negative, `forwardShade` which face
  two-sided lighting takes for the back (`vtFrontFacing`), and the normal matrix
  carries the determinant's sign so the surviving faces get outward normals. That
  is what the glTF specification asks of a renderer — reverse the winding when the
  node's global transform has a negative determinant, and transform normals by the
  inverse transpose — and it is upstream's behaviour. Flipping one half alone
  lights a mirrored mesh INSIDE OUT; nothing (no `normalSign` uniform) may cancel the
  determinant's sign. Assets really do carry such nodes — one node
  of `leonardo_da_vinci.glb` is mirrored, and it is the only place a shipped
  example shows this at all.
