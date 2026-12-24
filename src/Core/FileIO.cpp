#include "FileIO.h"
#include <chrono>
#include <fstream>

namespace fs = std::filesystem;

void writeTextFile(const fs::path& path, std::string_view text)
{
    // Finish writing beside the destination before replacing a previous save.
    auto temp = path;
    temp +=
        "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";
    try
    {
        std::ofstream output;
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.open(temp, std::ios::binary);
        output << text;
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
