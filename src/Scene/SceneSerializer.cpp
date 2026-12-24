#include "SceneSerializer.h"
#include "Assets/AssetPath.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>
#include <limits>
#include <map>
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
        throw std::runtime_error("Expected three vector components");
    return {readNumber(value[0]), readNumber(value[1]), readNumber(value[2])};
}

Json describeCamera(const CameraSettings& settings)
{
    const auto& e = settings.exposure;
    return {{"nearPlane", settings.nearPlane},
            {"farPlane", settings.farPlane},
            {"verticalFovDegrees", settings.verticalFovDegrees},
            {"exposure",
             {{"automatic", e.automatic},
              {"compensation", e.compensation},
              {"aperture", e.aperture},
              {"shutterSeconds", e.shutterSeconds},
              {"iso", e.iso}}}};
}

Json describeSettings(const EditorCameraState& editor, const SceneRenderSettings& s)
{
    const auto vector = [](glm::vec3 v)
    {
        return Json::array({v.x, v.y, v.z});
    };
    Json result;
    auto& camera = result["camera"];
    camera = describeCamera(editor.settings);
    if (editor.pose)
    {
        camera["position"] = vector(editor.pose->position);
        camera["yaw"] = editor.pose->yaw;
        camera["pitch"] = editor.pose->pitch;
    }
    result["lighting"] = {{"sunDirection", vector(s.sunDirection)},
                          {"sunColor", vector(s.sunColor)},
                          {"sunIntensity", s.sunIntensity},
                          {"environmentIntensity", s.environmentIntensity},
                          {"environmentRotationDegrees", s.environmentRotationDegrees}};
    result["rendering"] = {{"temperature", s.whiteBalance.temperature},
                           {"tint", s.whiteBalance.tint},
                           {"ssao", s.ssao},
                           {"ssr", s.ssr},
                           {"shadows", s.shadows},
                           {"shadowCascades", s.shadowCascades},
                           {"shadowDistance", s.shadowDistance},
                           {"bloom", s.bloom}};
    return result;
}

const Json& section(const Json& parent, const char* name)
{
    static const Json empty = Json::object();
    if (!parent.contains(name))
        return empty;
    const auto& value = parent.at(name);
    if (!value.is_object())
        throw std::runtime_error(std::string("Expected an object for ") + name);
    return value;
}

void readSetting(const Json& group, const char* key, float& value, float minimum,
                 float maximum = std::numeric_limits<float>::max())
{
    if (!group.contains(key))
        return;
    value = readNumber(group.at(key));
    if (value < minimum || value > maximum)
        throw std::runtime_error(std::string("Out of range: ") + key);
}

CameraSettings readCamera(const Json& camera)
{
    CameraSettings settings;
    readSetting(camera, "verticalFovDegrees", settings.verticalFovDegrees, 10, 120);
    readSetting(camera, "nearPlane", settings.nearPlane, 0.00001f, 10000.0f);
    readSetting(camera, "farPlane", settings.farPlane, 0, 1000000.0f);
    if (settings.farPlane != 0 && settings.farPlane <= settings.nearPlane)
        throw std::runtime_error("Camera far plane must be beyond the near plane");

    const auto& exposure = section(camera, "exposure");
    auto& e = settings.exposure;
    e.automatic = exposure.value("automatic", e.automatic);
    readSetting(exposure, "compensation", e.compensation, -16, 3);
    readSetting(exposure, "aperture", e.aperture, 1, 32);
    readSetting(exposure, "shutterSeconds", e.shutterSeconds, 0.001f, 1);
    readSetting(exposure, "iso", e.iso, 25, 6400);

    return settings;
}

// Missing fields keep the current environment's defaults, including in older v1 files.
void readSettings(const Json& document, SceneDocument& result)
{
    auto& s = result.scene.rendering;
    const auto& camera = section(document, "camera");
    result.editorCamera.settings = readCamera(camera);
    if (camera.contains("position") || camera.contains("yaw") || camera.contains("pitch"))
    {
        const EditorCameraState::Pose pose{readVector(camera.at("position")),
                                           readNumber(camera.at("yaw")),
                                           readNumber(camera.at("pitch"))};
        if (std::abs(pose.pitch) > 89.0f)
            throw std::runtime_error("Invalid editor camera pitch");
        result.editorCamera.pose = pose;
    }

    const auto& light = section(document, "lighting");
    if (light.contains("sunDirection"))
    {
        s.sunDirection = readVector(light.at("sunDirection"));
        const float length = glm::length(s.sunDirection);
        if (!std::isfinite(length) || length < 1e-6f)
            throw std::runtime_error("Invalid sun direction");
    }
    if (light.contains("sunColor"))
    {
        s.sunColor = readVector(light.at("sunColor"));
        if (glm::any(glm::lessThan(s.sunColor, glm::vec3(0))))
            throw std::runtime_error("Invalid sun color");
    }
    readSetting(light, "sunIntensity", s.sunIntensity, 0);
    readSetting(light, "environmentIntensity", s.environmentIntensity, 0);
    readSetting(light, "environmentRotationDegrees", s.environmentRotationDegrees, -360, 360);

    const auto& render = section(document, "rendering");
    readSetting(render, "temperature", s.whiteBalance.temperature, -1, 1);
    readSetting(render, "tint", s.whiteBalance.tint, -1, 1);
    s.ssao = render.value("ssao", s.ssao);
    s.ssr = render.value("ssr", s.ssr);
    s.shadows = render.value("shadows", s.shadows);
    if (render.contains("shadowCascades"))
    {
        const auto count = readIndex(render.at("shadowCascades"));
        if (count < 1 || count > SceneRenderSettings::maxShadowCascades)
            throw std::runtime_error("Invalid shadow cascade count");
        s.shadowCascades = static_cast<int>(count);
    }
    readSetting(render, "shadowDistance", s.shadowDistance, 0);
    s.bloom = render.value("bloom", s.bloom);
}

void checkTransform(const glm::mat4& matrix)
{
    const float determinant = glm::determinant(matrix);
    if (!std::isfinite(determinant) || determinant == 0.0f || !std::isfinite(matrix[3].x) ||
        !std::isfinite(matrix[3].y) || !std::isfinite(matrix[3].z))
        throw std::runtime_error("Invalid or singular scene transform");
}

RigidBodyComponent readRigidBody(const Json& data)
{
    RigidBodyComponent body;
    const auto type = data.at("type").get<std::string>();
    if (type == "dynamic")
        body.type = RigidBodyComponent::Type::Dynamic;
    else if (type == "kinematic")
        body.type = RigidBodyComponent::Type::Kinematic;
    else if (type != "static")
        throw std::runtime_error("Unknown rigid body type: " + type);
    readSetting(data, "mass", body.mass, 0.001f, 1e6f);
    body.continuousCollision = data.value("ccd", false);
    return body;
}

ColliderComponent readCollider(const Json& item)
{
    const auto& data = section(item, "collider");
    ColliderComponent collider;
    collider.enabled = data.value("enabled", true);
    collider.isTrigger = data.value("isTrigger", false);
    if (data.contains("layer"))
        collider.filter.layer = readIndex(data.at("layer"));
    if (data.contains("mask"))
        collider.filter.mask = readIndex(data.at("mask"));

    // Older scenes stored contact properties on the rigid body.
    const auto& legacy = section(item, "rigidBody");
    const auto& material = section(data, "material");
    readSetting(material.contains("friction") ? material : legacy, "friction",
                collider.material.friction, 0, 1);
    readSetting(material.contains("restitution") ? material : legacy, "restitution",
                collider.material.restitution, 0, 1);

    const auto shape = data.at("shape").get<std::string>();
    if (data.contains("center"))
        collider.center = readVector(data.at("center"));
    if (shape == "box")
    {
        if (data.contains("size"))
            collider.size = readVector(data.at("size"));
        if (glm::any(glm::lessThan(collider.size, glm::vec3(0.001f))))
            throw std::runtime_error("Invalid box size");
    }
    else if (shape == "mesh")
    {
        if (!item.contains("model") || collider.isTrigger)
            throw std::runtime_error("Mesh collider requires a model and cannot be a trigger");
        collider.shape = ColliderComponent::Shape::Mesh;
        collider.center = {};
    }
    else if (shape == "sphere" || shape == "capsule")
    {
        collider.shape = shape == "sphere" ? ColliderComponent::Shape::Sphere
                                           : ColliderComponent::Shape::Capsule;
        readSetting(data, "radius", collider.radius, 0.001f);
        if (shape == "capsule")
        {
            collider.height = std::max(collider.height, 2 * collider.radius);
            readSetting(data, "height", collider.height, 2 * collider.radius);
        }
    }
    else
        throw std::runtime_error("Unknown collider shape: " + shape);
    return collider;
}

Json describeRigidBody(const RigidBodyComponent& body)
{
    using Type = RigidBodyComponent::Type;
    const auto type = body.type == Type::Dynamic     ? "dynamic"
                      : body.type == Type::Kinematic ? "kinematic"
                                                     : "static";
    Json result{{"type", type}, {"mass", body.mass}};
    if (body.continuousCollision)
        result["ccd"] = true;
    return result;
}

Json describeCollider(const ColliderComponent& collider)
{
    using Shape = ColliderComponent::Shape;
    const auto shape = collider.shape == Shape::Mesh      ? "mesh"
                       : collider.shape == Shape::Box     ? "box"
                       : collider.shape == Shape::Capsule ? "capsule"
                                                          : "sphere";
    const auto center = collider.center;
    Json data{{"shape", shape}};
    if (!collider.enabled)
        data["enabled"] = false;
    if (collider.shape != Shape::Mesh)
        data["center"] = {center.x, center.y, center.z};
    data["isTrigger"] = collider.isTrigger;
    data["layer"] = collider.filter.layer;
    data["mask"] = collider.filter.mask;
    data["material"] = {{"friction", collider.material.friction},
                        {"restitution", collider.material.restitution}};
    if (collider.shape == Shape::Box)
        data["size"] = {collider.size.x, collider.size.y, collider.size.z};
    else if (collider.shape != Shape::Mesh)
    {
        data["radius"] = collider.radius;
        if (collider.shape == Shape::Capsule)
            data["height"] = collider.height;
    }
    return data;
}

LightComponent readLight(const Json& data)
{
    LightComponent light;
    const auto type = data.at("type").get<std::string>();
    if (type == "spot")
    {
        light.type = LightComponent::Type::Spot;
        readSetting(data, "outerAngle", light.outerAngle, 0.1f, 90.0f);
        light.innerAngle = std::min(light.innerAngle, light.outerAngle);
        readSetting(data, "innerAngle", light.innerAngle, 0.0f, light.outerAngle);
    }
    else if (type != "point")
        throw std::runtime_error("Unknown light type: " + type);

    if (data.contains("color"))
    {
        light.color = readVector(data.at("color"));
        if (glm::any(glm::lessThan(light.color, glm::vec3(0.0f))))
            throw std::runtime_error("Invalid light color");
    }
    readSetting(data, "intensity", light.intensity, 0);
    readSetting(data, "range", light.range, 0);
    light.castsShadows = data.value("castsShadows", light.castsShadows);
    return light;
}

Json describeLight(const LightComponent& light)
{
    const bool spot = light.type == LightComponent::Type::Spot;
    Json data{{"type", spot ? "spot" : "point"},
              {"color", {light.color.x, light.color.y, light.color.z}},
              {"intensity", light.intensity},
              {"range", light.range},
              {"castsShadows", light.castsShadows}};
    if (spot)
    {
        data["innerAngle"] = light.innerAngle;
        data["outerAngle"] = light.outerAngle;
    }
    return data;
}

void restoreAnimation(ModelComponent& model, const std::string& name, const Json& animation)
{
    const auto clip = readIndex(animation.at("clip"));
    const auto& clips = model.asset().scene->clips;
    if (clip >= clips.size())
        throw std::runtime_error("Animation clip not found on " + name);
    const auto state = animation.at("state").get<std::string>();
    auto& animator = *model.animator();
    animator.play(clip);
    if (state == "rest")
    {
        animator.reset();
        return;
    }
    if (state != "playing" && state != "paused")
        throw std::runtime_error("Unknown animation state on " + name);
    const float time = readNumber(animation.at("time"));
    if (time < 0 || time > clips[clip].duration || (state == "playing" && !clips[clip].duration))
        throw std::runtime_error("Invalid animation time on " + name);
    animator.seek(time);
    animator.setPlaying(state == "playing");
}

Json describe(const Scene& scene, Entity entity, const SceneSerializer::ModelPath& source,
              const fs::path& directory)
{
    Json item{{"id", entity.id}, {"name", scene.entities().name(entity)}};
    const auto* model = scene.tryGet<ModelComponent>(entity);
    if (model)
    {
        const auto path = fs::absolute(source(model->asset())).lexically_proximate(directory);
        const auto utf8 = path.generic_u8string();
        item["model"] = std::string(utf8.begin(), utf8.end());
    }
    const auto& transforms = scene.transforms();
    if (const Entity parent = transforms.parent(entity))
        item["parent"] = parent.id;

    const auto& local = transforms.local(entity);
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

    if (model)
    {
        if (model->materialVariant != defaultMaterialVariant)
            item["materialVariant"] = model->materialVariant;
        if (const auto* animator = model->animator())
        {
            const char* state = animator->isPlaying() ? "playing"
                                : animator->pose()    ? "paused"
                                                      : "rest";
            item["animation"] = {
                {"clip", animator->clipIndex()}, {"state", state}, {"time", animator->time()}};
        }
    }
    if (const auto* motion = scene.tryGet<MotionComponent>(entity))
    {
        const auto& t = motion->translation;
        const auto& r = motion->rotation;
        item["motion"] = {{"translation", {t.x, t.y, t.z}},
                          {"rotation", {r.x, r.y, r.z}},
                          {"period", motion->period},
                          {"enabled", motion->enabled}};
    }
    if (const auto* body = scene.tryGet<RigidBodyComponent>(entity))
        item["rigidBody"] = describeRigidBody(*body);
    if (const auto* collider = scene.tryGet<ColliderComponent>(entity))
        item["collider"] = describeCollider(*collider);
    if (const auto* light = scene.tryGet<LightComponent>(entity))
        item["light"] = describeLight(*light);
    if (const auto* camera = scene.tryGet<CameraComponent>(entity))
        item["camera"] = describeCamera(camera->settings);
    if (const auto* character = scene.tryGet<CharacterControllerComponent>(entity))
        item["characterController"] = {{"moveSpeed", character->moveSpeed},
                                       {"jumpHeight", character->jumpHeight},
                                       {"maxSlopeDegrees", character->maxSlopeDegrees}};
    if (const auto* controller = scene.tryGet<CameraControllerComponent>(entity))
        item["cameraController"] = {{"moveSpeed", controller->moveSpeed},
                                    {"lookSensitivity", controller->lookSensitivity},
                                    {"boostMultiplier", controller->boostMultiplier}};
    return item;
}
} // namespace

void SceneSerializer::save(const Scene& scene, const EditorCameraState& editorCamera,
                           const fs::path& path, const ModelPath& source)
{
    const auto directory = fs::absolute(path).parent_path();
    Json entities = Json::array();
    for (const auto& [entity, name] : scene.entities())
    {
        checkTransform(scene.transforms().world(entity));
        entities.push_back(describe(scene, entity, source, directory));
    }
    Json document{{"version", version}};
    document.update(describeSettings(editorCamera, scene.rendering));
    if (const auto main = scene.mainCamera())
        document["mainCamera"] = main.id;
    document["entities"] = std::move(entities);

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

SceneDocument SceneSerializer::load(const fs::path& path, const ModelLoader& loadModel,
                                    const SceneRenderSettings& defaults)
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

    SceneDocument result{Scene(defaults), {}};
    readSettings(document, result);
    auto& scene = result.scene;
    const auto directory = fs::absolute(path).parent_path();
    std::map<uint32_t, Entity> entities;
    for (const auto& item : entries)
    {
        const auto id = readIndex(item.at("id"));
        if (id == 0 || entities.contains(id))
            throw std::runtime_error("Zero or duplicate scene entity ID");
        const auto entity = scene.create(item.at("name").get<std::string>());
        entities.emplace(id, entity);
        const auto& name = scene.entities().name(entity);
        if (item.contains("transform"))
        {
            const auto& t = item.at("transform");
            if (!t.is_object())
                throw std::runtime_error("Invalid transform on " + name);
            Transform local;
            if (t.contains("position"))
                local.position = readVector(t.at("position"));
            if (t.contains("rotation"))
                local.rotation = readVector(t.at("rotation"));
            if (t.contains("scale"))
                local.scale = readVector(t.at("scale"));
            if (t.contains("skew"))
                local.skew = readVector(t.at("skew"));
            scene.transforms().setLocal(entity, local);
        }
        if (item.contains("model"))
        {
            const auto modelPath = item.at("model").get<std::string>();
            if (modelPath.empty() || modelPath.find('\0') != std::string::npos)
                throw std::runtime_error("Invalid model path");
            auto& model =
                scene.add<ModelComponent>(entity, loadModel(directory / utf8Path(modelPath)));
            if (item.contains("materialVariant"))
            {
                model.materialVariant = readIndex(item.at("materialVariant"));
                if (model.materialVariant >= model.asset().scene->materialVariants.size())
                    throw std::runtime_error("Material variant not found on " + name);
            }
            if (item.contains("animation"))
                restoreAnimation(model, name, item.at("animation"));
        }
        else if (item.contains("animation") || item.contains("materialVariant"))
            throw std::runtime_error("Missing model on " + name);
        if (item.contains("motion"))
        {
            const auto& data = section(item, "motion");
            auto& motion = scene.add<MotionComponent>(entity);
            motion.enabled = data.value("enabled", true);
            if (data.contains("translation"))
                motion.translation = readVector(data.at("translation"));
            if (data.contains("rotation"))
                motion.rotation = readVector(data.at("rotation"));
            readSetting(data, "period", motion.period, 0.1f, 3600.0f);
        }
        if (item.contains("collider"))
            scene.add<ColliderComponent>(entity, readCollider(item));
        if (item.contains("rigidBody"))
        {
            const auto body = readRigidBody(section(item, "rigidBody"));
            const auto* collider = scene.tryGet<ColliderComponent>(entity);
            if (collider && collider->shape == ColliderComponent::Shape::Mesh &&
                body.type != RigidBodyComponent::Type::Static)
                throw std::runtime_error("Mesh collider must be static: " + name);
            if (collider && collider->isTrigger && body.type == RigidBodyComponent::Type::Dynamic)
                throw std::runtime_error("Dynamic body cannot be a trigger: " + name);
            scene.add<RigidBodyComponent>(entity, body);
        }
        if (item.contains("camera"))
            scene.add<CameraComponent>(entity, readCamera(section(item, "camera")));
        if (item.contains("characterController"))
        {
            const auto& data = section(item, "characterController");
            auto& character = scene.add<CharacterControllerComponent>(entity);
            readSetting(data, "moveSpeed", character.moveSpeed, 0.0f, 100.0f);
            readSetting(data, "jumpHeight", character.jumpHeight, 0.0f, 100.0f);
            readSetting(data, "maxSlopeDegrees", character.maxSlopeDegrees, 0.0f, 89.0f);
        }
        if (item.contains("cameraController"))
        {
            const auto& data = section(item, "cameraController");
            auto& controller = scene.add<CameraControllerComponent>(entity);
            readSetting(data, "moveSpeed", controller.moveSpeed, 0.001f, 10000.0f);
            readSetting(data, "lookSensitivity", controller.lookSensitivity, 0.001f, 5.0f);
            readSetting(data, "boostMultiplier", controller.boostMultiplier, 1.0f, 100.0f);
        }
        if (item.contains("light"))
            scene.add<LightComponent>(entity, readLight(section(item, "light")));
    }

    if (document.contains("mainCamera"))
    {
        const auto id = readIndex(document.at("mainCamera"));
        if (!entities.contains(id) || !scene.setMainCamera(entities.at(id)))
            throw std::runtime_error("Missing or invalid main camera");
    }

    // File IDs can have gaps and parents can follow their children. The saved TRS
    // and shear are already local, so linking must not preserve the world matrix.
    for (const auto& item : entries)
    {
        if (!item.contains("parent"))
            continue;
        const auto parent = readIndex(item.at("parent"));
        const auto child = entities.at(readIndex(item.at("id")));
        if (parent && (!entities.contains(parent) ||
                       !scene.transforms().setParent(child, entities.at(parent))))
            throw std::runtime_error("Missing parent or cycle on " + scene.entities().name(child));
    }
    for (const auto& [id, entity] : entities)
        checkTransform(scene.transforms().world(entity));
    return result;
}
