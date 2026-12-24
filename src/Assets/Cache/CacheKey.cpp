#include "CacheKey.h"
#include <stdexcept>
#include <utility>
#include <vector>
#include <xxhash.h>

CacheKey::CacheKey(std::string name, std::initializer_list<std::span<const std::byte>> fields)
    : bucket(std::move(name))
{
    constexpr auto validChars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    if (bucket.empty() || bucket.find_first_not_of(validChars) != std::string::npos)
        throw std::invalid_argument("Invalid cache bucket");

    std::vector<XXH128_hash_t> hashes;
    hashes.reserve(fields.size() + 1);
    hashes.push_back(XXH3_128bits(bucket.data(), bucket.size()));
    for (auto field : fields)
        hashes.push_back(XXH3_128bits(field.data(), field.size()));
    const auto digest = XXH3_128bits(hashes.data(), hashes.size() * sizeof(XXH128_hash_t));
    hash = {digest.low64, digest.high64};
}
