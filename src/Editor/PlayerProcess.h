#pragma once

#include <filesystem>
#include <optional>

// The editor observes one standalone game. Closing the editor leaves the game running.
class PlayerProcess
{
  public:
    PlayerProcess() = default;
    ~PlayerProcess();
    PlayerProcess(const PlayerProcess&) = delete;
    PlayerProcess& operator=(const PlayerProcess&) = delete;

    void launch(const std::filesystem::path& scene, const std::filesystem::path& project);
    bool running() const { return handle_ != nullptr; }
    std::optional<unsigned long> pollExitCode();

  private:
    void* handle_ = nullptr;
};
