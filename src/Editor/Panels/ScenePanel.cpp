#include "ScenePanel.h"
#include "Core/FileIO.h"
#include "Editor/SceneEditing.h"
#include "Editor/UI/Icons.h"
#include "Editor/UI/Widgets.h"
#include "Editor/Workspace.h"
#include "Project/Project.h"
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

void ScenePanel::drawSceneSelector()
{
    const auto& project = workspace_.project();
    if (!project)
        return;

    auto preview =
        workspace_.scenePath().empty() ? "Untitled" : pathUtf8(workspace_.scenePath().stem());
    if (editing_.modified())
        preview += " *";

    ImGui::BeginDisabled(workspace_.loading());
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
            const bool current = path == workspace_.scenePath();
            if (sceneItem(label, current, path == project.mainScene()) && !current)
                workspace_.request(FileAction::OpenScene, path);
            ImGui::SetItemTooltip("%s", id.c_str());
            ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Set as Main Scene", nullptr, false,
                            !workspace_.scenePath().empty() &&
                                workspace_.scenePath() != project.mainScene()))
            workspace_.setMainScene();
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}

Entity ScenePanel::draw(const Scene& scene, const CameraView& camera, bool readOnly)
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
    Entity focus;
    if (ImGui::BeginChild("Hierarchy"))
        focus = drawHierarchy(scene, camera, readOnly, create);
    ImGui::EndChild();
    return focus;
}

Entity ScenePanel::drawHierarchy(const Scene& scene, const CameraView& camera, bool readOnly,
                                 bool create)
{
    Entity focus;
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
            if (!readOnly && scene.transforms().canSetParent(child, parent) &&
                scene.transforms().parent(child) != parent &&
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
        if (ImGui::Selectable("##Entity", editing_.selected() == entity,
                              ImGuiSelectableFlags_AllowDoubleClick,
                              {0, ImGui::GetTextLineHeight()}))
        {
            editing_.select(entity);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                focus = entity;
        }
        if (ImGui::IsItemVisible())
        {
            auto& draw = *ImGui::GetWindowDrawList();
            const auto tint =
                ImGui::GetColorU32(ImGuiCol_Text, editing_.selected() == entity ? 1.0f : 0.6f);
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
            editing_.select(entity);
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
        return {};
    // Keep a root drop target below the last row even when the list scrolls.
    auto space = ImGui::GetContentRegionAvail();
    space.x = std::max(space.x, 1.0f);
    space.y = std::max(space.y, ImGui::GetFrameHeight());
    if (scene.entities().empty())
        ImGui::GetWindowDrawList()->AddText(
            ImGui::GetCursorScreenPos(), ImGui::GetColorU32(ImGuiCol_TextDisabled), "Empty scene");
    if (ImGui::InvisibleButton("##SceneRoot", space))
        editing_.select({});
    if (create)
        ImGui::OpenPopup("CreateObject");
    if (ImGui::BeginPopupContextItem("CreateObject"))
    {
        if (ImGui::MenuItem("Empty Object"))
            editing_.createEntity("Empty");
        if (ImGui::MenuItem("Player"))
            editing_.createPlayer(camera);
        if (ImGui::MenuItem("Camera"))
            editing_.createCamera(camera);
        if (ImGui::MenuItem("Point Light"))
            editing_.createLight({}, camera);
        if (ImGui::MenuItem("Spot Light"))
            editing_.createLight({LightComponent::Type::Spot}, camera);
        ImGui::EndPopup();
    }
    dropOn({});
    // Mutate the hierarchy only after the row traversal has released its iterators.

    if (droppedChild)
        editing_.reparent(droppedChild, dropParent);
    if (editing_.selected() && ImGui::IsWindowFocused() && !ImGui::IsAnyItemActive() &&
        ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        entityToDelete = editing_.selected();
    if (entityToDelete)
    {
        editing_.deleteEntity(entityToDelete);
        return {};
    }
    return focus;
}
