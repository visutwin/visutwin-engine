// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 Arnis Lektauers
//
// Created by Arnis Lektauers on 05.09.2026
//
#include "omniShadowCasterClassification.h"

#include <cmath>
#include <vector>

#include "scene/camera.h"
#include "scene/graphNode.h"
#include "scene/light.h"
#include "scene/meshInstance.h"
#include "shadowCasterFiltering.h"
#include "core/math/defines.h"

namespace visutwin::canvas
{
    void cullShadowCastersOmni(Light* light, const std::vector<ShadowCasterBounds>& casters, const int frame)
    {
        if (!light || light->type() != LightType::LIGHTTYPE_OMNI || !light->node()) {
            return;
        }

        LightRenderData* faces[6] = {};
        for (int face = 0; face < 6; ++face) {
            faces[face] = light->getRenderData(nullptr, face);
            if (!faces[face] || !faces[face]->shadowCamera) {
                return;
            }
            faces[face]->visibleCasters.clear();
            faces[face]->visibleCastersFrame = frame;
        }

        // The six frusta share near, far and field of view.
        const Camera* shadowCamera = faces[0]->shadowCamera.get();
        const float nearClip = shadowCamera->nearClip();
        const float farClip = shadowCamera->farClip();
        const float slope = std::tan(shadowCamera->fov() * 0.5f *
            DEG_TO_RAD);

        // A cube bounding all six frusta: LARGER than the range, since the flat far planes'
        // corners stick out past the range sphere (a sphere test would drop lit casters).
        const float bounds = farClip * slope;

        const Vector3 lightPosition = light->node()->position();

        for (const auto& caster : casters) {
            MeshInstance* meshInstance = caster.meshInstance;
            if (!meshInstance->castsFor(light)) {
                continue;
            }
            // Culling off: in every face.
            if (!caster.cull) {
                for (auto* face : faces) {
                    face->visibleCasters.push_back(meshInstance);
                }
                meshInstance->setVisibleThisFrame(true);
                continue;
            }

            const BoundingBox& aabb = caster.aabb;
            const Vector3& halfExtents = aabb.halfExtents();
            const Vector3 offset = aabb.center() - lightPosition;
            const Vector3 distance = offset.abs();
            const float ex = halfExtents.getX();
            const float ey = halfExtents.getY();
            const float ez = halfExtents.getZ();

            // Cheap rejection against the bounding cube.
            if (distance.getX() > bounds + ex ||
                distance.getY() > bounds + ey ||
                distance.getZ() > bounds + ez) {
                continue;
            }

            const float x = offset.getX();
            const float y = offset.getY();
            const float z = offset.getZ();

            // A box is outside a plane when its signed distance is at most minus its extent along
            // the normal: axial + ea > near, axial - ea < far, slope * axial -+ lateral >
            // -(slope * ea + e). The side normals' common 1 / sqrt(1 + slope^2) cancels.
            const float slopeX = slope * x;
            const float slopeY = slope * y;
            const float slopeZ = slope * z;

            // Side-plane limits, shared by the two faces of each axis.
            const float limXY = -(slope * ex + ey);
            const float limXZ = -(slope * ex + ez);
            const float limYX = -(slope * ey + ex);
            const float limYZ = -(slope * ey + ez);
            const float limZX = -(slope * ez + ex);
            const float limZY = -(slope * ez + ey);

            bool visible = false;

            // +X
            if (x + ex > nearClip && x - ex < farClip &&
                slopeX - y > limXY && slopeX + y > limXY &&
                slopeX - z > limXZ && slopeX + z > limXZ) {
                faces[0]->visibleCasters.push_back(meshInstance);
                visible = true;
            }
            // -X
            if (-x + ex > nearClip && -x - ex < farClip &&
                -slopeX - y > limXY && -slopeX + y > limXY &&
                -slopeX - z > limXZ && -slopeX + z > limXZ) {
                faces[1]->visibleCasters.push_back(meshInstance);
                visible = true;
            }
            // +Y
            if (y + ey > nearClip && y - ey < farClip &&
                slopeY - x > limYX && slopeY + x > limYX &&
                slopeY - z > limYZ && slopeY + z > limYZ) {
                faces[2]->visibleCasters.push_back(meshInstance);
                visible = true;
            }
            // -Y
            if (-y + ey > nearClip && -y - ey < farClip &&
                -slopeY - x > limYX && -slopeY + x > limYX &&
                -slopeY - z > limYZ && -slopeY + z > limYZ) {
                faces[3]->visibleCasters.push_back(meshInstance);
                visible = true;
            }
            // +Z
            if (z + ez > nearClip && z - ez < farClip &&
                slopeZ - x > limZX && slopeZ + x > limZX &&
                slopeZ - y > limZY && slopeZ + y > limZY) {
                faces[4]->visibleCasters.push_back(meshInstance);
                visible = true;
            }
            // -Z
            if (-z + ez > nearClip && -z - ez < farClip &&
                -slopeZ - x > limZX && -slopeZ + x > limZX &&
                -slopeZ - y > limZY && -slopeZ + y > limZY) {
                faces[5]->visibleCasters.push_back(meshInstance);
                visible = true;
            }

            if (visible) {
                meshInstance->setVisibleThisFrame(true);
            }
        }
    }
}
