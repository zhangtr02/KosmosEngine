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
find_package(Stb REQUIRED)
find_package(WebP CONFIG REQUIRED)
find_path(CGLTF_INCLUDE_DIR NAMES cgltf.h REQUIRED)
find_program(SLANGC_EXECUTABLE NAMES slangc
    HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)

add_library(KosmosAssets STATIC
    src/Assets/Model.cpp src/Assets/Model.h
    src/Assets/Scene.cpp src/Assets/Scene.h
    src/Assets/ImportFiles.cpp src/Assets/ImportFiles.h
    src/Assets/GltfImporter.cpp src/Assets/GltfImporter.h
    src/Assets/GltfData.cpp src/Assets/GltfData.h
    src/Assets/FbxImporter.cpp src/Assets/FbxImporter.h
    src/Assets/TextureImporter.cpp src/Assets/TextureImporter.h
    src/Assets/Tangents.cpp src/Assets/Tangents.h
    3rdparty/cgltf.cpp 3rdparty/stb_image.cpp 3rdparty/ufbx/ufbx.c)
target_include_directories(KosmosAssets PUBLIC src/Assets)
target_include_directories(KosmosAssets SYSTEM PRIVATE ${Stb_INCLUDE_DIR} ${CGLTF_INCLUDE_DIR}
    3rdparty/ufbx)
target_compile_features(KosmosAssets PUBLIC cxx_std_20 PRIVATE c_std_99)
target_compile_definitions(KosmosAssets PUBLIC GLM_FORCE_RADIANS GLM_FORCE_DEPTH_ZERO_TO_ONE)
target_link_libraries(KosmosAssets PUBLIC glm::glm
    PRIVATE basisu::basisu_encoder draco::draco meshoptimizer::meshoptimizer
        mikktspace::mikktspace WebP::webpdecoder)

add_library(KosmosRenderer STATIC
    src/Renderer/ColorGrading.cpp src/Renderer/ColorGrading.h
    src/Renderer/Exposure.cpp src/Renderer/Exposure.h
    src/Renderer/FrameProfiler.cpp src/Renderer/FrameProfiler.h
    src/Renderer/SphericalHarmonics.cpp src/Renderer/SphericalHarmonics.h
    src/Renderer/VulkanRenderer.cpp src/Renderer/VulkanRenderer.h)
target_include_directories(KosmosRenderer PUBLIC src/Renderer)
# San Giuseppe Bridge (HDRI Haven), san_giuseppe_bridge_4k.hdr from Amazon Lumberyard Bistro.
# https://developer.nvidia.com/orca/amazon-lumberyard-bistro
target_compile_definitions(KosmosRenderer PUBLIC GLFW_INCLUDE_NONE
    PRIVATE KOSMOS_SHADER_DIR="${CMAKE_BINARY_DIR}/shaders"
        KOSMOS_ENVIRONMENT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/environment.hdr")
target_link_libraries(KosmosRenderer PUBLIC Vulkan::Vulkan KosmosAssets PRIVATE glfw)

add_executable(KosmosEditor
    src/Editor/main.cpp src/Editor/Editor.cpp src/Editor/Editor.h
    src/Editor/EditorImport.cpp
    src/Editor/Camera.cpp src/Editor/Camera.h
    src/Editor/TransformGizmo.cpp src/Editor/TransformGizmo.h src/Editor/Viewport.h)
set_target_properties(KosmosEditor PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
target_link_libraries(KosmosEditor PRIVATE KosmosRenderer glfw imgui::imgui)
if(WIN32)
    target_link_libraries(KosmosEditor PRIVATE comdlg32)
endif()
foreach(TARGET IN ITEMS KosmosAssets KosmosRenderer KosmosEditor)
    set_property(TARGET ${TARGET} PROPERTY CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(${TARGET} PRIVATE /W4 /utf-8 $<$<COMPILE_LANGUAGE:CXX>:/permissive->)
        set_property(TARGET ${TARGET} PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endforeach()

# Compile shaders offline; shader errors fail the build.
foreach(SHADER IN ITEMS mesh standard standard_masked picking shadow ssao bloom postprocess metering prefilter brdf_lut)
    set(SHADER_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${SHADER}.slang")
    set(DEFINES)
    if(SHADER STREQUAL "standard" OR SHADER STREQUAL "standard_masked")
        # The two standard material variants share one vertex shader.
        set(SHADER_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/mesh.slang")
        set(DEFINES -DSTANDARD_MATERIAL)
        set(STAGES vertex fragment)
        if(SHADER STREQUAL "standard_masked")
            list(APPEND DEFINES -DALPHA_MASK)
            set(STAGES fragment)
        endif()
    elseif(SHADER STREQUAL "picking")
        set(SHADER_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shadow.slang")
        set(DEFINES -DPICKING)
        set(STAGES vertex fragment)
    elseif(SHADER STREQUAL "mesh" OR SHADER STREQUAL "shadow" OR
       SHADER STREQUAL "ssao" OR SHADER STREQUAL "bloom" OR SHADER STREQUAL "postprocess")
        set(STAGES vertex fragment)
    else()
        set(STAGES compute)
    endif()
    foreach(STAGE IN LISTS STAGES)
        set(ENTRY "${STAGE}Main")
        set(OUTPUT "${CMAKE_BINARY_DIR}/shaders/${SHADER}.${STAGE}.spv")
        add_custom_command(
            OUTPUT "${OUTPUT}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/shaders"
            COMMAND "${SLANGC_EXECUTABLE}" "${SHADER_SOURCE}" ${DEFINES}
                -entry "${ENTRY}" -stage "${STAGE}"
                -target spirv -profile spirv_1_6 -matrix-layout-column-major -fvk-use-entrypoint-name
                -o "${OUTPUT}"
            DEPENDS "${SHADER_SOURCE}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.slang"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/environment.slang"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/brdf.slang"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/lighting.slang"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/transmission.slang"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/material.slang"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/skinning.slang"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/geometry.slang"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/morph.slang"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/fullscreen.slang" "${SLANGC_EXECUTABLE}"
            COMMENT "Compiling Slang ${SHADER} ${STAGE} shader"
            VERBATIM)
        list(APPEND SHADER_OUTPUTS "${OUTPUT}")
    endforeach()
endforeach()
add_custom_target(KosmosShaders DEPENDS ${SHADER_OUTPUTS})
add_dependencies(KosmosRenderer KosmosShaders)
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT KosmosEditor)
