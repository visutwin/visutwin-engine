// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 30.10.2026
//
// The EVSM 16F depth warp exponent, shared by every moments writer and reader; both must agree.
module vtshadowevsm;

// The largest exponent whose stored square, exp(2 * exponent), fits a half float.
public static const float kVsmExponent16F = 5.54;
