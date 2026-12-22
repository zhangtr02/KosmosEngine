#pragma once

#include "Scene.h"
#include <filesystem>
#include <functional>

namespace SceneSerializer
{
using ModelPath = std::function<std::filesystem::path(const ModelHandle&)>;
using ModelLoader = std::function<ModelHandle(const std::filesystem::path&)>;

void save(const Scene& scene, const std::filesystem::path& path, const ModelPath& source);
Scene load(const std::filesystem::path& path, const ModelLoader& loadModel);
} // namespace SceneSerializer
