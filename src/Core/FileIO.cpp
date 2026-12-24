#include "FileIO.h"
#include <chrono>
#include <fstream>
#include <random>

namespace fs = std::filesystem;

void writeFileAtomically(const fs::path& path, const std::function<void(std::ostream&)>& write)
{
    // Finish writing beside the destination before replacing a previous save.
    auto temp = path;
    // An editor and its player can publish the same cache key concurrently.
    temp += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
            "." + std::to_string(std::random_device{}()) + ".tmp";
    try
    {
        std::ofstream output;
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.open(temp, std::ios::binary);
        write(output);
        output.close();
        fs::rename(temp, path);
    }
    catch (...)
    {
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
}

void writeTextFile(const fs::path& path, std::string_view text)
{
    writeFileAtomically(path,
                        [text](std::ostream& output)
                        {
                            output << text;
                        });
}
