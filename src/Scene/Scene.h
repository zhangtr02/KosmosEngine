#pragma once

#include "SceneInstances.h"
#include "SceneRenderSettings.h"
#include <compare>
#include <map>
#include <optional>
#include <vector>

// IDs are never reused within a scene, even while a GPU pick is in flight.
struct Entity
{
    uint32_t id = 0;
    explicit operator bool() const { return id != 0; }
    auto operator<=>(const Entity&) const = default;
};

struct Transform
{
    glm::vec3 position{0.0f};
    glm::vec3 rotation{0.0f}; // Local Euler angles in degrees, as edited by the gizmo.
    glm::vec3 scale{1.0f};
    glm::vec3 skew{0.0f}; // Reparenting under a non-uniform scale can introduce shear.

    glm::mat4 matrix() const;
    bool setMatrix(const glm::dmat4& matrix);
    bool operator==(const Transform&) const = default;
};

class ModelComponent
{
  public:
    explicit ModelComponent(ModelHandle model);

    uint32_t materialVariant = defaultMaterialVariant;

    const ModelHandle& asset() const { return model_; }
    const ModelPose* pose() const { return pose_.world.empty() ? nullptr : &pose_; }
    const Aabb& bounds() const { return pose() ? pose_.bounds : model_.bounds; }

    size_t clip() const { return clip_; }
    float time() const { return time_; }
    bool playing() const { return playing_; }
    void playClip(size_t index);
    void setPlaying(bool play);
    void seek(float time);
    void resetAnimation();
    void update(float deltaTime);

  private:
    ModelHandle model_;
    ModelPose pose_;
    size_t clip_ = 0;
    float time_ = 0.0f;
    bool playing_ = false;
};

struct LightComponent
{
    enum class Type
    {
        Point,
        Spot
    };
    Type type = Type::Point;
    glm::vec3 color{1.0f};
    float intensity = 8000.0f; // Candela.
    float range = 1.0f;        // Zero means unlimited.
    float innerAngle = 20.0f;  // Half angles in degrees around local -Z.
    float outerAngle = 30.0f;
    bool castsShadows = false;

    PunctualLight parameters() const;
    bool operator==(const LightComponent&) const = default;
};

class SceneObject
{
  public:
    SceneObject(std::string name, std::optional<ModelHandle> asset);

    std::string name;
    std::optional<ModelComponent> model;
    std::optional<LightComponent> light;

    const Transform& local() const { return local_; }
    Entity parent() const { return parent_; }
    const auto& children() const { return children_; }

  private:
    friend class Scene;
    void setLocal(const Transform& local);
    void updateWorld(const SceneObject* parent) const;

    Entity parent_;
    std::vector<Entity> children_;
    Transform local_;
    glm::mat4 localMatrix_{1.0f};
    mutable glm::mat4 worldMatrix_{1.0f};
    mutable bool transformDirty_ = false;
};

class Scene
{
  public:
    Scene() = default;
    explicit Scene(const SceneRenderSettings& defaults) : rendering(defaults) {}

    SceneRenderSettings rendering;

    Entity create(std::string name, std::optional<ModelHandle> model = {});
    void destroy(Entity entity);
    const auto& objects() const { return objects_; }
    const auto& roots() const { return roots_; }
    bool hasModels() const;
    bool uses(ModelId model) const;
    SceneObject& get(Entity entity) { return objects_.at(entity); }
    const SceneObject& get(Entity entity) const { return objects_.at(entity); }

    // An empty parent means scene root. Editor drops preserve the world transform.
    bool canParent(Entity child, Entity parent) const;
    bool setParent(Entity child, Entity parent, bool keepWorld = false);
    bool setLocalTransform(Entity entity, const Transform& local);
    glm::mat4 worldTransform(Entity entity) const;
    void update(float deltaTime);

    // The renderer borrows poses until the next scene change.
    SceneInstances instances(Entity selected = {}) const;

  private:
    std::vector<Entity>& childrenOf(Entity parent);
    void transformChanged(Entity entity, SceneObject& object);
    void updateTransforms() const;

    uint32_t nextId_ = 1;
    std::map<Entity, SceneObject> objects_; // Keep submission order independent of parenting.
    std::vector<Entity> roots_;
    mutable std::vector<Entity> dirtyEntities_;
};
