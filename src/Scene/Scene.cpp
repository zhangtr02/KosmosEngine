#include "Scene.h"

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/euler_angles.hpp>
#include <glm/gtx/matrix_decompose.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

glm::mat4 Transform::matrix() const
{
    const auto orientation = glm::quat(glm::radians(rotation));
    if (skew == glm::vec3(0.0f))
        return NodeTransform{position, orientation, scale}.matrix();
    return glm::recompose(scale, orientation, position, skew, glm::vec4(0, 0, 0, 1));
}

bool Transform::setMatrix(const glm::dmat4& matrix)
{
    glm::dvec3 translation, scaling, shear, angles;
    glm::dquat orientation;
    glm::dvec4 perspective;
    if (!std::isfinite(glm::determinant(matrix)) ||
        !glm::decompose(matrix, scaling, orientation, translation, shear, perspective))
        return false;

    // Match the Z * Y * X order used by glm::quat(Euler angles).
    glm::extractEulerAngleZYX(glm::mat4_cast(orientation), angles.z, angles.y, angles.x);
    position = glm::vec3(translation);
    rotation = glm::vec3(glm::degrees(angles));
    scale = glm::vec3(scaling);
    skew = glm::vec3(shear);
    return true;
}

SceneObject::SceneObject(std::string name, ModelHandle model)
    : name(std::move(name)), model_(std::move(model))
{
    if (!model_.scene)
        throw std::invalid_argument("Scene object requires a model");
    const auto& clips = model_.scene->clips;
    for (size_t i = 0; i < clips.size(); ++i)
        if (clips[i].duration > 0.0f)
        {
            playClip(i);
            break;
        }
}

void SceneObject::playClip(size_t index)
{
    const auto& animation = model_.scene->clips.at(index);
    clip_ = index;
    time_ = 0.0f;
    playing_ = animation.duration > 0.0f;
    evaluatePose(*model_.scene, animation, time_, pose_);
}

void SceneObject::setPlaying(bool play)
{
    if (!play || model_.scene->clips.empty())
    {
        playing_ = false;
        return;
    }
    if (!pose() || time_ >= model_.scene->clips[clip_].duration)
        playClip(clip_);
    else
        playing_ = true;
}

void SceneObject::seek(float time)
{
    const auto& animation = model_.scene->clips.at(clip_);
    playing_ = false;
    time_ = std::clamp(time, 0.0f, animation.duration);
    evaluatePose(*model_.scene, animation, time_, pose_);
}

void SceneObject::resetAnimation()
{
    playing_ = false;
    time_ = 0.0f;
    pose_.world.clear();
}

Entity Scene::create(std::string name, ModelHandle model)
{
    if (!nextId_)
        throw std::overflow_error("Scene entity IDs exhausted");
    const Entity entity{nextId_++};
    objects_.try_emplace(entity, std::move(name), std::move(model));
    return entity;
}

void Scene::destroy(Entity entity)
{
    if (!objects_.erase(entity))
        return;
    // Direct children become roots. Leave their own children attached.
    for (auto& [id, object] : objects_)
        if (object.parent_ == entity)
            object.parent_ = {};
}

bool Scene::uses(ModelId model) const
{
    for (const auto& [id, object] : objects_)
        if (object.model().id == model)
            return true;
    return false;
}

bool Scene::canParent(Entity child, Entity parent) const
{
    if (!objects_.contains(child) || (parent && !objects_.contains(parent)))
        return false;
    for (Entity ancestor = parent; ancestor; ancestor = get(ancestor).parent())
        if (ancestor == child)
            return false;
    return true;
}

bool Scene::setParent(Entity child, Entity parent, bool keepWorld)
{
    if (!canParent(child, parent))
        return false;
    auto& object = get(child);
    if (object.parent_ == parent)
        return true;
    if (keepWorld)
    {
        // Solve newParentWorld * newLocal = oldWorld before changing the hierarchy.
        const glm::dmat4 parentWorld(worldTransform(parent));
        if (glm::determinant(parentWorld) == 0.0)
            return false;
        const glm::dmat4 oldWorld(worldTransform(child));
        if (!object.local.setMatrix(glm::inverse(parentWorld) * oldWorld))
            return false;
    }
    object.parent_ = parent;
    return true;
}

glm::mat4 Scene::worldTransform(Entity entity) const
{
    glm::mat4 world(1.0f);
    while (entity)
    {
        const auto& object = get(entity);
        world = object.local.matrix() * world;
        entity = object.parent();
    }
    return world;
}

void Scene::update(float deltaTime)
{
    for (auto& [id, object] : objects_)
        if (object.playing_)
        {
            const auto& scene = *object.model_.scene;
            const auto& clip = scene.clips[object.clip_];
            object.time_ = std::fmod(object.time_ + deltaTime, clip.duration);
            evaluatePose(scene, clip, object.time_, object.pose_);
        }
}

std::vector<ModelInstance> Scene::instances(Entity selected) const
{
    std::vector<ModelInstance> result;
    result.reserve(objects_.size());
    for (const auto& [entity, object] : objects_)
        result.push_back({object.model(), entity.id, worldTransform(entity), entity == selected,
                          object.pose(), object.materialVariant});
    return result;
}
