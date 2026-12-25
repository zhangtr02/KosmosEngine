#pragma once

#include "ModelHandle.h"
#include <optional>

struct XmpMetadata
{
    std::string title;
    std::string author;
    std::string description;
};

struct ModelAsset
{
    std::filesystem::path source;
    std::string name;
    ModelHandle handle;
    std::optional<XmpMetadata> xmp;

    // Every live instance and frame retains the immutable scene through its handle.
    bool isInUse() const { return handle.scene.use_count() > 1; }
    ModelId id() const { return handle.id; }
};
