#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_module_consumer.h"
#include "conjure/editor/editor_ui_host.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/theme_applier.h"

#include "conjure/core/api.h"
#include "conjure/core/event.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/layer.h"
#include "conjure/platform/event.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// The engine layer that draws the editor (docs/design/04_editor.md 3.2, 3.14, 5): on_update refreshes the panels'
// caches, on_imgui draws the workspace inside the frame the engine's imgui_layer opened. It is pushed after
// imgui_layer by the executable through editor_application's layer factory, and a project.open restart brings a new
// one over a new ImGui context.
//
// While attached it is the context's editor_ui_host (editor_context::set_ui_host), so the commands that need the UI
// reach it: editor.layout.reset asks the workspace for the default layout before its next dockspace. It loads the
// project's layout when it attaches (the ImGui frame is closed then) and saves it when it detaches.
//
// It shows the theme (3.15) through its theme_applier: when it attaches with an ImGui context (no frame is open then)
// it applies the theme's colours, metrics and fonts; before the workspace draws each frame it applies the colours and
// metrics again when a theme refresh was requested (editor.theme.set, a theme file changed on disk), the library's
// revision moved, the Theme editor's preview changed, the ImGui context is another one (a project.open restart
// brings a new one) or the UI scale changed (the uiScale setting, the window moved to a display with another content
// scale: the kit's tokens follow it); at the end of every frame (on_frame_end, outside the ImGui frame) it reloads the
// fonts when the shown theme's fonts differ from the loaded ones or the UI scale, framebuffer scale or GPU's texture
// limit changed (the atlas always fits the texture the renderer's device takes). Each application also sets the
// renderer's back-buffer clear to the theme's panel colour.
//
// It owns the widget kit's context (docs/design/04b_editor_widget_kit.md 3.16.1), as it owns the theme applier: the
// applier styles through it (theme_applier::attach_kit) and bakes the type roles into its typography; while the
// workspace draws, the kit context is current (kit::current) and brackets the frame (begin_frame, end_frame: the
// frame record and the canary count).
//
// The kit's registry holds the loaded modules' icons too (kit_icon_desc, 04b_editor_widget_kit.md 3.16.9): before the
// workspace updates or draws, after the context's module consumer reported a module that came, went or was reloaded,
// the layer removes every module icon it added and adds the consumer's again (a FULL reload attaches a new binary in
// the same call, code sweep F116), so a module's icons live exactly while it is loaded. An icon the registry refuses (a
// file outside the kit's SVG subset, a name already taken by a built-in or another module's icon) is left out with one
// WARN each time the icons are made again, and widgets drawing it show the crossed box.

namespace conjure::editor {
    class startup_window;
}

namespace conjure::editor::ui {

    /// <summary>
    /// The desktop startup display for editor_application::show_startup. Empty on unsupported hosts.
    /// </summary>
    [[nodiscard]] CONJURE_API std::shared_ptr<startup_window> create_startup_window();

    class CONJURE_API editor_layer final : public engine::layer, public editor_ui_host {
        private:
            editor_context *mContext = nullptr;
            kit::kit_context mKit = {};                 // before mThemes, which holds pointers into it
            theme_applier mThemes = {};
            std::unique_ptr<editor_workspace> mWorkspace = nullptr;
            std::filesystem::path mProjectRoot = {};    // the project the workspace's layout belongs to; empty: none
            core::event_subscription mModuleRecords = {};               // the module consumer's on_records_changed
            const editor_module_consumer *mModuleConsumer = nullptr;    // the consumer mModuleRecords is on
            std::vector<std::string> mModuleIcons = {};                 // the module icons it added to mKit's registry
            std::optional<math::vec2> mNumberPress = {};                // a lock we took, in logical window units
            u32 mFramesDrawn = 0;
            bool mHostRegistered = false;               // this layer is the context's UI host
            bool mThemeRefreshPending = false;
            bool mModuleIconsChanged = false;           // a module came, went or was reloaded since the last sync

        public:
            explicit editor_layer(editor_context &context);

            /// <summary>
            /// A layer destroyed while still the context's UI host (attached, never detached) unregisters itself; the
            /// context must then still be alive, as it is whenever the engine detaches its layers first.
            /// </summary>
            ~editor_layer() override;

        public:
            /// <summary>
            /// Creates the workspace and its default panels, points it at the project's layout file, loads that file
            /// and applies the theme (colours, metrics and fonts) when an ImGui context exists (otherwise the first
            /// draw and the first frame end do) and registers the layer as the context's UI host.
            /// </summary>
            [[nodiscard]] core::result<void> on_attach(engine::engine_context &engineContext) override;

            /// <summary>
            /// Saves the layout (unless the context moved on to another project meanwhile), destroys the workspace,
            /// ends a theme preview and unregisters the UI host when it is still this layer.
            /// </summary>
            void on_detach(engine::engine_context &engineContext) override;

            void on_update(engine::engine_context &engineContext) override;

            /// <summary>
            /// Applies the theme's colours and metrics when they are due (see the header comment), then draws the
            /// workspace. Nothing outside an ImGui frame.
            /// </summary>
            void on_imgui(engine::engine_context &engineContext) override;

            /// <summary>
            /// Reloads the fonts when the shown theme's fonts are not the loaded ones, or were loaded at another UI
            /// scale, framebuffer scale or texture limit (theme_applier::fonts_due; the ImGui frame is closed here).
            /// </summary>
            void on_frame_end(engine::engine_context &engineContext) override;

            /// <summary>
            /// Hands files dropped on the window to the workspace (editor_workspace::drop_files), whose Assets panel
            /// imports a drop on it. Consumes nothing: the panels read ImGui's own input state.
            /// </summary>
            [[nodiscard]] bool on_event(engine::engine_context &engineContext, const platform::event &event) override;

            /// <summary>
            /// The window was asked to close: editor_workspace::request_close. True (the window stays open) while an
            /// export runs, so the workspace asks Stop export / Keep going, or while the scene has unsaved changes, so
            /// it asks Save / Discard / Cancel, and quits after the answers that go on; false (the engine
            /// quits) otherwise and without a workspace.
            /// </summary>
            [[nodiscard]] bool on_close_request(engine::engine_context &engineContext) override;

            /// <summary>
            /// editor_ui_host: the workspace rebuilds the default layout at the start of its next draw, before the
            /// dockspace is submitted, and saves it.
            /// </summary>
            void request_layout_reset() override;

            /// <summary>
            /// editor_ui_host: records that the active theme changed (theme_refresh_pending()); the next on_imgui
            /// applies it before the workspace draws and clears the flag.
            /// </summary>
            void request_theme_refresh() override;

            [[nodiscard]] bool theme_refresh_pending() const noexcept {
                return mThemeRefreshPending;
            }

            /// <summary>
            /// The theme applier: the shown theme and the Theme editor's preview.
            /// </summary>
            [[nodiscard]] theme_applier &themes() noexcept {
                return mThemes;
            }

            [[nodiscard]] const theme_applier &themes() const noexcept {
                return mThemes;
            }

            /// <summary>
            /// The widget kit's context: tokens, typography, icons, the edit session and the frame record.
            /// </summary>
            [[nodiscard]] kit::kit_context &kit() noexcept {
                return mKit;
            }

            [[nodiscard]] const kit::kit_context &kit() const noexcept {
                return mKit;
            }

            /// <summary>
            /// A number field owns the hidden pointer, so the Game panel must leave it to the editor.
            /// </summary>
            [[nodiscard]] bool number_captured() const noexcept override {
                return mNumberPress.has_value();
            }

            [[nodiscard]] editor_workspace *workspace() noexcept {
                return mWorkspace.get();
            }

            [[nodiscard]] u32 frames_drawn() const noexcept {
                return mFramesDrawn;
            }

            /// <summary>
            /// The module icons the layer added to its kit's registry, in the consumer's order.
            /// </summary>
            [[nodiscard]] const std::vector<std::string> &module_icons() const noexcept {
                return mModuleIcons;
            }

        private:
            void unregister_host() noexcept;
            void update_number_pointer(engine::engine_context &engineContext);
            void release_number_pointer(engine::engine_context &engineContext, bool restore);

            /// <summary>
            /// Makes the module icons of the kit's registry those of the loaded modules (see the header comment); a
            /// frame in which no module came or went does nothing.
            /// </summary>
            void sync_module_icons();

            /// <summary>
            /// Removes the module icons the layer added and stops listening to the consumer.
            /// </summary>
            void release_module_icons();
    };

    /// <summary>
    /// The kit's width store over the context's user settings (#352), which the layer attaches when the context
    /// keeps_column_widths(): each change goes to editor_settings.json at once, that key alone, with one WARN the first
    /// time the file cannot be written. The context must outlive the store.
    /// </summary>
    [[nodiscard]] CONJURE_API kit::width_store user_width_store(editor_context &context);

    /// <summary>
    /// The layer factory editor_application::initialise takes.
    /// </summary>
    [[nodiscard]] CONJURE_API std::unique_ptr<engine::layer> create_editor_layer(editor_context &context);
}
