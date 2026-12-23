#pragma once

#include "Core/CameraSettings.h"
#include "Scene/Entity.h"
#include <glm/mat3x3.hpp>
#include <optional>

class Scene;

namespace CameraSystem
{
CameraView getView(const Scene& scene, Entity camera);
// Apply a world-space displacement and optionally set the camera's world orientation.
bool move(Scene& scene, Entity camera, glm::vec3 displacement,
          std::optional<glm::mat3> orientation = {});
} // namespace CameraSystem
