#include "Assets/Importers/AssetDependencies.h"
#include "Assets/Textures/TextureDecoder.h"
#include "FbxImporter.h"
#include <cmath>
#include <cstring>
#include <iostream>
#include <span>
#include <stdexcept>

namespace fbx
{
namespace
{
namespace fs = std::filesystem;

fs::path texturePath(const ufbx_texture& texture)
{
    const auto name =
        texture.relative_filename.length ? texture.relative_filename : texture.absolute_filename;
    std::string path(name.data, name.length);
    std::ranges::replace(path, '\\', '/');
    return utf8Path(path).lexically_normal();
}

float factor(const ufbx_material_map& map, float fallback)
{
    return map.has_value ? std::clamp(float(map.value_real), 0.0f, 1.0f) : fallback;
}

glm::vec3 color(const ufbx_material_map& map, float fallback)
{
    return map.has_value ? vec3(map.value_vec3) : glm::vec3(fallback);
}

// Bake separate scalar images into the same texture layouts used by the glTF shaders.
// Sample the red channel at texel centers if the input resolutions differ.
TextureSource packChannels(const TextureSource& first, const TextureSource& second, bool baseColor,
                           bool glossiness = false)
{
    const auto read = [](const TextureSource& source)
    {
        if (!source.hasImage())
            return TextureData{};
        auto image = decodeTexture(source, 16384);
        if (image.format != TextureFormat::Rgba8)
            throw std::runtime_error("Cannot repack block-compressed FBX scalar maps");
        return image;
    };
    const auto a = read(first), b = read(second);
    const auto& reference = a.data ? a : b;
    const auto width = reference.width, height = reference.height;
    const size_t size = size_t(width) * height * 4;
    auto pixels = std::make_shared_for_overwrite<uint8_t[]>(size);
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x)
        {
            const auto* src = a.data ? a.data.get() + (size_t(y) * width + x) * 4 : nullptr;
            const auto u = (2 * x + 1) * b.width / (2 * width);
            const auto v = (2 * y + 1) * b.height / (2 * height);
            const uint8_t scalar = b.data ? b.data.get()[(size_t(v) * b.width + u) * 4] : 255;
            auto* dst = pixels.get() + (size_t(y) * width + x) * 4;
            if (baseColor)
            {
                std::fill_n(dst, 3, uint8_t(255));
                if (src)
                    std::copy_n(src, 3, dst);
                dst[3] = scalar;
            }
            else
            {
                dst[0] = dst[3] = 255;
                dst[1] = src ? (glossiness ? 255 - src[0] : src[0]) : 255;
                dst[2] = scalar;
            }
        }
    TextureSource result;
    result.encoding = TextureEncoding::Rgba8;
    result.embedded = {{pixels, pixels.get()}, size};
    result.extent = {width, height};
    return result;
}
} // namespace

const ufbx_texture* MaterialTable::resolve(const ufbx_material_map& map)
{
    const auto* texture = map.texture;
    if (!texture || !map.texture_enabled || map.feature_disabled)
        return nullptr;
    if (texture->type != UFBX_TEXTURE_FILE)
    {
        if (texture->file_textures.count != 1)
            return nullptr;
        texture = texture->file_textures[0];
    }
    if (const auto it = images_.find(texture); it != images_.end())
        return it->second.hasImage() ? texture : nullptr;

    auto& image = images_[texture];
    const auto name = texturePath(*texture);
    if (texture->content.size)
    {
        const auto size = texture->content.size;
        if (size > INT32_MAX)
            throw std::runtime_error("Embedded FBX texture is too large");
        auto bytes = std::make_shared_for_overwrite<uint8_t[]>(size);
        std::memcpy(bytes.get(), texture->content.data, size);
        image.embedded = {{bytes, bytes.get()}, size};
    }
    else
    {
        // Exporters often leave the author's absolute path in the relative filename field.
        for (const auto& candidate :
             {name, name.filename(), fs::path("textures") / name.filename()})
        {
            image.path = dependencies_.resolve(candidate);
            if (!image.path.empty())
                break;
        }
        if (image.path.empty())
        {
            std::clog << "Missing FBX texture, using material values: " << pathUtf8(name) << '\n';
            return nullptr;
        }
    }
    const auto extension = fileExtension(name);
    if (extension == ".dds")
        image.encoding = TextureEncoding::Dds;
    else if (extension == ".webp")
        image.encoding = TextureEncoding::WebP;
    else if (extension == ".ktx2")
        image.encoding = TextureEncoding::BasisKtx2;
    return texture;
}

const FbxMaterial& MaterialTable::get(ImportedModel& model, const ufbx_material* source)
{
    const auto [it, inserted] = indices_.try_emplace(source, materials_.size());
    if (!inserted)
        return materials_[it->second];
    auto& result = materials_.emplace_back();
    result.index = static_cast<uint32_t>(model.materials.size());
    auto& material = model.materials.emplace_back();
    // Use ufbx's normalized PBR properties for both modern and legacy materials.
    material.baseColorFactor = {0.8f, 0.8f, 0.8f, 1.0f};
    material.metallicFactor = 0.0f;
    material.roughnessFactor = 0.5f;
    if (!source)
        return result;

    const auto& pbr = source->pbr;
    auto& slots = result.textures;
    result.baseColor = resolve(pbr.base_color);
    result.opacity = resolve(pbr.opacity);
    slots[BaseColorSlot] = result.baseColor ? result.baseColor : result.opacity;
    slots[NormalSlot] = resolve(pbr.normal_map);
    slots[OcclusionSlot] = resolve(pbr.ambient_occlusion);
    slots[EmissiveSlot] = resolve(pbr.emission_color);

    // The renderer samples roughness and metalness from a single texture.
    result.glossiness = source->features.roughness_as_glossiness.enabled;
    const auto& roughness = result.glossiness ? pbr.glossiness : pbr.roughness;
    result.roughness = resolve(roughness);
    result.metalness = resolve(pbr.metalness);
    slots[MetallicRoughnessSlot] = result.roughness ? result.roughness : result.metalness;
    material.metallicFactor = result.metalness ? 1.0f : factor(pbr.metalness, 0.0f);
    const float scalar = factor(roughness, 0.5f);
    material.roughnessFactor =
        result.roughness ? 1.0f : (result.glossiness ? 1.0f - scalar : scalar);

    float alpha = pbr.base_color.value_components == 4 ? float(pbr.base_color.value_vec4.w) : 1.0f;
    if (pbr.opacity.has_value)
        alpha = float(pbr.opacity.value_real);
    else if (const auto* opacity = ufbx_find_prop(&source->props, "Opacity"))
        alpha = float(opacity->value_real);
    const auto base = color(pbr.base_color, result.baseColor ? 1.0f : 0.8f);
    material.baseColorFactor =
        glm::vec4(base * factor(pbr.base_factor, 1.0f), std::clamp(alpha, 0.0f, 1.0f));
    material.normalScale = slots[NormalSlot] ? 1.0f : 0.0f;
    material.emissiveFactor = color(pbr.emission_color, slots[EmissiveSlot] ? 1.0f : 0.0f);
    if (pbr.emission_factor.has_value)
        material.emissiveStrength = float(pbr.emission_factor.value_real);
    material.doubleSided = source->features.double_sided.enabled;
    material.unlit = source->features.unlit.enabled;
    if (alpha < 1.0f || result.opacity)
    {
        material.alphaMode = AlphaMode::Blend;
        material.doubleSided = true;
    }
    return result;
}

void MaterialTable::finish(ImportedModel& model, const ImportProgress& progress)
{
    const auto imageOf = [&](const ufbx_texture* texture)
    {
        return texture ? images_.at(texture) : TextureSource{};
    };
    const auto inputOf = [&](const ufbx_texture* texture)
    {
        auto image = imageOf(texture);
        dependencies_.readContent(image.path);
        return image;
    };
    for (const auto& maps : materials_)
    {
        if (progress)
            progress(ImportStage::Reading);
        auto& material = model.materials[maps.index];
        for (size_t slot = 0; slot < MaterialTextureCount; ++slot)
        {
            const auto* texture = slot < BaseTextureCount ? maps.textures[slot] : nullptr;
            auto image = imageOf(texture);
            if (slot == MetallicRoughnessSlot && texture)
                image = packChannels(inputOf(maps.roughness), inputOf(maps.metalness), false,
                                     maps.glossiness);
            if (slot == BaseColorSlot && maps.opacity)
                image = packChannels(inputOf(maps.baseColor), inputOf(maps.opacity), true);
            image.srgb = slot == BaseColorSlot || slot == EmissiveSlot ||
                         slot == SpecularColorSlot || slot == SheenColorSlot ||
                         slot == DiffuseTransmissionColorSlot;
            image.flatNormal = slot == NormalSlot || slot == ClearcoatNormalSlot;
            auto& binding = material.textures[slot];
            binding.image = model.addTexture(std::move(image));
            if (texture)
            {
                if (texture->wrap_u == UFBX_WRAP_CLAMP)
                    binding.sampler.wrapU = TextureWrap::ClampToEdge;
                if (texture->wrap_v == UFBX_WRAP_CLAMP)
                    binding.sampler.wrapV = TextureWrap::ClampToEdge;
            }
        }
    }
    std::vector<std::optional<bool>> cutouts(model.textures.size());
    for (auto& material : model.materials)
    {
        const auto image = material.textures[BaseColorSlot].image;
        if (material.alphaMode == AlphaMode::Opaque &&
            model.textures[image].encoding == TextureEncoding::Dds)
        {
            auto& cutout = cutouts[image];
            if (!cutout)
            {
                if (progress)
                    progress(ImportStage::Reading);
                dependencies_.readContent(model.textures[image].path);
                cutout = hasDdsCutout(model.textures[image]);
            }
            if (*cutout)
            {
                material.alphaMode = AlphaMode::Mask;
                material.doubleSided = true;
            }
        }
        model.scene.restMaterials.push_back(material);
    }
}
} // namespace fbx
