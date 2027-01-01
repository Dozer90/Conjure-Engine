#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_module_consumer.h"
#include "conjure/editor/kit/containers.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Panels (docs/design/04_editor.md 4.2): one ImGui window each, drawn by the workspace every frame while
// open. Panels own only UI state and submit command_requests through the context's dispatcher. The registry
// lists the built-in panels and the ones loaded modules provide (04b_editor_widget_kit.md 3.16.9): a kit_panel_desc's
// draws with the kit through the panel's shell, inside a stock_canary_scope as every migrated panel; a legacy
// panel_desc's receives the raw ImGui context and draws in COMPAT, its stock widgets in the kit's nearest look. Around
// either draw the stock items the module submits are counted and noted in the module consumer (module.list).
//
// Every frame an open panel is drawn through a kit::panel_shell (docs/design/04b_editor_widget_kit.md 3.16.5, 3.16.8):
// the panel publishes its tab's decoration (icon(), then decorate(): a badge, the connected dot, the unsaved dot), the
// shell begins the panel's window with the dock chrome, and draw_contents() draws the body while it is visible, through
// the shell for header actions, the scrolling content and the footer. The window's identity is the registry name: its
// ImGui name is "<spacers>###<registry name>" with the dock chrome (the spacers spell the tab's width in a zero-ink
// font) and "<title>###<registry name>" without it, so the saved layout (3.14) never depends on the title or the
// decoration, and two panels that share a title stay two windows. A panel drawn on its own (a test) has no registry
// name: its window is its title and it gets no dock chrome.

namespace conjure::editor::ui {

    class asset_picker;

    class CONJURE_API editor_panel {
        friend class editor_workspace;
        friend class prefab_screen;
        private:
            kit::panel_chrome mChrome;
            asset_picker *mSharedPicker = nullptr;
            std::unique_ptr<asset_picker> mLocalPicker{};
            bool mOpen = true;

        public:
            explicit editor_panel(std::string title, bool open = true);
            virtual ~editor_panel();

            editor_panel(const editor_panel &) = delete;
            editor_panel &operator=(const editor_panel &) = delete;

        public:
            [[nodiscard]] std::string_view title() const noexcept {
                return mChrome.title();
            }

            /// <summary>
            /// The name the panel is registered under ("viewport"), "" until the workspace sets it.
            /// </summary>
            [[nodiscard]] std::string_view registry_name() const noexcept {
                return mChrome.registry_name();
            }

            /// <summary>
            /// The ImGui window name: "<spacers>###<registry name>" once drawn with the dock chrome, before that (and
            /// without it) "<title>###<registry name>", or the title while the panel has no registry name.
            /// </summary>
            [[nodiscard]] std::string_view window_name() const noexcept {
                return mChrome.window_name();
            }

            /// <summary>
            /// Gives the panel its registry name, which becomes the identity of its window (the workspace calls it when
            /// it instantiates the panel). An empty name makes the window the title again.
            /// </summary>
            void set_registry_name(std::string_view name);

            [[nodiscard]] bool is_open() const noexcept {
                return mOpen;
            }

            void set_open(bool open) noexcept {
                mOpen = open;
            }

            /// <summary>
            /// What the dock chrome keeps of the panel: its window name, the decoration and header actions of the last
            /// frame, the window it was drawn in, and whether its tab asked for its context menu.
            /// </summary>
            [[nodiscard]] const kit::panel_chrome &chrome() const noexcept {
                return mChrome;
            }

            /// <summary>
            /// Draws one frame of the panel through a kit::panel_shell: the icon and decorate() publish the tab's
            /// decoration, the shell begins the window (no close button: the Window menu and the tab's context menu
            /// close panels), draw_contents() runs while the contents are visible and skip_contents() while they are
            /// not, and the shell ends the window. In a window of its own (kit::panel_shell::set_window) the close
            /// button and Escape close the panel, which keeps what it holds. Does nothing while closed or outside an
            /// ImGui frame.
            /// </summary>
            void draw(editor_context &context);

        protected:
            /// <summary>
            /// The workspace's shared asset choices and previews, private to this panel when drawn on its own.
            /// </summary>
            [[nodiscard]] asset_picker &asset_fields(editor_context &context);

        public:

            /// <summary>
            /// The body between the window's begin and end, while its contents are visible. 'shell' adds header
            /// actions, the scrolling content child and the footer. Every panel draws its body here.
            /// </summary>
            virtual void draw_contents(editor_context &context, kit::panel_shell &shell) = 0;

            /// <summary>
            /// Runs instead of draw_contents() in a frame that shows none of the body: the panel's tab is behind
            /// another one, or its window is clipped away. Nothing may be drawn here; 'shell' tells the room the body
            /// would have (panel_shell::body). The default does nothing.
            /// </summary>
            virtual void skip_contents(editor_context &context, const kit::panel_shell &shell);

            /// <summary>
            /// The 12 px icon of the kit's registry the panel's tab shows before its title ("action.add"); "" for none,
            /// the default.
            /// </summary>
            [[nodiscard]] virtual std::string_view icon() const noexcept;

            /// <summary>
            /// Publishes the rest of the tab's decoration through 'shell' (set_badge, set_status_dot, set_unsaved).
            /// Called every frame while open, before the window begins and whether or not its tab is the one its node
            /// shows, so a tab behind another stays current and the tab's width follows from the next frame. The
            /// default publishes nothing.
            /// </summary>
            virtual void decorate(editor_context &context, kit::panel_shell &shell);

            /// <summary>
            /// Called once per frame before drawing, open or not (caches, polling).
            /// </summary>
            virtual void update(editor_context &context);

            /// <summary>
            /// The ImGui window name of a panel without the dock chrome: "<title>###<registryName>"
            /// ("Scene###viewport"), or the title alone when registryName is empty. ImGui identifies the window by the
            /// part from "###" on, so "###viewport" finds it whatever the name.
            /// </summary>
            [[nodiscard]] static std::string window_name_for(std::string_view title, std::string_view registryName);
    };

    /// <summary>
    /// Creates a panel instance.
    /// </summary>
    using panel_factory = std::function<std::unique_ptr<editor_panel>()>;

    struct panel_descriptor {
        std::string name = "";                              // "hierarchy": the registry name and the layout key
        std::string title = "";                             // "Hierarchy": the Window menu's label
        std::string owner = "editor";                       // module name for module panels
        panel_factory create = {};
        bool openByDefault = true;
        // A window of its own (kit::panel_shell::set_window): no layout docks it, keeps it, or closes it.
        bool window = false;
        bool listed = true;                                 // false: the Window menu leaves it out
    };

    class CONJURE_API panel_registry {
        private:
            std::vector<panel_descriptor> mDescriptors = {};

        public:
            panel_registry();
            ~panel_registry();

            panel_registry(const panel_registry &) = delete;
            panel_registry &operator=(const panel_registry &) = delete;

        public:
            /// <summary>
            /// Adds a descriptor; a duplicate name replaces the previous one.
            /// </summary>
            void add(panel_descriptor descriptor);

            /// <summary>
            /// Wraps a module consumer's panel entry into a descriptor under the entry's registry name
            /// ("<module>.<name>" for a kit panel, "<module>.<title>" for a legacy one), owned by the module, its panel
            /// drawing through the entry's callback (a copy: the module's callbacks stay valid until it detaches, which
            /// removes the entry and, through the workspace's sync, this descriptor). An entry without a draw function
            /// or a title is left out.
            /// </summary>
            void add_module_panel(const module_panel_entry &entry);

            /// <summary>
            /// Removes every descriptor of an owner and returns how many.
            /// </summary>
            usize remove_owned_by(std::string_view owner);

            /// <summary>
            /// Removes the descriptor with this name. False when there is none.
            /// </summary>
            bool remove(std::string_view name);

            [[nodiscard]] const panel_descriptor *find(std::string_view name) const noexcept;

            [[nodiscard]] std::span<const panel_descriptor> descriptors() const noexcept {
                return mDescriptors;
            }

            [[nodiscard]] usize size() const noexcept {
                return mDescriptors.size();
            }
    };
}
