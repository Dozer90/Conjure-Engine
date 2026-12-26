#pragma once

#include "conjure/editor/ui/editor_panel.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"

#include <memory>

namespace conjure::editor::ui {

    /// <summary>
    /// The project's single Properties tab. An explicit open overrides the lock, which lasts for this session.
    /// Settings and cooked facts come from the source's importer.
    /// </summary>
    class CONJURE_API asset_properties_panel final : public editor_panel {
        public:
            static constexpr const char *REGISTRY_NAME = "asset_properties";

        private:
            struct state;
            std::unique_ptr<state> mState{};

        public:
            asset_properties_panel();
            ~asset_properties_panel() override;

        public:
            /// <summary>
            /// Follows a selection while open and unlocked. An explicit request replaces even a locked selection.
            /// </summary>
            void show(const assets::asset_id &id, bool explicitOpen);

            /// <summary>
            /// The displayed file's stable identity or the null uuid before a file has been chosen.
            /// </summary>
            [[nodiscard]] assets::asset_id shown() const noexcept;

            /// <summary>
            /// Whether a single click in Assets leaves the shown file alone.
            /// </summary>
            [[nodiscard]] bool locked() const noexcept;

            /// <summary>
            /// Fills the body to the edges with the property grid.
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Draws the file's head, import problems, settings, cooked facts and source details.
            /// </summary>
            void draw_contents(editor_context &context, kit::panel_shell &shell) override;
    };
}
