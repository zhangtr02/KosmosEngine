#include "EntityManager.h"
#include <stdexcept>
#include <utility>

Entity EntityManager::create(std::string name)
{
    if (!nextId_)
        throw std::overflow_error("Scene entity IDs exhausted");
    const Entity entity{nextId_++};
    names_.emplace(entity, std::move(name));
    return entity;
}
