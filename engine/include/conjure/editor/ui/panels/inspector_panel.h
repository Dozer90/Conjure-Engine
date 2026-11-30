#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/property_drawer.h"

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The inspector (docs/design/04_editor.md D11, 3.5), drawn with the widget kit alone (04b_editor_widget_kit.md 3.16.3,
// 3.16.5, 3.16.11): one component.get document per component of the primary selection per frame, drawn through the
// property drawers in a kit::property_grid; edits go back through component.set with a coalesce key per component,
// so a drag is one undo entry.
//
// - The entity block: the enabled checkbox, the name field (TITLE, 26 px; entity.rename on a commit) and, while
//   playing or paused, the Entity pin button with its menu (pin with children, unpin the entity, unpin everything on
//   it); the guid in MONO_SMALL, elided, and the Layer slot, a ghost dropdown of the project's layer names
//   (13_scene.md S15: a grouping index, set through component.set or component.add, so undo puts back the entity's
//   layer component as it was); for a prefab instance's root the prefab banner (the prefab's path, the overrides
//   prefab.revert would drop, counted once per scene revision) with Revert (prefab.revert, disabled without an
//   override) and Apply (prefab.apply); a note when several entities are selected (the primary, the one selected last,
//   is shown) and when the entity was created in play. The mockup's Open is left out: the editor cannot open a prefab
//   for editing (no prefab edit mode exists).
// - A section per component (a script's entries a section each, titled by their class, its namespace as their tag),
//   with the component's icon where the kit has one, its rows through the drawers and a context menu (Remove, Copy as
//   JSON) on its header: the components the entity was given first, then its own (name, guid, parent, disabled, layer,
//   prefab markers), which the entity block, the banner and the Hierarchy show, collapsed until opened.
// - Add component: a dashed button opening a kit popup menu of the types the entity has not, filtered as you type.
//
// While playing or paused (D16, 3.13) it also offers play-mode persist through the kit's row marks: a pin on the
// Entity button, one on each component's header beside a "changed in play" dot, and one on each field's row, which also
// shows a change dot when play changed the value and the persisted mark when a pin keeps it. The dots compare the
// component with the snapshot of play.start (play_controller::snapshot_component_json; a running script's started and
// created flags and the class defaults its edited form leaves out do not count), for the selected entity only,
// collapsed components included, cached until the scene revision, the play markers or the simulated frame move. Pins go
// to play_controller directly as the UI client (0): they are UI state, so drawing and pinning never change the scene
// revision.
//
// The Persist pill's pinned list sends the inspector to a pin (reveal_pin, 04b 3.16.11 phase 3): its section opens,
// the groups on the way open, the grid scrolls to the field's row (a component pin to its section's header, an entity
// pin to the entity block) and lights it in the persist tone for a moment. The panel draws nothing without a current
// kit context.

namespace conjure::editor::ui {

    class CONJURE_API inspector_panel final : public editor_panel {
        public:
            /// <summary>
            /// The kit keys of the panel's parts, as the frame record lists them: the grid (its id scope holds every
            /// section, keyed by its component's registered name, a script entry by section_key()), the entity block
            /// and its controls, a section's context menu (in the section's id scope) and Add component with its menu
            /// and filter. A field's row is keyed by its JSON pointer in its component ("/position").
            /// </summary>
            static constexpr std::string_view GRID_KEY = "inspector";
            static constexpr std::string_view ENTITY_BLOCK_KEY = "#entity";
            static constexpr std::string_view ENABLED_KEY = "enabled";
            static constexpr std::string_view NAME_KEY = "name";
            static constexpr std::string_view ENTITY_PIN_KEY = "entity_pin";
            static constexpr std::string_view ENTITY_PIN_MENU_KEY = "entity_pin_menu";
            static constexpr std::string_view APPLY_PREFAB_KEY = "prefab_apply";
            static constexpr std::string_view REVERT_PREFAB_KEY = "prefab_revert";
            static constexpr std::string_view LAYER_KEY = "layer";
            static constexpr std::string_view LAYER_LIST_KEY = "layer_list";
            static constexpr std::string_view COMPONENT_MENU_KEY = "component_menu";
            static constexpr std::string_view ADD_COMPONENT_KEY = "add_component";
            static constexpr std::string_view ADD_COMPONENT_MENU_KEY = "add_component_menu";
            static constexpr std::string_view ADD_FILTER_KEY = "filter";

            /// <summary>
            /// The items of a section's context menu and of the Entity pin button's, keyed by their labels.
            /// </summary>
            static constexpr std::string_view REMOVE_ITEM = "Remove";
            static constexpr std::string_view COPY_JSON_ITEM = "Copy as JSON";
            static constexpr std::string_view PIN_WITH_CHILDREN_ITEM = "Pin with children";
            static constexpr std::string_view UNPIN_ENTITY_ITEM = "Unpin entity";
            static constexpr std::string_view UNPIN_ALL_ITEM = "Unpin everything on it";

            /// <summary>
            /// While playing, the prefab banner counts its instance's overrides at most once per this many simulated
            /// frames (about a quarter of a second at 60 fixed updates a second): the game moves values without a
            /// command, and the count's diff reads every entity of the instance and its asset.
            /// </summary>
            static constexpr u64 OVERRIDE_RECOUNT_FRAMES = 15;

        private:
            /// <summary>
            /// Whether one component of the selected entity differs from the snapshot of play.start, and that snapshot
            /// (its rows compare their values with it).
            /// </summary>
            struct component_marker {
                std::string component = "";                     // registered name
                bool changed = false;
                std::optional<core::json::document> before = std::nullopt;   // nullopt: new in play, or no snapshot
            };

            const property_drawer_registry *mDrawers = nullptr;
            kit::property_reveal mReveal = {};
            std::string mAddComponentFilter = "";
            kit::rect mMenuAnchor = {};                         // where the open section menu was asked for
            core::uuid mNameEditEntity = {};                    // the entity the open name edit began on
            std::vector<component_marker> mMarkers = {};        // valid for the key below
            core::uuid mMarkerEntity = {};
            u64 mMarkerRevision = 0;
            u64 mMarkerVersion = 0;
            u64 mMarkerFrame = 0;
            // The prefab banner's override count, counted for the instance root, its asset's version, the scene
            // revision and the simulated frame below (a diff of the instance against its asset is too costly for every
            // frame: override_count); nullopt: not known (the asset is not loaded). The revision the last draw saw
            // tells a revision still moving (a drag) from one that held for a frame.
            std::optional<u32> mOverrides = std::nullopt;
            core::uuid mOverridesEntity = {};
            u32 mOverridesAssetVersion = 0;
            u64 mOverridesRevision = 0;
            u64 mOverridesSeenRevision = 0;
            u64 mOverridesFrame = 0;
            u32 mOverrideCounts = 0;
            u32 mComponentsDrawn = 0;
            u32 mFieldsMarked = 0;
            u32 mMarkerReads = 0;
            bool mFilterFocus = false;                          // the filter takes the keyboard as its menu appears

        public:
            explicit inspector_panel(const property_drawer_registry &drawers);
            ~inspector_panel() override;

        public:
            /// <summary>
            /// The body begins at the window's edges (kit::panel_shell::set_flush): the sections fill across the panel.
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// The body for the primary selection, in the shell's content (an empty state without a scene or a live
            /// selected entity). Nothing without a current kit context.
            /// </summary>
            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Sends the inspector to what a pin keeps (the Persist pill's pinned list, 04b 3.16.11): an entity pin to
            /// the entity block, a component pin to its section's header, a field pin to its field's row (a script's
            /// fields pin to its section's header), opening the section and the groups on the way, scrolling it into
            /// view and lighting it in the persist tone (kit::property_reveal). The pin's entity must be the one
            /// selected by the next draw; a target that draw does not meet within kit::REVEAL_PATIENCE frames of the
            /// grid is dropped.
            /// </summary>
            void reveal_pin(const persist_entry &entry);

            /// <summary>
            /// The reveal request reveal_pin made and the highlight it shows.
            /// </summary>
            [[nodiscard]] const kit::property_reveal &reveal() const noexcept {
                return mReveal;
            }

            /// <summary>
            /// The key of the section that shows a component's value at 'pointer': the registered name, or for a
            /// script component the entry the pointer is in ("conjure.scripting.script_component[1]" for
            /// "/scripts/1/fields/speed"; the first entry for a pointer outside every entry).
            /// </summary>
            [[nodiscard]] static std::string section_key(std::string_view component, std::string_view pointer);

            /// <summary>
            /// The components the last draw showed (a script component once, whatever its entries).
            /// </summary>
            [[nodiscard]] u32 components_drawn() const noexcept {
                return mComponentsDrawn;
            }

            /// <summary>
            /// The fields the last draw asked marks for (0 while editing, when rows carry none): what open sections
            /// show.
            /// </summary>
            [[nodiscard]] u32 fields_marked() const noexcept {
                return mFieldsMarked;
            }

            /// <summary>
            /// Components read only for their change marker since the panel was made (collapsed ones, once per
            /// cache key): a test of the cache.
            /// </summary>
            [[nodiscard]] u32 marker_reads() const noexcept {
                return mMarkerReads;
            }

            /// <summary>
            /// True when the last draw marked the component (registered name) of the selected entity as changed in
            /// play. False while editing and for a component the last draw did not show.
            /// </summary>
            [[nodiscard]] bool changed_in_play(std::string_view component) const noexcept;

            /// <summary>
            /// How many times the prefab banner counted its instance's overrides since the panel was made: a test of
            /// the cache, which counts again for another instance or asset version, for a scene revision once it held
            /// for a frame, and while playing at most every OVERRIDE_RECOUNT_FRAMES simulated frames.
            /// </summary>
            [[nodiscard]] u32 override_counts() const noexcept {
                return mOverrideCounts;
            }

            /// <summary>
            /// The text of the Layer slot for a layer index: "Layer: " and the layer's name in the project's layer
            /// table, or its index where the table names none ("Layer: 3").
            /// </summary>
            [[nodiscard]] static std::string layer_text(editor_context &context, u8 layer);

        private:
            void draw_entity_block(editor_context &context, kit::property_grid &grid, const core::uuid &guid);
            void draw_entity_pin(editor_context &context, const core::uuid &guid, const kit::rect &bounds);
            void draw_layer(editor_context &context, const core::uuid &guid, const kit::rect &bounds);
            [[nodiscard]] std::optional<u32> override_count(editor_context &context, const core::uuid &guid);
            void draw_component(
              editor_context &context,
              kit::property_grid &grid,
              const core::uuid &guid,
              std::string_view typeName,
              bool openByDefault
            );
            void draw_scripts(
              editor_context &context,
              kit::property_grid &grid,
              const core::uuid &guid,
              std::string_view typeName,
              core::json::document &value
            );
            void draw_component_menu(
              editor_context &context,
              const kit::property_section &section,
              const core::uuid &guid,
              std::string_view typeName,
              const core::json::document *value,
              std::optional<usize> scriptEntry
            );
            void draw_add_component(editor_context &context, const kit::property_grid &grid, const core::uuid &guid);
            void refresh_marker_key(editor_context &context, const core::uuid &guid);
            [[nodiscard]] const component_marker &marker_of(
              editor_context &context,
              const core::uuid &guid,
              std::string_view typeName,
              const core::json::document *value
            );
    };
}
