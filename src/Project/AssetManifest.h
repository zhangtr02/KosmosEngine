#pragma once
#include <filesystem>
#include <map>
#include <string>
#include <vector>

struct AssetManifest
{
    struct Model
    {
        std::string geometry;
        std::string physics;
    };
    std::string name;
    std::string mainScene;
    std::vector<std::string> scenes;
    std::map<std::string, Model, std::less<>> models;

    void save(const std::filesystem::path& file) const;
    static AssetManifest load(const std::filesystem::path& file);
};
