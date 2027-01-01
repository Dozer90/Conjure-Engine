#pragma once

#include "conjure/editor/ui/editor_panel.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"

#include <memory>
#include <string>
#include <string_view>

namespace conjure::editor::ui {

    /// <summary>
    /// The project's Properties panel and each open file's sidebar. An explicit open overrides
    /// the panel's lock for this session.
    /// Settings and cooked facts come from the source's importer.
    /// </summary>
    class CONJURE_API asset_properties_panel final : public editor_panel {
        public:
            static constexpr const char *REGISTRY_NAME = "asset_properties";
            static constexpr std::string_view PICTURE_PREFIX = "picture_";
            static constexpr std::string_view SOUND_PREFIX = "sound_";
            static constexpr std::string_view MODEL_PREFIX = "model_";

            /// <summary>The view beside a file's shared Properties settings.</summary>
            enum class preview_kind : u8 {
                PICTURE,
                SOUND,
                MODEL
            };

            /// <summary>These file tabs belong to the current session and dock next to Scene.</summary>
            [[nodiscard]] static bool file_tab(std::string_view name) noexcept {
                return name.starts_with(PICTURE_PREFIX) || name.starts_with(SOUND_PREFIX) ||
                  name.starts_with(MODEL_PREFIX);
            }

        private:
            friend class editor_workspace;

            // Consume the model sidebar's View Material action after the panel loop.
            [[nodiscard]] assets::asset_id take_material_request();

            [[nodiscard]] bool dragging_model() const;
            [[nodiscard]] bool submit_model(editor_context &context);

            struct state;
            std::unique_ptr<state> mState{};

        public:
            asset_properties_panel();

            /// <summary>
            /// A tab for one file with its own view and the project's shared pending import edits.
            /// </summary>
            asset_properties_panel(
              asset_properties_panel &properties, assets::asset_id source, preview_kind kind = preview_kind::PICTURE
            );
            ~asset_properties_panel() override;

            [[nodiscard]] std::string_view icon() const noexcept override;

            /// <summary>
            /// Handles F for a focused picture or model instead of framing an object in Scene.
            /// </summary>
            bool fit_picture();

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
            /// Stage a setting on the displayed file. A null value requests the importer's default.
            /// Returns false if the setting or its editable source no longer exists.
            /// </summary>
            [[nodiscard]] bool stage(
              editor_context &context,
              std::string_view key,
              const core::json::document &value
            );

            /// <summary>
            /// The project close question, empty if nothing is waiting after reconciling external edits.
            /// </summary>
            [[nodiscard]] std::string close_question(editor_context &context);

            /// <summary>
            /// All live paths to name when a command would abandon edits, after reconciling outside changes.
            /// </summary>
            [[nodiscard]] std::string waiting_files(editor_context &context);

            /// <summary>
            /// Name the sources before Apply in the close dialog can hold the main thread.
            /// </summary>
            [[nodiscard]] std::string apply_progress(editor_context &context) const;

            /// <summary>
            /// Apply each waiting file through asset.import. Stop on the first failure and show that source.
            /// </summary>
            [[nodiscard]] bool apply_all(editor_context &context);

            /// <summary>
            /// Drop every waiting edit after the user confirms Discard and the project can close.
            /// </summary>
            void discard_all();

            /// <summary>
            /// Consume the undo shortcut for the focused file's last waiting edit, if any.
            /// </summary>
            [[nodiscard]] bool undo_focused(editor_context &context);

            /// <summary>
            /// Whether Properties had keyboard focus on its last draw.
            /// </summary>
            [[nodiscard]] bool focused() const noexcept;

            /// <summary>
            /// Whether the displayed file is still present and has a local edit for Undo in this open panel.
            /// </summary>
            [[nodiscard]] bool can_undo_waiting(editor_context &context) const;

            /// <summary>
            /// Apply the same local Undo after a menu has temporarily taken keyboard focus.
            /// </summary>
            [[nodiscard]] bool undo_focused(editor_context &context, bool hadFocus);

            /// <summary>
            /// Dispatch a requested import after its progress frame, even if the tab has since been covered.
            /// </summary>
            void update(editor_context &context) override;

            /// <summary>
            /// A covered tab relinquishes the undo shortcut.
            /// </summary>
            void skip_contents(editor_context &context, const kit::panel_shell &shell) override;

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
