// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 02.10.2026
//
// The uniform block of the cookie blit (programs/cookie-blit.slang), copying a light cookie into
// its clustered cookie atlas rect: a 2D cookie as is, a cube one face at a time along the face
// camera's rays (`invViewProj`), x flipped as every cube read here.
//
#pragma once

#include <cstdint>


namespace visutwin::canvas::cookie_shaders
{
    struct alignas(16) CookieBlitUniforms
    {
        float invViewProj[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    };
    static_assert(sizeof(CookieBlitUniforms) == 64);

}
