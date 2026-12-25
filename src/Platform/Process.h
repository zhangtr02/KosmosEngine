#pragma once

#include <filesystem>
#include <optional>
#include <vector>

// Closing the handle leaves the child process running.
class Process
{
  public:
    Process() = default;
    ~Process();
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    void launch(const std::filesystem::path& executable,
                const std::vector<std::filesystem::path>& arguments);
    bool running() const { return handle_ != nullptr; }
    std::optional<unsigned long> pollExitCode();

  private:
    void* handle_ = nullptr;
};
