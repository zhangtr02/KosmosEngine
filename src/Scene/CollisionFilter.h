#pragma once

#include <cstdint>

struct CollisionFilter
{
    uint32_t layer = 1;
    uint32_t mask = 1;

    bool detects(const CollisionFilter& other) const { return (mask & other.layer) != 0; }
    bool operator==(const CollisionFilter&) const = default;
};
