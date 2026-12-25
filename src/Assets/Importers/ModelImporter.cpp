#include "ModelImporter.h"
#include "Core/FileIO.h"

#include "Assets/Importers/Fbx/FbxImporter.h"
#include "Assets/Importers/Gltf/GltfImporter.h"

#include <stdexcept>

ImportedModel importModel(const std::filesystem::path& source, AssetDependencies& dependencies,
                          const ImportProgress& progress)
{
    const auto extension = fileExtension(source);
    if (extension == ".fbx")
        return importFbx(source, dependencies, progress);
    if (extension == ".gltf" || extension == ".glb")
        return importGltf(source, dependencies, progress);
    throw std::runtime_error("Choose a .gltf, .glb, or .fbx model.");
}
