#pragma once

#include "Scene/Components/TransformComponent.h"
#include <unordered_map>

// Every entity has one transform. Scene alone adds or removes hierarchy nodes.
class TransformSystem
{
  public:
    const Transform& local(Entity entity) const { return nodes_.at(entity).local_; }
    const glm::mat4& localMatrix(Entity entity) const { return nodes_.at(entity).localMatrix_; }
    glm::mat4 world(Entity entity) const;
    Entity parent(Entity entity) const { return nodes_.at(entity).parent_; }
    const auto& children(Entity entity) const { return nodes_.at(entity).children_; }
    const auto& roots() const { return roots_; }
    bool canSetParent(Entity child, Entity parent) const;
    bool setParent(Entity child, Entity parent, bool keepWorldTransform = false);
    bool setLocal(Entity entity, const Transform& local);
    void update() const;

  private:
    friend class Scene;
    void create(Entity entity);
    void destroy(Entity entity);
    std::vector<Entity>& mutableChildren(Entity parent);
    void onTransformChanged(Entity entity, TransformComponent& node);

    // Traversal order comes from roots and children, never from this lookup table.
    struct EntityHash
    {
        size_t operator()(Entity entity) const noexcept { return entity.id; }
    };
    std::unordered_map<Entity, TransformComponent, EntityHash> nodes_;
    std::vector<Entity> roots_;
    mutable std::vector<Entity> dirtyEntities_;
};
