#pragma once

#include "Assets/ImportedModel.h"
#include "TextureDecoder.h"
#include <functional>
#include <span>

// Delivers textures on the calling thread in source order. Empty sources are
// preserved so that the caller can supply its own fallback images.
using TextureConsumer = std::function<void(size_t index, const DecodedTexture& texture)>;
void loadTextures(std::span<const TextureSource> sources, uint32_t maxDimension,
                  const ImportProgress& progress, const TextureConsumer& consume);
