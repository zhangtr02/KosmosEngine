#pragma once
#include "Assets/AssetPath.h"
#include <map>

// Record the importer's actual lookups, including missing FBX fallback candidates.
class AssetDependencies
{
    using Path = std::filesystem::path;

  public:
    enum class Kind
    {
        Reference,
        Content
    };
    struct File
    {
        Path target;
        Kind kind = Kind::Reference;
        std::filesystem::file_time_type modified{};
    };

    explicit AssetDependencies(const Path& source) : directory_(assetDirectory(source)) {}

    Path resolve(const Path& candidate, Kind kind = Kind::Reference)
    {
        const auto file = resolveAssetFile(directory_, candidate);
        if (isLocalAssetPath(candidate))
            record(candidate, file, kind);
        return file;
    }

    // A resolved texture may later be read for channel packing or alpha detection.
    void readContent(const Path& file)
    {
        if (!file.empty())
            record(file.lexically_relative(directory_), file, Kind::Content);
    }

    const auto& files() const { return files_; }

  private:
    void record(const Path& path, const Path& target, Kind kind)
    {
        auto& file = files_.try_emplace(path, File{target}).first->second;
        if (kind == Kind::Content && file.kind != Kind::Content)
        {
            file.kind = kind;
            std::error_code error;
            file.modified = std::filesystem::last_write_time(target, error);
        }
    }

    Path directory_;
    std::map<Path, File> files_;
};
