# The engine's shaders (docs/design/02_renderer.md 3.12). Every permutation is listed here as
# "source;entry;stage;defines" and compiled by conjure_add_shaders() into
# ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders (/<Config>/shaders on a multi-configuration generator, which puts the
# executables in bin/<Config>, code sweep F329) with an index.json that rhi::shader_library reads: the
# engine opens <executable directory>/shaders by default (renderer_subsystem::shader_directory), so the
# blobs are built next to conjure_editor and conjure_runtime, where an export's distribution directory
# also takes them from. The fullscreen triangle is the pair that proves the pipeline on every CI
# platform; the rest are the renderer's shaders: every permutation listed here must be a stage of a
# program in the table of engine/src/renderer/assets/shader_asset.cpp, the one list the renderer loads
# its pipelines and the ImGui backend from (docs/design/02_renderer.md R18;
# tests/renderer/test_shader_asset.cpp fails when the two lists disagree).

if(CMAKE_CONFIGURATION_TYPES)
    set(engineShaderOutputDir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/shaders")
else()
    set(engineShaderOutputDir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders")
endif()

# Every shared .hlsli is listed as a DEPENDENCIES entry: generators without depfile support (the
# windows-vs preset) rebuild the blobs from this list, and sourceHash in index.json covers them.
conjure_add_shaders(
    TARGET conjure_shaders
    OUTPUT_DIR "${engineShaderOutputDir}"
    INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/shared"
    DEPENDENCIES
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/brdf.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/colour.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/common.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/fullscreen.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/gpu_types.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/gtao.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/light_cull.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/light_tile.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/mesh_pass.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/noise.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/octahedral.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/selection.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/shadow_lookup.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/shadows.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/skylight.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/skylight_air.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/ssao_blur.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/tonemap.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/ui_coverage.hlsli"
        "${CMAKE_CURRENT_SOURCE_DIR}/shared/volume_tint.hlsli"
    SHADERS
        "fullscreen_triangle.hlsl;vs_main;vertex;"
        "fullscreen_triangle.hlsl;ps_main;pixel;"
        "shadow_depth.hlsl;vs_main;vertex;ALPHA_MASK=0,1"
        "shadow_depth.hlsl;ps_main;pixel;ALPHA_MASK=1"
        "depth_prepass.hlsl;vs_main;vertex;"
        "depth_prepass.hlsl;ps_main;pixel;ALPHA_MASK=0,1"
        "forward_pbr.hlsl;vs_main;vertex;"
        "forward_pbr.hlsl;ps_main;pixel;ALPHA_MASK=0,1"
        "skylight.hlsl;vs_main;vertex;"
        "skylight.hlsl;ps_main;pixel;"
        "skylight_transmission.hlsl;cs_main;compute;"
        "skylight_multiple.hlsl;cs_main;compute;"
        "skylight_table.hlsl;cs_main;compute;"
        "skylight_diffuse.hlsl;cs_main;compute;"
        "skylight_specular.hlsl;cs_main;compute;"
        "skybox.hlsl;vs_main;vertex;"
        "skybox.hlsl;ps_main;pixel;"
        "sprite.hlsl;vs_main;vertex;"
        "sprite.hlsl;ps_main;pixel;"
        "debug_draw.hlsl;vs_main;vertex;"
        "debug_draw.hlsl;ps_main;pixel;"
        "tonemap.hlsl;vs_main;vertex;"
        "tonemap.hlsl;ps_main;pixel;"
        "blit.hlsl;vs_main;vertex;"
        "blit.hlsl;ps_main;pixel;ENCODE_SRGB=0,1"
        "clear.hlsl;vs_main;vertex;"
        "clear.hlsl;ps_main;pixel;"
        "ibl_brdf_lut.hlsl;vs_main;vertex;"
        "ibl_brdf_lut.hlsl;ps_main;pixel;"
        "imgui.hlsl;vs_main;vertex;"
        "imgui.hlsl;ps_main;pixel;"
        "ui.hlsl;vs_main;vertex;"
        "ui.hlsl;ps_main;pixel;"
        "light_cull.hlsl;cs_main;compute;"
        "ssao_gtao.hlsl;cs_main;compute;"
        "ssao_blur_h.hlsl;cs_horizontal;compute;"
        "ssao_blur_v.hlsl;cs_vertical;compute;"
        "exposure_histogram.hlsl;cs_main;compute;"
        "exposure_adapt.hlsl;cs_main;compute;"
        "bloom_down.hlsl;cs_main;compute;"
        "bloom_up.hlsl;cs_main;compute;"
        "light_cull_msaa.hlsl;cs_main;compute;"
        "msaa_depth_resolve.hlsl;vs_main;vertex;"
        "msaa_depth_resolve.hlsl;ps_main;pixel;"
        "msaa_hdr_resolve.hlsl;cs_main;compute;"
        "fxaa.hlsl;vs_main;vertex;"
        "fxaa.hlsl;ps_main;pixel;"
        "selection_mesh.hlsl;vs_main;vertex;"
        "selection_mesh.hlsl;ps_main;pixel;"
        "sprite.hlsl;ps_selection;pixel;SELECTION=1"
        "selection_edge.hlsl;vs_main;vertex;"
        "selection_edge.hlsl;ps_main;pixel;"
)
