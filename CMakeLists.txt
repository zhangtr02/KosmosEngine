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
    src/Core/Entity.h
    src/Core/Time.h
    src/Core/FileIO.cpp src/Core/FileIO.h
    src/Core/JobSystem.cpp src/Core/JobSystem.h
    src/Core/SceneTimings.h
    src/Core/SystemPaths.cpp src/Core/SystemPaths.h
    src/Core/Physics/ColliderGeometry.h
    src/Core/Physics/CollisionFilter.h
    src/Core/Physics/PhysicsBody.h
    src/Core/Physics/PhysicsMaterial.h
    src/Core/Rendering/CameraSettings.h
    src/Core/Rendering/SceneRenderSettings.h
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

add_subdirectory(src/Assets)

add_library(KosmosAnimation STATIC
    src/Animation/AnimationSampler.cpp src/Animation/AnimationSampler.h
    src/Animation/Animator.cpp src/Animation/Animator.h
    src/Animation/ModelPose.h
)
target_link_libraries(KosmosAnimation PUBLIC KosmosAssets)

add_library(KosmosInput STATIC
    src/Input/Input.cpp src/Input/Input.h
)
target_link_libraries(KosmosInput PUBLIC KosmosCore)

add_library(KosmosPlatform STATIC
    src/Platform/FileDialogs.cpp src/Platform/FileDialogs.h
    src/Platform/GlfwInput.cpp src/Platform/GlfwInput.h
    src/Platform/Process.cpp src/Platform/Process.h
    src/Platform/Window.cpp src/Platform/Window.h
)
target_compile_definitions(KosmosPlatform PRIVATE GLFW_INCLUDE_NONE)
target_link_libraries(KosmosPlatform PUBLIC KosmosInput PRIVATE glfw)
if(WIN32)
    target_link_libraries(KosmosPlatform PRIVATE comdlg32 ole32 uuid)
endif()

add_library(KosmosScene STATIC
    src/Scene/ComponentMap.h
    src/Scene/EditorCameraState.h
    src/Scene/EntityManager.cpp src/Scene/EntityManager.h
    src/Scene/Scene.cpp src/Scene/Scene.h
    src/Scene/SceneQuery.cpp src/Scene/SceneQuery.h
    src/Scene/SceneSerializer.cpp src/Scene/SceneSerializer.h
    src/Scene/Components/CameraComponent.h
    src/Scene/Components/CameraControllerComponent.h
    src/Scene/Components/CharacterControllerComponent.h
    src/Scene/Components/ColliderComponent.cpp src/Scene/Components/ColliderComponent.h
    src/Scene/Components/LightComponent.h
    src/Scene/Components/ModelComponent.h
    src/Scene/Components/MotionComponent.h
    src/Scene/Components/RigidBodyComponent.h
    src/Scene/Components/TransformComponent.h
    src/Scene/Systems/AnimationSystem.cpp src/Scene/Systems/AnimationSystem.h
    src/Scene/Systems/CameraSystem.cpp src/Scene/Systems/CameraSystem.h
    src/Scene/Systems/TransformSystem.cpp src/Scene/Systems/TransformSystem.h
)
target_link_libraries(KosmosScene PUBLIC KosmosAnimation PRIVATE nlohmann_json::nlohmann_json)

add_library(KosmosPhysics STATIC
    src/Physics/MeshCooker.cpp src/Physics/MeshCooker.h
    src/Physics/PhysicsEvent.h
    src/Physics/PhysicsQuery.h
    src/Physics/PhysicsShapeCache.cpp src/Physics/PhysicsShapeCache.h
    src/Physics/PhysicsWorld.cpp src/Physics/PhysicsWorld.h
    src/Physics/Jolt/JoltContactListener.h
    src/Physics/Jolt/JoltLayers.h
    src/Physics/Jolt/JoltMesh.h
)
target_link_libraries(KosmosPhysics PUBLIC KosmosAssets KosmosMath PRIVATE Jolt::Jolt)

add_subdirectory(src/Renderer)

add_subdirectory(src/Runtime)

set(KOSMOS_BIN_DIR "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
add_library(KosmosCooking STATIC
    src/Cooking/AssetCooker.cpp src/Cooking/AssetCooker.h
)
target_link_libraries(KosmosCooking PUBLIC KosmosProject PRIVATE KosmosAssets KosmosScene KosmosPhysics)

add_executable(KosmosCooker src/Cooker/main.cpp)
target_link_libraries(KosmosCooker PRIVATE KosmosCooking)

add_executable(KosmosPlayer
    src/Player/main.cpp
    src/Player/Benchmark.cpp src/Player/Benchmark.h
    src/Player/Player.cpp src/Player/Player.h
)
target_link_libraries(KosmosPlayer PRIVATE KosmosRuntime nlohmann_json::nlohmann_json)

add_subdirectory(src/Editor)
set_target_properties(KosmosEditor KosmosPlayer KosmosCooker PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${KOSMOS_BIN_DIR}")

foreach(TARGET IN ITEMS KosmosCore KosmosProject KosmosMath KosmosInput KosmosPlatform
        KosmosAssets KosmosAnimation KosmosScene KosmosPhysics KosmosRenderer KosmosRuntime
        KosmosEditor KosmosPlayer KosmosCooking KosmosCooker)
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
