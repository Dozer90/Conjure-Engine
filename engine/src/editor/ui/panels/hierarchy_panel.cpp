#include "conjure/editor/ui/panels/hierarchy_panel.h"

#include "editor/core/commands/command_support.h"
#include "editor/kit/edit_session.h"
#include "editor/ui/display_text.h"
#include "editor/ui/object_clipboard.h"
#include "editor/ui/panels/asset_placement.h"
#include "editor/ui/material_drop.h"
#include "editor/ui/script_attachment.h"
#include "editor/ui/panels/entity_menu.h"
#include "editor/ui/prefab_screen.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/entity_ref.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"

#include "conjure/core/json/document.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/engine/project.h"
#include "conjure/platform/key.h"
#include "conjure/scene/hierarchy.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        // The registered names of the components whose entities get a type icon of their own. Constant-evaluated, so
        // they are hashed and never interned (no allocation); finding their ids takes the registry's lock, so a frame
        // finds them once for all its rows (icon_components_of).
        constexpr core::string_id HIERARCHY_SKYLIGHT("conjure.renderer.skylight");
        constexpr core::string_id CAMERA_COMPONENT("conjure.renderer.camera");
        constexpr core::string_id HIERARCHY_PANEL_SCRIPT_COMPONENT("conjure.scripting.script_component");

        /// <summary>
        /// The empty state still takes a root drop. Without an open scene the shared handler explains why
        /// it cannot place the asset.
        /// </summary>
        void empty_tree_drop(editor_context &context, const std::shared_ptr<core::uuid> &dropped) {
            const auto asset = dragged_asset();
            const auto mouse = kit::mouse_position();
            if (!asset.has_value() || !mouse.has_value() || dragging_script(context, *asset) ||
              is_material(context, *asset)) {
                return;
            }
            const auto area = kit::rect::at(kit::layout_cursor(), kit::available_size());
            if (!area.contains(*mouse)) {
                return;
            }
            const f32 width = kit::require_kit().tokens().px(kit::metric::OVERLINE);
            kit::painter::window().stroke(area, kit::colour_token::DROP_LINE, 0.0f, width);
            if (kit::mouse_released(kit::mouse_button::LEFT)) {
                kit::focus_window();        // from Assets, whose Del would delete the file just dropped
                place_asset(context, *asset, {.reveal = dropped});
            }
        }

        constexpr std::string_view HIERARCHY_PANEL_STRIP_KEY = "filter_strip";
        constexpr std::string_view UNNAMED = "Entity";

        // What the play-mode markers mean, shown while the pointer rests on their columns (editor UX round 2, item 15):
        // the pin, the dot (a change no pin keeps), or a change every pin keeps.
        constexpr std::string_view PINNED_HINT = "Pinned: kept when play stops";
        constexpr std::string_view UNPINNED_HINT = "Changed in play, not pinned";
        constexpr std::string_view ALL_PINNED_HINT = "Changed in play, every change pinned";
        // A row with both the pin and the dot has one hint, so it joins the two (a recorded choice for the owner's
        // approval, not one of the three hints the design names).
        constexpr std::string_view PINNED_AND_UNPINNED_HINT =
          "Pinned: kept when play stops. Changed in play, not pinned";

        /// <summary>
        /// The buffers one row's texts are written into, so drawing a row allocates nothing: the short guid of an
        /// unnamed entity and its child count.
        /// </summary>
        struct row_texts {
            std::array<char, display::SHORT_GUID_TEXT> name = {};
            std::array<char, 16> count = {};
        };

        [[nodiscard]] std::string_view write_number(std::span<char> out, u64 value, std::string_view suffix) noexcept {
            const std::to_chars_result written = std::to_chars(out.data(), out.data() + out.size(), value);
            if (written.ec != std::errc()) {
                return {};
            }
            usize length = static_cast<usize>(written.ptr - out.data());
            const usize room = out.size() - length;
            const usize copied = std::min(room, suffix.size());
            std::copy_n(suffix.data(), copied, out.data() + length);
            length += copied;
            return std::string_view(out.data(), length);
        }

        [[nodiscard]] std::string guid_text(const scene::scene &scene, ecs::entity entity) {
            const std::optional<core::uuid> guid = scene.guid_of(entity);
            return guid.has_value() ? guid->to_string() : std::string("");
        }

        [[nodiscard]] bool has_component(const scene::scene &scene, ecs::entity entity, ecs::component_id id) {
            return id.is_valid() && scene.world().has_raw(entity, id);
        }

        /// <summary>
        /// What the row's play-mode markers mean: the pin, the dot, both, or a change every pin keeps (a touched entity
        /// without the dot); empty for a row without markers.
        /// </summary>
        [[nodiscard]] std::string_view hint_of(const hierarchy_row &row) noexcept {
            const bool pinned = has_flag(row.flags, hierarchy_row_flags::PINNED);
            const bool touched = has_flag(row.flags, hierarchy_row_flags::TOUCHED);
            const bool unpinned = has_flag(row.flags, hierarchy_row_flags::UNPINNED_CHANGE);
            if (unpinned) {
                return pinned ? PINNED_AND_UNPINNED_HINT : UNPINNED_HINT;
            }
            if (touched) {
                return ALL_PINNED_HINT;
            }
            return pinned ? PINNED_HINT : std::string_view();
        }

        /// <summary>
        /// True when the row's entity lies under 'ancestor', by the rows' parent chain: every ancestor of a shown row
        /// is shown above it (the rows are pre-order), so the chain is the entity's ancestry. O(depth).
        /// </summary>
        [[nodiscard]] bool lies_under(std::span<const hierarchy_row> rows, usize index, ecs::entity ancestor) noexcept {
            u32 parent = rows[index].parent;
            while (parent != NO_HIERARCHY_PARENT && parent < rows.size()) {
                if (rows[parent].entity == ancestor) {
                    return true;
                }
                parent = rows[parent].parent;
            }
            return false;
        }
    }

    hierarchy_panel::hierarchy_panel() :
        editor_panel("Hierarchy") {}

    hierarchy_panel::~hierarchy_panel() = default;

    void hierarchy_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_flush(true);
    }

    void hierarchy_panel::update(editor_context &context) {
        if (!context.has_scene()) {
            return;
        }
        // Names are refreshed per visible row while drawing, but a rename can change which rows match the filter. The
        // selection needs nothing here: each drawn row reads it (refresh_labels), so no frame walks every row.
        if (context.revision() != mSeenRevision) {
            mSeenRevision = context.revision();
            if (!mCache.filter().empty()) {
                mCache.invalidate();
            }
        }

        // A primary selected outside the tree (a viewport pick, a protocol client) is revealed and scrolled to.
        const core::uuid primary = context.selection().primary();
        if (!mDropped->is_null() && std::exchange(*mDropped, core::uuid{}) == primary) {
            reveal_created(context);
        }
        if (primary != mLastPrimary) {
            mLastPrimary = primary;
            const ecs::entity entity = primary.is_null() ? ecs::entity{} : context.scene().find_guid(primary);
            if (!mSelectedHere && !entity.is_null()) {
                mCache.reveal(context.scene(), entity);
                mSceneExpanded = true;
                mScrollTarget = primary;
                mRevealFrames = REVEAL_FRAMES;
            }
        }
        // Always cleared: a tree click that left the primary unchanged must not suppress the next outside reveal.
        mSelectedHere = false;
        (void) mCache.refresh_if_dirty(context.scene(), context.selection(), &context.play());
    }

    void hierarchy_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        mRowsDrawn = 0;
        draw_add_menu(context, shell);
        if (!context.has_scene()) {
            empty_tree_drop(context, mDropped);
            (void) kit::empty_state(NO_SCENE_KEY, {.icon = "entity.scene", .text = "No scene open"});
            return;
        }
        draw_filter();
        (void) mCache.refresh_if_dirty(context.scene(), context.selection(), &context.play());
        update_footer(context);
        shell.footer(mFooterStart, mFooterEnd);
        if (!shell.begin_content()) {
            return;
        }
        if (!mCache.filter().empty() && mCache.rows().empty()) {
            empty_tree_drop(context, mDropped);
            // The filter hides every entity: one action brings them back.
            const kit::empty_state_props props = {
              .icon = "search",
              .text = "No entities match the filter",
              .action = "Clear filter",
            };
            if (kit::empty_state(NO_MATCH_KEY, props)) {
                mCache.set_filter({});
            }
            return;
        }
        draw_tree(context);
        draw_menu(context);
    }

    std::string_view hierarchy_panel::type_icon(const editor_context &context, const hierarchy_row &row) {
        return type_icon(context, row, icon_components_of(context));
    }

    std::string_view hierarchy_panel::type_icon(
      const editor_context &context,
      const hierarchy_row &row,
      const icon_components &ids
    ) {
        return type_icon(context.has_scene() ? &context.scene() : nullptr, row, ids);
    }

    std::string_view hierarchy_panel::type_icon(
      const scene::scene *target,
      const hierarchy_row &row,
      const icon_components &ids
    ) {
        if (has_flag(row.flags, hierarchy_row_flags::PREFAB_INSTANCE)) {
            return "entity.prefab";
        }
        if (!target) {
            return {};
        }
        const scene::scene &scene = *target;
        if (has_component(scene, row.entity, ids.camera)) {
            return "entity.camera";
        }
        if (has_component(scene, row.entity, ids.skylight)) {
            return "entity.light.skylight";
        }
        if (has_component(scene, row.entity, ids.script)) {
            return "entity.script";
        }
        if (has_flag(row.flags, hierarchy_row_flags::HAS_CHILDREN)) {
            return "entity.group";
        }
        return {};
    }

    hierarchy_panel::icon_components hierarchy_panel::icon_components_of(const editor_context &context) {
        return context.has_scene() ? lookup_icons(context) : icon_components{};
    }

    hierarchy_panel::icon_components hierarchy_panel::lookup_icons(const editor_context &context) {
        icon_components ids = {};
        ids.camera = context.components().find(CAMERA_COMPONENT);
        ids.skylight = context.components().find(HIERARCHY_SKYLIGHT);
        ids.script = context.components().find(HIERARCHY_PANEL_SCRIPT_COMPONENT);
        return ids;
    }

    void hierarchy_panel::reveal_rows(editor_context &context, ecs::entity rename) {
        auto &scene = context.scene();
        const auto &selection = context.selection();
        if (!mCache.filter().empty()) {
            // A filtered tree includes the paths of its matches. Only a hidden row needs the filter cleared.
            (void) mCache.refresh_if_dirty(scene, selection, &context.play());
            if (rename.is_null()) {
                usize visible = 0;
                for (const auto &row : mCache.rows()) {
                    if (selection.contains(row.entity)) {
                        ++visible;
                    }
                }
                if (visible != selection.size()) {
                    mCache.set_filter({});
                }
            } else if (!mCache.find_row(rename).has_value()) {
                mCache.set_filter({});
            }
        }
        if (rename.is_null()) {
            for (const auto &guid : selection.guids()) {
                mCache.reveal(scene, scene.find_guid(guid));
            }
        } else {
            mCache.reveal(scene, rename);
        }
        mSceneExpanded = true;
    }

    void hierarchy_panel::reveal_created(editor_context &context) {
        mSelectedHere = false;
        mLastPrimary = {};  // An explicit reveal also scrolls back to an unchanged selection.
        mAnchor = context.selection().primary();
        reveal_rows(context);
    }

    void hierarchy_panel::begin_rename(editor_context &context, ecs::entity entity) {
        if (!context.has_scene() || entity.is_null() || !context.scene().contains(entity)) {
            return;
        }
        scene::scene &scene = context.scene();
        mRenaming = entity;
        mRenameScene = context.scene_generation();
        mRenameSession = context.play().session_changes();
        mRenameBuffer.assign(scene.name_of(entity).view());
        mRenameStart = true;
        mRenameRowKnown = false;
        reveal_rows(context, entity);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Drawing

    void hierarchy_panel::draw_add_menu(editor_context &context, kit::panel_shell &shell) {
        {
            const kit::disabled_scope noScene(!context.has_scene());
            if (shell.header_action(ADD_KEY, "action.add", "Add an entity") && context.has_scene()) {
                mAddMoment = context.moment();
                mAddParent = context.selection().primary();
                kit::open_popup(ADD_MENU_KEY);
            }
        }
        if (!kit::is_popup_open(ADD_MENU_KEY)) {
            return;
        }
        kit::popup_menu_props props = {.openerWidth = false, .alignRight = true};
        if (shell.chrome()) {
            for (const auto &action : chrome().header_actions()) {
                if (action.key == ADD_KEY) {
                    props.anchor = action.bounds;
                    break;
                }
            }
        }
        const kit::popup_menu menu(ADD_MENU_KEY, props);
        if (!menu.open()) {
            return;
        }
        if (!context.has_scene() || context.moment() != mAddMoment) {
            kit::close_current_popup();
            return;
        }

        // During Play a script may destroy the original primary. A surviving selection must not take its place.
        const auto &scene = context.scene();
        const auto entity = scene.find_guid(mAddParent);
        const auto parent = !entity.is_null() && scene.contains(entity) ? mAddParent : core::uuid{};
        if ((kit::menu_item("empty", {.label = "Empty"}) && entity_menu::create(context, parent)) ||
            entity_menu::draw_kinds(context, parent)) {
            reveal_created(context);
        }
    }

    void hierarchy_panel::draw_filter() {
        // The field shows the cache's filter, whoever set it (Clear filter, an agent through the cache), and copies
        // it only when it differs: a steady frame compares and allocates nothing.
        if (mFilterText != mCache.filter()) {
            mFilterText.assign(mCache.filter());
        }
        draw_filter(mCache, mFilterText, FILTER_KEY);
    }

    void hierarchy_panel::draw_filter(hierarchy_cache &cache, std::string &text, std::string_view key) {
        // The filter takes the whole row (3.16.12, the Hierarchy's Add) and narrows the rows as it is typed (a live
        // field); the cache ignores a text that trims to the filter it has. Its band is the mockup's (3.16.3): the
        // field PAD_SEARCH below the header's line, PAD_CONTROL in from the sides, CONTROL_HEIGHT plus its border
        // above and below tall (the mockup's 26 px box of content-box sizing, 28 in all), and GAP_ROW under it before
        // the tree, with no rule: the mockup draws none inside the panel.
        const kit::token_set &tokens = kit::require_kit().tokens();
        const f32 line = tokens.px(kit::metric::LINE_WIDTH);
        const f32 side = tokens.px(kit::metric::PAD_CONTROL);
        const f32 above = tokens.px(kit::metric::PAD_SEARCH);
        const f32 height = tokens.px(kit::metric::CONTROL_HEIGHT) + line * 2.0f;
        const f32 below = tokens.px(kit::metric::GAP_ROW);
        const math::vec2 origin = kit::layout_cursor();
        const f32 width = std::max(0.0f, kit::available_width());
        const kit::rect band = kit::rect::at(origin, math::vec2(width, above + height + below));
        {
            // The band's own record, as a tool strip records itself; passive, so the field takes the pointer.
            kit::widget_options frame = {};
            frame.kind = kit::widget_kind::CONTAINER;
            frame.interactive = false;
            frame.hoverable = false;
            frame.focusable = false;
            kit::widget_scope scope(HIERARCHY_PANEL_STRIP_KEY, band, frame);
            scope.describe(
              kit::colour_token::CLEAR,
              kit::colour_token::CLEAR,
              kit::colour_token::CLEAR,
              kit::type_role::BODY
            );
        }
        const kit::rect field = kit::rect::at(
          math::vec2(origin.x + side, origin.y + above),
          math::vec2(std::max(0.0f, width - side * 2.0f), height)
        );
        const kit::search_field_props props = {.placeholder = "Search entities", .live = true};
        const kit::edit_result edit = kit::search_field(key, text, props, field);
        if (edit.changed || edit.committed) {
            cache.set_filter(text);
        }
        // The tree starts right under the band, without the item spacing ImGui would add after the field.
        kit::layout_state after = kit::save_layout_state();
        after.cursor = math::vec2(origin.x, band.max.y);
        kit::restore_layout_state(after);
    }

    void hierarchy_panel::draw_tree(editor_context &context) {
        scene::scene &scene = context.scene();
        kit::tree_view_events events = {};
        bool keys = false;
        draw_rows(context, events, keys);
        // The panel's own keys, claimed every frame (a route is honoured from the frame after it is claimed) and acted
        // on while the tree has the keyboard: never while a rename's field takes them.
        const bool renamePressed = kit::shortcut(platform::key::F2);
        const bool deletePressed = kit::shortcut(platform::key::DEL);
        const bool canUseKeys = keys && mRenaming.is_null() && mDragTree == 0 && !events.drop;
        if (object_clipboard::shortcuts(context, canUseKeys)) {
            if (object_clipboard::paste(context)) {
                reveal_created(context);
            }
            return;
        }

        // What the tree asked for, applied once its window has closed: the context menu opens where draw_menu draws
        // it, in the panel's window and id scope.
        if (keys && renamePressed && !context.selection().primary().is_null()) {
            begin_rename(context, scene.find_guid(context.selection().primary()));
        }
        if (keys && deletePressed && !context.selection().empty()) {
            entity_menu::destroy_selection(context);
        }
        if (events.select.has_value()) {
            apply_select(context, events.select->row, events.select->mode);
        }
        if (events.toggle.has_value()) {
            apply_toggle(context, events.toggle->row, events.toggle->expand);
        }
        // Beginning a rename can refresh a filtered cache.
        const std::span<const hierarchy_row> rows = mCache.rows();
        if (events.open && *events.open > 0 && *events.open - 1 < rows.size()) {
            const auto target = rows[*events.open - 1].entity;
            if (const auto *copy = scene.world().get<const scene::prefab_instance>(target)) {
                request_prefab_view(context, copy->prefab.id());
            }
            return;
        }
        if (events.activate.has_value() && *events.activate > 0 && *events.activate - 1 < rows.size()) {
            const auto entity = rows[*events.activate - 1].entity;
            if (auto *draft = context.editing_prefab()) {
                draft->focus(entity);
            } else {
                const std::string guid = guid_text(scene, entity);
                support::fire_command(context, "view.focus", core::json::object({{"entity", guid}}));
            }
        }
        if (events.drop.has_value()) {
            apply_drop(context, *events.drop);
        }
        if (events.context.has_value()) {
            open_menu(context, *events.context, events.contextAt);
        }
        apply_rename(context, events.rename);
    }

    void hierarchy_panel::draw_rows(editor_context &context, kit::tree_view_events &events, bool &keys) {
        scene::scene &scene = context.scene();
        const std::span<const hierarchy_row> rows = mCache.rows();
        const kit::edit_session::scene_scope sceneEdits(kit::require_kit().edits());
        // The scene's own heading row first, then the cache's rows one deeper while the scene row is expanded.
        // A draft has no extra scene heading. Keep the existing action indices (one-based)
        // at the boundary so keyboard navigation, drag/drop, selection and rename agree.
        const bool draft = context.editing_prefab() != nullptr;
        const usize heading = draft ? 0 : 1;
        const usize skip = 1 - heading;
        const usize count = mSceneExpanded ? rows.size() + heading : heading;
        // The keyboard never lands on the scene's row, which is no entity: Up from the first root, Home and Page Up
        // stop at the first root, so a Shift range reaches it and a plain move never empties the selection.
        const kit::tree_view_props props = {
          .rows = count,
          .multiSelect = true,
          .dragDrop = true,
          .keyed = true,
          .firstKeyRow = heading,
        };
        kit::tree_view tree(draft ? "prefab_hierarchy" : TREE_KEY, props);
        // The child window's content origin includes its scroll. The heading and the space below the rows
        // both place at scene root. Use the tree's normal markers, without starting a reparent of its own.
        const auto asset = dragged_asset();
        const auto pointer = kit::mouse_position();
        asset_placement placement = {};
        const bool script = asset && dragging_script(context, *asset);
        const bool material = asset && is_material(context, *asset);
        const bool ontoObject = script || material;     // nothing of its own in the scene, so a row or nowhere
        if (asset && pointer && (!script || context.play().is_editing())) {
            const f32 height = std::max(1.0f, kit::require_kit().tokens().px(kit::metric::ROW));
            const f32 rowAt = (pointer->y - kit::layout_cursor().y) / height;
            if (rowAt >= 0.0f && rowAt < static_cast<f32>(count)) {
                const usize index = static_cast<usize>(rowAt);
                if (index >= heading) {
                    placement.parent = scene.guid_of(rows[index - heading].entity).value_or(core::uuid{});
                }
                if (material ? takes_material(context, placement.parent) : !script || index >= heading) {
                    tree.preview_drop(index, kit::drop_place::INSIDE);
                }
            } else if (!ontoObject) {
                tree.preview_drop(kit::NO_VIEW_ROW, kit::drop_place::END);
            }
        }
        // A selection made elsewhere is revealed every frame until the tree has drawn its row in REVEAL_FRAMES frames:
        // a tree that does not show yet (the panel's first frames, while the dock layout settles) has nowhere to
        // scroll, and one that has just appeared does not know its height yet.
        usize revealRow = kit::NO_VIEW_ROW;
        if (!mScrollTarget.is_null()) {
            const ecs::entity target = scene.find_guid(mScrollTarget);
            const std::optional<usize> row = target.is_null() ? std::nullopt : mCache.find_row(target);
            if (row.has_value() && mSceneExpanded) {
                revealRow = *row + 1;
                tree.reveal(revealRow - skip);
            } else {
                // Gone, filtered out or collapsed away under the scene's row: nothing to scroll to.
                mScrollTarget = {};
            }
        }
        if (!mRenaming.is_null()) {
            const bool sameScene = mRenameScene == context.scene_generation() &&
              mRenameSession == context.play().session_changes();
            const usize row = sameScene ? renamed_row() : rows.size();
            if (row < rows.size() && mSceneExpanded) {
                tree.rename(row + heading, mRenameBuffer, mRenameStart);
            } else {
                // Its row went (destroyed, collapsed away, filtered out): the rename ends without a change.
                mRenaming = {};
            }
            mRenameStart = false;
        }

        // While a row is dragged, its own descendants take no drop: entity.set_parent refuses a cycle.
        const std::optional<u64> dragKey = tree.drag_key();
        const ecs::entity dragged = dragKey.has_value() && *dragKey != SCENE_ROW_KEY ?
          ecs::entity::from_u64(*dragKey) :
          ecs::entity{};
        // Save As changes the path but leaves the scene's internal name alone. Keep path
        // conversion and allocation off the steady frame, including while hovering the row.
        if (mScenePath != context.scene_path() || mHintGeneration != context.scene_generation() ||
            mHintDirty != context.scene_dirty()) {
            mScenePath = context.scene_path();
            mHintGeneration = context.scene_generation();
            mHintDirty = context.scene_dirty();
            mSceneHint = mHintDirty ? UNSAVED_TIP : std::string_view{};
            if (!mScenePath.empty()) {
                if (!mSceneHint.empty()) {
                    mSceneHint += '\n';
                }
                std::string_view path = mScenePath;
                if (path.starts_with("project://")) {
                    path.remove_prefix(10);
                } else if (path.starts_with("assets://") && context.project() != nullptr) {
                    const auto &project = *context.project();
                    const auto root = project.assets_directory().lexically_relative(project.root_directory());
                    if (!root.empty()) {
                        mSceneHint += support::utf8_from_path(root) + "/";
                        path.remove_prefix(9);
                    }
                }
                mSceneHint += path;
            }
        }
        const std::string_view sceneName = context.scene_title();
        const icon_components iconIds = icon_components_of(context);
        const bool playing = !context.play().is_editing();

        while (tree.step()) {
            const usize first = tree.first() + skip;
            const usize last = tree.last() + skip;
            if (last > 1) {
                // Refreshed in place for the rows this run shows: 'rows' stays valid and sees the new names.
                mCache.refresh_labels(scene, context.selection(), first == 0 ? 0 : first - 1, last - 1);
            }
            for (usize index = first; index < last; ++index) {
                ++mRowsDrawn;
                if (index == revealRow && mRevealFrames > 0) {
                    --mRevealFrames;
                }
                if (index == 0) {
                    kit::tree_row row = {};
                    row.name = sceneName;
                    row.icon = "entity.scene";
                    row.key = SCENE_ROW_KEY;
                    row.selected = context.selection().scene_selected();
                    row.drops = kit::tree_drop_flags::INSIDE;
                    row.hasChildren = !scene.roots().empty();
                    row.expanded = mSceneExpanded;
                    row.heading = true;
                    row.hint = mSceneHint;
                    if (context.scene_dirty()) {
                        row.nameDotKey = UNSAVED_KEY;
                    }
                    row.draggable = false;
                    tree.row(index, row);
                    continue;
                }
                const usize cacheIndex = index - 1;
                const hierarchy_row &entry = rows[cacheIndex];
                row_texts texts = {};
                kit::tree_row row = {};
                row.name = entry.nameId.view();
                if (row.name.empty()) {
                    const std::optional<core::uuid> guid = scene.guid_of(entry.entity);
                    row.name = guid.has_value() ? display::short_guid(texts.name, *guid) : UNNAMED;
                }
                row.icon = type_icon(context, entry, iconIds);
                row.iconSpace = true;
                row.key = entry.entity.to_u64();
                row.parent = entry.parent == NO_HIERARCHY_PARENT ? (draft ? kit::NO_VIEW_ROW : 0) :
                  static_cast<usize>(entry.parent) + heading;
                row.depth = static_cast<u16>(std::min<u32>(entry.depth + (draft ? 0u : 1u), 0xFFFFu));
                row.hasChildren = has_flag(entry.flags, hierarchy_row_flags::HAS_CHILDREN);
                row.expanded = has_flag(entry.flags, hierarchy_row_flags::EXPANDED);
                row.selected = has_flag(entry.flags, hierarchy_row_flags::SELECTED);
                row.dimmed = has_flag(entry.flags, hierarchy_row_flags::DISABLED);
                // In play the pin and the dot keep their columns on every row, so they line up down the tree; the
                // child count stays left of them (editor UX round 2, item 15).
                row.pinned = has_flag(entry.flags, hierarchy_row_flags::PINNED);
                row.changed = has_flag(entry.flags, hierarchy_row_flags::UNPINNED_CHANGE);
                row.markers = playing;
                if (row.hasChildren) {
                    row.count = write_number(texts.count, entry.children, {});
                }
                row.hint = hint_of(entry);
                if (!playing && has_flag(entry.flags, hierarchy_row_flags::PREFAB_INSTANCE)) {
                    row.openHint = "Open Prefab";
                }
                if (!dragged.is_null() && lies_under(rows, cacheIndex, dragged)) {
                    row.drops = kit::tree_drop_flags::NONE;
                }
                tree.row(index - skip, row);
            }
        }

        if (revealRow != kit::NO_VIEW_ROW && mRevealFrames == 0) {
            mScrollTarget = {};
        }
        // Keep the original scene and inspected object for the entire gesture, including its release.
        if (!tree.drag_key().has_value()) {
            mDragTree = 0;
        } else if (mDragTree == 0) {
            mDragTree = tree.source_id();
            mDragHolder = context.selection().primary();
            mDragMoment = context.moment();
        }
        events = tree.events();
        if (draft) {
            const auto adjust = [](usize &row) {
                if (row != kit::NO_VIEW_ROW) {
                    ++row;
                }
            };
            if (events.select) {
                adjust(events.select->row);
            }
            if (events.toggle) {
                adjust(events.toggle->row);
            }
            if (events.drop) {
                adjust(events.drop->source);
                adjust(events.drop->target);
            }
            for (auto *row : {&events.open, &events.activate, &events.context}) {
                if (row->has_value()) {
                    adjust(**row);
                }
            }
        }
        keys = tree.has_keyboard();
        if (asset.has_value() && pointer.has_value() && kit::mouse_released(kit::mouse_button::LEFT)) {
            if (ontoObject) {
                if (!placement.parent.is_null()) {
                    kit::focus_window();
                    if (script) {
                        drop_script(context, *asset, placement.parent);
                    } else {
                        drop_material(context, *asset, {.object = placement.parent});
                    }
                }
                return;
            }
            kit::focus_window();            // from Assets, whose Del would delete the file just dropped
            placement.reveal = mDropped;
            place_asset(context, *asset, placement);
        }
    }

    void hierarchy_panel::draw_menu(editor_context &context) {
        const kit::popup_menu menu(MENU_KEY, {.anchor = mMenuAnchor});
        if (!menu.open()) {
            return;
        }
        if (context.moment() != mMenuMoment) {
            kit::close_current_popup();
            return;
        }
        if (mMenuOnScene) {
            if (kit::menu_item("create_empty", {.label = "Create empty"}) && entity_menu::create(context)) {
                reveal_created(context);
            }
            if (entity_menu::draw_kinds(context)) {
                reveal_created(context);
            }
            if (object_clipboard::draw_menu(context, mMenuClipboard) &&
              object_clipboard::paste(context, {.parent = core::uuid{}}, false, mMenuClipboard)) {
                reveal_created(context);
            }
            return;
        }
        const auto result = entity_menu::draw(context, mMenuGuid, mMenuCamera, mMenuClipboard);
        if (result.created || (result.paste && object_clipboard::paste(
          context, {.parent = mMenuGuid}, false, mMenuClipboard
        ))) {
            reveal_created(context);
        } else if (result.rename) {
            begin_rename(context, context.scene().find_guid(mMenuGuid));
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // What the tree asked for

    void hierarchy_panel::apply_select(editor_context &context, usize row, kit::select_mode mode) {
        if (mode == kit::select_mode::CLEAR || row == 0) {
            // Below the rows clears both targets. Only a plain click on the scene opens its Inspector.
            if (mode == kit::select_mode::REPLACE) {
                context.selection().select_scene();
                mInspectScene = true;
                mSelectedHere = true;
            } else if (mode == kit::select_mode::CLEAR) {
                context.selection().clear();
                mSelectedHere = true;
            }
            return;
        }
        const std::span<const hierarchy_row> rows = mCache.rows();
        if (row - 1 >= rows.size()) {
            return;
        }
        const ecs::entity entity = rows[row - 1].entity;
        switch (mode) {
            case kit::select_mode::TOGGLE:
                select_row(context, entity, true);
                break;
            case kit::select_mode::RANGE:
            case kit::select_mode::RANGE_ADD:
                if (mAnchor.is_null()) {
                    select_row(context, entity, mode == kit::select_mode::RANGE_ADD);
                } else {
                    select_range(context, entity, mode == kit::select_mode::RANGE_ADD);
                }
                break;
            case kit::select_mode::REPLACE:
            default:
                select_row(context, entity, false);
                break;
        }
    }

    void hierarchy_panel::apply_toggle(editor_context &context, usize row, bool expand) {
        if (row == 0) {
            mSceneExpanded = expand;
            return;
        }
        const std::span<const hierarchy_row> rows = mCache.rows();
        if (row - 1 < rows.size()) {
            mCache.set_expanded(context.scene(), rows[row - 1].entity, expand);
        }
    }

    void hierarchy_panel::apply_drop(editor_context &context, const kit::tree_drop &drop) {
        const std::span<const hierarchy_row> rows = mCache.rows();
        if (drop.source == 0 || drop.source - 1 >= rows.size()) {
            return;
        }
        scene::scene &scene = context.scene();
        const ecs::entity entity = rows[drop.source - 1].entity;
        const scene::hierarchy &tree = scene.tree();
        const ecs::entity oldParent = tree.parent_of(entity);
        // Where the entity goes: a parent (null for a root) and a sibling index among its children (or the roots)
        // before the entity leaves its place; the default is the end.
        ecs::entity parent = {};
        std::optional<u32> index = std::nullopt;
        if (drop.place == kit::drop_place::INSIDE && drop.target != 0 && drop.target - 1 < rows.size()) {
            parent = rows[drop.target - 1].entity;
        } else if ((drop.place == kit::drop_place::BEFORE || drop.place == kit::drop_place::AFTER) &&
          drop.target != 0 && drop.target - 1 < rows.size()) {
            const ecs::entity sibling = rows[drop.target - 1].entity;
            parent = tree.parent_of(sibling);
            const u32 at = editor::support::tree_position(scene, sibling);
            index = drop.place == kit::drop_place::AFTER ? at + 1 : at;
        }
        if (parent == oldParent) {
            // The entity leaves its place before it is inserted: a later place among the same siblings moves up by one.
            // Without an index it goes last (on the scene's row, below the rows, inside its own parent).
            const u32 current = editor::support::tree_position(scene, entity);
            const usize siblings = parent.is_null() ? scene.roots().size() : tree.children_of(parent).size();
            const u32 last = siblings > 0 ? static_cast<u32>(siblings - 1) : 0;
            u32 wanted = index.value_or(last);
            if (index.has_value() && current < wanted) {
                --wanted;
                index = wanted;
            }
            if (current == wanted) {
                // Dropped where it already is: no edit, no undo step (3.16.12).
                return;
            }
        }
        core::json::document args = core::json::object({{"entity", guid_text(scene, entity)}});
        if (parent.is_null()) {
            args.set_null("parent");
        } else {
            args.set("parent", guid_text(scene, parent));
            mCache.set_expanded(scene, parent, true);
        }
        if (index.has_value()) {
            args.set("index", *index);
        }
        support::fire_command(context, "entity.set_parent", std::move(args));
    }

    void hierarchy_panel::apply_rename(editor_context &context, const kit::edit_result &result) {
        if (mRenaming.is_null() || !(result.committed || result.cancelled)) {
            return;
        }
        const ecs::entity entity = mRenaming;
        mRenaming = {};
        if (!result.committed || !context.scene().contains(entity)) {
            return;
        }
        if (mRenameBuffer != context.scene().name_of(entity).view()) {
            support::fire_command(
              context,
              "entity.rename",
              core::json::object({{"entity", guid_text(context.scene(), entity)}, {"name", mRenameBuffer}})
            );
        }
    }

    void hierarchy_panel::open_menu(editor_context &context, usize row, const math::vec2 &at) {
        const std::span<const hierarchy_row> rows = mCache.rows();
        if (row != kit::NO_VIEW_ROW && row > 0 && row - 1 >= rows.size()) {
            return;
        }
        mMenuMoment = context.moment();
        mMenuClipboard = object_clipboard::menu_clipboard(context);
        mMenuOnScene = row == 0 || row == kit::NO_VIEW_ROW;
        mMenuAnchor = kit::rect{at, at};
        if (!mMenuOnScene) {
            const ecs::entity entity = rows[row - 1].entity;
            const std::optional<core::uuid> guid = context.scene().guid_of(entity);
            if (!guid.has_value()) {
                return;
            }
            mMenuGuid = *guid;
            // The selection's row bits use entity indices. A new object can reuse a selected object's index.
            if (!context.selection().contains(*guid)) {
                select_row(context, entity, false);
            }
            mMenuCamera = entity;
        }
        kit::open_popup(MENU_KEY);
    }

    void hierarchy_panel::update_footer(editor_context &context) {
        // Reused strings: a frame that writes the same texts allocates nothing.
        std::array<char, 24> digits = {};
        const usize entities = context.scene().guids().size();
        mFooterStart.assign(write_number(digits, entities, {}));
        mFooterStart.append(entities == 1 ? " entity" : " entities");
        const usize selected = context.selection().size();
        mFooterEnd.clear();
        if (selected > 0) {
            mFooterEnd.assign(write_number(digits, selected, " selected"));
        }
    }

    usize hierarchy_panel::renamed_row() {
        // Found again only when the rows were rebuilt: a frame of a rename walks no rows.
        const std::span<const hierarchy_row> rows = mCache.rows();
        const bool current = mRenameRowKnown && mRenameRebuild == mCache.rebuild_count() &&
          mRenameRow < rows.size() && rows[mRenameRow].entity == mRenaming;
        if (!current) {
            const std::optional<usize> found = mCache.find_row(mRenaming);
            mRenameRowKnown = found.has_value();
            mRenameRow = found.value_or(rows.size());
            mRenameRebuild = mCache.rebuild_count();
        }
        return mRenameRow;
    }

    void hierarchy_panel::select_row(editor_context &context, ecs::entity entity, bool additive) {
        const core::result<core::uuid> guid = entity_ref::guid_of(context.scene(), entity);
        if (!guid.has_value()) {
            return;
        }
        const std::array<core::uuid, 1> guids = {guid.value()};
        if (!additive) {
            context.selection().set(guids);
        } else if (context.selection().contains(guid.value())) {
            context.selection().remove(guids);
        } else {
            context.selection().add(guids);
        }
        context.selection().rebuild(context.scene());
        mAnchor = guid.value();
        mSelectedHere = true;
    }

    void hierarchy_panel::select_range(editor_context &context, ecs::entity entity, bool additive) {
        scene::scene &scene = context.scene();
        const ecs::entity anchor = scene.find_guid(mAnchor);
        const std::span<const hierarchy_row> rows = mCache.rows();
        const usize missing = rows.size();
        usize anchorIndex = missing;
        usize entityIndex = missing;
        for (usize index = 0; index < rows.size(); ++index) {
            if (rows[index].entity == anchor) {
                anchorIndex = index;
            }
            if (rows[index].entity == entity) {
                entityIndex = index;
            }
        }
        // An anchor that was deleted, filtered out or collapsed away starts a new range at the clicked row.
        if (anchor.is_null() || anchorIndex == missing || entityIndex == missing) {
            select_row(context, entity, additive);
            return;
        }
        const usize first = std::min(anchorIndex, entityIndex);
        const usize last = std::max(anchorIndex, entityIndex);
        std::vector<core::uuid> guids = {};
        guids.reserve(last - first + 1);
        for (usize index = first; index <= last; ++index) {
            const std::optional<core::uuid> guid = scene.guid_of(rows[index].entity);
            if (index != entityIndex && guid.has_value()) {
                guids.push_back(*guid);
            }
        }
        // Named last, the clicked row becomes the primary selection.
        const std::optional<core::uuid> clicked = scene.guid_of(entity);
        if (clicked.has_value()) {
            guids.push_back(*clicked);
        }
        if (additive) {
            context.selection().add(guids);
        } else {
            context.selection().set(guids);
        }
        context.selection().rebuild(scene);
        mSelectedHere = true;
    }
}
