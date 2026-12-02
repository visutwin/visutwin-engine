// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 31.10.2026
//
// What a forward fragment writes; a chunk override of this file writes something else. `color`
// goes to the first attachment; `outputs` holds color1-3 for further attachments and `secondary`
// for a BLENDMODE_SRC1_* blend, used only where the variant has room. vtOutputNormal and
// vtOutputGloss are readable. By default every attachment gets the colour, the second source 0.
void forwardFragmentOutput(inout float4 color, inout ForwardFragmentOutputs outputs)
{
    outputs.color1 = color;
    outputs.color2 = color;
    outputs.color3 = color;
    outputs.secondary = float4(0.0, 0.0, 0.0, 0.0);
}
