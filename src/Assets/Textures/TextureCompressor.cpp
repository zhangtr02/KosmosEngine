#include "TextureCompressor.h"
#include "Core/JobSystem.h"
#include "TextureProcessing.h"
#include <algorithm>
#include <array>
#include <basisu/encoder/basisu_uastc_enc.h>
#include <basisu/transcoder/basisu_transcoder.h>
#include <bit>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace
{
void initializeBasis()
{
    // The encoder initializes the transcoder too. All workers share these tables.
    static const bool ready = basisu::basisu_encoder_init();
    if (!ready)
        throw std::runtime_error("Unable to initialize Basis Universal");
}

void encodeLevel(const basisu::image& image, TextureFormat format, uint8_t* out, JobSystem& jobs)
{
    const auto stride = size_t(image.get_block_width(4)) * (format == TextureFormat::Bc4 ? 8 : 16);
    const auto encodeRow = [&](uint32_t row)
    {
        auto* dest = out + row * stride;
        const auto y = row * 4;
        basisu::color_rgba block[16];
        for (uint32_t x = 0; x < image.get_width(); x += 4)
        {
            image.extract_block_clamped(block, x, y, 4, 4);
            const auto* pixels = reinterpret_cast<const uint8_t*>(block);
            if (format == TextureFormat::Bc7)
            {
                // One transient UASTC block, no intermediate container or disk copy.
                basist::uastc_block encoded;
                basisu::encode_uastc(pixels, encoded,
                                     basisu::cPackUASTCLevelFastest |
                                         basisu::cPackUASTCFavorBC7Error);
                if (!basist::transcode_uastc_to_bc7(encoded, dest))
                    return false;
                dest += 16;
            }
            else
            {
                // BC5 is a pair of BC4 blocks. Keep X and Y directly from R and G.
                basist::encode_bc4(dest, pixels, 4);
                dest += 8;
                if (format == TextureFormat::Bc5)
                {
                    basist::encode_bc4(dest, pixels + 1, 4);
                    dest += 8;
                }
            }
        }
        return true;
    };
    // Each block row writes a disjoint part of this mip. Smaller mips stay local.
    const auto encodeRows = [&](size_t begin, size_t end)
    {
        for (size_t row = begin; row < end; ++row)
            if (!encodeRow(static_cast<uint32_t>(row)))
                throw std::runtime_error("BC7 encoding failed");
    };
    const auto rows = image.get_block_height(4);
    if (image.get_total_pixels() >= 256 * 256)
        jobs.parallelFor(rows, 8, encodeRows);
    else
        encodeRows(0, rows);
}

// Keep the fraction of texels passing the material cutoff close to the base mip.
void preserveCoverage(basisu::image& image, float cutoff, float coverage)
{
    if (coverage <= 0 || coverage >= 1)
        return;
    std::array<uint32_t, 256> histogram{};
    for (const auto& pixel : image.get_pixels())
        ++histogram[pixel.a];
    const float target = coverage * image.get_total_pixels();
    const int threshold = static_cast<int>(std::ceil(cutoff * 255.f));
    auto above = std::accumulate(histogram.begin() + threshold, histogram.end(), 0u);
    int level = threshold;
    while (level > 1 && above < target &&
           std::abs(float(above + histogram[level - 1]) - target) <= target - above)
        above += histogram[--level];
    while (level < 255 && above > target &&
           std::abs(float(above - histogram[level]) - target) <= above - target)
        above -= histogram[level++];
    if (above == std::accumulate(histogram.begin() + threshold, histogram.end(), 0u))
        return;
    const float scale = std::clamp(float(threshold) / level, 0.5f, 2.f);
    for (auto& pixel : image.get_pixels())
        pixel.a = static_cast<uint8_t>(std::min(255.f, pixel.a * scale + 0.5f));
}
} // namespace

TextureData compressTexture(const TextureData& rgba, const TextureBuildSettings& settings,
                            JobSystem& jobs)
{
    initializeBasis();
    const auto levels = static_cast<uint32_t>(std::bit_width(std::max(rgba.width, rgba.height)));
    auto result = TextureData::layout(settings.format, rgba.width, rgba.height, levels, UINT32_MAX);
    auto bytes = std::make_shared_for_overwrite<uint8_t[]>(result.bytes);
    basisu::image mip(rgba.data.get(), rgba.width, rgba.height, 4);
    float coverage = 0;
    if (settings.alphaCutoff > 0)
    {
        for (const auto& pixel : mip.get_pixels())
            coverage += pixel.a >= settings.alphaCutoff * 255.f;
        coverage /= mip.get_total_pixels();
    }
    for (uint32_t i = 0; i < levels; ++i)
    {
        const uint32_t w = std::max(1u, rgba.width >> i), h = std::max(1u, rgba.height >> i);
        if (i && i < rgba.mipOffsets.size())
            mip = basisu::image(rgba.data.get() + rgba.mipOffsets[i], w, h, 4);
        else if (i)
        {
            basisu::image next(w, h);
            if (!basisu::image_resample(mip, next, settings.usage == TextureUsage::Color, "box"))
                throw std::runtime_error("Basis mip generation failed");
            if (settings.usage == TextureUsage::Normal)
                next.renormalize_normal_map();
            preserveCoverage(next, settings.alphaCutoff, coverage);
            mip = std::move(next);
        }
        encodeLevel(mip, settings.format, bytes.get() + result.mipOffsets[i], jobs);
    }
    result.data = {bytes, bytes.get()};
    return result;
}

TextureData transcodeBasis(std::span<const uint8_t> encoded, TextureFormat target,
                           uint32_t maxDimension)
{
    initializeBasis();
    basist::ktx2_transcoder decoder;
    if (!decoder.init(encoded.data(), static_cast<uint32_t>(encoded.size())) ||
        (!decoder.is_etc1s() && !decoder.is_uastc()) || decoder.get_faces() != 1 ||
        decoder.get_layers() != 0)
        throw std::runtime_error("Expected a 2D ETC1S or UASTC KTX2 texture");

    const auto width = decoder.get_width(), height = decoder.get_height(),
               levels = decoder.get_levels();
    // Basis 2.1's KTX2 BC5 path always uses R/A, even for UASTC. For RGB
    // normals keep both R/G, and only take the ETC1S BC4 shortcut for grayscale.
    const bool redAlpha =
        decoder.is_uastc() ? decoder.get_dfd_channel_id0() == basist::KTX2_DF_CHANNEL_UASTC_RRRG
                           : decoder.get_dfd_channel_id0() == basist::KTX2_DF_CHANNEL_ETC1S_RRR &&
                                 decoder.get_has_alpha();
    const bool grayscale = decoder.get_dfd_channel_id0() == basist::KTX2_DF_CHANNEL_ETC1S_RRR;
    const bool packedNormal = target == TextureFormat::Bc5 && redAlpha;
    if (levels != static_cast<uint32_t>(std::bit_width(std::max(width, height))) ||
        (target == TextureFormat::Bc5 && !redAlpha) ||
        (target == TextureFormat::Bc4 && decoder.is_etc1s() && !grayscale))
        target = TextureFormat::Rgba8;
    using Format = basist::transcoder_texture_format;
    const auto format = target == TextureFormat::Bc7   ? Format::cTFBC7_RGBA
                        : target == TextureFormat::Bc5 ? Format::cTFBC5_RG
                        : target == TextureFormat::Bc4 ? Format::cTFBC4_R
                                                       : Format::cTFRGBA32;
    auto result = TextureData::layout(target, width, height, levels, maxDimension);
    if (!decoder.start_transcoding())
        throw std::runtime_error("Invalid KTX2 Basis data");
    auto bytes = std::make_shared_for_overwrite<uint8_t[]>(result.bytes);
    for (uint32_t i = 0; i < levels; ++i)
    {
        const auto count =
            result.levelBytes(i) / basist::basis_get_bytes_per_block_or_pixel(format);
        if (!decoder.transcode_image_level(i, 0, 0, bytes.get() + result.mipOffsets[i],
                                           static_cast<uint32_t>(count), format))
            throw std::runtime_error("Basis mip transcoding failed");
        if (packedNormal && target == TextureFormat::Rgba8)
        {
            // A partial chain needs XYZ to filter and renormalize its missing mips.
            auto* p = bytes.get() + result.mipOffsets[i];
            for (size_t j = 0; j < count; ++j, p += 4)
            {
                p[1] = p[3];
                const float x = p[0] / 127.5f - 1.f, y = p[1] / 127.5f - 1.f;
                p[2] = static_cast<uint8_t>(128.f +
                                            127.f * std::sqrt(std::max(0.f, 1 - x * x - y * y)));
            }
        }
    }
    result.data = {bytes, bytes.get()};
    return result;
}
