cmake_minimum_required(VERSION 4.2)
project(KosmosEngine LANGUAGES C CXX)

find_package(Vulkan 1.3 REQUIRED)
find_package(basisu CONFIG REQUIRED)
find_package(draco CONFIG REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(meshoptimizer CONFIG REQUIRED)
find_package(mikktspace CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(Stb REQUIRED)
find_package(WebP CONFIG REQUIRED)
find_path(CGLTF_INCLUDE_DIR NAMES cgltf.h REQUIRED)

add_library(KosmosAssets STATIC
    src/Assets/Model.cpp src/Assets/Model.h
    src/Assets/ModelScene.cpp src/Assets/ModelScene.h
    src/Assets/AssetPath.h
    src/Assets/GltfImporter.cpp src/Assets/GltfImporter.h
    src/Assets/GltfData.cpp src/Assets/GltfData.h
    src/Assets/FbxImporter.cpp src/Assets/FbxImporter.h
    src/Assets/TextureDecoder.cpp src/Assets/TextureDecoder.h
    src/Assets/TangentGenerator.cpp src/Assets/TangentGenerator.h
    src/Assets/Material.h
    src/Math/Aabb.h src/Math/Plane.h src/Math/Frustum.h src/Math/Ray.h
    src/Assets/CgltfAdapter.cpp src/Assets/CgltfAdapter.h
    src/Assets/ModelImporter.h src/Assets/ModelImporter.cpp
    3rdparty/stb_image.cpp 3rdparty/ufbx/ufbx.c)
target_include_directories(KosmosAssets PUBLIC src/Assets src)
target_include_directories(KosmosAssets SYSTEM PRIVATE ${Stb_INCLUDE_DIR} ${CGLTF_INCLUDE_DIR}
    3rdparty/ufbx)
target_compile_features(KosmosAssets PUBLIC cxx_std_20 PRIVATE c_std_99)
target_compile_definitions(KosmosAssets PUBLIC GLM_FORCE_RADIANS GLM_FORCE_DEPTH_ZERO_TO_ONE)
target_link_libraries(KosmosAssets PUBLIC glm::glm
    PRIVATE basisu::basisu_encoder draco::draco meshoptimizer::meshoptimizer
        mikktspace::mikktspace WebP::webpdecoder)

add_library(KosmosScene STATIC
    src/Scene/Scene.cpp src/Scene/Scene.h src/Scene/SceneInstances.h
    src/Scene/SceneSerializer.cpp src/Scene/SceneSerializer.h src/Scene/SceneRenderSettings.h)
target_link_libraries(KosmosScene PUBLIC KosmosAssets PRIVATE nlohmann_json::nlohmann_json)

add_library(KosmosRenderer STATIC
    src/Renderer/ColorGrading.cpp src/Renderer/ColorGrading.h
    src/Renderer/Exposure.cpp src/Renderer/Exposure.h
    src/Renderer/LightClusters.cpp src/Renderer/LightClusters.h
    src/Renderer/FrameGraph.cpp src/Renderer/FrameGraph.h
    src/Renderer/TexturePool.cpp src/Renderer/TexturePool.h
    src/Renderer/FrameProfiler.cpp src/Renderer/FrameProfiler.h
    src/Renderer/SphericalHarmonics.cpp src/Renderer/SphericalHarmonics.h
    src/Renderer/RenderTypes.h src/Renderer/RenderSettings.h src/Renderer/ShaderTypes.h
    src/Renderer/RenderQueue.cpp src/Renderer/RenderQueue.h
    src/Renderer/GpuCulling.cpp
    src/Renderer/Environment.cpp src/Renderer/Environment.h
    src/Renderer/Shadow.cpp src/Renderer/Shadow.h
    src/Renderer/RenderPasses.cpp src/Renderer/RenderResources.cpp
    src/Renderer/Vulkan/VulkanSwapchain.cpp
    src/Renderer/Vulkan/VulkanContext.cpp src/Renderer/Vulkan/VulkanContext.h
    src/Renderer/Vulkan/VulkanResources.cpp src/Renderer/Vulkan/VulkanPipeline.cpp
    src/Renderer/Renderer.cpp src/Renderer/Renderer.h)
target_include_directories(KosmosRenderer PUBLIC src/Renderer)
# San Giuseppe Bridge (HDRI Haven), san_giuseppe_bridge_4k.hdr from Amazon Lumberyard Bistro.
# https://developer.nvidia.com/orca/amazon-lumberyard-bistro
target_compile_definitions(KosmosRenderer PUBLIC GLFW_INCLUDE_NONE
    PRIVATE KOSMOS_SHADER_DIR="${CMAKE_BINARY_DIR}/shaders"
        KOSMOS_ENVIRONMENT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/environment.hdr")
target_link_libraries(KosmosRenderer PUBLIC Vulkan::Vulkan KosmosAssets PRIVATE glfw)

add_library(KosmosRuntime STATIC src/Runtime/AssetManager.cpp src/Runtime/AssetManager.h)
target_link_libraries(KosmosRuntime PUBLIC KosmosScene KosmosRenderer)

add_executable(KosmosEditor
    src/Editor/main.cpp src/Editor/Editor.cpp src/Editor/Editor.h
    src/Editor/EditorPanels.cpp src/Editor/EditorImport.cpp src/Editor/EditorScene.cpp
    src/Editor/EditorCamera.cpp src/Editor/EditorCamera.h
    src/Editor/LightGizmo.cpp
    src/Editor/TransformGizmo.cpp src/Editor/TransformGizmo.h src/Editor/EditorViewport.h)
set_target_properties(KosmosEditor PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
target_link_libraries(KosmosEditor PRIVATE KosmosRuntime glfw imgui::imgui)
if(WIN32)
    target_link_libraries(KosmosEditor PRIVATE comdlg32)
endif()
foreach(TARGET IN ITEMS KosmosAssets KosmosScene KosmosRenderer KosmosRuntime KosmosEditor)
    set_property(TARGET ${TARGET} PROPERTY CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(${TARGET} PRIVATE /W4 /utf-8 $<$<COMPILE_LANGUAGE:CXX>:/permissive->)
        set_property(TARGET ${TARGET} PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endforeach()

include(cmake/Shaders.cmake)
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT KosmosEditor)
