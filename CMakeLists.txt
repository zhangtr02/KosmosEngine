cmake_minimum_required(VERSION 4.2)
project(KosmosEngine LANGUAGES C CXX)

find_package(Vulkan 1.3 REQUIRED)
find_package(VulkanMemoryAllocator CONFIG REQUIRED)
find_package(basisu CONFIG REQUIRED)
find_package(draco CONFIG REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(Jolt CONFIG REQUIRED)
find_package(meshoptimizer CONFIG REQUIRED)
find_package(mikktspace CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(Stb REQUIRED)
find_package(WebP CONFIG REQUIRED)
find_package(xxHash CONFIG REQUIRED)
find_path(CGLTF_INCLUDE_DIR NAMES cgltf.h REQUIRED)

add_library(KosmosCore STATIC
    src/Core/BinaryArchive.h
    src/Core/FileIO.cpp src/Core/FileIO.h
    src/Core/JobSystem.cpp src/Core/JobSystem.h
    src/Core/ResourcePath.cpp src/Core/ResourcePath.h
    src/Core/CameraSettings.h
    src/Core/SceneRenderSettings.h
)
target_include_directories(KosmosCore PUBLIC src)
target_compile_features(KosmosCore PUBLIC cxx_std_20)
target_compile_definitions(KosmosCore PUBLIC GLM_FORCE_RADIANS GLM_FORCE_DEPTH_ZERO_TO_ONE)
target_link_libraries(KosmosCore PUBLIC glm::glm)

add_library(KosmosProject STATIC
    src/Project/AssetManifest.cpp src/Project/AssetManifest.h
    src/Project/Project.cpp src/Project/Project.h
)
target_link_libraries(KosmosProject PUBLIC KosmosCore PRIVATE nlohmann_json::nlohmann_json)

add_library(KosmosMath STATIC
    src/Math/Aabb.h
    src/Math/Frustum.h
    src/Math/Plane.h
    src/Math/Ray.h
    src/Math/Transform.cpp src/Math/Transform.h
)
target_link_libraries(KosmosMath PUBLIC KosmosCore)

add_library(KosmosAssets STATIC
    src/Assets/CookedFile.cpp src/Assets/CookedFile.h
    src/Assets/AnimationClip.h
    src/Assets/Cache/CacheKey.cpp src/Assets/Cache/CacheKey.h
    src/Assets/Cache/DerivedDataCache.cpp src/Assets/Cache/DerivedDataCache.h
    src/Assets/Cache/ModelCache.cpp src/Assets/Cache/ModelCache.h
    src/Assets/Cache/TextureCache.cpp src/Assets/Cache/TextureCache.h
    src/Assets/CollisionMesh.cpp src/Assets/CollisionMesh.h
    src/Assets/AssetManager.cpp src/Assets/AssetManager.h
    src/Assets/AssetPath.h
    src/Assets/Importers/AssetDependencies.h
    src/Assets/Importers/CgltfAdapter.cpp src/Assets/Importers/CgltfAdapter.h
    src/Assets/Importers/FbxImporter.cpp src/Assets/Importers/FbxImporter.h
    src/Assets/Importers/GltfData.cpp src/Assets/Importers/GltfData.h
    src/Assets/Importers/GltfImporter.cpp src/Assets/Importers/GltfImporter.h
    src/Assets/Importers/ModelImporter.cpp src/Assets/Importers/ModelImporter.h
    src/Assets/Material.h
    src/Assets/ModelAsset.h
    src/Assets/ImportedModel.cpp src/Assets/ImportedModel.h
    src/Assets/ModelSerializer.cpp src/Assets/ModelSerializer.h
    src/Assets/TextureData.cpp src/Assets/TextureData.h
    src/Assets/Processing/TextureProcessor.cpp src/Assets/Processing/TextureProcessor.h
    src/Assets/Processing/TextureCompressor.cpp src/Assets/Processing/TextureCompressor.h
    src/Assets/TextureSerializer.cpp src/Assets/TextureSerializer.h
    src/Assets/ModelHandle.h
    src/Assets/ModelScene.cpp src/Assets/ModelScene.h
    src/Assets/Processing/TangentGenerator.cpp src/Assets/Processing/TangentGenerator.h
    src/Assets/Processing/TextureDecoder.cpp src/Assets/Processing/TextureDecoder.h
    src/Assets/Processing/TextureLoader.cpp src/Assets/Processing/TextureLoader.h
    3rdparty/stb_image.cpp 3rdparty/ufbx/ufbx.c)
target_include_directories(KosmosAssets SYSTEM PRIVATE ${Stb_INCLUDE_DIR} ${CGLTF_INCLUDE_DIR}
    3rdparty/ufbx)
target_compile_features(KosmosAssets PRIVATE c_std_99)
target_link_libraries(KosmosAssets PUBLIC KosmosMath
    PRIVATE basisu::basisu_encoder draco::draco meshoptimizer::meshoptimizer
        mikktspace::mikktspace WebP::webpdecoder xxHash::xxhash nlohmann_json::nlohmann_json)

add_library(KosmosAnimation STATIC
    src/Animation/AnimationSampler.cpp src/Animation/AnimationSampler.h
    src/Animation/Animator.cpp src/Animation/Animator.h
    src/Animation/ModelPose.h
)
target_link_libraries(KosmosAnimation PUBLIC KosmosAssets)

add_library(KosmosInput STATIC
    src/Input/Input.cpp src/Input/Input.h
    src/Input/GlfwInput.cpp src/Input/GlfwInput.h
)
target_link_libraries(KosmosInput PUBLIC KosmosCore PRIVATE glfw)

add_library(KosmosScene STATIC
    src/Scene/Components/CameraComponent.h
    src/Scene/Components/CameraControllerComponent.h
    src/Scene/Components/CharacterControllerComponent.h
    src/Scene/Components/ColliderComponent.h
    src/Scene/Components/LightComponent.h
    src/Scene/Components/ModelComponent.h
    src/Scene/Components/MotionComponent.h
    src/Scene/Components/RigidBodyComponent.h
    src/Scene/Components/TransformComponent.h
    src/Scene/CollisionFilter.h
    src/Scene/ComponentMap.h
    src/Scene/EditorCameraState.h
    src/Scene/PhysicsMaterial.h
    src/Scene/Entity.h
    src/Scene/EntityManager.cpp src/Scene/EntityManager.h
    src/Scene/Scene.cpp src/Scene/Scene.h
    src/Scene/SceneQuery.cpp src/Scene/SceneQuery.h
    src/Scene/SceneSerializer.cpp src/Scene/SceneSerializer.h
    src/Scene/Systems/AnimationSystem.cpp src/Scene/Systems/AnimationSystem.h
    src/Scene/Systems/CameraSystem.cpp src/Scene/Systems/CameraSystem.h
    src/Scene/Systems/TransformSystem.cpp src/Scene/Systems/TransformSystem.h
)
target_link_libraries(KosmosScene PUBLIC KosmosAnimation PRIVATE nlohmann_json::nlohmann_json)

add_library(KosmosPhysics STATIC
    src/Physics/ColliderGeometry.cpp src/Physics/ColliderGeometry.h
    src/Physics/JoltContactListener.h
    src/Physics/JoltLayers.h
    src/Physics/JoltMesh.h
    src/Physics/MeshCooker.cpp src/Physics/MeshCooker.h
    src/Physics/PhysicsShapeCache.cpp src/Physics/PhysicsShapeCache.h
    src/Physics/PhysicsEvent.h
    src/Physics/PhysicsQuery.h
    src/Physics/PhysicsWorld.cpp src/Physics/PhysicsWorld.h
)
target_link_libraries(KosmosPhysics PUBLIC KosmosScene PRIVATE Jolt::Jolt)

add_library(KosmosRenderer STATIC
    src/Renderer/RenderPipeline.cpp src/Renderer/RenderPipeline.h
    src/Renderer/Renderer.cpp src/Renderer/Renderer.h
    src/Renderer/RendererSettings.h
    src/Renderer/ShaderTypes.h
    src/Renderer/Frame/FrameContext.cpp src/Renderer/Frame/FrameContext.h
    src/Renderer/Frame/FrameHistory.cpp src/Renderer/Frame/FrameHistory.h
    src/Renderer/Frame/FrameResources.cpp src/Renderer/Frame/FrameResources.h
    src/Renderer/FrameGraph/FrameGraph.cpp src/Renderer/FrameGraph/FrameGraph.h
    src/Renderer/FrameGraph/TexturePool.cpp src/Renderer/FrameGraph/TexturePool.h
    src/Renderer/Lighting/Environment.cpp src/Renderer/Lighting/Environment.h
    src/Renderer/Lighting/LightClusters.cpp src/Renderer/Lighting/LightClusters.h
    src/Renderer/Lighting/Shadow.cpp src/Renderer/Lighting/Shadow.h
    src/Renderer/Lighting/SphericalHarmonics.cpp src/Renderer/Lighting/SphericalHarmonics.h
    src/Renderer/Passes/DepthPass.cpp
    src/Renderer/Passes/ForwardPass.cpp
    src/Renderer/Passes/GeometryPass.cpp src/Renderer/Passes/GeometryPass.h
    src/Renderer/Passes/GpuCulling.cpp src/Renderer/Passes/GpuCulling.h
    src/Renderer/Passes/PickingPass.cpp src/Renderer/Passes/PickingPass.h
    src/Renderer/PostProcess/ColorGrading.cpp src/Renderer/PostProcess/ColorGrading.h
    src/Renderer/PostProcess/Exposure.cpp src/Renderer/PostProcess/Exposure.h
    src/Renderer/PostProcess/PostProcess.cpp
    src/Renderer/PostProcess/ScreenSpaceReflections.cpp
    src/Renderer/Profiling/FrameProfiler.cpp src/Renderer/Profiling/FrameProfiler.h
    src/Renderer/Resources/Descriptors.cpp
    src/Renderer/Resources/GpuGeometry.cpp src/Renderer/Resources/GpuGeometry.h
    src/Renderer/Resources/GpuMaterials.cpp src/Renderer/Resources/GpuMaterials.h
    src/Renderer/Resources/GpuModel.cpp src/Renderer/Resources/GpuModel.h
    src/Renderer/Resources/GpuSampler.cpp src/Renderer/Resources/GpuSampler.h
    src/Renderer/Resources/GpuTexture.cpp src/Renderer/Resources/GpuTexture.h
    src/Renderer/Resources/RenderTargets.cpp
    src/Renderer/Scene/RenderQueue.cpp src/Renderer/Scene/RenderQueue.h
    src/Renderer/Scene/RenderScene.h
    src/Renderer/Scene/RenderView.cpp src/Renderer/Scene/RenderView.h
    src/Renderer/Scene/Visibility.cpp src/Renderer/Scene/Visibility.h
    src/Renderer/Vulkan/VulkanAllocator.cpp src/Renderer/Vulkan/VulkanAllocator.h
    src/Renderer/Vulkan/VulkanContext.cpp src/Renderer/Vulkan/VulkanContext.h
    src/Renderer/Vulkan/VulkanPipelines.cpp src/Renderer/Vulkan/VulkanPipelines.h
    src/Renderer/Vulkan/VulkanResources.cpp
    src/Renderer/Vulkan/VulkanSwapchain.cpp src/Renderer/Vulkan/VulkanSwapchain.h
    src/Renderer/Vulkan/VulkanTextureUpload.cpp src/Renderer/Vulkan/VulkanTextureUpload.h
)
target_compile_definitions(KosmosRenderer PUBLIC GLFW_INCLUDE_NONE)
target_link_libraries(KosmosRenderer PUBLIC Vulkan::Vulkan KosmosAnimation PRIVATE glfw GPUOpen::VulkanMemoryAllocator)

add_library(KosmosRuntime STATIC
    src/Runtime/Application.cpp src/Runtime/Application.h
    src/Runtime/ViewportCamera.cpp src/Runtime/ViewportCamera.h
    src/Runtime/AssetLoader.cpp src/Runtime/AssetLoader.h
    src/Runtime/CameraControllerSystem.cpp src/Runtime/CameraControllerSystem.h
    src/Runtime/CharacterController.cpp src/Runtime/CharacterController.h
    src/Runtime/CharacterSystem.cpp src/Runtime/CharacterSystem.h
    src/Runtime/Engine.cpp src/Runtime/Engine.h
    src/Runtime/FreeFlightController.cpp src/Runtime/FreeFlightController.h
    src/Runtime/PhysicsSystem.cpp src/Runtime/PhysicsSystem.h
    src/Runtime/MotionSystem.cpp src/Runtime/MotionSystem.h
    src/Runtime/PlaySession.cpp src/Runtime/PlaySession.h
    src/Runtime/TransformInterpolation.cpp src/Runtime/TransformInterpolation.h
)
target_link_libraries(KosmosRuntime PUBLIC KosmosProject KosmosInput KosmosScene KosmosPhysics KosmosRenderer PRIVATE glfw)

set(KOSMOS_BIN_DIR "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
add_library(KosmosCooking STATIC
    src/Assets/Cooking/AssetCooker.cpp src/Assets/Cooking/AssetCooker.h
)
target_link_libraries(KosmosCooking PUBLIC KosmosProject PRIVATE KosmosPhysics)

add_executable(KosmosCooker src/Cooker/main.cpp)
target_link_libraries(KosmosCooker PRIVATE KosmosCooking)

add_executable(KosmosPlayer
    src/Player/main.cpp
    src/Player/Player.cpp src/Player/Player.h
)
target_link_libraries(KosmosPlayer PRIVATE KosmosRuntime glfw)

add_executable(KosmosEditor
    src/Editor/Editor.cpp src/Editor/Editor.h
    src/Editor/EditorImport.cpp
    src/Editor/EditorCooking.cpp
    src/Editor/EditorPlayMode.cpp
    src/Editor/PlayerProcess.cpp src/Editor/PlayerProcess.h
    src/Editor/EditorScene.cpp
    src/Editor/EditorViewport.cpp src/Editor/EditorViewport.h
    src/Editor/EditorWidgets.cpp src/Editor/EditorWidgets.h src/Editor/Icons.h
    src/Editor/PhysicsDebug.cpp src/Editor/PhysicsDebug.h
    src/Editor/Notifications/NotificationManager.cpp src/Editor/Notifications/NotificationManager.h
    src/Editor/Notifications/NotificationView.cpp src/Editor/Notifications/NotificationView.h
    src/Editor/Gizmos/CameraGizmo.cpp
    src/Editor/Gizmos/ColliderGizmo.cpp
    src/Editor/Gizmos/LightGizmo.cpp
    src/Editor/Gizmos/TransformGizmo.cpp src/Editor/Gizmos/TransformGizmo.h
    src/Editor/main.cpp
    src/Editor/Panels/AssetsPanel.cpp
    src/Editor/Panels/DetailsPanel.cpp
    src/Editor/Panels/StatsPanel.cpp
    src/Editor/Panels/PhysicsProperties.cpp
    src/Editor/Panels/PropertyWidgets.h
    src/Editor/Panels/ScenePanel.cpp
)
set_target_properties(KosmosEditor KosmosPlayer KosmosCooker PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${KOSMOS_BIN_DIR}")
target_link_libraries(KosmosEditor PRIVATE KosmosRuntime KosmosCooking glfw imgui::imgui)
if(WIN32)
    target_link_libraries(KosmosEditor PRIVATE comdlg32 ole32 uuid)
endif()
foreach(TARGET IN ITEMS KosmosCore KosmosProject KosmosMath KosmosInput KosmosAssets KosmosAnimation KosmosScene KosmosPhysics KosmosRenderer KosmosRuntime KosmosEditor KosmosPlayer KosmosCooking KosmosCooker)
    set_property(TARGET ${TARGET} PROPERTY CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(${TARGET} PRIVATE /W4 /utf-8 $<$<COMPILE_LANGUAGE:CXX>:/permissive->)
        set_property(TARGET ${TARGET} PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endforeach()

include(cmake/Shaders.cmake)

# San Giuseppe Bridge (HDRI Haven), san_giuseppe_bridge_4k.hdr from Amazon Lumberyard Bistro.
# https://developer.nvidia.com/orca/amazon-lumberyard-bistro
# Share one runtime layout and refresh assets even when the executables do not relink.
add_custom_target(KosmosResources
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${KOSMOS_BIN_DIR}/shaders" "${KOSMOS_BIN_DIR}/assets"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${SHADER_OUTPUTS} "${KOSMOS_BIN_DIR}/shaders"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/assets/environment.hdr" "${KOSMOS_BIN_DIR}/assets"
    VERBATIM)
add_dependencies(KosmosResources KosmosShaders)
add_dependencies(KosmosPlayer KosmosResources)
add_custom_target(KosmosEditorResources
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/lucide/lucide.ttf" "${KOSMOS_BIN_DIR}/assets"
    VERBATIM)
add_dependencies(KosmosEditorResources KosmosResources)
add_dependencies(KosmosEditor KosmosEditorResources KosmosPlayer KosmosCooker)

set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT KosmosEditor)
