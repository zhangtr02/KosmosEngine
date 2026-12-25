#pragma once

#include "EditorCameraState.h"
#include "Scene.h"
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

struct SceneDocument
{
    Scene scene;
    EditorCameraState editorCamera;
};

namespace SceneSerializer
{
using ModelPath = std::function<std::string(const ModelHandle&)>;
using ModelLoader = std::function<ModelHandle(std::string_view)>;

// Rewrite model references while preserving omitted settings and entity IDs.
using RemapModel = std::function<std::string(std::string_view, bool needsMesh)>;
void writeRemappedScene(const std::filesystem::path& source,
                        const std::filesystem::path& destination, const RemapModel& remap);
void save(const Scene& scene, const EditorCameraState& editorCamera,
          const std::filesystem::path& path, const ModelPath& source);
SceneDocument load(const std::filesystem::path& path, const ModelLoader& loadModel,
                   const SceneRenderSettings& defaults);
} // namespace SceneSerializer
