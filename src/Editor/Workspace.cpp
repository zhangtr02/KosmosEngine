#include "Workspace.h"
#include "Assets/AssetPath.h"
#include "Cooking/AssetCooker.h"
#include "Platform/FileDialogs.h"
#include "Runtime/Engine.h"
#include "SceneEditing.h"
#include <chrono>
#include <stdexcept>
#include <utility>

namespace fs = std::filesystem;

namespace
{
fs::path chooseFile(const Window& window, FileAction action, const Project& project)
{
    if (action == FileAction::OpenProject || action == FileAction::NewProject)
    {
        const bool create = action == FileAction::NewProject;
        return FileDialogs::chooseFile(window, {.title = create ? "New Project" : "Open Project",
                                                .description = "Kosmos Project (*.kproject)",
                                                .pattern = "*.kproject",
                                                .extension = "kproject",
                                                .save = create,
                                                .confirmOverwrite = false});
    }
    const bool model = action == FileAction::ImportModel;
    fs::path initial;
    if (project)
    {
        initial = project.assetsDirectory();
        const auto preferred = initial / (model ? "Models" : "Scenes");
        if (fs::is_directory(preferred))
            initial = preferred;
    }
    if (model)
        return FileDialogs::chooseFile(window, {.title = "Import Model",
                                                .description = "Models (*.gltf, *.glb, *.fbx)",
                                                .pattern = "*.gltf;*.glb;*.fbx",
                                                .directory = initial});
    const bool save = action == FileAction::SaveSceneAs;
    return FileDialogs::chooseFile(window, {.title = save ? "Save Scene As" : "Open Scene",
                                            .description = "Kosmos Scene (*.kosmos)",
                                            .pattern = "*.kosmos",
                                            .extension = "kosmos",
                                            .directory = initial,
                                            .save = save});
}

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

Workspace::Workspace(Window& window, Engine& engine, SceneEditing& editing,
                     NotificationManager& notifications)
    : window_(window), engine_(engine), editing_(editing), notifications_(notifications)
{
}

Workspace::~Workspace()
{
    engine_.assetLoader().cancel();
    if (cookJob_.valid())
        cookJob_.wait();
}

const Project& Workspace::project() const { return engine_.project(); }

bool Workspace::loading() const { return engine_.assetLoader().isLoading(); }

bool Workspace::modified() const { return editing_.modified(); }

void Workspace::request(FileAction action, fs::path path)
{
    pendingFile_ = {action, std::move(path)};
}

bool Workspace::executeRequest(const EditorCameraState& camera)
{
    const auto request = std::exchange(pendingFile_, {});
    const auto action = request.action;
    if (action == FileAction::SaveScene || action == FileAction::SaveSceneAs)
        saveScene(camera, action == FileAction::SaveSceneAs);
    else if (action == FileAction::CookContent)
        beginCook();
    else if (action == FileAction::NewScene || action == FileAction::CloseProject)
        replaceScene({Scene(engine_.renderer().sceneDefaults()), {}}, {},
                     action == FileAction::NewScene ? engine_.project() : Project{});
    else if (action == FileAction::OpenScene || action == FileAction::OpenProject ||
             action == FileAction::NewProject || action == FileAction::ImportModel)
    {
        if (request.path.empty())
            chooseImportFile(action);
        else
            beginImport(action, request.path);
    }
    return action != FileAction::Exit;
}

void Workspace::update()
{
    pollImport();
    pollCook();
}

Workspace::Changes Workspace::takeChanges() { return std::exchange(changes_, {}); }

void Workspace::cancelImport() { engine_.assetLoader().cancel(); }

bool Workspace::needsConfirmation() const
{
    const auto action = pending();
    return modified() && action != FileAction::None && action != FileAction::SaveScene &&
           action != FileAction::SaveSceneAs && action != FileAction::ImportModel;
}

void Workspace::replaceScene(SceneDocument document, fs::path path, Project project)
{
    const bool projectChanged = project.file() != engine_.project().file();
    engine_.replaceScene(std::move(document.scene), std::move(project));
    scenePath_ = std::move(path);
    editing_.markSaved();
    changes_.loadedCamera = document.editorCamera;
    changes_.projectChanged = projectChanged;
}

void Workspace::setMainScene()
{
    try
    {
        engine_.setMainScene(scenePath_);
        notifications_.show(NotificationType::Success, "Main scene set",
                            pathUtf8(scenePath_.filename()));
    }
    catch (const std::exception& error)
    {
        notifications_.show(NotificationType::Error, "Set main scene failed", error.what());
    }
}

bool Workspace::saveScene(const EditorCameraState& camera, bool saveAs)
{
    try
    {
        const auto path = saveAs || scenePath_.empty()
                              ? chooseFile(window_, FileAction::SaveSceneAs, engine_.project())
                              : scenePath_;
        if (path.empty())
            return false;
        if (fileExtension(path) != ".kosmos")
            throw std::runtime_error("Save scenes with a .kosmos extension");
        // A standalone copy outside Assets must remain loadable without a project.
        const auto& project = engine_.project();
        const bool inProject = project.containsAsset(path);
        const auto paths = inProject ? project : Project{};
        const auto directory = fs::absolute(path).parent_path();
        SceneSerializer::save(editing_.scene(), camera, path,
                              [&](const ModelHandle& model)
                              {
                                  if (const auto* asset = engine_.assets().find(model.id))
                                      return paths.reference(asset->source, directory);
                                  throw std::runtime_error("Missing model source for scene object");
                              });
        scenePath_ = path;
        changes_.saved = true;
        editing_.markSaved();
        notifications_.show(NotificationType::Success, "Scene saved", pathUtf8(path.filename()));
        if (inProject && project.mainScene().empty())
            setMainScene();
        return true;
    }
    catch (const std::exception& error)
    {
        notifications_.show(NotificationType::Error, "Save scene failed", error.what());
        return false;
    }
}

void Workspace::chooseImportFile(FileAction action)
{
    if (engine_.assetLoader().isLoading())
        return;
    try
    {
        const auto source = chooseFile(window_, action, engine_.project());
        if (!source.empty())
            beginImport(action, source);
    }
    catch (const std::exception& error)
    {
        notifications_.show(NotificationType::Error, "File picker failed", error.what());
    }
}

void Workspace::beginImport(FileAction action, const fs::path& source)
{
    const bool opening = action != FileAction::ImportModel;
    const auto cancel = [this]
    {
        cancelImport();
    };
    importNotice_ = notifications_.progress(opening ? "Opening scene" : "Importing model",
                                            pathUtf8(source.filename()), cancel);
    try
    {
        if (opening)
        {
            auto project = engine_.project();
            if (action == FileAction::OpenScene)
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
                    replaceScene({Scene(engine_.renderer().sceneDefaults()), {}}, {},
                                 std::move(project));
                    finishImport(missing ? NotificationType::Warning : NotificationType::Success,
                                 missing ? "Main scene missing" : "Project ready");
                    return;
                }
            }
            engine_.assetLoader().openScene(openingScene_, std::move(project));
        }
        else if (const auto* asset = engine_.assets().find(source))
        {
            changes_.importedAsset = asset->id();
            finishImport(NotificationType::Info, "Already imported");
        }
        else
            engine_.assetLoader().importModel(source, engine_.project());
    }
    catch (const std::exception& error)
    {
        finishImport(NotificationType::Error, opening ? "Open scene failed" : "Import failed",
                     error.what());
    }
}

void Workspace::finishImport(NotificationType type, const char* title, const char* error)
{
    notifications_.finish(importNotice_, type, title, error);
    openingScene_.clear();
    importNotice_ = 0;
}

void Workspace::pollImport()
{
    if (!engine_.assetLoader().isLoading())
        return;

    const bool opening = !openingScene_.empty();
    try
    {
        auto result = engine_.assetLoader().poll();
        if (!result)
        {
            if (!engine_.assetLoader().isCanceling())
                notifications_.update(importNotice_,
                                      importStageLabel(engine_.assetLoader().stage()));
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
            changes_.importedAsset = result->modelId;
            finishImport(NotificationType::Success, "Import complete");
        }
    }
    catch (const std::exception& error)
    {
        finishImport(NotificationType::Error, opening ? "Open scene failed" : "Import failed",
                     error.what());
    }
}

void Workspace::beginCook()
{
    try
    {
        if (engine_.project().mainScene().empty())
            throw std::runtime_error("Set a main scene before cooking content.");
        const auto directory = FileDialogs::chooseDirectory(
            window_, "Cook Content - choose an empty folder outside Assets");
        if (directory.empty())
            return;
        // Only saved assets cross the worker boundary. Nothing references the live scene.
        auto& jobs = engine_.jobs();
        cookJob_ = jobs.submit(JobSystem::Priority::Background,
                               [project = engine_.project(), directory, &jobs]
                               {
                                   cookProject(project, directory, jobs);
                               });
        cookNotice_ = notifications_.progress("Cooking content", pathUtf8(directory));
    }
    catch (const std::exception& error)
    {
        notifications_.show(NotificationType::Error, "Cook failed", error.what());
    }
}

void Workspace::pollCook()
{
    if (!cookJob_.valid() ||
        cookJob_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    try
    {
        cookJob_.get();
        notifications_.finish(cookNotice_, NotificationType::Success, "Content cooked");
    }
    catch (const std::exception& error)
    {
        notifications_.finish(cookNotice_, NotificationType::Error, "Cook failed", error.what());
    }
}
