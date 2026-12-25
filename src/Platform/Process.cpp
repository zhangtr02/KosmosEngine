#include "Process.h"

#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

Process::~Process()
{
#ifdef _WIN32
    if (handle_)
        CloseHandle(handle_);
#endif
}

void Process::launch(const std::filesystem::path& executable,
                     const std::vector<std::filesystem::path>& arguments)
{
#ifdef _WIN32
    if (running())
        throw std::logic_error("Process is already running.");
    // Quote each argument using the Windows C runtime's escaping rules.
    auto command = L"\"" + executable.wstring() + L"\"";
    for (const auto& argument : arguments)
    {
        command += L" \"";
        size_t slashes = 0;
        for (wchar_t c : argument.native())
        {
            if (c == L'\\')
            {
                ++slashes;
                continue;
            }
            command.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
            command += c;
            slashes = 0;
        }
        command.append(2 * slashes, L'\\');
        command += L'"';
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
        throw std::system_error(GetLastError(), std::system_category(), "Launch process");
    CloseHandle(process.hThread);
    handle_ = process.hProcess;
#else
    throw std::runtime_error("Launching a process requires Windows.");
#endif
}

std::optional<unsigned long> Process::pollExitCode()
{
#ifdef _WIN32
    if (handle_ && WaitForSingleObject(handle_, 0) == WAIT_OBJECT_0)
    {
        DWORD code = 0;
        GetExitCodeProcess(handle_, &code);
        CloseHandle(handle_);
        handle_ = nullptr;
        return code;
    }
#endif
    return {};
}
