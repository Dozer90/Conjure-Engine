#pragma once

#include "conjure/core/clock.h"
#include "conjure/core/image.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/result.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/texture_asset.h"
#endif

#include <array>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::platform {
    class window;
}

namespace conjure::engine {
    class project;
    struct export_report;
}

namespace conjure::engine::game_icon {

    inline constexpr std::array<u32, 9> SIZES = {16, 20, 24, 32, 40, 48, 64, 128, 256};

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // Shared with the start screen. Only files below the project's own root qualify, even through links.
    [[nodiscard]] core::result<renderer::texture_asset> read_picture(const project &game, bool generateMips);
#endif

    [[nodiscard]] std::vector<core::image> pictures(const project &game, std::vector<std::string> &warnings);
    [[nodiscard]] std::string launcher_id(std::string_view name);
    [[nodiscard]] core::result<std::vector<core::image>> load(const std::filesystem::path &root);
    void apply(platform::window &window, const std::filesystem::path &root);

    // Only the staging folder of an export with a player. Icon errors become warnings.
    void stage(
      const project &game,
      const std::filesystem::path &output,
      export_report &report,
      const std::function<bool()> &proceed,
      core::clock &clock = core::default_clock()
    );

#if CONJURE_PLATFORM_WINDOWS
    // The program is a complete staged copy. Write and verify resources on a separate disposable copy.
    [[nodiscard]] core::status embed(
      const std::filesystem::path &program,
      std::span<const core::image> images,
      const std::function<bool()> &proceed,
      core::clock &clock = core::default_clock()
    );
#endif
}
