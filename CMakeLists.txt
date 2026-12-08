cmake_minimum_required(VERSION 3.24)
project(SulfurWindows LANGUAGES C)

if(NOT WIN32 OR NOT MINGW OR NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Configure this build with Clang from the MSYS2 CLANG64 shell. Use Bazel for Linux.")
endif()

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
find_package(Vulkan REQUIRED COMPONENTS glslc)
find_program(SPIRV_VAL spirv-val REQUIRED)
find_library(WINPTHREAD_STATIC_LIBRARY NAMES libwinpthread.a REQUIRED)

include(FetchContent)
FetchContent_Declare(monocypher
    URL https://codeload.github.com/LoupVaillant/Monocypher/tar.gz/refs/tags/4.0.3
    URL_HASH SHA256=a7cbae546fbdc489bca632c3747e1ceb8ca3d4bd39e2706a0916f28ccd280e50)
FetchContent_MakeAvailable(monocypher)
add_library(sulfur_monocypher STATIC
    "${monocypher_SOURCE_DIR}/src/monocypher.c"
    "${monocypher_SOURCE_DIR}/src/optional/monocypher-ed25519.c")
target_include_directories(sulfur_monocypher SYSTEM PUBLIC
    "${monocypher_SOURCE_DIR}/src" "${monocypher_SOURCE_DIR}/src/optional")

add_library(sulfur_window STATIC
    src/status.c
    src/appearance.c
    src/cache.c
    src/compute/dispatch.c
    src/compute/execution.c
    src/compute/pipeline.c
    src/compute/program.c
    src/device/device.c
    src/event/event.c
    src/event/loop.c
    src/format/image/image.c
    src/graphics/environment.c
    src/graphics/graphics.c
    src/graphics/material.c
    src/graphics/text.c
    src/input/input.c
    src/math/arithmetic/arithmetic.c
    src/math/coordinate/coordinate.c
    src/math/geometry/convex.c
    src/math/geometry/distance.c
    src/math/geometry/extrusion.c
    src/math/geometry/extrusion_surface.c
    src/math/geometry/geometry.c
    src/math/geometry/intersection.c
    src/math/geometry/mesh.c
    src/math/geometry/normals.c
    src/math/geometry/polygon.c
    src/math/geometry/polygon_3d.c
    src/math/geometry/primitive.c
    src/math/geometry/tangents.c
    src/math/matrix/matrix.c
    src/math/quaternion/quaternion.c
    src/math/spherical_harmonics/spherical_harmonics.c
    src/math/transform/transform.c
    src/math/vector/vector.c
    src/memory/buffer.c
    src/memory/memory.c
    src/memory/transfer.c
    src/mesh/attributes.c
    src/mesh/builder.c
    src/mesh/deduplication.c
    src/mesh/editing.c
    src/mesh/normals.c
    src/mesh/rebase.c
    src/mesh/storage.c
    src/mesh/tangents.c
    src/mesh/topology.c
    src/mesh/validation.c
    src/runtime/runtime.c
    src/scheduler/distribution.c
    src/scheduler/native.c
    src/scheduler/scheduler.c
    src/scheduler/workload.c
    src/text/font.c
    src/window/win32.c
    src/window/window.c
    src/window/window_context.c)
target_compile_definitions(sulfur_window PRIVATE _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
target_compile_options(sulfur_window PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_include_directories(sulfur_window PUBLIC include PRIVATE src "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/src")
target_link_libraries(sulfur_window PUBLIC Vulkan::Vulkan PRIVATE
    sulfur_monocypher "${WINPTHREAD_STATIC_LIBRARY}" user32 gdi32)

set(generated_graphics "${CMAKE_CURRENT_BINARY_DIR}/src/graphics")
file(MAKE_DIRECTORY "${generated_graphics}")

function(embed_graphics_shader name source stage header)
    set(shader "${CMAKE_CURRENT_SOURCE_DIR}/src/graphics/${source}")
    set(spirv "${generated_graphics}/${name}.spv")
    set(embed "${generated_graphics}/${header}")
    set(encoder "${CMAKE_CURRENT_SOURCE_DIR}/tools/windows/embed_spirv.cmake")
    add_custom_command(OUTPUT "${embed}"
        BYPRODUCTS "${spirv}"
        COMMAND Vulkan::glslc --target-env=vulkan1.0 "-fshader-stage=${stage}" ${ARGN} "${shader}" -o "${spirv}"
        COMMAND "${SPIRV_VAL}" --target-env vulkan1.0 "${spirv}"
        COMMAND "${CMAKE_COMMAND}" "-DINPUT=${spirv}" "-DOUTPUT=${embed}"
            "-DSYMBOL=sulfur_graphics_${name}_spirv" -P "${encoder}"
        DEPENDS "${shader}" src/graphics/material_sampling.glsl "${encoder}"
        VERBATIM)
    target_sources(sulfur_window PRIVATE "${embed}")
endfunction()

foreach(stage vert frag)
    embed_graphics_shader(${stage} draw.${stage} ${stage} draw_${stage}_spirv.h)
    embed_graphics_shader(geometry_${stage} draw.${stage} ${stage} geometry_${stage}_spirv.h -DSULFUR_GEOMETRY)
    embed_graphics_shader(texture_${stage} draw.${stage} ${stage} texture_${stage}_spirv.h -DSULFUR_GEOMETRY -DSULFUR_TEXTURE)
    embed_graphics_shader(normal_${stage} draw.${stage} ${stage} normal_${stage}_spirv.h -DSULFUR_NORMAL)
endforeach()
embed_graphics_shader(custom_draw_vert draw.vert vert custom_draw_vert_spirv.h -DSULFUR_CUSTOM_DRAW)
embed_graphics_shader(custom_post_vert draw.vert vert custom_post_vert_spirv.h -DSULFUR_CUSTOM_POST)
embed_graphics_shader(composite_frag draw.frag frag composite_frag_spirv.h -DSULFUR_COMPOSITE)
embed_graphics_shader(material_pack draw.frag comp material_pack_spirv.h -DSULFUR_PACK_MATERIAL_MAP)
embed_graphics_shader(optical_depth draw.frag comp optical_depth_spirv.h -DSULFUR_OPTICAL_DEPTH)
foreach(mode RANGE 8)
    embed_graphics_shader(environment_${mode} environment.comp comp environment_${mode}.inc -DMODE=${mode})
endforeach()

function(material_shader model stages)
    foreach(stage IN LISTS stages)
        set(name material_${model}_${stage})
        embed_graphics_shader(${name} draw.${stage} ${stage} ${name}_spirv.h -DSULFUR_MATERIAL ${ARGN})
    endforeach()
endfunction()

set(traditional -DSULFUR_MATERIAL_TRADITIONAL)
set(lighting ${traditional} -DSULFUR_LIGHTING)
set(layers ${lighting} -DSULFUR_PBR_LAYER_MAPS)
set(optical ${layers} -DSULFUR_OPTICAL_MAPS)
set(packed ${lighting} -DSULFUR_PBR_LAYER_MAPS -DSULFUR_PACKED_MAPS)
set(compact ${lighting} -DSULFUR_OPTICAL_MAPS -DSULFUR_OPTICAL_COMPACT)
material_shader(unlit "vert;frag")
material_shader(traditional "vert;frag" ${traditional})
material_shader(lighting "vert;frag" ${lighting})
material_shader(shadow "vert;frag" -DSULFUR_SHADOW)
material_shader(shadow_opaque vert -DSULFUR_SHADOW_OPAQUE)
material_shader(environment_traditional frag ${traditional} -DSULFUR_IBL)
material_shader(environment_lighting frag ${lighting} -DSULFUR_IBL)
material_shader(lighting_layers "vert;frag" ${layers})
material_shader(environment_lighting_layers frag ${layers} -DSULFUR_IBL)
material_shader(lighting_optical "vert;frag" ${optical})
material_shader(environment_lighting_optical frag ${optical} -DSULFUR_IBL)
material_shader(lighting_packed "vert;frag" ${packed})
material_shader(environment_lighting_packed frag ${packed} -DSULFUR_IBL)
material_shader(lighting_optical_compact "vert;frag" ${compact})
material_shader(environment_lighting_optical_compact frag ${compact} -DSULFUR_IBL)
material_shader(environment_lighting_optical_minimal frag ${compact} -DSULFUR_IBL -DSULFUR_OPTICAL_MINIMAL)

add_executable(sulfur_window_demo examples/window/native.c)
target_compile_options(sulfur_window_demo PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(sulfur_window_demo PRIVATE sulfur_window)
