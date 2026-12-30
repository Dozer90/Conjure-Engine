#include "conjure/renderer/shader_asset.h"
#include "conjure/renderer/renderer_error.h"

#include "conjure/core/error.h"

#include <array>
#include <utility>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    /// <summary>
    /// Every shader permutation the renderer loads, as (name, vertexEntry, pixelEntry, computeEntry,
    /// pixelDefines, vertexDefines). This is the list pipeline_cache and imgui_renderer resolve their
    /// programs in (renderer/shader_program_loader.h; design R18, code sweep F395), so an entry missing
    /// here fails program resolution. The other list is engine/shaders/CMakeLists.txt, which names what the
    /// build compiles. test_shader_asset holds the two against each other. The Scene selection programs are
    /// resolved on first selection. The sprite mask shares the sprite vertex shader, with SELECTION=1 naming
    /// the separate pixel stage in the program key.
    /// </summary>
    const std::array<shader_program_desc, 37> &program_table() {
        static const std::array<shader_program_desc, 37> table = {{
          {"shadow_depth", "vs_main", "", "", "", "ALPHA_MASK=0"},
          {"shadow_depth", "vs_main", "ps_main", "", "ALPHA_MASK=1", "ALPHA_MASK=1"},
          {"depth_prepass", "vs_main", "ps_main", "", "ALPHA_MASK=0", ""},
          {"depth_prepass", "vs_main", "ps_main", "", "ALPHA_MASK=1", ""},
          {"forward_pbr", "vs_main", "ps_main", "", "ALPHA_MASK=0", ""},
          {"forward_pbr", "vs_main", "ps_main", "", "ALPHA_MASK=1", ""},
          {"skylight", "vs_main", "ps_main", "", "", ""},
          {"skylight_transmission", "", "", "cs_main", "", ""},
          {"skylight_multiple", "", "", "cs_main", "", ""},
          {"skylight_table", "", "", "cs_main", "", ""},
          {"skylight_diffuse", "", "", "cs_main", "", ""},
          {"skylight_specular", "", "", "cs_main", "", ""},
          {"skybox", "vs_main", "ps_main", "", "", ""},
          {"sprite", "vs_main", "ps_main", "", "", ""},
          {"debug_draw", "vs_main", "ps_main", "", "", ""},
          {"tonemap", "vs_main", "ps_main", "", "", ""},
          {"blit", "vs_main", "ps_main", "", "ENCODE_SRGB=0", ""},
          {"blit", "vs_main", "ps_main", "", "ENCODE_SRGB=1", ""},
          {"clear", "vs_main", "ps_main", "", "", ""},
          {"ibl_brdf_lut", "vs_main", "ps_main", "", "", ""},
          {"imgui", "vs_main", "ps_main", "", "", ""},
          {"light_cull", "", "", "cs_main", "", ""},
          {"ssao_gtao", "", "", "cs_main", "", ""},
          {"ssao_blur_h", "", "", "cs_horizontal", "", ""},
          {"ssao_blur_v", "", "", "cs_vertical", "", ""},
          {"exposure_histogram", "", "", "cs_main", "", ""},
          {"exposure_adapt", "", "", "cs_main", "", ""},
          {"bloom_down", "", "", "cs_main", "", ""},
          {"bloom_up", "", "", "cs_main", "", ""},
          {"light_cull_msaa", "", "", "cs_main", "", ""},
          {"msaa_depth_resolve", "vs_main", "ps_main", "", "", ""},
          {"msaa_hdr_resolve", "", "", "cs_main", "", ""},
          {"fxaa", "vs_main", "ps_main", "", "", ""},
          {"ui", "vs_main", "ps_main", "", "", ""},
          {"selection_mesh", "vs_main", "ps_main", "", "", ""},
          {"sprite", "vs_main", "ps_selection", "", "SELECTION=1", ""},
          {"selection_edge", "vs_main", "ps_main", "", "", ""},
        }};
        return table;
    }
}

shader_asset::shader_asset() {}

shader_asset::shader_asset(shader_program_desc desc) :
    mDesc(std::move(desc)) {}

shader_asset::~shader_asset() {}

std::span<const shader_program_desc> shader_asset::built_in_programs() noexcept {
    return program_table();
}

core::result<shader_asset> shader_asset::find_built_in(
  std::string_view name,
  std::string_view pixelDefines,
  std::string_view vertexDefines
) {
    for (const shader_program_desc &program : program_table()) {
        if (program.name == name && program.pixelDefines == pixelDefines && program.vertexDefines == vertexDefines) {
            return shader_asset(program);
        }
    }
    return core::make_error(
      core::error_code::NOT_FOUND,
      "shader_asset: no built-in program '{}' with defines '{}' / '{}'",
      name,
      pixelDefines,
      vertexDefines
    );
}

core::result<void> shader_asset::validate(rhi::shader_library &library) const {
    const auto check = [&library, this](std::string_view entry, std::string_view defines) -> core::result<void> {
        if (entry.empty()) {
            return core::result<void>();
        }
        rhi::shader_key key = {};
        key.name = mDesc.name;
        key.entry = entry;
        key.defines = defines;
        if (!library.contains(key)) {
            return core::make_error(
              renderer_error::SHADER_NOT_FOUND,
              "shader '{}' entry '{}' defines '{}' is not in the shader library",
              key.name,
              key.entry,
              key.defines
            );
        }
        return core::result<void>();
    };
    CONJURE_TRY(check(mDesc.vertexEntry, mDesc.vertexDefines));
    CONJURE_TRY(check(mDesc.pixelEntry, mDesc.pixelDefines));
    CONJURE_TRY(check(mDesc.computeEntry, ""));
    return core::result<void>();
}
