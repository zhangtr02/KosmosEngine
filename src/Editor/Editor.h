#pragma once

#include "EditorCamera.h"
#include "Renderer.h"
#include "TransformGizmo.h"

#include <atomic>
#include <future>
#include <optional>
#include <string>
#include <vector>

struct GLFWwindow;

class Editor
{
  public:
    Editor(GLFWwindow* window, Renderer& renderer);
    ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;
    void frame(float deltaTime);

  private:
    struct Asset
    {
        std::string name;
        ModelHandle model;
        std::optional<XmpMetadata> xmp;
    };

    struct Object
    {
        size_t asset;
        glm::vec3 position{0.0f};
        glm::vec3 rotation{0.0f};
        glm::vec3 scale{1.0f};
        size_t clip = 0;
        float animationTime = 0.0f;
        bool playing = false;
        ModelPose pose;
        uint32_t materialVariant = defaultMaterialVariant;
        glm::mat4 transform() const;
    };

    std::optional<VkOffset2D> updatePicking(bool gizmoInput, VkRect2D viewport);
    void updateAnimations(float deltaTime);
    void renderScene(VkRect2D viewport, std::optional<VkOffset2D> pickPixel);
    void syncOverlay();
    void destroyOverlay();
    float updateStyle();
    void importAsset();
    void pollImport();
    void showImportResult(const char* result);
    void drawImportNotification(float right, float bottom, float scale);
    bool addObject(size_t asset);
    const Aabb& boundsOf(const Object& object) const;
    float navigationDistance() const;
    void frameObject(size_t object, float aspect);
    void drawScene(float aspect);
    void drawPerformance();
    void drawAssets(float aspect);
    void drawDetails();
    void drawAnimation(Object& object, const ModelScene& scene);
    void drawRenderingSettings();

    GLFWwindow* window_;
    Renderer& renderer_;
    EditorCamera camera_;
    TransformGizmo gizmo_;
    OverlayTarget overlay_{};
    std::atomic<ImportStage> importStage_{ImportStage::Reading};
    std::atomic<bool> stopImport_{false};
    std::future<Asset> importJob_;
    std::string importName_;
    const char* importResult_ = nullptr;
    double importNoticeUntil_ = 0.0;
    std::vector<Asset> assets_;
    std::vector<Object> objects_;
    std::optional<size_t> selectedAsset_;
    std::optional<size_t> selectedObject_;
    size_t metadataAsset_ = 0;
    std::optional<glm::vec2> pickPress_;
    std::optional<int> pendingTemperature_;
    FrameProfile profile_;
    double nextProfileUpdate_ = 0.0;
    float appliedScale_ = 0.0f;
    char filter_[64]{};
    std::string error_;
};
