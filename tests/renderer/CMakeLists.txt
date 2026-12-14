# renderer tests: one file per public header of conjure::renderer plus the topic files
# docs/design/02_renderer.md 10 names (culling, draw lists, cascades, the atlas allocator, the render
# graph, the transient pool, the GPU type mirror, the tonemap reference, exposure maths, the
# pipeline and resource caches, the warning latches, the display encoding, the null-device frame and the
# failure paths), the GTAO estimator and the shadow lookups compiled natively (test_gtao_reference.cpp,
# test_shadow_lookup_reference.cpp), the game UI's pass (test_ui_pass.cpp) and its SDF coverage compiled
# natively and held to the CPU rasteriser of the UI goldens (test_ui_coverage_reference.cpp, which compiles
# tests/support/engine/src/soft_raster.cpp into this binary: the renderer tests link no engine test support).
# Everything runs on the null device; the [gpu] cases create a WARP D3D12
# device and skip (exit 77) when precondition::SOFTWARE_GPU_ADAPTER does not hold, and the [gpu] cases of the
# Vulkan shaders create the CPU Vulkan device (lavapipe) and skip when precondition::SOFTWARE_VULKAN_ADAPTER does
# not. The shader index conjure_shaders produces is read through CONJURE_TEST_SHADER_DIR; the HLSL sources
# (gpu_types.hlsli, imgui.hlsl, ui.hlsl, tonemap.hlsli, colour.hlsli, gtao.hlsli, shadow_lookup.hlsli,
# ui_coverage.hlsli) through CONJURE_TEST_SHADER_SOURCE_DIR, CONJURE_TEST_TONEMAP_HLSLI, CONJURE_TEST_COLOUR_HLSLI,
# CONJURE_TEST_GTAO_HLSLI, CONJURE_TEST_SHADOW_LOOKUP_HLSLI and CONJURE_TEST_UI_COVERAGE_HLSLI. Private renderer
# headers (engine/src/renderer) are reachable because the topic tests exercise the internals directly.

if(NOT TARGET conjure::renderer)
    return()
endif()

set(CONJURE_RENDERER_TEST_SOURCES
    gltf_test_builder.cpp
    gltf_test_builder.h
    hlsl_shim.h
    hlsl_shim_glm.h
    renderer_imgui_frame_support.cpp
    renderer_imgui_frame_support.h
    renderer_test_support.cpp
    renderer_test_support.h
    test_camera.cpp
    test_cascade_builder.cpp
    test_components.cpp
    test_culling.cpp
    test_debug_draw.cpp
    test_debug_font.cpp
    test_display_encoding.cpp
    test_draw_list_builder.cpp
    test_environment_asset.cpp
    test_exposure_math.cpp
    test_gltf_importer.cpp
    test_gpu_ids.cpp
    test_gpu_resource_cache.cpp
    test_gpu_types.cpp
    test_gtao_reference.cpp
    test_imgui_renderer.cpp
    test_jpeg_xl.cpp
    test_light.cpp
    test_limits.cpp
    test_log_category.cpp
    test_material_asset.cpp
    test_mesh_asset.cpp
    test_model_asset.cpp
    test_pipeline_cache.cpp
    test_render_graph.cpp
    test_render_scene.cpp
    test_render_settings.cpp
    test_render_target.cpp
    test_renderer.cpp
    test_renderer_error.cpp
    test_renderer_failures.cpp
    test_renderer_gpu.cpp
    test_renderer_null_frame.cpp
    test_shader_asset.cpp
    test_shadow_atlas_allocator.cpp
    test_shadow_lookup_reference.cpp
    test_sprite_batch.cpp
    test_texture_asset.cpp
    test_tonemap_reference.cpp
    test_transient_pool.cpp
    test_ui_coverage_reference.cpp
    test_ui_draw_list.cpp
    test_ui_pass.cpp
    test_warn_latch.cpp
)

set(CONJURE_RENDERER_TEST_DEPS
    conjure::thirdparty::nvrhi
)
if(CONJURE_BUILD_EDITOR AND TARGET conjure::thirdparty::imgui)
    list(APPEND CONJURE_RENDERER_TEST_DEPS conjure::thirdparty::imgui)
endif()

conjure_add_test_module(renderer
    SOURCES
        ${CONJURE_RENDERER_TEST_SOURCES}
    DEPS
        ${CONJURE_RENDERER_TEST_DEPS}
    TIMEOUT 300
)

# The CPU rasteriser of the UI goldens, which test_ui_coverage_reference.cpp holds ui_coverage.hlsli to. Added after
# the module so it stays out of the module's source groups, which are rooted at this directory.
# conjure_test_support_engine compiles the same file, so this module must not link it as well (two definitions of
# every soft_raster function): soft_raster moves to a library of its own before a module needs both.
target_sources(conjure_renderer_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support/engine/src/soft_raster.cpp")
get_target_property(rendererTestLibraries conjure_renderer_tests LINK_LIBRARIES)
foreach(supportLibrary IN ITEMS conjure::test_support_engine conjure_test_support_engine)
    if(supportLibrary IN_LIST rendererTestLibraries)
        message(FATAL_ERROR "conjure_renderer_tests compiles soft_raster.cpp and must not link ${supportLibrary}")
    endif()
endforeach()

add_dependencies(conjure_renderer_tests conjure_shaders)
get_target_property(shaderOutputDir conjure_shaders CONJURE_SHADER_OUTPUT_DIR)
target_compile_definitions(conjure_renderer_tests PRIVATE
    CONJURE_TEST_SHADER_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${shaderOutputDir}>"
    CONJURE_TEST_SHADER_SOURCE_DIR="$<PATH:CMAKE_PATH,NORMALIZE,${PROJECT_SOURCE_DIR}/engine/shaders>"
    CONJURE_TEST_TONEMAP_HLSLI="$<PATH:CMAKE_PATH,NORMALIZE,${PROJECT_SOURCE_DIR}/engine/shaders/shared/tonemap.hlsli>"
    CONJURE_TEST_COLOUR_HLSLI="$<PATH:CMAKE_PATH,NORMALIZE,${PROJECT_SOURCE_DIR}/engine/shaders/shared/colour.hlsli>"
    CONJURE_TEST_GTAO_HLSLI="$<PATH:CMAKE_PATH,NORMALIZE,${PROJECT_SOURCE_DIR}/engine/shaders/shared/gtao.hlsli>"
    CONJURE_TEST_SHADOW_LOOKUP_HLSLI="$<PATH:CMAKE_PATH,NORMALIZE,${PROJECT_SOURCE_DIR}/engine/shaders/shared/shadow_lookup.hlsli>"
    CONJURE_TEST_UI_COVERAGE_HLSLI="$<PATH:CMAKE_PATH,NORMALIZE,${PROJECT_SOURCE_DIR}/engine/shaders/shared/ui_coverage.hlsli>"
)
target_include_directories(conjure_renderer_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/engine/src"
    "${PROJECT_SOURCE_DIR}/tests/support/engine/include"
)

# Every public header of the module must compile on its own (build-only check, part of ALL).
conjure_header_check(conjure_renderer)

# The depfiles of the shader build (cmake/ConjureShaders.cmake), both under a scratch directory whose name has a
# space: build.shader_depfile_rewrite runs cmake/ConjureShaderDepfile.cmake over handwritten depfiles case by case,
# build.shader_depfile_no_rebuild builds a one-shader project six times with the compilers and backends of this
# tree and fails when a build compiles a shader that nothing changed for, or misses one whose header changed. Only
# the Ninja and Makefile generators read depfiles, so the second entry exists only under them.
set(shaderDepfileTestRoot "${CMAKE_CURRENT_BINARY_DIR}/shader depfile tests")
add_test(NAME build.shader_depfile_rewrite
    COMMAND "${CMAKE_COMMAND}"
        "-DCONJURE_TEST_ROOT=${shaderDepfileTestRoot}"
        "-DCONJURE_DEPFILE_SCRIPT=${PROJECT_SOURCE_DIR}/cmake/ConjureShaderDepfile.cmake"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/shader_depfile_rewrite.cmake"
)
set_tests_properties(build.shader_depfile_rewrite PROPERTIES LABELS "build;renderer" TIMEOUT 60)

if(CMAKE_GENERATOR MATCHES "Ninja|Makefiles")
    # The probe compiles with the glslang this tree's shaders use (cmake/ConjureShaders.cmake, included by engine/).
    set(shaderDepfileGlslang "")
    if(CONJURE_RHI_VULKAN AND CONJURE_SPIRV_COMPILER STREQUAL "glslang")
        conjure_find_glslang(shaderDepfileGlslang shaderDepfileGlslangDependency)
    endif()
    add_test(NAME build.shader_depfile_no_rebuild
        COMMAND "${CMAKE_COMMAND}"
            "-DCONJURE_PROBE_ROOT=${shaderDepfileTestRoot}/probe"
            "-DCONJURE_PROBE_CMAKE_DIR=${PROJECT_SOURCE_DIR}/cmake"
            "-DCONJURE_PROBE_GENERATOR=${CMAKE_GENERATOR}"
            "-DCONJURE_PROBE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            "-DCONJURE_RHI_D3D12=${CONJURE_RHI_D3D12}"
            "-DCONJURE_RHI_VULKAN=${CONJURE_RHI_VULKAN}"
            "-DCONJURE_SPIRV_COMPILER=${CONJURE_SPIRV_COMPILER}"
            "-DCONJURE_DXC_EXECUTABLE=${CONJURE_DXC_EXECUTABLE}"
            "-DCONJURE_GLSLANG_EXECUTABLE=${shaderDepfileGlslang}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/shader_depfile_probe.cmake"
    )
    set_tests_properties(build.shader_depfile_no_rebuild PROPERTIES LABELS "build;renderer" TIMEOUT 180)
else()
    message(STATUS "tests: build.shader_depfile_no_rebuild is not registered, the ${CMAKE_GENERATOR} generator reads "
        "no depfiles")
endif()
