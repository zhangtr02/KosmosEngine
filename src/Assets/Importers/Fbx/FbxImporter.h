#pragma once

#include "Assets/ImportProgress.h"
#include "Assets/Model/ImportedModel.h"

#include <ufbx.h>
#include <unordered_map>

class AssetDependencies;

ImportedModel importFbx(const std::filesystem::path& source, AssetDependencies& dependencies,
                        const ImportProgress& progress = {});

namespace fbx
{
inline std::string_view text(ufbx_string value) { return {value.data, value.length}; }

inline glm::vec3 vec3(ufbx_vec3 value) { return {float(value.x), float(value.y), float(value.z)}; }

glm::mat4 matrix(const ufbx_matrix& source);

struct FbxMaterial
{
    uint32_t index{};
    std::array<const ufbx_texture*, BaseTextureCount> textures{};
    const ufbx_texture* baseColor{};
    const ufbx_texture* roughness{};
    const ufbx_texture* metalness{};
    const ufbx_texture* opacity{};
    bool glossiness{};
};

// Collect texture bindings first, then pack material channels once per material.
class MaterialTable
{
  public:
    explicit MaterialTable(AssetDependencies& dependencies) : dependencies_(dependencies) {}
    const FbxMaterial& get(ImportedModel& model, const ufbx_material* source);
    void finish(ImportedModel& model, const ImportProgress& progress);

  private:
    const ufbx_texture* resolve(const ufbx_material_map& map);
    AssetDependencies& dependencies_;
    std::unordered_map<const ufbx_texture*, TextureSource> images_;
    std::unordered_map<const ufbx_material*, size_t> indices_;
    std::vector<FbxMaterial> materials_;
};

void appendMesh(ImportedModel& model, const ufbx_node& node, MaterialTable& materials,
                const ImportProgress& progress);
void appendAnimations(ModelScene& scene, const ufbx_scene& source, const ImportProgress& progress);
} // namespace fbx
