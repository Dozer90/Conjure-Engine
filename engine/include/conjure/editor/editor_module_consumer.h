#pragma once

#include "conjure/editor/command_registry.h"
#include "conjure/editor/kit_panel_desc.h"
#include "conjure/editor/panel_desc.h"

#include "conjure/core/api.h"
#include "conjure/core/event.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/modules/module_consumer.h"
#include "conjure/modules/module_registration_set.h"
#include "conjure/modules/module_types.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// The editor's module consumer (docs/design/04_editor.md D13, R14; 04b_editor_widget_kit.md 3.16.9): turns
// editor.command records into command_descriptors owned by the module, and keeps the module's editor UI records for the
// UI (panels, kit icons and kit drawers); detach removes them all. Each UI record is copied at attach, its texts into
// strings of its own, so nothing reads the module's text after its entry returned; the callbacks and their user data
// stay the module's, valid until it detaches, and the UI calls them only while it draws that module's panel or row. A
// module whose panels use the legacy editor.panel record (the raw ImGui context) is told once at each attach, in an
// INFO, that they draw in COMPAT and the record is deprecated. It vetoes an unload with UNLOAD_BLOCKED while the editor
// plays, because scripts and systems of the module may be live.

namespace conjure::editor {

    class play_controller;

    /// <summary>
    /// Which record a module panel came from.
    /// </summary>
    enum class module_panel_record : u8 {
        KIT = 0,            // kit_panel_desc: drawn with the widget kit through its panel shell
        LEGACY              // panel_desc: the raw ImGui context, drawn in COMPAT (deprecated)
    };

    /// <summary>
    /// "kit", "legacy"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(module_panel_record record) noexcept;

    /// <summary>
    /// A panel a loaded module provides. The texts are copies; in 'kit' and 'legacy' only the callback, its user data
    /// and openByDefault are meaningful (their text pointers are cleared).
    /// </summary>
    struct module_panel_entry {
        std::string owner = "";
        std::string name = "";                  // the registry name: "<owner>.<name>" (kit), "<owner>.<title>" (legacy)
        std::string title = "";
        std::string icon = "";                  // the tab's icon in the kit's registry; "" for none (always, legacy)
        module_panel_record record = module_panel_record::KIT;
        kit_panel_desc kit = {};                // KIT
        panel_desc legacy = {};                 // LEGACY
        modules::module_id module = {};
        u32 stockItems = 0;                     // stock ImGui items its last drawn frame submitted (note_stock_items)

        /// <summary>
        /// Whether the panel opens when it is first registered and the layout file does not say.
        /// </summary>
        [[nodiscard]] bool open_by_default() const noexcept {
            return record == module_panel_record::KIT ? kit.openByDefault : legacy.openByDefault;
        }
    };

    /// <summary>
    /// An icon a loaded module adds to the kit's registry (kit_icon_desc), its texts copied.
    /// </summary>
    struct module_icon_entry {
        std::string owner = "";
        std::string name = "";
        std::string svg = "";
        modules::module_id module = {};
    };

    /// <summary>
    /// A property drawer a loaded module provides (kit_drawer_desc), its type name copied.
    /// </summary>
    struct module_drawer_entry {
        std::string owner = "";
        std::string typeName = "";
        kit_drawer_draw_fn draw = nullptr;
        void *userData = nullptr;
        modules::module_id module = {};
    };

    class CONJURE_API editor_module_consumer final : public modules::module_consumer {
        private:
            command_registry *mRegistry = nullptr;
            const play_controller *mPlay = nullptr;
            std::vector<module_panel_entry> mPanels = {};
            std::vector<module_icon_entry> mIcons = {};
            std::vector<module_drawer_entry> mDrawers = {};
            std::vector<std::string> mModuleNames = {};     // owner strings, index = position in mAttached
            std::vector<modules::module_id> mAttached = {};
            core::event<> mOnRecordsChanged = {};

        public:
            editor_module_consumer(command_registry &registry, const play_controller *play);
            ~editor_module_consumer() override;

        public:
            [[nodiscard]] core::string_id name() const noexcept override;

            /// <summary>
            /// Refuses with REGISTRATION_CONFLICT: the reserved module name "editor"; a command without a name, already
            /// registered or with a schema that does not compile; a legacy panel without a title; a kit panel without
            /// a name, a title or a draw function, whose name holds a line break, '=' or "##", or whose registry name
            /// another of the module's panels has (a legacy one's "<module>.<title>" included); a panel whose registry
            /// name another attached module's panel has (module names may hold '.'); an icon without a name or an SVG,
            /// named twice, or named as another attached module's icon; a drawer without a type name or a draw
            /// function, for a type the module names twice or another attached module draws. On a reload the module's
            /// own attached records are no conflict.
            /// </summary>
            [[nodiscard]] core::result<void> validate(
              modules::module_id id,
              const modules::module_registration_set &set,
              const modules::module_registry &registry
            ) override;

            /// <summary>
            /// Registers the module's commands and copies its panels, icons and drawers (on_records_changed when it
            /// brought any); one INFO when it has legacy panels.
            /// </summary>
            void attach(
              modules::module_id id,
              modules::module_context &context,
              const modules::module_registration_set &set
            ) override;
            [[nodiscard]] core::result<void> can_detach(modules::module_id id, modules::unload_policy policy) override;

            /// <summary>
            /// Removes the module's commands, panels, icons and drawers (on_records_changed when it had any).
            /// </summary>
            void detach(modules::module_id id, modules::reload_context *reload) override;
            void restore(modules::module_id id, const modules::reload_context &reload) override;
            [[nodiscard]] u32 live_use_count(modules::module_id id) const override;

            /// <summary>
            /// The panels of every attached module, in attach order.
            /// </summary>
            [[nodiscard]] std::span<const module_panel_entry> panels() const noexcept {
                return mPanels;
            }

            /// <summary>
            /// The kit icons of every attached module, in attach order.
            /// </summary>
            [[nodiscard]] std::span<const module_icon_entry> icons() const noexcept {
                return mIcons;
            }

            /// <summary>
            /// The kit drawers of every attached module, in attach order.
            /// </summary>
            [[nodiscard]] std::span<const module_drawer_entry> drawers() const noexcept {
                return mDrawers;
            }

            /// <summary>
            /// The drawer an attached module provides for a reflected type; nullptr when none does. Valid until the
            /// next attach or detach.
            /// </summary>
            [[nodiscard]] const module_drawer_entry *find_drawer(std::string_view typeName) const noexcept;

            /// <summary>
            /// Records how many stock ImGui items the panel registered as 'name' submitted in its last drawn frame (the
            /// UI counts them around every module panel's draw, 3.16.9); module.list reports it. Nothing for a name no
            /// attached module's panel has.
            /// </summary>
            void note_stock_items(std::string_view name, u32 count) noexcept;

            /// <summary>
            /// Emitted after attach or detach changed the UI records: the panels, icons or drawers.
            /// </summary>
            [[nodiscard]] core::event<> &on_records_changed() noexcept {
                return mOnRecordsChanged;
            }

            /// <summary>
            /// Modules whose records are currently applied.
            /// </summary>
            [[nodiscard]] std::span<const modules::module_id> attached() const noexcept {
                return mAttached;
            }
    };
}
