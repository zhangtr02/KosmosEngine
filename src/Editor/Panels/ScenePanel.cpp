#include "Core/FileIO.h"
#include "Editor/Editor.h"
#include "Editor/EditorWidgets.h"
#include "Editor/Icons.h"
#include "Runtime/Simulation/MotionSystem.h"
#include <algorithm>
#include <imgui.h>

namespace
{
const char* entityIcon(const Scene& scene, Entity entity)
{
    if (scene.tryGet<CharacterControllerComponent>(entity))
        return Icons::Player;
    if (scene.tryGet<CameraComponent>(entity))
        return Icons::Camera;
    if (const auto* light = scene.tryGet<LightComponent>(entity))
        return light->type == LightComponent::Type::Spot ? Icons::SpotLight : Icons::PointLight;
    if (const auto* collider = scene.tryGet<ColliderComponent>(entity);
        collider && collider->enabled && collider->isTrigger)
        return Icons::Trigger;
    if (MotionSystem::isActive(scene, entity))
        return Icons::Motion;
    return scene.tryGet<ModelComponent>(entity) ? Icons::Model : Icons::Empty;
}

bool sceneItem(const std::string& label, bool current, bool main)
{
    const auto pos = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetTextLineHeight();
    const float pad = height + ImGui::GetStyle().ItemInnerSpacing.x;
    const float width = ImGui::GetContentRegionAvail().x;
    // Let the popup fit the names while reserving space for both status icons.
    const float desired = std::min(ImGui::CalcTextSize(label.c_str()).x, 24 * height) + 2 * pad;
    const bool clicked =
        ImGui::Selectable("##Scene", current, 0, {std::max(width, desired), height});
    if (current)
        ImGui::SetItemDefaultFocus();

    auto& draw = *ImGui::GetWindowDrawList();
    const auto color = ImGui::GetColorU32(ImGuiCol_Text);
    if (current)
        draw.AddText(pos, color, Icons::Check);
    if (main)
        draw.AddText({pos.x + width - height, pos.y}, IM_COL32(248, 199, 93, 255),
                     Icons::MainScene);
    draw.PushClipRect(pos, {pos.x + width - pad, pos.y + height}, true);
    draw.AddText({pos.x + pad, pos.y}, color, label.c_str());
    draw.PopClipRect();
    return clicked;
}
} // namespace

void Editor::drawSceneSelector()
{
    const auto& project = engine_.project();
    if (!project)
        return;

    auto preview = scenePath_.empty() ? "Untitled" : pathUtf8(scenePath_.stem());
    if (dirty_)
        preview += " *";

    ImGui::BeginDisabled(assetLoader_.isLoading());
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##Scenes", preview.c_str(), ImGuiComboFlags_HeightLarge))
    {
        if (ImGui::IsWindowAppearing())
        {
            try
            {
                projectScenes_ = project.findScenes();
            }
            catch (const std::exception& error)
            {
                projectScenes_.clear();
                notifications_.show(NotificationType::Error, "Scene discovery failed",
                                    error.what());
            }
        }
        if (projectScenes_.empty())
            ImGui::TextDisabled("No scenes in Assets");

        const auto assets = project.assetsDirectory();
        for (const auto& path : projectScenes_)
        {
            const auto relative = path.lexically_relative(assets);
            const auto id = pathUtf8(relative);
            auto label = pathUtf8(path.stem());
            if (relative.parent_path() != "Scenes")
                label = relative.has_parent_path() ? pathUtf8(relative.parent_path()) + "/" + label
                                                   : "./" + label;
            ImGui::PushID(id.c_str());
            const bool current = path == scenePath_;
            if (sceneItem(label, current, path == project.mainScene()) && !current)
                pendingFile_ = {FileAction::Open, path};
            ImGui::SetItemTooltip("%s", id.c_str());
            ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Set as Main Scene", nullptr, false,
                            !scenePath_.empty() && scenePath_ != project.mainScene()))
            setMainScene();
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}

void Editor::drawScenePanel(float aspect)
{
    bool create = false;
    if (ImGui::BeginMenuBar())
    {
        ImGui::TextUnformatted("Scene");
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - EditorWidgets::iconButtonWidth() -
                             ImGui::GetStyle().FramePadding.x);
        create = EditorWidgets::iconButton(Icons::Create, "Create Object");
        ImGui::EndMenuBar();
    }

    drawSceneSelector();
    if (ImGui::BeginChild("Hierarchy"))
        drawHierarchy(aspect, create);
    ImGui::EndChild();
}

void Editor::drawHierarchy(float aspect, bool create)
{
    const auto& scene = engine_.activeScene();
    const bool readOnly = engine_.playSession() || !openingScene_.empty();
    Entity entityToDelete;
    constexpr const char* payloadType = "SceneEntity";
    Entity droppedChild, dropParent;
    const auto dropOn = [&](Entity parent)
    {
        if (!ImGui::BeginDragDropTarget())
            return;
        const auto* payload = ImGui::GetDragDropPayload();
        if (payload->IsDataType(payloadType))
        {
            const auto child = *static_cast<const Entity*>(payload->Data);
            if (!readOnly && scene_.transforms().canSetParent(child, parent) &&
                scene_.transforms().parent(child) != parent &&
                ImGui::AcceptDragDropPayload(payloadType))
            {
                droppedChild = child;
                dropParent = parent;
            }
        }
        ImGui::EndDragDropTarget();
    };

    const auto drawRow = [&](auto& self, Entity entity) -> void
    {
        const auto& children = scene.transforms().children(entity);
        ImGui::PushID(static_cast<int>(entity.id));
        const auto start = ImGui::GetCursorScreenPos();
        const auto& name = scene.entities().name(entity);
        if (ImGui::Selectable("##Entity", selected_ == entity,
                              ImGuiSelectableFlags_AllowDoubleClick,
                              {0, ImGui::GetTextLineHeight()}))
        {
            selected_ = entity;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                focusEntity(entity, aspect);
        }
        if (ImGui::IsItemVisible())
        {
            auto& draw = *ImGui::GetWindowDrawList();
            const auto tint = ImGui::GetColorU32(ImGuiCol_Text, selected_ == entity ? 1.0f : 0.6f);
            draw.AddText(start, tint, entityIcon(scene, entity));
            draw.AddText({start.x + ImGui::GetFrameHeight(), start.y},
                         ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
        }
        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload(payloadType, &entity, sizeof(entity));
            ImGui::TextUnformatted(name.c_str());
            ImGui::EndDragDropSource();
        }
        dropOn(entity);
        if (ImGui::BeginPopupContextItem())
        {
            selected_ = entity;
            if (ImGui::MenuItem("Delete", "Del"))
                entityToDelete = entity;
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopID();
        if (!children.empty())
        {
            ImGui::Indent();
            for (const auto child : children)
                self(self, child);
            ImGui::Unindent();
        }
    };
    for (const auto root : scene.transforms().roots())
        drawRow(drawRow, root);
    if (readOnly)
        return;
    // Keep a root drop target below the last row even when the list scrolls.
    auto space = ImGui::GetContentRegionAvail();
    space.x = std::max(space.x, 1.0f);
    space.y = std::max(space.y, ImGui::GetFrameHeight());
    if (scene_.entities().empty())
        ImGui::GetWindowDrawList()->AddText(
            ImGui::GetCursorScreenPos(), ImGui::GetColorU32(ImGuiCol_TextDisabled), "Empty scene");
    if (ImGui::InvisibleButton("##SceneRoot", space))
        selected_ = {};
    if (create)
        ImGui::OpenPopup("CreateObject");
    if (ImGui::BeginPopupContextItem("CreateObject"))
    {
        if (ImGui::MenuItem("Empty Object"))
            createEntity("Empty");
        if (ImGui::MenuItem("Player"))
            createPlayer();
        if (ImGui::MenuItem("Camera"))
            createCamera();
        if (ImGui::MenuItem("Point Light"))
            createLight({});
        if (ImGui::MenuItem("Spot Light"))
            createLight({LightComponent::Type::Spot});
        ImGui::EndPopup();
    }
    dropOn({});
    // Mutate the hierarchy only after the row traversal has released its iterators.
    if (droppedChild && scene_.transforms().setParent(droppedChild, dropParent, true))
    {
        selected_ = droppedChild;
        dirty_ = true;
    }
    if (selected_ && ImGui::IsWindowFocused() && !ImGui::IsAnyItemActive() &&
        ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        entityToDelete = selected_;
    if (entityToDelete)
    {
        if (entityToDelete == previewCamera_)
            previewCamera({});
        scene_.destroy(entityToDelete);
        selected_ = {};
        dirty_ = true;
    }
}
