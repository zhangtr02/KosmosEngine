#include "ModelCache.h"
#include "Assets/Importers/AssetDependencies.h"
#include "Assets/Importers/ModelImporter.h"
#include "Assets/ModelSerializer.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <xxhash.h>

namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Kind = AssetDependencies::Kind;

// Bump for changes in importer behavior, including texture lookup rules.
constexpr uint32_t importerVersion = 1;
constexpr size_t maxManifestBytes = 4 << 20;
constexpr size_t maxModelBytes = 1ull << 30;

CacheKey::Hash hashFile(const fs::path& path, const ImportProgress& progress)
{
    std::ifstream file(path, std::ios::binary);
    std::unique_ptr<XXH3_state_t, decltype(&XXH3_freeState)> state(XXH3_createState(),
                                                                   XXH3_freeState);
    if (!state || XXH3_128bits_reset(state.get()) != XXH_OK)
        throw std::runtime_error("Cannot initialize model hash");
    constexpr auto chunk = 1 << 20;
    auto buffer = std::make_unique_for_overwrite<char[]>(chunk);
    while (file)
    {
        if (progress)
            progress(ImportStage::Reading);
        file.read(buffer.get(), chunk);
        XXH3_128bits_update(state.get(), buffer.get(), file.gcount());
    }
    if (!file.eof() || file.bad())
        throw std::runtime_error("Cannot hash model input");
    const auto hash = XXH3_128bits_digest(state.get());
    return {hash.low64, hash.high64};
}

CacheKey manifestKey(const fs::path& source, const ImportProgress& progress)
{
    const auto name = pathUtf8(source.filename());
    const auto digest = hashFile(source, progress);
    const uint32_t layout[] = {importerVersion,       ModelSerializer::version,
                               sizeof(Vertex),        sizeof(Material),
                               sizeof(PunctualLight), sizeof(AnimationBinding)};
    return {"ModelDependencies",
            {std::as_bytes(std::span(name)), std::as_bytes(std::span(digest)),
             std::as_bytes(std::span(layout))}};
}

CacheKey modelKey(const CacheKey& key, std::string_view manifest)
{
    return {"Models", {std::as_bytes(std::span(key.hash)), std::as_bytes(std::span(manifest))}};
}

// Reference-only images are decoded again during GPU upload. Their pixels do not
// affect the imported model. Still check resolution, including previously missing files.
Json describe(const fs::path& directory, const fs::path& candidate, const fs::path& file, Kind kind,
              const ImportProgress& progress)
{
    Json entry{{"path", pathUtf8(candidate)},
               {"target", file.empty() ? "" : pathUtf8(file.lexically_relative(directory))}};
    if (kind == Kind::Content)
        entry["hash"] = file.empty() ? Json(nullptr) : Json(hashFile(file, progress));
    return entry;
}

bool current(const fs::path& directory, std::string_view manifest, const ImportProgress& progress)
{
    const auto entries = Json::parse(manifest);
    if (!entries.is_array())
        return false;
    for (const auto& entry : entries)
    {
        const auto path = utf8Path(entry.at("path").get<std::string>());
        const auto kind = entry.contains("hash") ? Kind::Content : Kind::Reference;
        if (entry != describe(directory, path, resolveAssetFile(directory, path), kind, progress))
            return false;
    }
    return true;
}

ImportedModel loadOrImport(const DerivedDataCache& cache, const fs::path& source,
                           const ImportProgress& progress, bool& hit)
{
    std::optional<CacheKey> key;
    fs::file_time_type sourceTime;
    try
    {
        sourceTime = fs::last_write_time(source);
        key.emplace(manifestKey(source, progress));
        const auto manifest = cache.read(*key, maxManifestBytes);
        if (manifest && current(source.parent_path(), *manifest, progress))
        {
            if (auto bytes = cache.read(modelKey(*key, *manifest), maxModelBytes))
            {
                auto model = ModelSerializer::decode(*bytes, source);
                hit = true;
                return model;
            }
        }
    }
    catch (const std::exception& e)
    {
        std::clog << "Model cache read skipped: " << e.what() << '\n';
    }

    AssetDependencies dependencies(source);
    auto model = importModel(source, dependencies, progress);
    if (!key)
        return model;
    try
    {
        Json entries = Json::array();
        // A file may have been replaced during a long import. Never publish old
        // geometry under a new dependency hash. Timestamps only guard this window.
        for (const auto& [path, file] : dependencies.files())
        {
            entries.push_back(
                describe(source.parent_path(), path, file.target, file.kind, progress));
            if (resolveAssetFile(source.parent_path(), path) != file.target ||
                (file.kind == Kind::Content && fs::last_write_time(file.target) != file.modified))
                return model;
        }
        if (fs::last_write_time(source) != sourceTime)
            return model;
        const auto manifest = entries.dump();
        if (progress)
            progress(ImportStage::Reading);
        const auto bytes = ModelSerializer::encode(model, source);
        // Publish the small lookup record only after its payload is available.
        if (bytes.size() <= maxModelBytes && manifest.size() <= maxManifestBytes &&
            cache.write(modelKey(*key, manifest), bytes))
            cache.write(*key, manifest);
    }
    catch (const std::exception& e)
    {
        std::clog << "Model cache write skipped: " << e.what() << '\n';
    }
    return model;
}
} // namespace

ImportedModel ModelCache::load(const std::filesystem::path& source, const ImportProgress& progress)
{
    const auto start = std::chrono::steady_clock::now();
    bool hit = false;
    auto model = loadOrImport(cache_, source, progress, hit);
    if (progress)
        progress(ImportStage::Reading);
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    stats_.seconds += elapsed.count();
    ++(hit ? stats_.hits : stats_.misses);
    std::clog << "Model DDC " << (hit ? "hit " : "miss ") << pathUtf8(source.filename()) << " ("
              << elapsed.count() * 1000 << " ms)\n";
    return model;
}
