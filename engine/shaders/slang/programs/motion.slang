// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
// The motion-vector program: the forward vertex family, which under VT_MOTION_PROGRAM also
// projects each vertex as it stood a frame ago, and the fragment stage that writes the
// difference of the two screen positions (forward/motion-fragment.slang). Drawn for the mesh
// instances that moved or deformed since the previous frame (RenderPassMotionVectors).
//
// It is the shadow program with two more varyings: the shared vertex stage writes only what a
// depth-only fragment reads, and the shadow pass's opacity frontend decides where the surface
// is. The shadow fragment entries come along with their chunk and are not used.
import vtdraw;

#define VT_SHADOW_PROGRAM 1
#define VT_MOTION_PROGRAM 1

import vtsrgb;   // srgbToLinear / linearToSrgb, the exact sRGB transfer, for every chunk
#include "forward/forward-fragment-head.slang"
#include "forward/common-dither.slang"
#include "forward/common-material-flags.slang"
#include "forward/common-clip-planes.slang"
#include "forward/forward-vertex.slang"
#include "forward/shadow-fragment.slang"
#include "forward/motion-fragment.slang"
