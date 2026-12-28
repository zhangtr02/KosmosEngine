#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct AssetManifest;

// A default-constructed project keeps the standalone scene workflow.
class Project
{
  public:
    static Project create(const std::filesystem::path& file);
    static Project open(const std::filesystem::path& file);
    static Project openCooked(const std::filesystem::path& manifest);
    const AssetManifest* manifest() const { return manifest_.get(); }
    static Project forScene(const std::filesystem::path& scene);

    explicit operator bool() const { return !file_.empty(); }
    const std::filesystem::path& file() const { return file_; }
    const std::string& name() const { return name_; }
    const std::filesystem::path& mainScene() const { return mainScene_; }
    std::filesystem::path root() const { return file_.parent_path(); }
    std::filesystem::path assetsDirectory() const;
    // Writable generated files stay outside cooked content and standalone scenes.
    std::filesystem::path dataDirectory() const;
    std::filesystem::path cacheDirectory() const;
    std::vector<std::filesystem::path> findScenes() const;
    void setMainScene(const std::filesystem::path& scene);

    // Keep res:// as text until resolution. Filesystem paths can collapse its double slash.
    std::filesystem::path resolve(std::string_view reference,
                                  const std::filesystem::path& base) const;
    std::string reference(const std::filesystem::path& file,
                          const std::filesystem::path& base) const;
    bool containsAsset(const std::filesystem::path& file) const;

  private:
    void save(const std::filesystem::path& mainScene) const;
    std::shared_ptr<const AssetManifest> manifest_;
    std::filesystem::path file_;
    std::string name_;
    std::filesystem::path mainScene_;
};
