#include "RenderView.h"
#include "RenderScene.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <stdexcept>

RenderView buildRenderView(std::span<const ModelInstance> instances, const CameraView& camera,
                           glm::uvec2 viewport)
{
    Aabb sceneBounds;
    if (instances.empty())
        sceneBounds.expand(glm::vec3(0));
    for (const auto& instance : instances)
    {
        const auto& bounds = instance.pose ? instance.pose->bounds : instance.model.bounds;
        sceneBounds.expand(bounds.transformed(instance.transform));
    }

    const auto& settings = camera.settings;
    const float nearPlane = settings.nearPlane;
    float farPlane = settings.farPlane;
    if (farPlane == 0.0f)
    {
        const float radius = std::max(sceneBounds.radius(), 0.001f);
        farPlane = std::max(nearPlane * 2.0f, glm::distance(camera.position, sceneBounds.center()) +
                                                  2.0f * radius + 10.0f);
    }
    if (!(nearPlane > 0 && farPlane > nearPlane && std::isfinite(farPlane) &&
          settings.verticalFovDegrees > 0 && settings.verticalFovDegrees < 180) ||
        !viewport.x || !viewport.y)
        throw std::invalid_argument("Invalid camera projection");

    // Reversed Z maps near to 1 and far to 0. Vulkan's viewport points down.
    auto projection = glm::perspective(glm::radians(settings.verticalFovDegrees),
                                       float(viewport.x) / float(viewport.y), farPlane, nearPlane);
    projection[1][1] *= -1.0f;
    return {camera.view, projection, nearPlane, farPlane, sceneBounds};
}
