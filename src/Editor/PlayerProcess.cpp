#include "PlayerProcess.h"
#include "Core/ResourcePath.h"

#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

PlayerProcess::~PlayerProcess()
{
#ifdef _WIN32
    if (handle_)
        CloseHandle(handle_);
#endif
}

void PlayerProcess::launch(const std::filesystem::path& scene, const std::filesystem::path& project)
{
#ifdef _WIN32
    if (running())
        throw std::logic_error("Standalone game is already running.");
    const auto player = executableDirectory() / "KosmosPlayer.exe";
    if (!std::filesystem::is_regular_file(player))
        throw std::runtime_error("KosmosPlayer.exe is missing from the editor directory.");
    if (!std::filesystem::is_regular_file(scene))
        throw std::runtime_error("Scene file missing. Save the scene and try again.");

    // Launch directly without a shell. Both paths can contain spaces and Unicode.
    auto command = L"\"" + player.wstring() + L"\" ";
    if (!project.empty())
        command += L"\"" + project.wstring() + L"\" --scene ";
    command += L"\"" + std::filesystem::absolute(scene).wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(player.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &startup, &process))
        throw std::system_error(GetLastError(), std::system_category(), "Launch KosmosPlayer");
    CloseHandle(process.hThread);
    handle_ = process.hProcess;
#else
    throw std::runtime_error("Launching the standalone player from the editor requires Windows.");
#endif
}

std::optional<unsigned long> PlayerProcess::pollExitCode()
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
