#pragma once

#include "Math/Transform.h"
#include "Scene/Entity.h"
#include <vector>

class TransformComponent
{
    friend class TransformSystem;
    void setLocal(const Transform& local);
    void updateWorld(const TransformComponent* parent) const;

    Entity parent_;
    std::vector<Entity> children_;
    Transform local_;
    glm::mat4 localMatrix_{1.0f};
    mutable glm::mat4 worldMatrix_{1.0f};
    mutable bool dirty_ = false;
};
