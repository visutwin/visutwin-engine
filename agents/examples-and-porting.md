# Example assets and porting

Matching upstream's example assets and porting numeric generators.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **An example asset standing in for upstream's must match its PIXELS, not just
  its subject.** A stand-in with the wrong pixel values reads as a lighting bug that
  is identical on both backends. Before chasing a brightness gap that is identical on
  Metal and Vulkan, compare the example's textures against upstream's (`md5`, then
  mean pixel value) — an engine bug is rarely backend-identical. A substituted
  texture breaks parity through any channel the shader READS, not just albedo: gloss
  picks the environment-atlas MIP — `level = (1 - gloss) * 5` — so a gloss map that
  averages 0.51 where upstream's averages 0.75 reads a heavily prefiltered level and
  turns `materials/material-refraction`'s capsules into a flat opaque wash. Settle it by setting a
  CONSTANT value on both sides. `textures/checkboard.png` and the whole seaside-rocks01
  set (`seaside-rocks01-gloss.jpg` included) are upstream's exact bytes.
- **Porting a JavaScript numeric generator byte for byte owes five things**, each met in the
  dynamic sky's noise: `int + float` is a FLOAT in C++ (a double in JS), `Math.round` is not
  `floor(x + 0.5)` just below a half, a Float32Array stores float32 while the values computed
  beside it stay double, an out-of-range read (`array[-1]`) is `undefined` there, a NaN a typed
  array stores as 0 and C++ reads out of bounds (the sanitizer build caught it; the bytes still
  matched by luck), and the file needs `-ffp-contract=off`. Hold the port to
  the original's bytes by running its own functions under Node and hashing the output.
