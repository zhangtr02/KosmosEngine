#include "CookedFile.h"
#include "Cache/CacheKey.h"
#include "Core/FileIO.h"
#include <format>
#include <fstream>

namespace fs = std::filesystem;

namespace
{
std::string contentId(uint64_t version, std::string_view bytes)
{
    const CacheKey key("Cooked",
                       {std::as_bytes(std::span(&version, 1)), std::as_bytes(std::span(bytes))});
    return std::format("{:016x}{:016x}", key.hash[1], key.hash[0]);
}
} // namespace

fs::path CookedFile::path(const fs::path& directory, std::string_view id)
{
    if (id.size() != 32 || id.find_first_not_of("0123456789abcdef") != id.npos)
        throw std::runtime_error("Invalid cooked asset ID");
    return directory / (std::string(id) + ".bin");
}

std::string CookedFile::write(const fs::path& directory, uint64_t version, std::string_view data)
{
    auto id = contentId(version, data);
    const auto file = path(directory, id);
    // A cook writes into a fresh staging directory, so existing payloads are duplicates.
    if (!fs::exists(file))
        writeFileAtomically(file,
                            [&](std::ostream& out)
                            {
                                out.write(data.data(), data.size());
                            });
    return id;
}

std::string CookedFile::read(const fs::path& file, uint64_t version, size_t limit)
{
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    const std::streamoff size = input.tellg();
    if (size <= 0 || uint64_t(size) > limit)
        throw std::runtime_error("Missing or invalid cooked asset: " + pathUtf8(file));
    std::string data(static_cast<size_t>(size), '\0');
    input.seekg(0);
    if (!input.read(data.data(), size) || contentId(version, data) != file.stem().string())
        throw std::runtime_error("Corrupt or incompatible cooked asset: " + pathUtf8(file));
    return data;
}
