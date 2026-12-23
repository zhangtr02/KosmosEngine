#include "CameraSystem.h"
#include "Scene/Scene.h"

#include <glm/gtc/matrix_transform.hpp>
#include <stdexcept>

namespace
{
// Rebuild the rigid camera frame from -Z and +Y, retaining roll under scale or shear.
glm::dmat3 cameraBasis(const glm::dmat3& matrix)
{
    const auto right = glm::cross(matrix[1], matrix[2]);
    if (!(glm::dot(right, right) > 0.0))
        throw std::invalid_argument("Singular camera transform");
    const auto z = glm::normalize(matrix[2]);
    const auto x = glm::normalize(right);
    return {x, glm::cross(z, x), z};
}
} // namespace

void CameraSystem::attach(Scene& scene, Entity root, const CameraView& view)
{
    // Both editor cameras and temporary play cameras are created at the scene root.
    Transform pose;
    if (!pose.setMatrix(glm::inverse(glm::dmat4(view.view))))
        throw std::runtime_error("Cannot copy camera pose");
    Transform local;
    local.position = view.position;
    local.rotation = pose.rotation;
    scene.add<CameraComponent>(root, view.settings);
    scene.transforms().setLocal(root, local);
}

CameraView CameraSystem::getView(const Scene& scene, Entity camera)
{
    return getView(scene, camera, scene.transforms().world(camera));
}

CameraView CameraSystem::getView(const Scene& scene, Entity camera, const glm::mat4& world)
{
    const auto* component = scene.tryGet<CameraComponent>(camera);
    if (!component)
        throw std::invalid_argument("Expected a camera entity");

    const auto rotation = glm::transpose(cameraBasis(glm::dmat3(world)));
    const glm::vec3 position(world[3]);
    const auto view = glm::translate(glm::dmat4(rotation), -glm::dvec3(position));
    return {glm::mat4(view), position, component->settings, camera.id};
}

bool CameraSystem::move(Scene& scene, Entity camera, glm::vec3 displacement,
                        std::optional<glm::mat3> orientation)
{
    if (!scene.tryGet<CameraComponent>(camera))
        return false;

    auto& transforms = scene.transforms();
    const glm::dmat3 parent(transforms.world(transforms.parent(camera)));
    if (glm::determinant(parent) == 0)
        return false;
    const auto toLocal = glm::inverse(parent);
    auto local = transforms.local(camera);
    local.position += glm::vec3(toLocal * glm::dvec3(displacement));
    if (orientation)
    {
        // Convert the desired axes to parent space. Reparenting may have left
        // shear on the camera itself, so factor out its contribution to the axes.
        const auto target = cameraBasis(toLocal * glm::dmat3(*orientation));
        Transform stretch;
        stretch.scale = local.scale;
        stretch.skew = local.skew;
        const auto rotation = target * glm::transpose(cameraBasis(glm::dmat3(stretch.matrix())));
        Transform pose;
        if (!pose.setMatrix(glm::dmat4(rotation)))
            return false;
        local.rotation = pose.rotation;
    }
    return transforms.setLocal(camera, local);
}
