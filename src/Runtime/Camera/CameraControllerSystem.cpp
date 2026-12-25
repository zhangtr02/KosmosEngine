#include "CameraControllerSystem.h"
#include "Scene/Scene.h"
#include "Scene/Systems/CameraSystem.h"

void CameraControllerSystem::update(Scene& scene, const Input& input, float deltaTime)
{
    const auto camera = scene.mainCamera();
    const auto* controller = scene.tryGet<CameraControllerComponent>(camera);
    if (camera != active_ || !controller)
        flight_.stop();
    active_ = camera;
    if (!controller)
        return;

    const auto view = CameraSystem::getView(scene, camera);
    const auto controls = FlightInput::from(input);
    const float speed =
        controller->moveSpeed * (controls.boost ? controller->boostMultiplier : 1.0f);
    const auto motion =
        flight_.update(controls, view, deltaTime, speed, controller->lookSensitivity);
    motion.apply(scene, camera, view);
}
