#include "AssetPath.h"
#include "Editor.h"
#include "ModelImporter.h"

#include <GLFW/glfw3.h>
#include <algorithm>
#include <chrono>
#include <imgui.h>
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
struct ImportCanceled
{
};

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
    const bool save = action == FileAction::SaveAs;
    const bool model = action == FileAction::Import;
    dialog.lpstrTitle = model ? L"Import Model" : save ? L"Save Scene As" : L"Open Scene";
    dialog.lpstrFilter = model ? L"Models (*.gltf, *.glb, *.fbx)\0*.gltf;*.glb;*.fbx\0"
                               : L"Kosmos Scene (*.kosmos)\0*.kosmos\0";
    dialog.lpstrDefExt = model ? nullptr : L"kosmos";
    dialog.Flags =
        OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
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

ModelHandle Editor::loadModel(const fs::path& source)
{
    const auto report = [this](ImportStage stage)
    {
        if (stopImport_.load(std::memory_order_relaxed))
            throw ImportCanceled{};
        importStage_.store(stage, std::memory_order_relaxed);
    };
    report(ImportStage::Reading);
    const auto path = fs::canonical(source);
    for (const auto* list : {&assets_, &pendingAssets_})
    {
        const auto it = std::ranges::find(*list, path, &Asset::source);
        if (it != list->end())
            return it->model;
    }

    const auto stem = pathUtf8(path.stem());
    auto name = stem;
    for (int suffix = 2;
         std::ranges::find(assets_, name, &Asset::name) != assets_.end() ||
         std::ranges::find(pendingAssets_, name, &Asset::name) != pendingAssets_.end();
         ++suffix)
        name = stem + "-" + std::to_string(suffix);

    auto model = importModel(path, report);
    auto xmp = std::move(model.xmp);
    auto handle = renderer_.uploadModel(std::move(model), report);
    pendingAssets_.push_back({path, std::move(name), handle, std::move(xmp)});
    return handle;
}

void Editor::startImport(FileAction action)
{
    if (importJob_.valid())
        return;
    try
    {
        const auto source = chooseFile(action);
        if (source.empty())
            return;
        const bool opening = action == FileAction::Open;
        importName_ = pathUtf8(source.filename());
        error_.clear();
        if (!opening)
        {
            const auto it = std::ranges::find(assets_, fs::canonical(source), &Asset::source);
            if (it != assets_.end())
            {
                selectedAsset_ = static_cast<size_t>(it - assets_.begin());
                filter_[0] = '\0';
                showImportResult("Already imported");
                return;
            }
        }
        stopImport_.store(false, std::memory_order_relaxed);
        importStage_.store(ImportStage::Reading, std::memory_order_relaxed);
        importNoticeUntil_ = 0.0;
        openingScene_ = opening ? source : fs::path{};
        auto load = [this, source, opening, defaults = renderer_.defaultSettings()]()
            -> std::optional<SceneDocument>
        {
            if (opening)
            {
                const auto resolve = [this](const fs::path& path) { return loadModel(path); };
                return SceneSerializer::load(source, resolve, defaults);
            }
            loadModel(source);
            return {};
        };
        importJob_ = std::async(std::launch::async, std::move(load));
    }
    catch (const std::exception& error)
    {
        openingScene_.clear();
        error_ = error.what();
        showImportResult("Import failed");
    }
}

void Editor::pollImport()
{
    if (!importJob_.valid() ||
        importJob_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;

    // Keep successful uploads reusable even if a later model failed or was canceled.
    for (auto& asset : pendingAssets_)
        assets_.push_back(std::move(asset));
    pendingAssets_.clear();
    try
    {
        auto loaded = importJob_.get();
        if (stopImport_.load(std::memory_order_relaxed))
            throw ImportCanceled{};
        if (loaded)
            replaceScene(std::move(*loaded), openingScene_);
        else
        {
            selectedAsset_ = assets_.size() - 1;
            filter_[0] = '\0';
        }
        showImportResult(loaded ? "Scene opened" : "Import complete");
    }
    catch (const ImportCanceled&)
    {
        showImportResult("Import canceled");
    }
    catch (const std::exception& error)
    {
        error_ = error.what();
        showImportResult("Import failed");
    }
    openingScene_.clear();
}

void Editor::showImportResult(const char* result)
{
    importResult_ = result;
    importNoticeUntil_ = ImGui::GetTime() + 2.5;
}

void Editor::drawImportNotification(float right, float bottom, float scale)
{
    const bool importing = importJob_.valid();
    if (!importing && ImGui::GetTime() >= importNoticeUntil_)
        return;

    ImGui::SetNextWindowPos({right, bottom}, ImGuiCond_Always, {1.0f, 1.0f});
    ImGui::SetNextWindowSize({270.0f * scale, 0.0f});
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
                           ImGuiWindowFlags_NoFocusOnAppearing;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.045f, 0.058f, 0.077f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.15f, 0.21f, 0.30f, 1.0f));
    if (ImGui::Begin("##ImportNotification", nullptr, flags))
    {
        const bool stopping = importing && stopImport_.load(std::memory_order_relaxed);
        if (importing)
        {
            const float height = ImGui::GetFrameHeight();
            const auto cursor = ImGui::GetCursorScreenPos();
            const float angle = static_cast<float>(ImGui::GetTime()) * 5.0f;
            auto* draw = ImGui::GetWindowDrawList();
            draw->PathArcTo({cursor.x + 7.0f * scale, cursor.y + height * 0.5f}, 5.0f * scale,
                            angle, angle + 4.6f);
            draw->PathStroke(ImGui::GetColorU32(ImGuiCol_CheckMark), 0, 2.0f * scale);
            ImGui::Dummy({14.0f * scale, height});
            ImGui::SameLine();
        }
        ImGui::AlignTextToFramePadding();
        const char* activity = openingScene_.empty() ? "Importing" : "Opening scene";
        ImGui::TextUnformatted(importing ? (stopping ? "Canceling..." : activity) : importResult_);
        if (importing)
        {
            const auto& style = ImGui::GetStyle();
            const float buttonWidth = ImGui::CalcTextSize("Cancel").x + style.FramePadding.x * 2.0f;
            ImGui::SameLine(ImGui::GetWindowWidth() - style.WindowPadding.x - buttonWidth);
            ImGui::BeginDisabled(stopping);
            if (ImGui::Button("Cancel"))
                stopImport_.store(true, std::memory_order_relaxed);
            ImGui::EndDisabled();
        }
        if (!importName_.empty())
            ImGui::TextWrapped("%s", importName_.c_str());
        if (importing && !stopping)
            ImGui::TextDisabled("%s",
                                importStageLabel(importStage_.load(std::memory_order_relaxed)));
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
}
