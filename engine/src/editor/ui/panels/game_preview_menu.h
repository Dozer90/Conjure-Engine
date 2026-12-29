#pragma once

#include "conjure/editor/user_settings.h"

#include "conjure/core/types.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::kit {
    class panel_shell;
    struct rect;
}

namespace conjure::editor::ui {

    // The editor's Game header and its local, cancellable Customise Previews draft.
    class game_preview_menu {
        private:
            struct row {
                game_shape shape = {};
                std::string originalName = {};
                u64 key = 0;
                bool shown = true;
            };

            game_previews mOriginal = {};
            std::optional<game_previews> mUnsavedBase = {};
            std::vector<std::string> mHidden = {};
            std::vector<row> mRows = {};
            std::string_view mDeviceGroup = {};
            std::string mProblem = {};
            u64 mNextKey = 0;
            bool mRequested = false;

        public:
            void draw(editor_context &context, kit::panel_shell &shell);
            void request() noexcept {
                mRequested = true;
            }

        private:
            void begin_edit(editor_context &context);
            [[nodiscard]] bool save(editor_context &context);
            void customise(editor_context &context);
            void visibility(const std::string &name, std::string_view label, const kit::rect &area);
            void draw_presets();
            void draw_devices();
            void draw_custom();
    };
}
