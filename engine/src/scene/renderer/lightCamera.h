// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.10.2025
//
#pragma once

#include "core/math/vector4.h"

#include "scene/camera.h"
#include "scene/constants.h"
#include "scene/light.h"

namespace visutwin::canvas
{
    class LightCamera
    {
    public:
        // The cube face rotations; the order +X, -X, +Y, -Y, +Z, -Z is a contract
        // (omniShadowCasterClassification).
        static Quaternion pointLightRotations[6];

        static Camera* create(const std::string& name, LightType lightType, int face = 0);

        /** World-to-cookie projection of a spot cookie: a shadow caster's VP, for cookie-only
         *  lights. */
        static Matrix4 evalSpotCookieMatrix(const Light& light);
        /// The same into `viewport` (a clustered light's cookie atlas rect).
        static Matrix4 evalSpotCookieMatrix(const Light& light, const Vector4& viewport);

        /// World-to-UV of the cookie TEXTURE sampled directly (non-clustered): undoes the shadow
        /// projections' Y flip, since a cookie is an image.
        static Matrix4 evalSpotCookieTextureMatrix(const Light& light);

        /** NDC-to-UV bias shared by spot shadow and cookie projections. */
        static Matrix4 spotProjectionBias();

        /// NDC to UV within `viewport` (normalized, top-left origin), z to [0,1], for a rect of
        /// the clustered atlas; spotProjectionBias() is the whole texture.
        static Matrix4 viewportProjectionBias(const Vector4& viewport);
    };
}
