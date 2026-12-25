#pragma once

#include <compare>
#include <cstdint>

// IDs are never reused within a scene, even while a GPU pick is in flight.
struct Entity
{
    uint32_t id = 0;
    explicit operator bool() const { return id != 0; }
    auto operator<=>(const Entity&) const = default;
};
