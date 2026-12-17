#include "ModelImporter.h"
#include "AssetPath.h"

#include "FbxImporter.h"
#include "GltfImporter.h"

#include <stdexcept>

Model importModel(const std::filesystem::path& source, const ImportProgress& progress)
{
    const auto extension = fileExtension(source);
    if (extension == ".fbx")
        return importFbx(source, progress);
    if (extension == ".gltf" || extension == ".glb")
        return importGltf(source, progress);
    throw std::runtime_error("Choose a .gltf, .glb, or .fbx model.");
}
