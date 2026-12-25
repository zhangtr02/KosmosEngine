add_executable(KosmosEditor
    Editor.cpp Editor.h
    MenuBar.cpp
    SceneEditing.cpp SceneEditing.h
    Selection.h
    Workspace.cpp Workspace.h
    main.cpp
    Notifications/NotificationManager.cpp Notifications/NotificationManager.h
    Notifications/NotificationView.cpp Notifications/NotificationView.h
    Panels/AssetsPanel.cpp Panels/AssetsPanel.h
    Panels/Inspector.cpp Panels/Inspector.h
    Panels/PhysicsProperties.cpp
    Panels/RenderingPanel.cpp
    Panels/ScenePanel.cpp Panels/ScenePanel.h
    Panels/StatsPanel.cpp Panels/StatsPanel.h
    Play/PlayMode.cpp Play/PlayMode.h
    Play/PlayToolbar.cpp
    UI/EditorLayout.cpp UI/EditorLayout.h
    UI/EditorStyle.cpp
    UI/Icons.h
    UI/ImGuiBackend.cpp UI/ImGuiBackend.h
    UI/PropertyWidgets.h
    UI/Widgets.cpp UI/Widgets.h
    Viewport/EditorViewport.cpp Viewport/EditorViewport.h
    Viewport/PhysicsDebug.cpp Viewport/PhysicsDebug.h
    Viewport/ViewportProjection.h
    Viewport/Gizmos/CameraGizmo.cpp
    Viewport/Gizmos/ColliderGizmo.cpp
    Viewport/Gizmos/Gizmos.h
    Viewport/Gizmos/LightGizmo.cpp
    Viewport/Gizmos/TransformGizmo.cpp Viewport/Gizmos/TransformGizmo.h
)
target_link_libraries(KosmosEditor PRIVATE KosmosRuntime KosmosCooking Vulkan::Vulkan imgui::imgui)
