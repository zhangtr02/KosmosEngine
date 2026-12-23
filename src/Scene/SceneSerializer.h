#pragma once

#include "EditorCameraState.h"
#include "Scene.h"
#include <filesystem>
#include <functional>

struct SceneDocument
{
    Scene scene;
    EditorCameraState editorCamera;
};

namespace SceneSerializer
{
using ModelPath = std::function<std::filesystem::path(const ModelHandle&)>;
using ModelLoader = std::function<ModelHandle(const std::filesystem::path&)>;

void save(const Scene& scene, const EditorCameraState& editorCamera,
          const std::filesystem::path& path, const ModelPath& source);
SceneDocument load(const std::filesystem::path& path, const ModelLoader& loadModel,
                   const SceneRenderSettings& defaults);
} // namespace SceneSerializer
