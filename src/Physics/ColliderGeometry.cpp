#include "ColliderGeometry.h"

#include <algorithm>
#include <cmath>

std::optional<ColliderGeometry> worldCollider(const ColliderComponent& collider,
                                              const glm::mat4& world)
{
    glm::mat3 axes(world);
    glm::vec3 scale;
    for (int i = 0; i < 3; ++i)
    {
        scale[i] = glm::length(axes[i]);
        if (!(scale[i] > 0) || !std::isfinite(scale[i]))
            return {};
        axes[i] /= scale[i];
    }
    // A rigid shape cannot represent shear.
    if (std::abs(glm::dot(axes[0], axes[1])) > 1e-4f ||
        std::abs(glm::dot(axes[1], axes[2])) > 1e-4f ||
        std::abs(glm::dot(axes[2], axes[0])) > 1e-4f)
        return {};
    const auto translation = glm::vec3(world[3]);
    if (glm::any(glm::isnan(translation)) || glm::any(glm::isinf(translation)))
        return {};
    const bool mirrored = glm::determinant(axes) < 0;
    if (mirrored)
        axes[0] = -axes[0];

    if (collider.shape == ColliderComponent::Shape::Mesh)
    {
        // Mesh vertices already include their offset from the model pivot.
        if (mirrored)
            scale.x = -scale.x;
        return ColliderGeometry{
            {translation, glm::normalize(glm::quat_cast(axes))}, collider.shape, {}, 0, 0, scale};
    }

    const auto position = glm::vec3(world * glm::vec4(collider.center, 1));
    // Preserve circular cross sections even under non-uniform scaling.
    const bool sphere = collider.shape == ColliderComponent::Shape::Sphere;
    const float radialScale =
        sphere ? std::max({scale.x, scale.y, scale.z}) : std::max(scale.x, scale.z);
    const float radius = collider.radius * radialScale;
    const float halfCylinder = collider.shape == ColliderComponent::Shape::Capsule
                                   ? std::max(0.0f, collider.height * scale.y * 0.5f - radius)
                                   : 0.0f;
    const auto size = collider.size * scale;
    const auto dimensions = collider.shape == ColliderComponent::Shape::Box
                                ? size
                                : glm::vec3(radius, radius + halfCylinder, radius);
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(position[i]) || !std::isfinite(dimensions[i]) || dimensions[i] <= 0)
            return {};
    return ColliderGeometry{{position, glm::normalize(glm::quat_cast(axes))},
                            collider.shape,
                            size,
                            radius,
                            halfCylinder};
}
