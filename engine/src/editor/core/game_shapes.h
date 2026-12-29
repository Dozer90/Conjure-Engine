#pragma once

#include "conjure/editor/user_settings.h"

#include <span>
#include <string>
#include <string_view>

namespace conjure::editor {
    class editor_context;

    // Stored by name. Labels can contain spaces, punctuation, and the orientation of a device.
    struct game_preset {
        game_shape shape = {};
        std::string_view group = {};
        std::string label = {};
        std::string_view model = {};
        bool portrait = false;
    };

    inline constexpr usize MAX_CUSTOM_PREVIEWS = 64;
    inline constexpr usize MAX_PREVIEW_NAME = 96;

    [[nodiscard]] std::span<const game_preset> game_presets();
    [[nodiscard]] bool valid_custom_shape(const game_shape &shape);
    [[nodiscard]] bool preview_visible(const game_previews &menu, std::string_view name);
    // Null for Free Aspect, a hidden row, or a name no longer present.
    [[nodiscard]] const game_shape *find_game_shape(const game_previews &menu, std::string_view name);

    // Read the latest settings before writing the edited list. False means the list changed on disk.
    [[nodiscard]] core::result<bool> save_preview_list(
      const std::filesystem::path &folder, const game_previews &original, const game_previews &next
    );

    // Empty for a size this device can show. Ratios always fit the available area.
    [[nodiscard]] std::string game_shape_problem(const editor_context &context, const game_shape &shape);
}
