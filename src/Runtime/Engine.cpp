#include "Engine.h"
#include "RenderSceneBuilder.h"
#include "Scene/Systems/CameraSystem.h"

Engine::Engine(GLFWwindow* window)
    : renderer_(window), assets_(
                             [this](ModelId id)
                             {
                                 renderer_.releaseModel(id);
                             }),
      scene_(renderer_.sceneDefaults()), assetLoader_(assets_, renderer_)
{
}

void Engine::replaceScene(Scene scene)
{
    scene_ = std::move(scene);
    renderer_.resetSceneHistory();
}

void Engine::update(float deltaTime) { scene_.update(deltaTime); }

bool Engine::renderMainCamera(VkRect2D viewport)
{
    const auto main = scene_.mainCamera();
    if (!main)
        return false;
    render(CameraSystem::getView(scene_, main), viewport);
    return true;
}

void Engine::render(const CameraView& camera, VkRect2D viewport, Entity selected,
                    const std::function<void(VkCommandBuffer)>& overlay,
                    std::optional<VkOffset2D> pickPixel)
{
    const auto input = buildRenderScene(scene_, selected);
    renderer_.draw(input, scene_.rendering, camera, viewport, overlay, pickPixel);
}
