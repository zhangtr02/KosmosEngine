#pragma once

#include "Scene.h"
#include "SceneRenderSettings.h"
#include <filesystem>
#include <functional>
#include <optional>

struct SceneState
{
    Scene scene;
    std::optional<CameraPose> cameraPose;
};

namespace SceneSerializer
{
using ModelPath = std::function<std::filesystem::path(const ModelHandle&)>;
using ModelLoader = std::function<ModelHandle(const std::filesystem::path&)>;

void save(const Scene& scene, const CameraPose& cameraPose, const std::filesystem::path& path,
          const ModelPath& source);
SceneState load(const std::filesystem::path& path, const ModelLoader& loadModel,
                const SceneRenderSettings& defaults);
} // namespace SceneSerializer
