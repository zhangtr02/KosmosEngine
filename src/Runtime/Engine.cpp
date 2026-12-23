#include "Engine.h"
#include "RenderSceneBuilder.h"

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

void Engine::render(const glm::mat4& view, const glm::vec3& position, float nearPlane,
                    VkRect2D viewport, Entity selected,
                    const std::function<void(VkCommandBuffer)>& overlay,
                    std::optional<VkOffset2D> pickPixel)
{
    const auto input = buildRenderScene(scene_, selected);
    renderer_.draw(input, scene_.rendering, view, position, nearPlane, viewport, overlay,
                   pickPixel);
}
