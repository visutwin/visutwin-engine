// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 04.10.2025
//
#include "lightCamera.h"

#include "scene/graphNode.h"

namespace visutwin::canvas
{
    Quaternion LightCamera::pointLightRotations[6] = {
        Quaternion::fromEulerAngles(0, 90, 180),
        Quaternion::fromEulerAngles(0, -90, 180),
        Quaternion::fromEulerAngles(90, 0, 0),
        Quaternion::fromEulerAngles(-90, 0, 0),
        Quaternion::fromEulerAngles(0, 180, 180),
        Quaternion::fromEulerAngles(0, 0, 180)
    };

    Matrix4 LightCamera::evalSpotCookieMatrix(const Light& light)
    {
        return evalSpotCookieMatrix(light, Vector4(0.0f, 0.0f, 1.0f, 1.0f));
    }

    Matrix4 LightCamera::evalSpotCookieMatrix(const Light& light, const Vector4& viewport)
    {
        // Non-const: GraphNode resolves the world transform lazily.
        GraphNode* node = light.node();
        if (!node) {
            return Matrix4::identity();
        }

        // At the light looking down the beam (-90 degrees about X: a spot emits along -Y). Cached;
        // it holds no per-light state.
        static const std::unique_ptr<Camera> cookieCamera = [] {
            auto camera = std::unique_ptr<Camera>(create("SpotCookieCamera", LightType::LIGHTTYPE_SPOT));
            return camera;
        }();

        cookieCamera->setFov(std::min(light.outerConeAngle() * 2.0f, 179.0f));
        cookieCamera->setNearClip(0.01f);
        cookieCamera->setFarClip(std::max(light.range(), 0.1f));
        cookieCamera->node()->setPosition(node->position());
        cookieCamera->node()->setRotation(
            node->rotation() * Quaternion::fromEulerAngles(-90.0f, 0.0f, 0.0f));

        const Matrix4 viewProj = cookieCamera->projectionMatrix()
            * cookieCamera->node()->worldTransform().inverse();
        return viewportProjectionBias(viewport) * viewProj;
    }

    Matrix4 LightCamera::evalSpotCookieTextureMatrix(const Light& light)
    {
        // v' = 1 - v of the projected point, as w - v before the divide.
        Matrix4 flipV = Matrix4::identity();
        flipV.setElement(1, 1, -1.0f);
        flipV.setElement(3, 1, 1.0f);
        return flipV * evalSpotCookieMatrix(light);
    }

    Matrix4 LightCamera::spotProjectionBias()
    {
        return viewportProjectionBias(Vector4(0.0f, 0.0f, 1.0f, 1.0f));
    }

    Matrix4 LightCamera::viewportProjectionBias(const Vector4& viewport)
    {
        // NDC to the viewport rect with Y flipped (top-left origin), z [-1,1] to [0,1] as the
        // shadow vertex stage remaps.
        Matrix4 bias = Matrix4::identity();
        bias.setElement(0, 0, viewport.getZ() * 0.5f);
        bias.setElement(3, 0, viewport.getX() + viewport.getZ() * 0.5f);
        bias.setElement(1, 1, -viewport.getW() * 0.5f);
        bias.setElement(3, 1, viewport.getY() + viewport.getW() * 0.5f);
        bias.setElement(2, 2, 0.5f);
        bias.setElement(3, 2, 0.5f);
        return bias;
    }

    Camera* LightCamera::create(const std::string& name, LightType lightType, int face)
    {
        Camera* camera = new Camera();
        camera->setOwnedNode(std::make_unique<GraphNode>(name));
        camera->setAspectRatio(1.0f);
        camera->setAspectRatioMode(AspectRatioMode::ASPECT_MANUAL);
        camera->setScissorRectClear(true);

        switch (lightType) {
        case LightType::LIGHTTYPE_OMNI:
        case LightType::LIGHTTYPE_POINT:
            camera->node()->setRotation(pointLightRotations[face]);
            camera->setFov(90.0f);
            camera->setProjection(ProjectionType::Perspective);
            break;

        case LightType::LIGHTTYPE_SPOT:
            camera->setProjection(ProjectionType::Perspective);
            break;

        case LightType::LIGHTTYPE_DIRECTIONAL:
            camera->setProjection(ProjectionType::Orthographic);
            break;
        }

        return camera;
    }
}
