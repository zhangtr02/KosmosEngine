#include "ResourcePath.h"
#include <cstdlib>
#include <stdexcept>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace
{
std::filesystem::path executablePath()
{
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    const auto size = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!size || size == buffer.size())
        throw std::runtime_error("Cannot locate executable");
    buffer.resize(size);
    return buffer;
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0)
        throw std::runtime_error("Cannot locate executable");
    return std::filesystem::canonical(buffer.c_str());
#else
    return std::filesystem::read_symlink("/proc/self/exe");
#endif
}
} // namespace

const std::filesystem::path& executableDirectory()
{
    static const auto directory = executablePath().parent_path();
    return directory;
}

std::filesystem::path userCacheDirectory()
{
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    const auto size =
        GetEnvironmentVariableW(L"LOCALAPPDATA", buffer.data(), static_cast<DWORD>(buffer.size()));
    if (size && size < buffer.size())
        return buffer.substr(0, size);
#else
    if (const auto* local = std::getenv("XDG_CACHE_HOME"); local && *local)
        return local;
    if (const auto* home = std::getenv("HOME"); home && *home)
        return std::filesystem::path(home) / ".cache";
#endif
    return std::filesystem::temp_directory_path();
}
