
if (CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
    set(SHADER_COMPILER shader_compiler)
    set(SHADER_HOST_DEFS)
else()
    set(SHADER_COMPILER wine ${CMAKE_BINARY_DIR}/bin/shader_compiler.exe)
    set(SHADER_HOST_DEFS -DARRAY_GRAD_FLOAT3)
endif()

function(add_shader TARGET_NAME SRC_FILE TARGET_LEVEL)
    set(SHADER_OUTPUT ${CMAKE_BINARY_DIR}/shaders/${TARGET_NAME}.bin)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/shaders")
    add_custom_command(
        OUTPUT ${SHADER_OUTPUT}
        COMMAND ${SHADER_COMPILER} -O3 -t ${TARGET_LEVEL} ${SHADER_HOST_DEFS} ${ARGN} ${CMAKE_CURRENT_SOURCE_DIR}/${SRC_FILE} -o ${SHADER_OUTPUT}
        MAIN_DEPENDENCY ${CMAKE_CURRENT_SOURCE_DIR}/${SRC_FILE}
    )
    add_custom_target(${TARGET_NAME} ALL DEPENDS ${SHADER_OUTPUT})
    add_dependencies(${TARGET_NAME} shader_compiler)
endfunction()

add_shader(standard_vs standard_vs.hlsl vs_4_0)
add_shader(decoration_vs standard_vs.hlsl vs_4_0 -DINSTANCED)
add_shader(character_vs character_vs.hlsl vs_4_0)
add_shader(transformed_vs transformed_vs.hlsl vs_4_0)
add_shader(editor_lightmap_vs editor_lightmap_vs.hlsl vs_4_0)
add_shader(particle_vs particle_vs.hlsl vs_4_0)
add_shader(particle_stretched_vs particle_vs.hlsl vs_4_0 -DSTRETCHED)
add_shader(weather_vs particle_vs.hlsl vs_4_0 -DWEATHER)
add_shader(shadow_standard_vs shadow_standard_vs.hlsl vs_4_0)
add_shader(shadow_character_vs shadow_character_vs.hlsl vs_4_0)
add_shader(shadow_standard_cutout_vs shadow_standard_vs.hlsl vs_4_0 -DCUTOUT)
add_shader(shadow_character_cutout_vs shadow_character_vs.hlsl vs_4_0 -DCUTOUT)

add_shader(outline_character_vs outline_character_vs.hlsl vs_4_0)
add_shader(outline_standard_vs outline_standard_vs.hlsl vs_4_0)

add_shader(standard_ps standard_ps.hlsl ps_4_0)
add_shader(standard_nogas_ps standard_ps.hlsl ps_4_0 -DMAX_GAS_REGIONS=0)
add_shader(terrain_ps standard_ps.hlsl ps_4_0 -DTERRAIN)
add_shader(terrain_nogas_ps standard_ps.hlsl ps_4_0 -DTERRAIN -DMAX_GAS_REGIONS=0)
add_shader(terrain_mirror_ps standard_ps.hlsl ps_4_0 -DTERRAIN -DMIRROR_IMAGE)
add_shader(decoration_ps standard_ps.hlsl ps_4_0 -DINSTANCE_LIGHT)
add_shader(decoration_nogas_ps standard_ps.hlsl ps_4_0 -DINSTANCE_LIGHT -DMAX_GAS_REGIONS=0)
add_shader(ui_ps ui_ps.hlsl ps_4_0)
add_shader(ui_sdf_ps ui_ps.hlsl ps_4_0 -DUI_SDF)
add_shader(shadow_debug_ps shadow_debug_ps.hlsl ps_4_0)
add_shader(shadow_cutout_ps shadow_cutout_ps.hlsl ps_4_0)
add_shader(outline_ps outline_ps.hlsl ps_4_0)

add_shader(gamma_vs gamma_vs.hlsl vs_4_0)
add_shader(gamma_ps gamma_ps.hlsl ps_4_0)

add_shader(scenefx_ps scenefx_ps.hlsl ps_4_0)

add_shader(depth_resolve_ps depth_resolve_ps.hlsl ps_4_1)
add_shader(depth_resolve_farthest_ps depth_resolve_ps.hlsl ps_4_1 -DFARTHEST)
add_shader(depth_copy_ps depth_resolve_ps.hlsl ps_4_0 -DSINGLE_SAMPLE)
