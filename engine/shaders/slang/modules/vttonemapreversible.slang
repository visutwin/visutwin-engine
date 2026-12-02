// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 15.10.2026
//
// Karis's reversible tone mapping: HDR compressed into [0, 1) by its largest component, so one
// bright sample does not dominate a filter or blend; expand afterwards. Apply to the EXPOSED
// colour. Shared by TAA and compose's sharpening.
module vttonemapreversible;

public float3 reversibleTonemap(float3 c)
{
    return c / (1.0 + max(c.r, max(c.g, c.b)));
}

public float3 reversibleTonemapInverse(float3 c)
{
    return c / max(1.0 - max(c.r, max(c.g, c.b)), 1e-4);
}
