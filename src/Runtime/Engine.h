#pragma once

#include "AssetLoader.h"
#include "Renderer/Renderer.h"

// Destruction order keeps the renderer alive until all uploads and scene references are gone.
class Engine
{
  public:
    explicit Engine(GLFWwindow* window);
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    Scene& scene() { return scene_; }
    AssetManager& assets() { return assets_; }
    AssetLoader& assetLoader() { return assetLoader_; }
    Renderer& renderer() { return renderer_; }

    void replaceScene(Scene scene);
    void update(float deltaTime);
    void render(const glm::mat4& view, const glm::vec3& position, float nearPlane,
                VkRect2D viewport, Entity selected = {},
                const std::function<void(VkCommandBuffer)>& overlay = {},
                std::optional<VkOffset2D> pickPixel = {});

  private:
    Renderer renderer_;
    AssetManager assets_;
    Scene scene_;
    AssetLoader assetLoader_;
};
