#include "Assets/AssetPath.h"
#include "Editor.h"

#include <GLFW/glfw3.h>
#include <algorithm>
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

void drawSpinner(float scale)
{
    const float height = ImGui::GetFrameHeight();
    const auto cursor = ImGui::GetCursorScreenPos();
    const float angle = static_cast<float>(ImGui::GetTime()) * 5.0f;
    auto* draw = ImGui::GetWindowDrawList();
    draw->PathArcTo({cursor.x + 7.0f * scale, cursor.y + height * 0.5f}, 5.0f * scale, angle,
                    angle + 4.6f);
    draw->PathStroke(ImGui::GetColorU32(ImGuiCol_CheckMark), 0, 2.0f * scale);
    ImGui::Dummy({14.0f * scale, height});
    ImGui::SameLine();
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

void Editor::startImport(FileAction action)
{
    if (assetLoader_.isLoading())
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
            if (const auto* asset = assets_.find(source))
            {
                selectedAsset_ = asset->id();
                filter_[0] = '\0';
                showImportResult("Already imported");
                return;
            }
        }
        importNoticeUntil_ = 0.0;
        openingScene_ = opening ? source : fs::path{};
        if (opening)
            assetLoader_.openScene(source);
        else
            assetLoader_.importModel(source);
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
    try
    {
        auto result = assetLoader_.poll();
        if (!result)
            return;
        if (result->canceled)
            showImportResult("Import canceled");
        else if (result->document)
        {
            replaceScene(std::move(*result->document), openingScene_);
            showImportResult("Scene opened");
        }
        else
        {
            selectedAsset_ = result->modelId;
            filter_[0] = '\0';
            showImportResult("Import complete");
        }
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

void Editor::drawNotifications(float right, float bottom, float scale)
{
    const bool importing = assetLoader_.isLoading();
    const bool showImport = importing || ImGui::GetTime() < importNoticeUntil_;
    if (!showImport && !buildingColliders_)
        return;

    ImGui::SetNextWindowPos({right, bottom}, ImGuiCond_Always, {1.0f, 1.0f});
    ImGui::SetNextWindowSize({270.0f * scale, 0.0f});
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
                           ImGuiWindowFlags_NoFocusOnAppearing;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.045f, 0.058f, 0.077f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.15f, 0.21f, 0.30f, 1.0f));
    if (ImGui::Begin("##Notifications", nullptr, flags))
    {
        if (showImport)
        {
            const bool stopping = importing && assetLoader_.isCanceling();
            if (importing)
                drawSpinner(scale);
            ImGui::AlignTextToFramePadding();
            const char* activity = openingScene_.empty() ? "Importing" : "Opening scene";
            ImGui::TextUnformatted(importing ? (stopping ? "Canceling..." : activity)
                                             : importResult_);
            if (importing)
            {
                const auto& style = ImGui::GetStyle();
                const float buttonWidth =
                    ImGui::CalcTextSize("Cancel").x + style.FramePadding.x * 2.0f;
                ImGui::SameLine(ImGui::GetWindowWidth() - style.WindowPadding.x - buttonWidth);
                ImGui::BeginDisabled(stopping);
                if (ImGui::Button("Cancel"))
                    assetLoader_.cancel();
                ImGui::EndDisabled();
            }
            if (!importName_.empty())
                ImGui::TextWrapped("%s", importName_.c_str());
            if (importing && !stopping)
                ImGui::TextDisabled("%s", importStageLabel(assetLoader_.stage()));
        }
        if (buildingColliders_)
        {
            if (showImport)
                ImGui::Separator();
            drawSpinner(scale);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Building mesh colliders");
        }
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
}
