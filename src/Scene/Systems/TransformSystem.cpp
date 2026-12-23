#include "TransformSystem.h"
#include <algorithm>
#include <glm/matrix.hpp>

void TransformComponent::setLocal(const Transform& local)
{
    local_ = local;
    localMatrix_ = local.matrix();
}

void TransformComponent::updateWorld(const TransformComponent* parent) const
{
    worldMatrix_ = parent ? parent->worldMatrix_ * localMatrix_ : localMatrix_;
    dirty_ = false;
}

void TransformSystem::create(Entity entity)
{
    nodes_.try_emplace(entity);
    roots_.push_back(entity);
}

std::vector<Entity>& TransformSystem::mutableChildren(Entity parent)
{
    return parent ? nodes_.at(parent).children_ : roots_;
}

void TransformSystem::destroy(Entity entity)
{
    const auto it = nodes_.find(entity);
    if (it == nodes_.end())
        return;
    const auto& node = it->second;
    std::erase(mutableChildren(node.parent_), entity);
    if (node.dirty_)
        std::erase(dirtyEntities_, entity);

    // Direct children become roots with their existing local transforms.
    for (const auto child : node.children_)
    {
        auto& orphan = nodes_.at(child);
        orphan.parent_ = {};
        roots_.push_back(child);
        onTransformChanged(child, orphan);
    }
    if (!node.children_.empty())
        std::ranges::sort(roots_);
    nodes_.erase(it);
}

bool TransformSystem::canSetParent(Entity child, Entity parent) const
{
    if (!nodes_.contains(child) || (parent && !nodes_.contains(parent)))
        return false;
    for (Entity ancestor = parent; ancestor; ancestor = nodes_.at(ancestor).parent_)
        if (ancestor == child)
            return false;
    return true;
}

bool TransformSystem::setParent(Entity child, Entity parent, bool keepWorldTransform)
{
    if (!canSetParent(child, parent))
        return false;
    auto& node = nodes_.at(child);
    if (node.parent_ == parent)
        return true;
    auto local = node.local_;
    if (keepWorldTransform)
    {
        // Solve newParentWorld * newLocal = oldWorld before changing the hierarchy.
        const glm::dmat4 parentWorld(world(parent));
        if (glm::determinant(parentWorld) == 0.0)
            return false;
        const glm::dmat4 oldWorld(world(child));
        if (!local.setMatrix(glm::inverse(parentWorld) * oldWorld))
            return false;
    }
    auto& siblings = mutableChildren(parent);
    siblings.insert(std::ranges::lower_bound(siblings, child), child);
    std::erase(mutableChildren(node.parent_), child);
    node.parent_ = parent;
    if (keepWorldTransform)
        node.setLocal(local);
    onTransformChanged(child, node);
    return true;
}

bool TransformSystem::setLocal(Entity entity, const Transform& local)
{
    auto& node = nodes_.at(entity);
    if (node.local_ == local)
        return false;
    node.setLocal(local);
    onTransformChanged(entity, node);
    return true;
}

void TransformSystem::onTransformChanged(Entity entity, TransformComponent& node)
{
    // A leaf can update immediately when no ancestor is waiting to be resolved.
    if (node.children_.empty() && dirtyEntities_.empty())
    {
        node.updateWorld(node.parent_ ? &nodes_.at(node.parent_) : nullptr);
        return;
    }
    if (!node.dirty_)
    {
        dirtyEntities_.push_back(entity);
        node.dirty_ = true;
    }
}

void TransformSystem::update() const
{
    if (dirtyEntities_.empty())
        return;

    // Only directly edited nodes are queued. Resolve each affected subtree parent first.
    std::vector<const TransformComponent*> pending;
    for (const auto entity : dirtyEntities_)
    {
        const auto* root = &nodes_.at(entity);
        if (!root->dirty_)
            continue; // Already visited through a dirty ancestor.
        for (Entity p = root->parent_; p;)
        {
            const auto& ancestor = nodes_.at(p);
            if (ancestor.dirty_)
                root = &ancestor;
            p = ancestor.parent_;
        }

        root->updateWorld(root->parent_ ? &nodes_.at(root->parent_) : nullptr);
        if (!root->children_.empty())
            pending.push_back(root);
        while (!pending.empty())
        {
            const auto* parent = pending.back();
            pending.pop_back();
            for (const auto child : parent->children_)
            {
                const auto& node = nodes_.at(child);
                node.updateWorld(parent);
                if (!node.children_.empty())
                    pending.push_back(&node);
            }
        }
    }
    dirtyEntities_.clear();
}

glm::mat4 TransformSystem::world(Entity entity) const
{
    update();
    return entity ? nodes_.at(entity).worldMatrix_ : glm::mat4(1.0f);
}
