#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/property_drawer.h"

#include "conjure/core/api.h"
#include "conjure/core/event.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The inspector (docs/design/04_editor.md D11, 3.5), drawn with the widget kit alone (04b_editor_widget_kit.md 3.16.3,
// 3.16.5, 3.16.11). A single object uses component.set with a coalesce key per drag. A selection shares the fields
// of the components and the scripts on every object. Its property drawers commit one component.set_many per gesture.
//
// Top to bottom:
//
// - The entity block shows the object count in place of the name for several objects. Its first row has
//   the enabled checkbox, the name field (TITLE, 26 px; entity.rename on a commit), while playing or paused the entity
//   pin (an icon-only button named by its state, with its menu: pin with children, unpin the entity, unpin everything
//   on it), and always the settings button (an icon button, "Inspector settings") whose menu offers
//   Paste Component Values as New and Advanced, a check
//   item off at every launch (panel state, never saved or on the protocol); for a prefab instance's root the prefab
//   banner (the prefab's path, kept outside Advanced as it names what Revert and Apply act on, and the overrides
//   prefab.revert would drop, counted once per scene revision) with Changes..., Revert (prefab.revert, disabled
//   without an override) and Apply (prefab.apply), below them why Apply was refused, until the next press, another
//   scene or selection, a scene edit or the start or stop of Play. A note identifies entities created in Play.
//   Changes... shows one copy at a time, without changing the selection or modifying the prefab.
// - The Entity section (open by default, styled as a component's): the Layer row, an enum field of the project's layer
//   names (13_scene.md S15: a grouping index, set through component.set or component.add, so undo puts back the
//   entity's layer component as it was), and in Advanced the read-only Guid row and the entity's parent link, prefab
//   instance and prefab link, each a group of its fields without pins. Its header pin persists the entity's own
//   settings: a component pin each for its name, layer, prefab instance and prefab link (the guid, the parent link and
//   the disabled tag are the entity's, which its own pin keeps).
// - A section per component the entity was given (a script's entries a section each, titled by their class, its
//   namespace as their tag), with the component's icon where the kit has one, its rows through the drawers and a
//   context menu for component values, Copy as JSON and Remove. Asset references show their name outside Advanced and
//   their guid in it. The entity's own components (name, guid, parent, disabled, layer, prefab markers) are never
//   drawn here: the entity block and the Entity section show them.
// - Add Component searches missing components and project scripts. Attached classes stay visible but disabled.
//
// While playing or paused (D16, 3.13) it also offers play-mode persist through the kit's row marks: the entity pin, a
// pin on each component's header beside a "changed in play" dot, and on each field's row a leading status column (the
// pin while anything in the row is pinned, else a change dot when play changed the value) and the persisted mark when
// a pin keeps it. An Alt + left click on a row pins the whole value or, again, unpins it; on one component of a plain
// vector (Position's Y) it pins that component alone ("transform.position.y"), whose field then shows the persisted
// mark by itself. The dots compare the component with the snapshot of play.start (play_controller::
// snapshot_component_json; a running script's started and created flags and the class defaults its edited form leaves
// out do not count), for the selected entity only, collapsed components included, cached until the scene revision,
// the play markers or the simulated frame move. Pins go to play_controller directly as the UI client (0): they are UI
// state, so drawing and pinning never change the scene revision.
//
// The Persist panel's rows send the inspector to a pin (reveal_pin, 04b 3.16.11 phase 3): its section opens,
// the groups on the way open, the grid scrolls to the field's row (a component pin to its section's header, an entity
// pin to the entity block) and lights it in the persist tone for a moment. The panel draws nothing without a current
// kit context.

namespace conjure::editor::ui {

    namespace support {
        class tracked_command;
    }

    class asset_part_cache;
    class clip_kinds;
    class inspector_selection;
    class copy_changes_window;
    struct listener_watch;
    struct script_key;

    class CONJURE_API inspector_panel final : public editor_panel {
        friend class editor_workspace;
        friend class prefab_screen;
        public:
            /// <summary>
            /// The kit keys of the panel's parts, as the frame record lists them: the grid (its id scope holds every
            /// section, keyed by its component's registered name, a script entry by section_key()), the entity block
            /// and its controls, the settings button and its menu, the Entity section and its Layer and Guid rows (the
            /// entity's own components in Advanced are groups keyed by their registered names), a section's context
            /// menu (in the section's id scope) and Add component with its menu and filter. A field's row is keyed by
            /// its JSON pointer in its component ("/position").
            /// </summary>
            static constexpr std::string_view GRID_KEY = "inspector";
            static constexpr std::string_view ENTITY_BLOCK_KEY = "#entity";
            static constexpr std::string_view ENABLED_KEY = "enabled";
            static constexpr std::string_view NAME_KEY = "name";
            static constexpr std::string_view ENTITY_PIN_KEY = "entity_pin";
            static constexpr std::string_view ENTITY_PIN_MENU_KEY = "entity_pin_menu";
            static constexpr std::string_view SETTINGS_KEY = "settings";
            static constexpr std::string_view SETTINGS_MENU_KEY = "settings_menu";
            static constexpr std::string_view CHANGES_PREFAB_KEY = "prefab_changes";
            static constexpr std::string_view APPLY_PREFAB_KEY = "prefab_apply";
            static constexpr std::string_view REVERT_PREFAB_KEY = "prefab_revert";
            static constexpr std::string_view ENTITY_SECTION_KEY = "#entity_section";
            static constexpr std::string_view LAYER_KEY = "layer";
            static constexpr std::string_view GUID_KEY = "guid";
            static constexpr std::string_view COMPONENT_MENU_KEY = "component_menu";
            static constexpr std::string_view LOCATE_SCRIPT_KEY = "locate_script";
            static constexpr std::string_view REMOVE_SCRIPT_KEY = "remove_script";
            static constexpr std::string_view ADD_COMPONENT_KEY = "add_component";
            static constexpr std::string_view ADD_COMPONENT_MENU_KEY = "add_component_menu";
            static constexpr std::string_view ADD_FILTER_KEY = "filter";

            /// <summary>
            /// The items of a section's context menu, of the entity pin's and of the settings menu, keyed by their
            /// labels.
            /// </summary>
            static constexpr std::string_view OPEN_SCRIPT_ITEM = "Open script";
            static constexpr std::string_view SHOW_IN_FOLDER_ITEM = "Show in folder";
            static constexpr std::string_view REMOVE_ITEM = "Remove";
            static constexpr std::string_view COPY_JSON_ITEM = "Copy as JSON";
            static constexpr std::string_view PIN_WITH_CHILDREN_ITEM = "Pin with children";
            static constexpr std::string_view UNPIN_ENTITY_ITEM = "Unpin entity";
            static constexpr std::string_view UNPIN_ALL_ITEM = "Unpin everything on it";
            static constexpr std::string_view ADVANCED_ITEM = "Advanced";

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
            std::unique_ptr<inspector_selection> mSelection{};      // braces for GCC, as for mApply below
            u64 mSelectionScope = 0;
            std::unique_ptr<copy_changes_window> mChanges{};
            kit::property_reveal mReveal = {};
            std::string mPriorityList = {};  // workspace request, by component name
            std::string mSpriteNeedsChoice = {};    // scope of a clip the sheet no longer offers
            std::string mAddComponentFilter = "";
            std::shared_ptr<script_attachment> mAddScripts = {};
            std::vector<std::string> mOpenComponentGroups = {};
            struct scene_edit {
                scene_moment moment = {};
                u64 revision = 0;
                core::uuid owner = {};
                std::string_view field = {};
                math::vec3 value = {};
            };

            scene_edit mSceneEdit = {};
            void draw_scene(editor_context &context);

            core::json::document mComponentClipboard = {};
            kit::rect mMenuAnchor = {};                         // where the open section menu was asked for
            u64 mMenuOwner = 0;
            u64 mMenuAttachment = 0;
            struct action_target {
                core::uuid guid = {};
                u64 handle = 0;
                u64 generation = 0;
                u64 session = 0;

                [[nodiscard]] bool operator==(const action_target &) const noexcept = default;
            };
            action_target mNameEdit = {};
            action_target mActionTarget = {};
            u64 mActionScope = 0;
            bool mSkyTimeRefused = false;
            proportion_lock mScaleLock = {};
            ecs::entity mScaleOwner = {};                   // the object whose scale it belongs to
            core::event_subscription mSelectionChanged = {};
            std::vector<component_marker> mMarkers = {};        // valid for the key below
            core::uuid mMarkerEntity = {};
            u64 mMarkerRevision = 0;
            u64 mMarkerVersion = 0;
            u64 mMarkerFrame = 0;
            // The prefab banner's override count, counted for the instance root, its asset's version, the scene
            // revision, whether the game plays, and the simulated frame below (a diff of the instance against its
            // asset is too costly for every frame: override_count); nullopt: not known (the asset is not loaded). The
            // revision the last draw saw tells a revision still moving (a drag) from one that held for a frame.
            std::optional<u32> mOverrides = std::nullopt;
            core::uuid mOverridesEntity = {};
            u32 mOverridesAssetVersion = 0;
            u64 mOverridesRevision = 0;
            u64 mOverridesSeenRevision = 0;
            u64 mOverridesFrame = 0;
            bool mOverridesPlaying = false;
            u32 mOverrideCounts = 0;
            // Apply's prefab.apply while its answer is on the way (it waits for a prefab that still loads), the
            // instance it was pressed for, and why it was refused, with the scene revision that answer is about.
            // Braces, not '= nullptr': GCC needs tracked_command complete for the copy-initialised form.
            std::unique_ptr<support::tracked_command> mApply{};
            std::unique_ptr<clip_kinds> mClipKinds{};           // whether the audio clips in slots are music or sounds
            std::weak_ptr<listener_watch> mListenerWatch = {};  // owned by the current world's observers
            std::unique_ptr<asset_part_cache> mPartCache{};     // the meshes of the model dragged or listed last
            asset_part_source mPartSource = {};                 // what a mesh slot asks for them, given to every walk
            object_source mObjects = {};
            property_list_edit mListEdit = {};
            core::uuid mApplyEntity = {};
            std::string mApplyProblem = "";
            u64 mApplyRevision = 0;
            u64 mApplyScene = 0;                        // editor_context::scene_generation() at the press
            u64 mLocateRequest = 0;                     // the missing class whose Locate button was pressed
            bool mApplyEditing = true;                  // whether the scene was being edited then, or played
            u32 mComponentsDrawn = 0;
            u32 mFieldsMarked = 0;
            u32 mMarkerReads = 0;
            bool mFilterFocus = false;                          // the filter takes the keyboard as its menu appears
            bool mFormsWarned = false;                          // a value's form could not be saved, said once
            bool mAdvanced = false;                             // the settings menu's Advanced: off at every launch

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
            /// The class hash of the missing script to locate in the open scene, once after a press, or zero.
            /// The workspace takes it after drawing the panels and opens the file picker.
            /// </summary>
            [[nodiscard]] u64 take_locate_request() noexcept;

            /// <summary>
            /// Sends the inspector to what a pin keeps (the Persist panel's rows, 04b 3.16.11): an entity pin to
            /// the entity block, a component pin to its section's header, a field pin to its field's row (a script's
            /// fields pin to its section's header), opening the section and the groups on the way, scrolling it into
            /// view and lighting it in the persist tone (kit::property_reveal). A pin on one of the entity's own
            /// components goes where the panel shows it: its name (or disabled tag) to the entity block, its layer to
            /// the Entity section's Layer row, its parent link or prefab markers to their group in Advanced, else to
            /// the Entity section's header. The pin's entity must be the one selected by the next draw; a target that
            /// draw does not meet within kit::REVEAL_PATIENCE frames of the grid is dropped.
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
            /// Whether the settings menu's Advanced is on: the Entity section then shows the guid and the entity's own
            /// components, and asset references their guids. Off at every launch; never saved or on the protocol.
            /// </summary>
            [[nodiscard]] bool advanced() const noexcept {
                return mAdvanced;
            }

            /// <summary>
            /// Turns Advanced on or off, as the settings menu's item does (from the next draw).
            /// </summary>
            void set_advanced(bool advanced) noexcept {
                mAdvanced = advanced;
            }

            /// <summary>
            /// The user components the last draw showed as sections (a script component once, whatever its entries;
            /// the entity's own components, which the entity block and the Entity section show, are not counted).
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
            /// The name the Layer row shows for a layer index: the layer's name in the project's layer table, or
            /// "Layer " and its index where the table names none ("Layer 3").
            /// </summary>
            [[nodiscard]] static std::string layer_name(editor_context &context, u8 layer);

        private:
            [[nodiscard]] static asset_name_fn asset_labels(editor_context &context);
            [[nodiscard]] static std::string_view icon_of(std::string_view registered) noexcept;
            static void draw_locked_header(
              kit::property_grid &grid, bool enabled, std::string name, std::string_view hint
            );
            static bool draw_add_button(const kit::property_grid &grid, kit::rect &button, std::string_view reason);
            void draw_entity_block(editor_context &context, kit::property_grid &grid, const core::uuid &guid);
            void draw_entity_pin(editor_context &context, const core::uuid &guid, const kit::rect &bounds);
            void draw_settings(editor_context &context, const kit::rect &bounds);
            void draw_entity_section(editor_context &context, kit::property_grid &grid, const core::uuid &guid);
            void draw_layer(
              editor_context &context,
              kit::property_section &section,
              const core::uuid &guid,
              const core::json::document *live
            );
            void draw_own_component(
              editor_context &context,
              kit::property_section &section,
              const core::uuid &guid,
              std::string_view typeName
            );
            void apply_prefab(editor_context &context, const core::uuid &guid);
            void take_apply_answer(editor_context &context, const core::uuid &shown);
            void forget_apply();
            [[nodiscard]] std::optional<u32> override_count(editor_context &context, const core::uuid &guid);
            void draw_component(
              editor_context &context,
              kit::property_grid &grid,
              const core::uuid &guid,
              std::string_view typeName
            );
            void draw_scripts(
              editor_context &context,
              kit::property_grid &grid,
              const core::uuid &guid,
              std::string_view typeName,
              core::json::document &value
            );

            /// <summary>
            /// Keeps the form a value is shown in: for this editor, and in the user's settings where it keeps the
            /// widths a person drags.
            /// </summary>
            void choose_value_form(editor_context &context, std::string_view key, std::string_view form);

            [[nodiscard]] bool draw_component_menu(
              editor_context &context,
              const kit::property_section &section,
              const core::uuid &guid,
              std::string_view typeName,
              const core::json::document *value,
              std::optional<usize> scriptEntry,
              bool missingScript = false,
              const script_key *sharedScript = nullptr,
              u64 attachment = 0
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
