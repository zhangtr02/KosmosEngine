find_program(SLANGC_EXECUTABLE NAMES slangc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)

# Each variant has its own preprocessor defines, entry points and include dependencies.
function(add_shader name source)
    cmake_parse_arguments(SHADER "" "" "STAGES;DEFINES" ${ARGN})
    set(input "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${source}.slang")
    set(defines ${SHADER_DEFINES})
    list(TRANSFORM defines PREPEND "-D")
    foreach(stage IN LISTS SHADER_STAGES)
        set(profile spirv_1_6)
        # Slang requires this profile for GatherRed. No dynamic gather offsets are used.
        if(stage STREQUAL "fragment" AND (source STREQUAL "ssr" OR source STREQUAL "hiz"))
            set(profile spirv_1_6+spvImageGatherExtended)
        endif()
        set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders/${name}.${stage}.spv")
        add_custom_command(
            OUTPUT "${output}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
            COMMAND "${SLANGC_EXECUTABLE}" "${input}" ${defines}
                -entry "${stage}Main" -stage "${stage}" -target spirv -profile "${profile}"
                -matrix-layout-column-major -fvk-use-entrypoint-name
                -depfile "${output}.d" -o "${output}"
            DEPENDS "${input}" "${SLANGC_EXECUTABLE}"
            DEPFILE "${output}.d"
            COMMENT "Compiling Slang ${name} ${stage}"
            VERBATIM)
        list(APPEND outputs "${output}")
    endforeach()
    set(SHADER_OUTPUTS ${SHADER_OUTPUTS} ${outputs} PARENT_SCOPE)
endfunction()

# One depth tile size for the frame graph, depth reduction and SSR traversal.
set(hiz_tile HIZ_TILE_SIZE=8)
target_compile_definitions(KosmosRenderer PRIVATE ${hiz_tile})
add_shader(hiz hiz STAGES vertex fragment DEFINES ${hiz_tile})
add_shader(taa taa STAGES vertex fragment)
add_shader(ssr ssr STAGES vertex fragment DEFINES ${hiz_tile})
add_shader(forward forward STAGES vertex fragment)
# The camera depth pass shares the forward vertex shader and material evaluation.
add_shader(surface forward STAGES fragment DEFINES SSR_SURFACE)
# One diagnostic fragment per material binding scheme, shared by all surface views.
add_shader(debug forward STAGES fragment DEFINES DEBUG_SURFACE)
add_shader(bindless_debug forward STAGES fragment DEFINES STANDARD_MATERIAL BINDLESS DEBUG_SURFACE)
add_shader(standard forward STAGES vertex fragment DEFINES STANDARD_MATERIAL)
add_shader(bindless forward STAGES vertex fragment DEFINES STANDARD_MATERIAL BINDLESS)
add_shader(bindless_surface forward STAGES fragment DEFINES STANDARD_MATERIAL BINDLESS SSR_SURFACE)
# Masked materials share the standard vertex shader.
add_shader(standard_masked forward STAGES fragment DEFINES STANDARD_MATERIAL ALPHA_MASK)
add_shader(depth depth STAGES vertex fragment)
add_shader(velocity depth STAGES vertex fragment DEFINES VELOCITY DIRECT_ONLY)
add_shader(picking depth STAGES vertex fragment DEFINES PICKING)
add_shader(direct_picking depth STAGES vertex DEFINES PICKING DIRECT_ONLY)
# Devices with a smaller storage buffer limit use the same vertices without the draw buffer.
add_shader(direct_depth depth STAGES vertex DEFINES DIRECT_ONLY)
add_shader(direct_forward forward STAGES vertex DEFINES DIRECT_ONLY)
add_shader(direct_standard forward STAGES vertex DEFINES DIRECT_ONLY STANDARD_MATERIAL)
add_shader(ssao ssao STAGES vertex fragment)
add_shader(bloom bloom STAGES vertex fragment)
add_shader(postprocess postprocess STAGES vertex fragment)
add_shader(exposure_metering exposure_metering STAGES compute)
add_shader(culling culling STAGES compute)
add_shader(compact compact STAGES compute)
add_shader(ibl_prefilter ibl_prefilter STAGES compute)
add_shader(brdf_lut brdf_lut STAGES compute)

add_custom_target(KosmosShaders DEPENDS ${SHADER_OUTPUTS})
add_dependencies(KosmosRenderer KosmosShaders)
