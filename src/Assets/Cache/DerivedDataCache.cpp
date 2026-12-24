#include "DerivedDataCache.h"
#include "Core/FileIO.h"
#include <format>
#include <fstream>
#include <xxhash.h>

namespace
{
// Local, rebuildable data. Increment this version when the record layout changes.
constexpr uint32_t recordMagic = 0x4344444b; // KDDC
constexpr uint32_t recordVersion = 1;
struct Header
{
    uint32_t magic = recordMagic;
    uint32_t version = recordVersion;
    CacheKey::Hash key;
    uint64_t size;
    uint64_t checksum;
};
static_assert(sizeof(Header) == 40);
} // namespace

std::filesystem::path DerivedDataCache::file(const CacheKey& key) const
{
    return directory_ / key.bucket / std::format("{:016x}{:016x}.bin", key.hash[1], key.hash[0]);
}

std::optional<std::string> DerivedDataCache::read(const CacheKey& key, size_t maxBytes) const
{
    if (directory_.empty())
        return {};
    std::ifstream input(file(key), std::ios::binary | std::ios::ate);
    if (!input)
        return {};
    const std::streamoff size = input.tellg();
    if (size < static_cast<std::streamoff>(sizeof(Header)))
        return {};
    input.seekg(0);
    Header header{};
    if (!input.read(reinterpret_cast<char*>(&header), sizeof(header)) ||
        header.magic != recordMagic || header.version != recordVersion || header.key != key.hash ||
        header.size > maxBytes || header.size != static_cast<uint64_t>(size) - sizeof(Header))
        return {};

    std::string data(static_cast<size_t>(header.size), '\0');
    if (!input.read(data.data(), data.size()) ||
        XXH3_64bits(data.data(), data.size()) != header.checksum)
        return {};
    return data;
}

bool DerivedDataCache::write(const CacheKey& key, std::string_view bytes) const
{
    if (directory_.empty())
        return false;
    try
    {
        const auto path = file(key);
        std::filesystem::create_directories(path.parent_path());
        const Header header{.key = key.hash,
                            .size = bytes.size(),
                            .checksum = XXH3_64bits(bytes.data(), bytes.size())};
        writeFileAtomically(path,
                            [&](std::ostream& output)
                            {
                                output.write(reinterpret_cast<const char*>(&header),
                                             sizeof(header));
                                output.write(bytes.data(), bytes.size());
                            });
        return true;
    }
    catch (const std::exception&)
    {
        return false; // Read-only projects and full disks must still be usable.
    }
}
