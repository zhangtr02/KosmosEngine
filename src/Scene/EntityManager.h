#pragma once

#include "Core/Entity.h"
#include <map>
#include <string>

class EntityManager
{
  public:
    Entity create(std::string name);
    void destroy(Entity entity) { names_.erase(entity); }
    bool isAlive(Entity entity) const { return names_.contains(entity); }
    const std::string& name(Entity entity) const { return names_.at(entity); }
    auto begin() const { return names_.begin(); }
    auto end() const { return names_.end(); }
    auto size() const { return names_.size(); }
    bool empty() const { return names_.empty(); }

  private:
    uint32_t nextId_ = 1;
    std::map<Entity, std::string> names_;
};
