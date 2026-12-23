#include "Editor/Editor.h"
#include <algorithm>
#include <imgui.h>

void Editor::drawScenePanel(float aspect)
{
    const auto& scene = engine_.activeScene();
    const bool readOnly = engine_.playSession() || !openingScene_.empty();
    bool create = false;
    if (ImGui::BeginMenuBar())
    {
        ImGui::TextUnformatted("Scene");
        const float size = ImGui::GetFrameHeight();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - size - ImGui::GetStyle().FramePadding.x);
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
        create = ImGui::Button("+", {size, size});
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("Create");
        ImGui::EndMenuBar();
    }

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
        if (ImGui::Selectable(scene.entities().name(entity).c_str(), selected_ == entity,
                              ImGuiSelectableFlags_AllowDoubleClick))
        {
            selected_ = entity;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                focusEntity(entity, aspect);
        }
        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload(payloadType, &entity, sizeof(entity));
            ImGui::TextUnformatted(scene.entities().name(entity).c_str());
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
        ImGui::GetWindowDrawList()->AddText(ImGui::GetCursorScreenPos(),
                                            ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                            "No scene objects");
    if (ImGui::InvisibleButton("##SceneRoot", space))
        selected_ = {};
    if (create)
        ImGui::OpenPopup("CreateObject");
    if (ImGui::BeginPopupContextItem("CreateObject"))
    {
        if (ImGui::MenuItem("Empty"))
            createEntity("Empty");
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
