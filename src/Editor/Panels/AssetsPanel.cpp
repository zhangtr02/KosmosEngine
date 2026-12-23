#include "Editor/Editor.h"

#include "PropertyWidgets.h"
#include <algorithm>
#include <cctype>
#include <imgui.h>
#include <string_view>

using namespace PropertyWidgets;

void Editor::drawAssetsPanel(float aspect)
{
    const auto& style = ImGui::GetStyle();
    const float rightEdge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    ImGui::BeginDisabled(assetLoader_.isLoading());
    if (ImGui::Button("Import"))
        chooseImportFile(FileAction::Import);
    ImGui::EndDisabled();
    const float addWidth = ImGui::CalcTextSize("Add to Scene").x + style.FramePadding.x * 2.0f;
    if (rightEdge - ImGui::GetItemRectMax().x > style.ItemSpacing.x + addWidth)
        ImGui::SameLine();
    const auto* selected = assets_.find(selectedAsset_);
    ImGui::BeginDisabled(!selected);
    if (ImGui::Button("Add to Scene"))
    {
        const bool firstModel = scene_.components<ModelComponent>().empty();
        if (createEntity(selected->name,
                         [&](Entity entity)
                         {
                             scene_.add<ModelComponent>(entity, selected->handle);
                         }) &&
            firstModel)
            focusEntity(selected_, aspect);
    }
    ImGui::EndDisabled();
    constexpr Property unloadUnused{"Unload Unused", "Unload assets unused by the current scene."};
    const float unloadWidth =
        ImGui::CalcTextSize(unloadUnused.label).x + style.FramePadding.x * 2.0f;
    if (rightEdge - ImGui::GetItemRectMax().x > style.ItemSpacing.x + unloadWidth)
        ImGui::SameLine();
    ImGui::BeginDisabled(assetLoader_.isLoading() || assets_.models().empty());
    if (drawPropertyButton(unloadUnused))
    {
        const auto count = assets_.unloadUnused();
        if (count)
            notifications_.show(NotificationType::Info, "Assets unloaded",
                                std::to_string(count) + (count == 1 ? " model" : " models"));
        else
            notifications_.show(NotificationType::Info, "No unused assets");
        if (!assets_.find(selectedAsset_))
            selectedAsset_ = {};
    }
    ImGui::EndDisabled();
    const float filterWidth = ImGui::CalcTextSize("Search").x + style.FramePadding.x * 3.0f;
    if (rightEdge - ImGui::GetItemRectMax().x > style.ItemSpacing.x + filterWidth)
        ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##filter", "Search", filter_, sizeof(filter_));
    ImGui::Separator();

    ImGui::BeginChild("Asset list");
    bool any = false;
    std::optional<ModelId> metadataToShow;
    std::optional<ModelId> unload;
    const std::string_view query(filter_);
    const auto sameLetter = [](unsigned char a, unsigned char b)
    {
        return std::tolower(a) == std::tolower(b);
    };
    for (const auto& asset : assets_.models())
    {
        if (!query.empty() && std::ranges::search(asset.name, query, sameLetter).empty())
            continue;
        any = true;
        const auto id = asset.id();
        ImGui::PushID(static_cast<int>(id.value));
        if (ImGui::Selectable(asset.name.c_str(), selectedAsset_ == id))
            selectedAsset_ = id;
        if (ImGui::BeginPopupContextItem())
        {
            if (asset.xmp && ImGui::MenuItem("Show Metadata"))
                metadataToShow = id;
            const bool inUse = asset.isInUse();
            if (ImGui::MenuItem("Unload", nullptr, false, !inUse && !assetLoader_.isLoading()))
                unload = id;
            if (inUse && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Used by the scene.");
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (!any && !assets_.models().empty())
        ImGui::TextDisabled("No matching assets");
    ImGui::EndChild();

    if (unload && assets_.unload(*unload) && selectedAsset_ == *unload)
        selectedAsset_ = {};
    if (metadataToShow)
    {
        metadataAsset_ = *metadataToShow;
        ImGui::OpenPopup("Asset Metadata");
        const auto viewport = ImGui::GetMainViewport()->WorkSize;
        const float fontSize = ImGui::GetFontSize();
        ImGui::SetNextWindowSize(
            {std::min(32.0f * fontSize, viewport.x), std::min(20.0f * fontSize, viewport.y)},
            ImGuiCond_Appearing);
    }
    if (ImGui::BeginPopupModal("Asset Metadata", nullptr, ImGuiWindowFlags_NoSavedSettings))
    {
        const auto* asset = assets_.find(metadataAsset_);
        if (!asset || !asset->xmp)
        {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        const auto& metadata = *asset->xmp;
        ImGui::TextUnformatted(asset->name.c_str());
        ImGui::Separator();
        ImGui::BeginChild("Metadata fields", {0.0f, -ImGui::GetFrameHeightWithSpacing()});
        const std::pair<const char*, const std::string&> fields[]{
            {"Title", metadata.title},
            {"Author", metadata.author},
            {"Description", metadata.description}};
        for (const auto& [label, value] : fields)
            if (!value.empty())
            {
                ImGui::TextDisabled("%s", label);
                ImGui::TextWrapped("%s", value.c_str());
            }
        ImGui::EndChild();
        if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
