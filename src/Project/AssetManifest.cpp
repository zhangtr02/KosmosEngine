#include "AssetManifest.h"
#include "Core/FileIO.h"
#include <fstream>
#include <nlohmann/json.hpp>

namespace
{
using Json = nlohmann::ordered_json;
constexpr int version = 1;
constexpr auto target = "Windows-x64-Vulkan-BC";
} // namespace

void AssetManifest::save(const std::filesystem::path& file) const
{
    Json data{{"version", version},     {"target", target}, {"name", name},
              {"mainScene", mainScene}, {"scenes", scenes}, {"models", Json::object()}};
    for (const auto& [ref, model] : models)
    {
        auto& entry = data["models"][ref];
        entry["geometry"] = model.geometry;
        if (!model.physics.empty())
            entry["physics"] = model.physics;
    }
    writeTextFile(file, data.dump(2) + "\n");
}

AssetManifest AssetManifest::load(const std::filesystem::path& file)
{
    std::ifstream input(file);
    if (!input)
        throw std::runtime_error("Cannot open manifest " + pathUtf8(file));
    const auto data = Json::parse(input);
    if (data.at("version") != version || data.at("target") != target ||
        !data.at("models").is_object())
        throw std::runtime_error("Unsupported asset manifest or target");
    AssetManifest result;
    data.at("name").get_to(result.name);
    data.at("mainScene").get_to(result.mainScene);
    data.at("scenes").get_to(result.scenes);
    for (const auto& [ref, entry] : data.at("models").items())
        result.models.emplace(
            ref, Model{entry.at("geometry").get<std::string>(), entry.value("physics", "")});
    return result;
}
