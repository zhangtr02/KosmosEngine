#include "SceneSerializer.h"
#include "AssetPath.h"

#include <chrono>
#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace fs = std::filesystem;

namespace
{
using Json = nlohmann::ordered_json;
constexpr uint32_t version = 1;

// JSON's numeric conversions can truncate a fraction or wrap a negative ID.
uint32_t readIndex(const Json& value)
{
    if (!value.is_number_unsigned() || value.get<uint64_t>() > UINT32_MAX)
        throw std::runtime_error("Expected an unsigned scene ID or index");
    return value.get<uint32_t>();
}

float readNumber(const Json& value)
{
    if (!value.is_number() || !std::isfinite(value.get<float>()))
        throw std::runtime_error("Expected a finite number");
    return value.get<float>();
}

glm::vec3 readVector(const Json& value)
{
    if (!value.is_array() || value.size() != 3)
        throw std::runtime_error("Expected three transform components");
    return {readNumber(value[0]), readNumber(value[1]), readNumber(value[2])};
}

void checkTransform(const glm::mat4& matrix)
{
    const float determinant = glm::determinant(matrix);
    if (!std::isfinite(determinant) || determinant == 0.0f || !std::isfinite(matrix[3].x) ||
        !std::isfinite(matrix[3].y) || !std::isfinite(matrix[3].z))
        throw std::runtime_error("Invalid or singular scene transform");
}

void restoreAnimation(SceneObject& object, const Json& animation)
{
    const auto clip = readIndex(animation.at("clip"));
    const auto& clips = object.model().scene->clips;
    if (clip >= clips.size())
        throw std::runtime_error("Animation clip not found on " + object.name);
    const auto state = animation.at("state").get<std::string>();
    object.playClip(clip);
    if (state == "rest")
    {
        object.resetAnimation();
        return;
    }
    if (state != "playing" && state != "paused")
        throw std::runtime_error("Unknown animation state on " + object.name);
    const float time = readNumber(animation.at("time"));
    if (time < 0 || time > clips[clip].duration || (state == "playing" && !clips[clip].duration))
        throw std::runtime_error("Invalid animation time on " + object.name);
    object.seek(time);
    object.setPlaying(state == "playing");
}

Json describe(const SceneObject& object, Entity entity, const fs::path& source,
              const fs::path& directory)
{
    const auto path = fs::absolute(source).lexically_proximate(directory).generic_u8string();
    Json item{
        {"id", entity.id}, {"name", object.name}, {"model", std::string(path.begin(), path.end())}};
    if (object.parent())
        item["parent"] = object.parent().id;

    const auto& local = object.local;
    Json transform = Json::object();
    const auto write = [&](const char* key, glm::vec3 value, glm::vec3 fallback = glm::vec3(0))
    {
        if (value != fallback)
            transform[key] = {value.x, value.y, value.z};
    };
    write("position", local.position);
    write("rotation", local.rotation);
    write("scale", local.scale, glm::vec3(1));
    write("skew", local.skew);
    if (!transform.empty())
        item["transform"] = std::move(transform);

    if (object.materialVariant != defaultMaterialVariant)
        item["materialVariant"] = object.materialVariant;
    if (!object.model().scene->clips.empty())
    {
        const char* state = object.playing() ? "playing" : object.pose() ? "paused" : "rest";
        item["animation"] = {{"clip", object.clip()}, {"state", state}, {"time", object.time()}};
    }
    return item;
}
} // namespace

void SceneSerializer::save(const Scene& scene, const fs::path& path, const ModelPath& source)
{
    const auto directory = fs::absolute(path).parent_path();
    Json entities = Json::array();
    for (const auto& [entity, object] : scene.objects())
    {
        checkTransform(scene.worldTransform(entity));
        entities.push_back(describe(object, entity, source(object.model()), directory));
    }
    const Json document{{"version", version}, {"entities", std::move(entities)}};

    // Finish writing beside the destination before replacing a previous save.
    auto temp = path;
    temp +=
        "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";
    try
    {
        std::ofstream output;
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.open(temp, std::ios::binary);
        output << document.dump(2) << '\n';
        output.close();
        fs::rename(temp, path);
    }
    catch (...)
    {
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
}

Scene SceneSerializer::load(const fs::path& path, const ModelLoader& loadModel)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot read scene " + pathUtf8(path));
    const auto document = Json::parse(input);
    if (readIndex(document.at("version")) != version)
        throw std::runtime_error("Unsupported scene version");
    const auto& entries = document.at("entities");
    if (!entries.is_array())
        throw std::runtime_error("Expected an array of scene entities");

    Scene scene;
    const auto directory = fs::absolute(path).parent_path();
    std::map<uint32_t, Entity> entities;
    for (const auto& item : entries)
    {
        const auto id = readIndex(item.at("id"));
        if (id == 0 || entities.contains(id))
            throw std::runtime_error("Zero or duplicate scene entity ID");
        const auto model = item.at("model").get<std::string>();
        if (model.empty() || model.find('\0') != std::string::npos)
            throw std::runtime_error("Invalid model path");
        const auto entity = scene.create(item.at("name").get<std::string>(),
                                         loadModel(directory / utf8Path(model)));
        entities.emplace(id, entity);
        auto& object = scene.get(entity);
        if (item.contains("transform"))
        {
            const auto& t = item.at("transform");
            if (!t.is_object())
                throw std::runtime_error("Invalid transform on " + object.name);
            if (t.contains("position"))
                object.local.position = readVector(t.at("position"));
            if (t.contains("rotation"))
                object.local.rotation = readVector(t.at("rotation"));
            if (t.contains("scale"))
                object.local.scale = readVector(t.at("scale"));
            if (t.contains("skew"))
                object.local.skew = readVector(t.at("skew"));
        }
        if (item.contains("materialVariant"))
        {
            object.materialVariant = readIndex(item.at("materialVariant"));
            if (object.materialVariant >= object.model().scene->materialVariants.size())
                throw std::runtime_error("Material variant not found on " + object.name);
        }
        if (item.contains("animation"))
            restoreAnimation(object, item.at("animation"));
    }

    // File IDs can have gaps and parents can follow their children. The saved TRS
    // and shear are already local, so linking must not preserve the world matrix.
    for (const auto& item : entries)
    {
        if (!item.contains("parent"))
            continue;
        const auto parent = readIndex(item.at("parent"));
        const auto child = entities.at(readIndex(item.at("id")));
        if (parent && (!entities.contains(parent) || !scene.setParent(child, entities.at(parent))))
            throw std::runtime_error("Missing parent or cycle on " + scene.get(child).name);
    }
    for (const auto& [id, entity] : entities)
        checkTransform(scene.worldTransform(entity));
    return scene;
}
