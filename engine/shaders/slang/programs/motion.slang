// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 29.11.2026
//
// The motion-vector program (RenderPassMotionVectors): the forward vertex family under
// VT_MOTION_PROGRAM and forward/motion-fragment.slang, drawn for instances that moved or
// deformed. The shadow program plus two varyings; its opacity frontend decides coverage, and
// the shadow fragment entries come along unused.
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
