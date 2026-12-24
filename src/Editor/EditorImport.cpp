#include "Assets/AssetPath.h"
#include "Editor.h"

#include <GLFW/glfw3.h>
#include <iterator>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <commdlg.h>
#endif

namespace fs = std::filesystem;

namespace
{
const char* importStageLabel(ImportStage stage)
{
    switch (stage)
    {
    case ImportStage::Reading:
        return "Reading model data";
    case ImportStage::BuildingMeshes:
        return "Building meshes";
    case ImportStage::GeneratingTangents:
        return "Generating tangents";
    case ImportStage::ReadingAnimation:
        return "Reading animation clips";
    case ImportStage::UploadingGeometry:
        return "Uploading geometry";
    case ImportStage::UploadingTextures:
        return "Uploading textures";
    case ImportStage::Finalizing:
        return "Finalizing asset";
    }
    return "Working";
}
} // namespace

fs::path Editor::chooseFile(FileAction action)
{
#ifdef _WIN32
    wchar_t filename[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = glfwGetWin32Window(window_);
    dialog.lpstrFile = filename;
    dialog.nMaxFile = static_cast<DWORD>(std::size(filename));
    const bool project = action == FileAction::NewProject || action == FileAction::OpenProject;
    const bool save = action == FileAction::SaveAs || action == FileAction::NewProject;
    const bool model = action == FileAction::Import;
    fs::path initial;
    if (!project && engine_.project())
    {
        initial = engine_.project().assetsDirectory();
        const auto preferred = initial / (model ? "Models" : "Scenes");
        if (fs::is_directory(preferred))
            initial = preferred;
        dialog.lpstrInitialDir = initial.c_str();
    }
    if (project)
    {
        dialog.lpstrTitle = save ? L"New Project" : L"Open Project";
        dialog.lpstrFilter = L"Kosmos Project (*.kproject)\0*.kproject\0";
        dialog.lpstrDefExt = L"kproject";
    }
    else
    {
        dialog.lpstrTitle = model ? L"Import Model" : save ? L"Save Scene As" : L"Open Scene";
        dialog.lpstrFilter = model ? L"Models (*.gltf, *.glb, *.fbx)\0*.gltf;*.glb;*.fbx\0"
                                   : L"Kosmos Scene (*.kosmos)\0*.kosmos\0";
        dialog.lpstrDefExt = model ? nullptr : L"kosmos";
    }
    dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!save)
        dialog.Flags |= OFN_FILEMUSTEXIST;
    else if (!project)
        dialog.Flags |= OFN_OVERWRITEPROMPT;
    if (save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog))
        return filename;
    if (const auto error = CommDlgExtendedError())
        throw std::runtime_error("Cannot open file picker (error " + std::to_string(error) + ")");
    return {};
#else
    (void)action;
    throw std::runtime_error("The file picker requires Windows.");
#endif
}

void Editor::chooseImportFile(FileAction action)
{
    if (assetLoader_.isLoading())
        return;
    try
    {
        const auto source = chooseFile(action);
        if (!source.empty())
            beginImport(action, source);
    }
    catch (const std::exception& error)
    {
        notifications_.show(NotificationType::Error, "File picker failed", error.what());
    }
}

void Editor::beginImport(FileAction action, const fs::path& source)
{
    const bool opening = action != FileAction::Import;
    const auto cancel = [this]
    {
        assetLoader_.cancel();
    };
    importNotice_ = notifications_.progress(opening ? "Opening scene" : "Importing model",
                                            pathUtf8(source.filename()), cancel);
    try
    {
        if (opening)
        {
            auto project = engine_.project();
            if (action == FileAction::Open)
            {
                if (!project.containsAsset(source))
                {
                    if (auto owner = Project::forScene(source))
                        project = std::move(owner);
                }
                openingScene_ = source;
            }
            else
            {
                project = action == FileAction::NewProject ? Project::create(source)
                                                           : Project::open(source);
                openingScene_ = project.mainScene();
                if (openingScene_.empty() || !fs::is_regular_file(openingScene_))
                {
                    const bool missing = !openingScene_.empty();
                    replaceScene({Scene(renderer_.sceneDefaults()), {}}, {}, std::move(project));
                    finishImport(missing ? NotificationType::Warning : NotificationType::Success,
                                 missing ? "Main scene missing" : "Project ready");
                    return;
                }
            }
            assetLoader_.openScene(openingScene_, std::move(project));
        }
        else if (const auto* asset = assets_.find(source))
        {
            selectedAsset_ = asset->id();
            filter_[0] = '\0';
            finishImport(NotificationType::Info, "Already imported");
        }
        else
            assetLoader_.importModel(source, engine_.project());
    }
    catch (const std::exception& error)
    {
        finishImport(NotificationType::Error, opening ? "Open scene failed" : "Import failed",
                     error.what());
    }
}

void Editor::finishImport(NotificationType type, const char* title, const char* error)
{
    notifications_.finish(importNotice_, type, title, error);
    openingScene_.clear();
    importNotice_ = 0;
}

void Editor::pollImport()
{
    if (!assetLoader_.isLoading())
        return;

    const bool opening = !openingScene_.empty();
    try
    {
        auto result = assetLoader_.poll();
        if (!result)
        {
            if (!assetLoader_.isCanceling())
                notifications_.update(importNotice_, importStageLabel(assetLoader_.stage()));
            return;
        }
        if (result->canceled)
            finishImport(NotificationType::Info,
                         opening ? "Open scene canceled" : "Import canceled");
        else if (result->document)
        {
            replaceScene(std::move(*result->document), openingScene_, std::move(result->project));
            finishImport(NotificationType::Success, "Scene opened");
        }
        else
        {
            selectedAsset_ = result->modelId;
            filter_[0] = '\0';
            finishImport(NotificationType::Success, "Import complete");
        }
    }
    catch (const std::exception& error)
    {
        finishImport(NotificationType::Error, opening ? "Open scene failed" : "Import failed",
                     error.what());
    }
}
