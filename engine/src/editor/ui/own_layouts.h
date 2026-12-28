#pragma once

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor::ui {

    struct layout_tab {
        std::string name = "";
        bool open = false;

        bool operator==(const layout_tab &) const = default;
    };

    // Leaves contain ordered panel names. A split has exactly two children and the first one's share.
    struct layout_node {
        std::vector<layout_tab> tabs = {};
        std::string front = "";
        std::vector<layout_node> children = {};
        f32 share = 0.5f;
        bool vertical = false;

        bool operator==(const layout_node &) const = default;
    };

    struct floating_layout {
        f32 x = 0.0f;
        f32 y = 0.0f;
        f32 w = 0.0f;
        f32 h = 0.0f;
        layout_node tree = {};

        bool operator==(const floating_layout &) const = default;
    };

    struct layout_snapshot {
        layout_node dock = {};
        std::vector<floating_layout> floating = {};

        bool operator==(const layout_snapshot &) const = default;
    };

    struct named_layout {
        std::string id = "";
        std::string name = "";
        layout_snapshot data = {};

        bool operator==(const named_layout &) const = default;
    };

    // Owned by one workspace. The project remembers a preset id, never a second editable library.
    class own_layouts {
        private:
            std::filesystem::path mDirectory = {};
            std::string mOriginal = "";
            std::string mChanged = "";      // the file as another editor left it, for the next attempt
            std::string mError = "No user configuration folder is available.";
            std::vector<named_layout> mEntries = {};

        public:
            [[nodiscard]] const std::vector<named_layout> &entries() const noexcept {
                return mEntries;
            }

            [[nodiscard]] const std::string &error() const noexcept {
                return mError;
            }

            [[nodiscard]] const named_layout *find(std::string_view id) const;
            [[nodiscard]] core::status load(const std::filesystem::path &directory);
            [[nodiscard]] core::status save(std::string_view name, layout_snapshot data);
            [[nodiscard]] core::status update(std::string_view id, layout_snapshot data);
            [[nodiscard]] core::status rename(std::string_view id, std::string_view name);
            [[nodiscard]] core::status remove(std::string_view id);

        private:
            // After an attempt that another editor's change refused: the next one starts from that change. Returns the
            // entries it replaced. The caller keeps them while it works, because its id or name may point into them.
            [[nodiscard]] std::vector<named_layout> take_changes();
            [[nodiscard]] core::status commit(std::vector<named_layout> next);
    };

    // The toolbar chooses an action. The workspace takes it after drawing or before the next dockspace.
    enum class layout_action : u8 {
        NONE,
        USE,
        SAVE,
        UPDATE,
        RENAME,
        REMOVE
    };

    struct layout_menu_state {
        own_layouts library = {};
        std::string active = "";
        std::string target = "";
        std::string field = "";
        std::string error = "";
        layout_action action = layout_action::NONE;
        std::vector<std::string> fronts = {};
    };

}
