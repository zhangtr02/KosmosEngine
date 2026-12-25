#pragma once

#include "AssetLoader.h"
#include "Core/JobSystem.h"
#include "Core/Rendering/CameraSettings.h"
#include "Physics/PhysicsShapeCache.h"
#include "PlaySession.h"
#include "Renderer/Renderer.h"
#include <optional>
#include <string>

struct PhysicsPreparation
{
    enum State
    {
        Ready,
        Building,
        Failed
    };
    State state = Ready;
    std::string error;
    bool operator==(const PhysicsPreparation&) const = default;
};

// Destruction order keeps the renderer alive until all uploads and scene references are gone.
class Engine
{
  public:
    explicit Engine(GLFWwindow* window, JobSystem::Config jobConfig = {});
    Engine(GLFWwindow* window, size_t workerCount) : Engine(window, JobSystem::Config{workerCount})
    {
    }
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Editing and saving always target the original scene.
    Scene& scene() { return scene_; }
    Scene& activeScene() { return play_ ? play_->scene() : scene_; }
    PlaySession* playSession() { return play_ ? &*play_ : nullptr; }
    const PhysicsShapeCache& physicsShapes() const { return shapes_; }
    PhysicsPreparation preparePhysics();
    void startPlay(const CameraView& fallback);
    void stopPlay();
    JobSystem& jobs() { return jobs_; }
    AssetManager& assets() { return assets_; }
    AssetLoader& assetLoader() { return assetLoader_; }
    Renderer& renderer() { return renderer_; }

    const Project& project() const { return project_; }
    void setMainScene(const std::filesystem::path& path) { project_.setMainScene(path); }
    void replaceScene(Scene scene, Project project);
    void update(float deltaTime, const Input* input = nullptr,
                const PlaySession::BeforePhysics& beforePhysics = {});
    // Runtime entry point. A scene without a main camera submits no frame.
    bool renderMainCamera(VkRect2D viewport,
                          const std::function<void(VkCommandBuffer)>& overlay = {});
    void render(const CameraView& camera, VkRect2D viewport, Entity selected = {},
                const std::function<void(VkCommandBuffer)>& overlay = {},
                std::optional<VkOffset2D> pickPixel = {});

  private:
    JobSystem jobs_;
    SceneUpdateContext sceneUpdate_{jobs_};
    Renderer renderer_;
    PhysicsShapeCache shapes_;
    AssetManager assets_;
    Project project_;
    Scene scene_;
    std::optional<PlaySession> play_;
    AssetLoader assetLoader_;
};
