#include "shape.hpp"

#include <physbuzz/graphics/transfer.hpp>
#include <physbuzz/physics/collision.hpp>
#include <physbuzz/physics/components/gravity.hpp>
#include <physbuzz/physics/dynamics.hpp>
#include <physbuzz/render/defines.hpp>
#include <physbuzz/render/shadow.hpp>

template <>
Physbuzz::ObjectID ObjectBuilder::create(Physbuzz::Scene &scene, Physbuzz::ObjectID object, Shape &info) {
    // setup rendering
    Physbuzz::RenderComponent render = {
        .model = {{
            .mesh = info.resources.mesh,
            .skeleton = info.resources.skeleton,
            .materials = {info.resources.material},
            .submeshMaterialIndices = {0},
        }},
    };

    Physbuzz::TransformComponent transform = {
        .transform = info.transform,
    };

    scene.setComponent(object, info.identifier, info.resources, render, transform);

    if (!info.resources.shadowMesh) {
        const Physbuzz::Model::Info &modelInfo = render.model.getInfo();

        Physbuzz::ShadowComponent shadow = {
            .model = {{
                .mesh = *info.resources.shadowMesh,
                .skeleton = info.resources.skeleton,
                .materials = modelInfo.materials,
                .submeshMaterialIndices = modelInfo.submeshMaterialIndices,
            }},
        };

        scene.setComponent(object, shadow);
    }

    if (info.hasPhysics) {
        info.body.applyTransform(info.transform);

        scene.setComponent(object, info.body);
    }

    if (info.hasGravity) {
        Physbuzz::GravityComponent gravity;
        scene.setComponent(object, gravity);
    }

    return object;
}
