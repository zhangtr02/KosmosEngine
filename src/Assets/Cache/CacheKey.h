#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>

struct CacheKey
{
    using Hash = std::array<uint64_t, 2>;

    // Each field is hashed separately, so field boundaries are part of the key.
    CacheKey(std::string bucket, std::initializer_list<std::span<const std::byte>> fields);
    const std::string bucket;
    Hash hash;
};
