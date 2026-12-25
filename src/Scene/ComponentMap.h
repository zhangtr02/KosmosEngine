#pragma once

#include "Core/Entity.h"
#include <map>
#include <stdexcept>
#include <utility>

// Each entity can have at most one component of this type. Iterate in entity ID order.
template <typename T> class ComponentMap
{
  public:
    template <typename... Args> T& emplace(Entity entity, Args&&... args)
    {
        auto [it, inserted] = entries_.try_emplace(entity, std::forward<Args>(args)...);
        if (!inserted)
            throw std::logic_error("Component already exists");
        return it->second;
    }
    void remove(Entity entity) { entries_.erase(entity); }
    T* tryGet(Entity entity)
    {
        auto it = entries_.find(entity);
        return it == entries_.end() ? nullptr : &it->second;
    }
    const T* tryGet(Entity entity) const
    {
        auto it = entries_.find(entity);
        return it == entries_.end() ? nullptr : &it->second;
    }
    auto begin() { return entries_.begin(); }
    auto end() { return entries_.end(); }
    auto begin() const { return entries_.begin(); }
    auto end() const { return entries_.end(); }
    auto size() const { return entries_.size(); }
    bool empty() const { return entries_.empty(); }

  private:
    std::map<Entity, T> entries_;
};
