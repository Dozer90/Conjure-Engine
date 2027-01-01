#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/hierarchy_cache.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/entity.h"

#include <memory>
#include <string>
#include <string_view>

// The scene tree (docs/design/04_editor.md D11, docs/design/04b_editor_widget_kit.md 3.16.3), drawn with the widget kit
// alone: the header's Add action (select its new child of the live primary, or its new root without one), a
// filter field in a band of its own as the mockup draws it (28 px tall, 8 below the header and 6 above the tree, no
// rule under it), a keyed kit::tree_view of hierarchy_cache's rows under the scene's own heading row, and a footer
// counting the scene's entities and the selection.
//
// - Each row shows the type icon (prefab, camera, Skylight, script or group), the name or short guid and the
//   child count. Rows with no type icon leave the icon column free.
//   In play every row keeps two marker columns at its right edge, filled or not, so they
//   line up down the tree: the dot's at the edge and the pin's just left of it, the child count left of both. No text
//   names a pin: the pin icon shows when a pin names the entity, the dot while an editor command's change of the
//   entity is kept by no pin (hierarchy_row_flags::UNPINNED_CHANGE; a change the running game made marks nothing).
//   Resting on the columns explains them: "Pinned: kept when play stops", "Changed in play, not pinned" (both when
//   both show), or "Changed in play, every change pinned". A disabled entity's row is dimmed, name and icon alike; a
//   selected row has the selected look.
// - Selection: a click selects, Ctrl+click toggles, Shift+click (and Shift with a key) selects the range from the last
//   clicked row, a click below the rows or on the scene's row clears it; the arrows, Home, End and the page keys move
//   it, never onto the scene's row (Home and Up stop at the first root); a double click or Enter frames the entity
//   (view.focus). A selection made elsewhere (a viewport pick, a protocol client), or one that exists when the panel
//   first draws, expands its ancestors and scrolls its row into view, as soon as the tree shows. A newly
//   created row anchors the next range. Creation and Rename clear a filter only if it hides a needed row.
// - Reparenting by drag and drop (entity.set_parent, keeping the world transform): inside a row makes the entity its
//   last child, before or after a row its sibling there, on the scene's row or below the rows the last root; an
//   entity's own descendants take no drop.
// - The row menu offers Create > Parent or Child, Duplicate (Ctrl+D), Rename (F2), Focus (F), Move to root (for
//   an entity with a parent) and Delete (Del, the selection). Cameras also offer Set Game Camera to This View.
//   The scene's row offers Create empty (a root).
// - Inline rename (F2 or the menu): Enter or a click elsewhere commits (entity.rename, when the name changed), Escape
//   cancels; Delete, the selection's, destroys it (entity.destroy_many) while the tree has the keyboard.

namespace conjure::editor::ui {

    class CONJURE_API hierarchy_panel final : public editor_panel {
        friend class editor_workspace;
        friend class inspector_panel;
        friend class prefab_screen;

        public:
            /// <summary>
            /// The keys of the panel's kit widgets, which tests and automation find in the frame record: the header's
            /// Add action, the filter field (its edit's id is kit::field_id(FILTER_KEY)), the tree, the context menu's
            /// popup and the empty states.
            /// </summary>
            static constexpr std::string_view ADD_KEY = "add";
            static constexpr std::string_view ADD_MENU_KEY = "add_entity";
            static constexpr std::string_view UNSAVED_KEY = "title.unsaved";
            static constexpr std::string_view UNSAVED_TIP = "Unsaved changes";
            static constexpr std::string_view FILTER_KEY = "filter";
            static constexpr std::string_view TREE_KEY = "entities";
            static constexpr std::string_view MENU_KEY = "entity_menu";
            static constexpr std::string_view NO_SCENE_KEY = "no_scene";
            static constexpr std::string_view NO_MATCH_KEY = "no_match";

            /// <summary>
            /// The tree key of the scene's own heading row: the packed bits of the null entity, which no live entity
            /// has, so it never names a row of an entity.
            /// </summary>
            static constexpr u64 SCENE_ROW_KEY = 0;

            /// <summary>
            /// How many frames of the tree drawing a revealed row the reveal is asked for: a tree's first frames may
            /// draw the row before its window knows its content's height (a window ImGui keeps hidden as it appears, a
            /// dock node settling), which a scroll is held to, so the request is repeated until it holds. Asking again
            /// once the row shows changes nothing.
            /// </summary>
            static constexpr u32 REVEAL_FRAMES = 3;

            /// <summary>
            /// The components whose entities get a type icon of their own (type_icon), looked up once per draw: each
            /// lookup takes the registry's lock, so the rows share one.
            /// </summary>
            struct icon_components {
                ecs::component_id camera = {};
                ecs::component_id script = {};
                ecs::component_id skylight = {};
            };

        private:
            hierarchy_cache mCache = {};
            std::shared_ptr<core::uuid> mDropped = std::make_shared<core::uuid>();
            std::string mFilterText = "";               // the filter field's text (hierarchy_cache::set_filter)
            std::string mRenameBuffer = "";
            std::string mScenePath = "";
            std::string mSceneHint = "";
            u64 mHintGeneration = 0;
            bool mHintDirty = false;
            std::string mFooterStart = "";              // "67 entities", kept so steady frames allocate nothing
            std::string mFooterEnd = "";                // "1 selected"
            ecs::entity mRenaming = {};
            u64 mRenameScene = 0;
            u64 mRenameSession = 0;
            core::uuid mAnchor = {};                    // the row a shift-click range starts from
            core::uuid mLastPrimary = {};               // the primary selection the last update saw
            core::uuid mScrollTarget = {};              // scroll this entity's row into view: asked each draw until
                                                        // the tree has drawn the row in REVEAL_FRAMES frames
            u64 mMenuClipboard = 0;
            core::uuid mMenuGuid = {};                  // the entity the context menu acts on
            ecs::entity mMenuCamera = {};
            scene_moment mMenuMoment = {};
            scene_moment mAddMoment = {};
            core::uuid mAddParent = {};
            scene_moment mDragMoment = {};
            core::uuid mDragHolder = {};
            u32 mDragTree = 0;
            kit::rect mMenuAnchor = {};                 // where the context menu opens
            u64 mSeenRevision = 0;
            usize mRenameRow = 0;                       // the renamed entity's cache row, as of mRenameRebuild
            u32 mRenameRebuild = 0;
            u32 mRowsDrawn = 0;
            u32 mRevealFrames = 0;                      // frames of the tree drawing mScrollTarget's row still to come
            bool mRenameStart = false;                  // the rename begins this frame: its field takes the keyboard
            bool mRenameRowKnown = false;
            bool mSelectedHere = false;                 // the tree changed the selection since the last update
            bool mInspectScene = false;
            bool mSceneExpanded = true;                 // the scene's heading row shows the roots
            bool mMenuOnScene = false;                  // the context menu was opened on the scene's row

        public:
            hierarchy_panel();
            ~hierarchy_panel() override;

        public:
            void update(editor_context &context) override;

            /// <summary>
            /// The body begins at the window's edges (kit::panel_shell::set_flush): the tool row, the tree and the
            /// footer run across the panel, as in the mockup.
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;
            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            [[nodiscard]] hierarchy_cache &cache() noexcept {
                return mCache;
            }

            /// <summary>
            /// Rows drawn by the last draw_contents (the tree's visible rows, the scene's row included).
            /// </summary>
            [[nodiscard]] u32 rows_drawn() const noexcept {
                return mRowsDrawn;
            }

            /// <summary>
            /// Starts the inline rename of an entity's row (what F2 and the context menu's Rename do): reveals the
            /// row, fills the field with the current name and gives it the keyboard on the next draw. No-op for an
            /// entity the scene does not hold.
            /// </summary>
            void begin_rename(editor_context &context, ecs::entity entity);

            /// <summary>
            /// True while a row shows the inline rename field.
            /// </summary>
            [[nodiscard]] bool is_renaming() const noexcept {
                return !mRenaming.is_null();
            }

            /// <summary>
            /// The first matching icon in order of priority. A prefab instance uses "entity.prefab", a camera
            /// "entity.camera", a Skylight "entity.light.skylight", a scripted entity "entity.script" and a parent
            /// "entity.group". Otherwise the name keeps the icon column and the result is empty.
            /// </summary>
            [[nodiscard]] static std::string_view type_icon(const editor_context &context, const hierarchy_row &row);

            /// <summary>
            /// type_icon with the icon components already looked up (icon_components_of): what each drawn
            /// row uses, so a frame looks them up once whatever the rows. An invalid id gives no icon of that type.
            /// </summary>
            [[nodiscard]] static std::string_view type_icon(
              const editor_context &context,
              const hierarchy_row &row,
              const icon_components &ids
            );

            /// <summary>
            /// The camera, Skylight and script components by registered name. IDs are invalid for unloaded modules
            /// or when there is no scene.
            /// </summary>
            [[nodiscard]] static icon_components icon_components_of(const editor_context &context);

            /// <summary>
            /// True while the scene's heading row shows the roots (collapsed by its chevron or Left).
            /// </summary>
            [[nodiscard]] bool scene_expanded() const noexcept {
                return mSceneExpanded;
            }

        private:
            void draw_add_menu(editor_context &context, kit::panel_shell &shell);
            void reveal_created(editor_context &context);
            void reveal_rows(editor_context &context, ecs::entity rename = {});
            void draw_filter();
            static void draw_filter(hierarchy_cache &cache, std::string &text, std::string_view key);
            [[nodiscard]] static std::string_view type_icon(
              const scene::scene *target,
              const hierarchy_row &row,
              const icon_components &ids
            );
            [[nodiscard]] static icon_components lookup_icons(const editor_context &context);
            void draw_tree(editor_context &context);
            void draw_rows(editor_context &context, kit::tree_view_events &events, bool &keys);
            void draw_menu(editor_context &context);
            void apply_select(editor_context &context, usize row, kit::select_mode mode);
            void apply_toggle(editor_context &context, usize row, bool expand);
            void apply_drop(editor_context &context, const kit::tree_drop &drop);
            void apply_rename(editor_context &context, const kit::edit_result &result);
            void open_menu(editor_context &context, usize row, const math::vec2 &at);
            void update_footer(editor_context &context);
            [[nodiscard]] usize renamed_row();
            void select_row(editor_context &context, ecs::entity entity, bool additive);
            void select_range(editor_context &context, ecs::entity entity, bool additive);
    };
}
