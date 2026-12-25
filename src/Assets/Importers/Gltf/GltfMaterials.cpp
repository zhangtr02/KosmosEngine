#include "CgltfAdapter.h"
#include "GltfImporter.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <stdexcept>

namespace
{
TextureSampler readSampler(const cgltf_sampler* source)
{
    TextureSampler sampler;
    if (!source)
        return sampler;
    const auto wrap = [](cgltf_wrap_mode mode)
    {
        switch (mode)
        {
        case cgltf_wrap_mode_mirrored_repeat:
            return TextureWrap::MirroredRepeat;
        case cgltf_wrap_mode_clamp_to_edge:
            return TextureWrap::ClampToEdge;
        default:
            return TextureWrap::Repeat;
        }
    };
    sampler.wrapU = wrap(source->wrap_s);
    sampler.wrapV = wrap(source->wrap_t);
    sampler.nearestMag = source->mag_filter == cgltf_filter_type_nearest;
    switch (source->min_filter)
    {
    case cgltf_filter_type_linear:
        sampler.mip = MipFilter::None;
        break;
    case cgltf_filter_type_linear_mipmap_nearest:
        sampler.mip = MipFilter::Nearest;
        break;
    default:
        break;
    }
    sampler.nearestMin = source->min_filter == cgltf_filter_type_nearest_mipmap_linear;
    return sampler;
}

bool readAdvancedMaterial(const cgltf_data& data, const cgltf_material& source, Material& material,
                          std::array<cgltf_texture_view, MaterialTextureCount>& views)
{
    auto& advanced = material.advanced;
    if (source.has_pbr_specular_glossiness)
    {
        const auto& pbr = source.pbr_specular_glossiness;
        material.baseColorFactor = glm::make_vec4(pbr.diffuse_factor);
        advanced.specular = glm::vec4(glm::make_vec3(pbr.specular_factor), 1.0f);
        advanced.workflow.y = pbr.glossiness_factor;
        advanced.workflow.z = 1.0f;
        views[BaseColorSlot] = pbr.diffuse_texture;
        views[MetallicRoughnessSlot] = pbr.specular_glossiness_texture;
        return true;
    }
    if (source.has_ior)
        advanced.workflow.x = source.ior.ior;
    if (source.has_specular)
    {
        const auto& specular = source.specular;
        advanced.specular =
            glm::vec4(glm::make_vec3(specular.specular_color_factor), specular.specular_factor);
        views[SpecularSlot] = specular.specular_texture;
        views[SpecularColorSlot] = specular.specular_color_texture;
    }
    if (source.has_clearcoat)
    {
        const auto& coat = source.clearcoat;
        advanced.clearcoat = {
            coat.clearcoat_factor, coat.clearcoat_roughness_factor,
            coat.clearcoat_normal_texture.texture ? coat.clearcoat_normal_texture.scale : 0.0f,
            0.0f};
        views[ClearcoatSlot] = coat.clearcoat_texture;
        views[ClearcoatRoughnessSlot] = coat.clearcoat_roughness_texture;
        views[ClearcoatNormalSlot] = coat.clearcoat_normal_texture;
    }
    if (source.has_sheen)
    {
        const auto& sheen = source.sheen;
        advanced.sheen =
            glm::vec4(glm::make_vec3(sheen.sheen_color_factor), sheen.sheen_roughness_factor);
        views[SheenColorSlot] = sheen.sheen_color_texture;
        views[SheenRoughnessSlot] = sheen.sheen_roughness_texture;
    }
    if (source.has_anisotropy)
    {
        const auto& anisotropy = source.anisotropy;
        advanced.anisotropy = {anisotropy.anisotropy_strength,
                               std::cos(anisotropy.anisotropy_rotation),
                               std::sin(anisotropy.anisotropy_rotation),
                               anisotropy.anisotropy_texture.texture ? 1.0f : 0.0f};
        views[AnisotropySlot] = anisotropy.anisotropy_texture;
    }
    if (source.has_iridescence)
    {
        const auto& film = source.iridescence;
        advanced.iridescence = {film.iridescence_factor, film.iridescence_ior,
                                film.iridescence_thickness_min, film.iridescence_thickness_max};
        views[IridescenceSlot] = film.iridescence_texture;
        views[IridescenceThicknessSlot] = film.iridescence_thickness_texture;
    }
    if (source.has_transmission)
    {
        advanced.transmission.x = source.transmission.transmission_factor;
        views[TransmissionSlot] = source.transmission.transmission_texture;
    }
    if (source.has_volume)
    {
        const auto& volume = source.volume;
        advanced.transmission.y = volume.thickness_factor;
        const float distance = volume.attenuation_distance == std::numeric_limits<float>::max()
                                   ? 0.0f
                                   : volume.attenuation_distance;
        advanced.attenuation = glm::vec4(glm::make_vec3(volume.attenuation_color), distance);
        views[ThicknessSlot] = volume.thickness_texture;
    }
    if (source.has_dispersion)
        advanced.transmission.z = source.dispersion.dispersion;
    if (source.has_diffuse_transmission)
    {
        const auto& diffuse = source.diffuse_transmission;
        advanced.diffuseTransmission =
            glm::vec4(glm::make_vec3(diffuse.diffuse_transmission_color_factor),
                      diffuse.diffuse_transmission_factor);
        views[DiffuseTransmissionSlot] = diffuse.diffuse_transmission_texture;
        views[DiffuseTransmissionColorSlot] = diffuse.diffuse_transmission_color_texture;
    }
    const std::span extensions(source.extensions, source.extensions_count);
    const auto* volumeScatter = gltf::findExtension(extensions, "KHR_materials_volume_scatter");
    const auto* retro = gltf::findExtension(extensions, "KHR_materials_retroreflection");
    if (volumeScatter)
    {
        const auto color = gltfJsonProperty(volumeScatter->data, "multiscatterColorFactor");
        advanced.scattering = glm::vec4(color ? gltf::jsonVector<3>(*color) : glm::vec3(1), 0);
    }
    if (retro)
    {
        if (const auto factor = gltfJsonProperty(retro->data, "retroreflectionFactor"))
            advanced.workflow.w = gltf::jsonNumber(*factor);
        if (const auto map = gltfJsonProperty(retro->data, "retroreflectionTexture"))
            if (map->isString || !gltfTextureView(map->text, data, views[RetroreflectionSlot]))
                throw std::runtime_error("Invalid glTF retroreflection texture");
    }
    return source.has_ior || source.has_specular || source.has_clearcoat || source.has_sheen ||
           source.has_anisotropy || source.has_iridescence || source.has_transmission ||
           source.has_volume || source.has_dispersion || source.has_diffuse_transmission ||
           volumeScatter || retro;
}
} // namespace

uint32_t GltfImporter::getTexture(const cgltf_texture_view& view, bool srgb, bool flatNormal)
{
    TextureSource source{.srgb = srgb, .flatNormal = flatNormal};
    if (view.texture)
    {
        const auto& texture = *view.texture;
        const auto* image = texture.image;
        if (texture.basisu_image)
        {
            image = texture.basisu_image;
            source.encoding = TextureEncoding::BasisKtx2;
        }
        else if (texture.webp_image)
        {
            image = texture.webp_image;
            source.encoding = TextureEncoding::WebP;
        }
        source = imageSource(image, source);
    }
    return model.addTexture(std::move(source));
}

uint32_t GltfImporter::getMaterial(const cgltf_material* source)
{
    const size_t index = source ? cgltf_material_index(data.get(), source) : data->materials_count;
    auto& cached = materialIndices[index];
    if (cached != UINT32_MAX)
        return cached;
    Material material;
    require(!source || source->alpha_mode == cgltf_alpha_mode_opaque ||
                source->alpha_mode == cgltf_alpha_mode_mask ||
                source->alpha_mode == cgltf_alpha_mode_blend,
            "invalid alpha mode");
    if (source)
    {
        material.alphaMode = source->alpha_mode == cgltf_alpha_mode_mask    ? AlphaMode::Mask
                             : source->alpha_mode == cgltf_alpha_mode_blend ? AlphaMode::Blend
                                                                            : AlphaMode::Opaque;
        material.alphaCutoff = source->alpha_cutoff;
        material.doubleSided = source->double_sided;
        material.unlit = source->unlit;
    }
    require(material.alphaMode != AlphaMode::Mask ||
                (std::isfinite(material.alphaCutoff) && material.alphaCutoff >= 0.0f),
            "invalid alpha cutoff");
    std::array<cgltf_texture_view, MaterialTextureCount> views{};
    if (source && source->has_pbr_metallic_roughness)
    {
        material.baseColorFactor = glm::make_vec4(source->pbr_metallic_roughness.base_color_factor);
        views[BaseColorSlot] = source->pbr_metallic_roughness.base_color_texture;
    }
    if (source && !material.unlit)
    {
        if (source->has_pbr_metallic_roughness)
        {
            views[MetallicRoughnessSlot] =
                source->pbr_metallic_roughness.metallic_roughness_texture;
            material.metallicFactor = source->pbr_metallic_roughness.metallic_factor;
            material.roughnessFactor = source->pbr_metallic_roughness.roughness_factor;
        }
        views[NormalSlot] = source->normal_texture;
        views[OcclusionSlot] = source->occlusion_texture;
        views[EmissiveSlot] = source->emissive_texture;
        material.emissiveFactor = glm::make_vec3(source->emissive_factor);
        if (source->has_emissive_strength)
            material.emissiveStrength = source->emissive_strength.emissive_strength;
    }
    const bool advanced =
        source && !material.unlit && readAdvancedMaterial(*data, *source, material, views);
    const auto& optical = material.advanced.transmission;
    require(std::isfinite(optical.x) && optical.x >= 0.0f && optical.x <= 1.0f &&
                std::isfinite(optical.y) && optical.y >= 0.0f && std::isfinite(optical.z) &&
                optical.z >= 0.0f,
            "invalid transmission, thickness or dispersion factor");
    const auto& attenuation = material.advanced.attenuation;
    const bool hasVolume = source && source->has_volume && advanced && !material.unlit;
    require(std::isfinite(attenuation.w) &&
                (!hasVolume || source->volume.attenuation_distance > 0.0f),
            "invalid attenuation distance");
    for (int i = 0; i < 3; ++i)
        require(std::isfinite(attenuation[i]) && attenuation[i] >= 0.0f && attenuation[i] <= 1.0f,
                "invalid attenuation color");
    uint32_t uvSlots = source ? animatedUvSlots[cgltf_material_index(data.get(), source)] : 0;
    for (size_t slot = 0; slot < views.size(); ++slot)
    {
        const auto& view = views[slot];
        const bool srgb = slot == BaseColorSlot || slot == EmissiveSlot ||
                          slot == SpecularColorSlot || slot == SheenColorSlot ||
                          slot == DiffuseTransmissionColorSlot ||
                          (slot == MetallicRoughnessSlot && material.advanced.workflow.z != 0);
        material.textures[slot] = {
            getTexture(view, srgb, slot == NormalSlot || slot == ClearcoatNormalSlot),
            readSampler(view.texture ? view.texture->sampler : nullptr)};
        const auto flag = 1u << slot;
        if (!view.texture || !view.has_transform)
            uvSlots &= ~flag;
        if (uvSlots & flag)
        {
            auto& transform = material.uv[slot];
            transform = {glm::make_vec2(view.transform.offset),
                         glm::make_vec2(view.transform.scale), view.transform.rotation};
            require(std::isfinite(transform.offset.x) && std::isfinite(transform.offset.y) &&
                        std::isfinite(transform.scale.x) && std::isfinite(transform.scale.y) &&
                        std::isfinite(transform.rotation),
                    "invalid texture transform");
        }
    }
    require(std::isfinite(material.emissiveStrength) && material.emissiveStrength >= 0.0f,
            "invalid emissive strength");
    for (int component = 0; component < 3; ++component)
        require(std::isfinite(material.emissiveFactor[component]) &&
                    material.emissiveFactor[component] >= 0.0f &&
                    material.emissiveFactor[component] <= 1.0f,
                "invalid emissive factor");
    if (views[NormalSlot].texture)
        material.normalScale = views[NormalSlot].scale;
    if (views[OcclusionSlot].texture)
        material.occlusionStrength = views[OcclusionSlot].scale;
    require(std::isfinite(material.normalScale), "invalid normal scale");
    require(std::isfinite(material.occlusionStrength) && material.occlusionStrength >= 0.0f &&
                material.occlusionStrength <= 1.0f,
            "invalid occlusion strength");
    require(std::isfinite(material.metallicFactor) && material.metallicFactor >= 0.0f &&
                material.metallicFactor <= 1.0f && std::isfinite(material.roughnessFactor) &&
                material.roughnessFactor >= 0.0f && material.roughnessFactor <= 1.0f,
            "invalid metallic or roughness factor");
    for (int component = 0; component < 4; ++component)
        require(std::isfinite(material.baseColorFactor[component]) &&
                    material.baseColorFactor[component] >= 0.0f &&
                    material.baseColorFactor[component] <= 1.0f,
                "invalid base-color factor");
    cached = static_cast<uint32_t>(model.materials.size());
    materialInfo.push_back({views, uvSlots});
    material.animatedUv = uvSlots != 0;
    if (advanced || material.animatedUv)
        material.gpuIndex = ++model.scene.gpuMaterialCount;
    model.materials.push_back(material);
    model.scene.restMaterials.push_back(material);
    return cached;
}
