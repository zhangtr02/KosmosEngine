#include "TextureProcessing.h"
#include "Assets/Model/Material.h"
#include "TextureSource.h"
#include "TextureCompressor.h"
#include "TextureDecoder.h"

namespace
{
TextureUsage usageFor(size_t slot, bool srgb)
{
    if (srgb)
        return TextureUsage::Color;
    switch (slot)
    {
    case NormalSlot:
    case ClearcoatNormalSlot:
        return TextureUsage::Normal;
    case OcclusionSlot:
    case ClearcoatSlot:
    case IridescenceSlot:
    case TransmissionSlot:
        return TextureUsage::Mask;
    default:
        return TextureUsage::Data;
    }
}
} // namespace

std::vector<TextureBuildSettings> textureSettings(std::span<const TextureSource> sources,
                                                  std::span<const Material> materials,
                                                  bool supportsBC)
{
    std::vector<TextureBuildSettings> result(sources.size());
    if (!supportsBC)
        return result;
    for (const auto& material : materials)
    {
        for (size_t slot = 0; slot < material.textures.size(); ++slot)
        {
            const auto index = material.textures[slot].image;
            const auto& source = sources[index];
            if (!source.hasImage() || source.encoding == TextureEncoding::Dds)
                continue;
            auto usage = usageFor(slot, source.srgb);
            float cutoff = 0;
            if (slot == BaseColorSlot && material.alphaMode == AlphaMode::Mask &&
                material.baseColorFactor.a > 0)
                cutoff = std::clamp(material.alphaCutoff / material.baseColorFactor.a, 0.f, 1.f);
            auto& settings = result[index];
            if (settings.format != TextureFormat::Rgba8)
            {
                // Shared ORM must keep G and B even if it is also the occlusion map.
                if (settings.usage != usage)
                    usage = TextureUsage::Data;
                if (settings.alphaCutoff != cutoff)
                    cutoff = 0;
            }
            const auto format = usage == TextureUsage::Normal ? TextureFormat::Bc5
                                : usage == TextureUsage::Mask ? TextureFormat::Bc4
                                                              : TextureFormat::Bc7;
            settings = {usage, format, cutoff};
        }
    }
    return result;
}

TextureData buildTexture(const TextureSource& source, const TextureBuildSettings& settings,
                         uint32_t maxDimension, JobSystem& jobs)
{
    if (settings.format == TextureFormat::Rgba8)
        return decodeTexture(source, maxDimension);
    if (source.encoding == TextureEncoding::BasisKtx2)
    {
        const auto& image = source.embedded;
        auto texture =
            transcodeBasis({image.data.get(), image.size}, settings.format, maxDimension);
        if (texture.format != TextureFormat::Rgba8)
            return texture;
        return compressTexture(texture, settings, jobs);
    }
    return compressTexture(decodeTexture(source, maxDimension), settings, jobs);
}
