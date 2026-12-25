#pragma once

#include "Assets/ImportProgress.h"
#include "Assets/Importers/AssetDependencies.h"
#include "Assets/Model/ImportedModel.h"
#include <cgltf.h>
#include <unordered_map>
#include <utility>

ImportedModel importGltf(const std::filesystem::path& source, AssetDependencies& dependencies,
                         const ImportProgress& progress = {});

// One instance per import. Embedded image spans share ownership of the parsed file.
class GltfImporter
{
  public:
    GltfImporter(std::shared_ptr<cgltf_data> parsed, const std::filesystem::path& file,
                 AssetDependencies& inputs, const ImportProgress& report)
        : data(std::move(parsed)), path(file), dependencies(inputs), progress(report)
    {
    }

    ImportedModel load();

  private:
    void require(bool condition, const char* message) const;
    std::filesystem::path
    resolveUri(std::string_view uri,
               AssetDependencies::Kind kind = AssetDependencies::Kind::Reference) const;
    void loadBuffers();
    void readAnimationBindings();
    void readMetadata();
    void readEnvironment(const cgltf_scene& scene);
    void readNodes(const cgltf_scene& scene);
    void readMeshes();
    void readAnimations();
    TextureSource imageSource(const cgltf_image* image, TextureSource source);
    uint32_t getTexture(const cgltf_texture_view& view, bool srgb, bool flatNormal = false);
    uint32_t getMaterial(const cgltf_material* source);
    uint32_t getSkin(const cgltf_skin* skin, bool hasMorphs);

    struct MeshContext
    {
        uint32_t nodeIndex, skin, firstInstance, instanceCount;
        Aabb bounds;
    };
    void appendPrimitive(MeshContext& mesh, const cgltf_primitive& primitive,
                         const cgltf_material* source);

    const std::shared_ptr<cgltf_data> data;
    const std::filesystem::path path;
    AssetDependencies& dependencies;
    const ImportProgress& progress;
    ImportedModel model;
    bool dracoRequired = false;
    bool pointerRequired = false;
    std::unordered_map<const cgltf_animation_channel*, AnimationBinding> pointerTargets;
    std::vector<uint32_t> animatedUvSlots;
    std::vector<EncodedImage> embeddedImages;
    std::vector<uint32_t> sceneIndices;
    std::vector<const cgltf_node*> sceneSources;
    std::vector<uint32_t> skinOffsets;
    // One extra slot for primitives without an authored material.
    std::vector<uint32_t> materialIndices;
    struct MaterialInfo
    {
        std::array<cgltf_texture_view, MaterialTextureCount> views;
        uint32_t animatedSlots;
    };
    std::vector<MaterialInfo> materialInfo;
};
