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

ModelComponent::ModelComponent(ModelHandle model) : model_(std::move(model))
{
    if (!model_.scene)
        throw std::invalid_argument("Invalid model component");
    const auto& clips = model_.scene->clips;
    for (size_t i = 0; i < clips.size(); ++i)
        if (clips[i].duration > 0.0f)
        {
            playClip(i);
            break;
        }
}

void ModelComponent::playClip(size_t index)
{
    const auto& animation = model_.scene->clips.at(index);
    clip_ = index;
    time_ = 0.0f;
    playing_ = animation.duration > 0.0f;
    evaluatePose(*model_.scene, animation, time_, pose_);
}

void ModelComponent::setPlaying(bool play)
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

void ModelComponent::seek(float time)
{
    const auto& animation = model_.scene->clips.at(clip_);
    playing_ = false;
    time_ = std::clamp(time, 0.0f, animation.duration);
    evaluatePose(*model_.scene, animation, time_, pose_);
}

void ModelComponent::resetAnimation()
{
    playing_ = false;
    time_ = 0.0f;
    pose_.world.clear();
}

void ModelComponent::update(float deltaTime)
{
    if (!playing_)
        return;
    const auto& clip = model_.scene->clips[clip_];
    time_ = std::fmod(time_ + deltaTime, clip.duration);
    evaluatePose(*model_.scene, clip, time_, pose_);
}

PunctualLight LightComponent::parameters() const
{
    const bool spot = type == Type::Spot;
    return {.node = noParentNode,
            .type = spot ? PunctualLightType::Spot : PunctualLightType::Point,
            .color = color,
            .intensity = intensity,
            .range = range,
            .coneCosines =
                spot ? glm::cos(glm::radians(glm::vec2(innerAngle, outerAngle))) : glm::vec2(0.0f),
            .castsShadows = castsShadows};
}

SceneObject::SceneObject(std::string name, std::optional<ModelHandle> asset) : name(std::move(name))
{
    if (asset)
        model.emplace(std::move(*asset));
}

void SceneObject::setLocal(const Transform& local)
{
    local_ = local;
    localMatrix_ = local.matrix();
}

void SceneObject::updateWorld(const SceneObject* parent) const
{
    worldMatrix_ = parent ? parent->worldMatrix_ * localMatrix_ : localMatrix_;
    transformDirty_ = false;
}

Entity Scene::create(std::string name, std::optional<ModelHandle> model)
{
    if (!nextId_)
        throw std::overflow_error("Scene entity IDs exhausted");
    const Entity entity{nextId_++};
    objects_.try_emplace(entity, std::move(name), std::move(model));
    roots_.push_back(entity);
    return entity;
}

std::vector<Entity>& Scene::childrenOf(Entity parent)
{
    return parent ? get(parent).children_ : roots_;
}

void Scene::destroy(Entity entity)
{
    const auto it = objects_.find(entity);
    if (it == objects_.end())
        return;
    const auto& object = it->second;
    std::erase(childrenOf(object.parent_), entity);
    if (object.transformDirty_)
        std::erase(dirtyEntities_, entity);

    // Direct children become roots with their existing local transforms.
    for (const auto child : object.children_)
    {
        auto& orphan = get(child);
        orphan.parent_ = {};
        roots_.push_back(child);
        transformChanged(child, orphan);
    }
    if (!object.children_.empty())
        std::ranges::sort(roots_);
    objects_.erase(it);
}

bool Scene::hasModels() const
{
    for (const auto& [id, object] : objects_)
        if (object.model)
            return true;
    return false;
}

bool Scene::uses(ModelId model) const
{
    for (const auto& [id, object] : objects_)
        if (object.model && object.model->asset().id == model)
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
    auto local = object.local_;
    if (keepWorld)
    {
        // Solve newParentWorld * newLocal = oldWorld before changing the hierarchy.
        const glm::dmat4 parentWorld(worldTransform(parent));
        if (glm::determinant(parentWorld) == 0.0)
            return false;
        const glm::dmat4 oldWorld(worldTransform(child));
        if (!local.setMatrix(glm::inverse(parentWorld) * oldWorld))
            return false;
    }
    auto& siblings = childrenOf(parent);
    siblings.insert(std::ranges::lower_bound(siblings, child), child);
    std::erase(childrenOf(object.parent_), child);
    object.parent_ = parent;
    if (keepWorld)
        object.setLocal(local);
    transformChanged(child, object);
    return true;
}

bool Scene::setLocalTransform(Entity entity, const Transform& local)
{
    auto& object = get(entity);
    if (object.local_ == local)
        return false;
    object.setLocal(local);
    transformChanged(entity, object);
    return true;
}

void Scene::transformChanged(Entity entity, SceneObject& object)
{
    // A leaf can update immediately when no ancestor is waiting to be resolved.
    if (object.children_.empty() && dirtyEntities_.empty())
    {
        object.updateWorld(object.parent_ ? &get(object.parent_) : nullptr);
        return;
    }
    if (!object.transformDirty_)
    {
        dirtyEntities_.push_back(entity);
        object.transformDirty_ = true;
    }
}

void Scene::updateTransforms() const
{
    if (dirtyEntities_.empty())
        return;

    // Only directly edited nodes are queued. Resolve each affected subtree parent first.
    std::vector<const SceneObject*> pending;
    for (const auto entity : dirtyEntities_)
    {
        const auto* root = &get(entity);
        if (!root->transformDirty_)
            continue; // Already visited through a dirty ancestor.
        for (Entity p = root->parent_; p;)
        {
            const auto& ancestor = get(p);
            if (ancestor.transformDirty_)
                root = &ancestor;
            p = ancestor.parent_;
        }

        root->updateWorld(root->parent_ ? &get(root->parent_) : nullptr);
        if (!root->children_.empty())
            pending.push_back(root);
        while (!pending.empty())
        {
            const auto* parent = pending.back();
            pending.pop_back();
            for (const auto child : parent->children_)
            {
                const auto& object = get(child);
                object.updateWorld(parent);
                if (!object.children_.empty())
                    pending.push_back(&object);
            }
        }
    }
    dirtyEntities_.clear();
}

glm::mat4 Scene::worldTransform(Entity entity) const
{
    updateTransforms();
    return entity ? get(entity).worldMatrix_ : glm::mat4(1.0f);
}

void Scene::update(float deltaTime)
{
    for (auto& [id, object] : objects_)
        if (object.model)
            object.model->update(deltaTime);
}

SceneInstances Scene::instances(Entity selected) const
{
    updateTransforms();
    SceneInstances result;
    result.models.reserve(objects_.size());
    for (const auto& [entity, object] : objects_)
    {
        if (object.model)
        {
            const auto& model = *object.model;
            const auto& instance =
                result.models.emplace_back(model.asset(), entity.id, object.worldMatrix_,
                                           entity == selected, model.pose(), model.materialVariant);
            // Imported lights follow animated model nodes as well as the entity transform.
            for (const auto& light : instance.model.scene->lights)
                if (instance.nodeVisible(light.node))
                    result.lights.push_back({light, instance.nodeTransform(light.node)});
        }
        if (object.light)
            result.lights.push_back({object.light->parameters(), object.worldMatrix_});
    }
    return result;
}
