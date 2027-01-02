#include "editor/ui/prefab_screen.h"

#include "editor/core/component_access.h"
#include "editor/core/prefab_view.h"
#include "editor/core/scene_view.h"
#include "editor/core/scene_view_items.h"
#include "editor/ui/asset_picker.h"
#include "editor/ui/display_text.h"
#include "editor/ui/light_handles.h"
#include "editor/ui/panels/entity_menu.h"
#include "editor/ui/panels/inspector_selection.h"
#include "editor/ui/panels/model_preview.h"
#include "editor/ui/scene_picture.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/picker.h"
#include "conjure/editor/ui/prompt.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/ui/panels/hierarchy_panel.h"
#include "conjure/editor/ui/panels/inspector_panel.h"

#include "conjure/engine/project.h"
#include "conjure/platform/key.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"

#include <algorithm>
#include <array>
#include <format>
#include <span>
#include <string>
#include <utility>

namespace conjure::editor::ui {

    std::string_view prefab_panel_notice(const editor_context &context) {
        const auto *view = context.viewed_prefab();
        return view && view->writable ? "This panel shows the scene. Choose Back to use it." : PREFAB_READ_ONLY;
    }

    bool prefab_menu_notice(const editor_context &context) {
        if (!context.viewed_prefab()) {
            return false;
        }
        (void) kit::menu_item("prefab_reason", {.label = prefab_panel_notice(context), .enabled = false});
        kit::menu_separator();
        return true;
    }

    void request_prefab_view(editor_context &context, const core::uuid &id) {
        if (auto *draft = context.editing_prefab()) {
            draft->openChild = id;    // open only after the local target has released the context
            return;
        }
        auto &imports = context.imports();
        const auto *current = context.viewed_prefab();
        const auto address = current ? current->address() : prefab_address{};
        const auto open = [&context, id, address, meant = context.moment()] {
            const auto *view = context.viewed_prefab();
            if (context.moment() != meant || (view ? view->address() : prefab_address{}) != address) {
                context.imports().refuse_action("The view changed during import. Open the prefab again.");
                return;
            }
            const auto result = context.open_prefab(id);
            if (!result.has_value()) {
                context.imports().refuse_action(std::string(result.get_error().message()));
            }
        };
        // A project switch detaches the importer and drops its callback. Never capture the panel or a row.
        if (id.is_null() || !context.play().is_editing() || !imports.needs_imports(id)) {
            open();
        } else if (!imports.wait_for("Importing the Prefab", id, open)) {
            imports.refuse_action("Another action is waiting for imports. Open the prefab when it finishes.");
        }
    }

    picture_claim prefab_screen::claim_picture(const editor_context &context, bool movingModel) const {
        // Update precedes begin. A switch to a child, or back to its parent, must
        // show that document before a model can take the next extraction.
        const auto *view = context.viewed_prefab();
        if (!view || mPages.empty() || mPages.back()->token != view->token || mFirstPicture) {
            return picture_claim::RESERVE;
        }
        const bool dragging = !movingModel && (kit::mouse_dragging(kit::mouse_button::LEFT) ||
          kit::mouse_dragging(kit::mouse_button::MIDDLE) || kit::mouse_dragging(kit::mouse_button::RIGHT));
        if (dragging || context.is_dragging() || context.scene_flying() || mViewport.mBox ||
          mViewport.mCameraDrag != viewport_panel::camera_drag::NONE || mViewport.mGizmo.is_dragging() ||
          (mViewport.mLightHandles && mViewport.mLightHandles->is_dragging())) {
            return picture_claim::RESERVE;
        }
        return mDrawn ? picture_claim::SHARE : picture_claim::NONE;
    }

    bool prefab_screen::begin(editor_context &context) {
        auto &view = *context.viewed_prefab();
        const bool changed = mPages.empty() || !mPages.back() || mPages.back()->token != view.token;
        if (changed) {
            release(context);
            mFirstPicture = true;
        }
        mPages.resize(context.prefab_depth());
        auto &current = mPages.back();
        if (!current || current->token != view.token) {
            current = std::make_unique<page>(mDrawers);
            current->tree.cache().set_expanded(view.scene, view.root, true);
            current->token = view.token;
            current->hierarchy.set_expanded(view.scene, view.root, true);
        }
        mDrawn = false;
        mOpen = {};
        const bool handle = mViewport.mLightHandles && mViewport.mLightHandles->is_dragging();
        mBack = !mViewport.mBox && !handle && !mHadPopup && !kit::any_popup_open() &&
          !kit::text_input_active() && !context.scene_flying() && kit::key_pressed(platform::key::ESCAPE);
        return changed;
    }

    void prefab_screen::draw(editor_context &context, std::string_view name, kit::panel_shell &shell) {
        auto *view = context.viewed_prefab();
        auto &current = *mPages.back();
        if (!view || view->token != current.token) {
            return;     // Assets already opened the next document. Begin its panels together next frame.
        }
        if (view->writable && (name == "viewport" || name == "hierarchy" || name == "inspector")) {
            const prefab_target target(context, view->address());
            if (!target) {
                return;
            }
            if (name == "hierarchy") {
                shell.set_subject(view->token);
                current.tree.update(context);
                current.tree.draw_contents(context, shell);
            } else if (name == "inspector") {
                shell.set_subject(view->token);
                current.inspector.draw_contents(context, shell);
                if (current.inspector.mLocalPicker) {
                    (void) current.inspector.mLocalPicker->end();
                }
            } else {
                const kit::id_scope scope(view->token);
                draw_path(*view);
                draw_scene(context, *view, current.tree.cache());
            }
            view->selected = view->scene.find_guid(view->selection.primary());
            if (!view->openChild.is_null()) {
                mOpen = std::exchange(view->openChild, core::uuid{});
            }
            return;
        }
        if (name == "viewport") {
            const kit::id_scope scope(view->token);
            draw_path(*view);
            draw_scene(context, *view, current.hierarchy);
        } else if (name == "hierarchy") {
            draw_tree(context, *view, current, shell);
        } else if (name == "inspector") {
            if (shell.begin_content()) {
                const kit::id_scope scope(view->token);
                draw_inspector(context, *view);
            }
        } else {
            // Other editing surfaces (including module panels) have no access to either world here.
            if (name == "game") {
                const kit::id_scope scope(view->token);
                draw_path(*view);
            }
            if (shell.begin_content()) {
                (void) kit::empty_state("prefab_locked", {.text = prefab_panel_notice(context)});
            }
        }
    }

    void prefab_screen::reveal_created(editor_context &context) {
        if (!mPages.empty() && mPages.back()->token == context.editing_prefab()->token) {
            mPages.back()->tree.reveal_created(context);
        }
    }

    void prefab_screen::release(editor_context &context) {
        const auto *front = context.viewed_prefab();
        const bool handle = mViewport.mLightHandles && mViewport.mLightHandles->is_dragging();
        if ((handle || mViewport.gizmo().is_dragging()) && front && !mPages.empty() &&
          mPages.back()->token == front->token) {
            if (const prefab_target target(context, front->address()); target) {
                if (mViewport.gizmo().is_dragging()) {
                    mViewport.gizmo().end_drag(context);
                }
                // A hidden viewport cannot see the release. Close a held light or volume step in its draft.
                mViewport.clear_picture_input(context);
                return;
            }
        }
        mViewport.clear_picture_input(context);
    }

    void prefab_screen::finish(editor_context &context) {
        // Escape can close a menu before any of its widgets are submitted this frame.
        mHadPopup = kit::any_popup_open();
        const auto *view = context.viewed_prefab();
        if (!mDrawn || mBack || !view || view->token != mPages.back()->token) {
            release(context);
        }
        if (!view || view->token != mPages.back()->token) {
            return;
        }
        if (mQuestion != question::NONE) {
            answer(context);
            return;
        }
        constexpr auto GLOBAL = kit::shortcut_route::GLOBAL;
        const bool shortcut = kit::shortcut(platform::key::S, platform::key_modifier_flags::CONTROL, GLOBAL);
        const bool undo = kit::shortcut(platform::key::Z, platform::key_modifier_flags::CONTROL, GLOBAL);
        const bool redo = kit::shortcut(platform::key::Y, platform::key_modifier_flags::CONTROL, GLOBAL);
        const bool duplicate = kit::shortcut(platform::key::D, platform::key_modifier_flags::CONTROL, GLOBAL);
        const bool focus = kit::shortcut(platform::key::F, platform::key_modifier_flags::NONE, GLOBAL);
        const bool keys = !mHadPopup && !context.scene_flying() && !kit::text_input_active() && !mViewport.mBox;
        const bool requested = std::exchange(mSave, false);
        if (context.is_dragging() || view->history.has_transaction(0)) {
            return;
        }
        if (mBack || mLeaveAll) {
            mLeave = true;
            if (view->dirty) {
                ask(context, question::SAVE);
            } else {
                leave(context);
            }
        } else if ((requested || (keys && shortcut)) && (view->writable || view->dirty)) {
            (void) save(context);
        } else if (keys && (undo || redo) &&
          (undo ? view->history.can_undo_locally() : view->history.can_redo_locally())) {
            if (const prefab_target target(context, view->address()); target) {
                (void) support::run_status(context, undo ? "history.undo" : "history.redo", core::json::object({}));
            }
        } else if (view->writable && keys && (duplicate || focus)) {
            if (const prefab_target target(context, view->address()); target) {
                if (duplicate && entity_menu::duplicate(context)) {
                    mPages.back()->tree.reveal_created(context);
                } else if (focus) {
                    support::fire_command(context, "view.focus", core::json::object({}));
                }
            }
        } else if (!mOpen.is_null()) {
            request_prefab_view(context, mOpen);
        }
    }

    namespace {
        constexpr std::string_view DRAFT_QUESTION = "prefab_changes";
    }

    void prefab_screen::ask(editor_context &context, question kind) {
        const auto *front = context.viewed_prefab();
        if (!front) {
            return;
        }
        if (mQuestion == question::NONE) {
            mAsked = front->address();
            kit::open_popup(DRAFT_QUESTION);
        }
        mQuestion = kind;
    }

    void prefab_screen::cancel() {
        mLeave = false;
        mLeaveAll = false;
        mQuestion = question::NONE;
        mProblem.clear();
    }

    void prefab_screen::leave(editor_context &context) {
        release(context);
        context.leave_prefab();
        mLeave = false;
        mQuestion = question::NONE;
        mProblem.clear();
    }

    bool prefab_screen::save(editor_context &context, std::string_view path) {
        auto *front = context.viewed_prefab();
        if (!front) {
            return false;
        }
        auto &view = *front;
        const auto saved = editor::support::save_view(context, view.address(), path);
        if (!saved.has_value()) {
            if (path.empty() && view.conflict) {
                ask(context, question::CONFLICT);
            } else {
                mProblem = saved.get_error().message();
                if (mQuestion == question::NONE) {
                    ask(context, question::FAILURE);
                }
            }
            return false;
        }
        if (mLeave) {
            leave(context);
        } else {
            cancel();
        }
        return true;
    }

    void prefab_screen::answer(editor_context &context) {
        auto *front = context.viewed_prefab();
        if (!front) {
            return;
        }
        auto &view = *front;
        if (!kit::is_popup_open(DRAFT_QUESTION) || mAsked != view.address()) {
            prompt::close(DRAFT_QUESTION);
            cancel();
            return;
        }
        const auto keep = [this] {
            cancel();
            return true;
        };
        if (mQuestion == question::SAVE) {
            prompt dialog("Unsaved Changes");
            string_builder line("Save your changes to ");
            line.append_name(view.name, icons::of_asset(view.sourcePath));
            dialog.add_text_line(std::move(line.append("?")));
            dialog.add_problem(mProblem);
            dialog.add_button("Save", button_look::PRIMARY, [&] { return save(context); });
            dialog.add_button("Don't Save", button_look::PLAIN, [&] {
                view.dirty = false;
                leave(context);
                return true;
            });
            dialog.add_button("Cancel", button_look::PLAIN, keep);
            dialog.draw(DRAFT_QUESTION);
        } else if (mQuestion == question::CONFLICT) {
            prompt dialog(std::format("{} Changed on Disk", view.name), icons::IMPORTANT);
            dialog.add_text_line("The file was changed outside this editor.");
            dialog.add_text_line("Save your edits as a separate prefab, or keep editing.");
            dialog.add_button("Save As...", button_look::PRIMARY, [&] {
                mCopy = view.name + " Copy";
                mProblem.clear();
                mQuestion = question::COPY;
                return false;
            });
            dialog.add_button("Keep Editing", button_look::PLAIN, keep);
            dialog.draw(DRAFT_QUESTION);
        } else if (mQuestion == question::COPY) {
            prompt dialog("Save Prefab As");
            dialog.add_text_field("Path in Assets", mCopy, [this](std::string_view value) {
                mCopy = value;
                mProblem.clear();
            });
            dialog.add_problem(mProblem);
            dialog.add_button("Save", button_look::PRIMARY, [&] {
                if (mCopy.empty()) {
                    mProblem = "Enter a name for the new prefab.";
                    return false;
                }
                return save(context, mCopy);
            });
            dialog.add_button("Cancel", button_look::PLAIN, keep);
            dialog.draw(DRAFT_QUESTION);
        } else {
            prompt dialog("Could Not Save Prefab", icons::FAILED);
            dialog.add_problem(mProblem);
            dialog.add_button("Close", button_look::PLAIN, keep);
            dialog.draw(DRAFT_QUESTION);
        }
    }

    void prefab_screen::draw_path(const prefab_view &view) {
        kit::toolbar_strip strip("prefab_path", kit::strip_size::TOOL);
        const auto &ui = kit::require_kit();
        const auto &tokens = ui.tokens();
        const auto &metrics = ui.metrics();
        const kit::button_props back = {.label = "‹ Back", .height = kit::control_height::TINY};
        const auto button = strip.place(kit::measure(back, metrics, tokens));
        if (kit::button("prefab_back", back, button)) {
            mBack = true;
        }
        (void) kit::tooltip("Return to the previous view (Esc)");
        const f32 gap = tokens.px(kit::metric::GAP_HEADER);
        auto path = strip.bounds().inset(gap, 0.0f);
        path.min.x = button.max.x + gap;
        const kit::label_props readOnly = {
          .text = view.fromModel ? "Read-only. Exporting the model again replaces this prefab." : "Read-only",
          .colour = kit::colour_token::MUTED,
          .align = kit::text_align::RIGHT,
        };
        const f32 note = view.writable ? 0.0f :
          std::min(kit::measure(readOnly, metrics, tokens).x, path.width() * 0.5f);
        if (note > 0.0f) {
            const auto area = kit::rect{math::vec2(path.max.x - note, path.min.y), path.max};
            kit::label(readOnly, area);
            (void) kit::tooltip(readOnly.text);
            path.max.x = area.min.x - gap;
        }
        if (path.empty()) {
            return;
        }

        // One accessible path. Give the current prefab priority when its parents no longer fit.
        kit::widget_scope item("prefab_crumbs", path, {
          .kind = kit::widget_kind::LABEL, .interactive = false, .focusable = false,
        });
        kit::require_kit().record().append_text(item.record_index(), view.path);
        const auto paint = kit::painter::window();
        const kit::clip_scope clip(paint, path);
        const f32 icon = tokens.px(kit::metric::ICON);
        const std::string_view names = view.path;
        const auto split = names.rfind(" / ");
        const auto label = split == std::string_view::npos ? names : names.substr(split + 3);
        const f32 width = metrics.measure(kit::type_role::HEADING, label).x;
        const f32 last = path.max.x - width - icon - gap;
        const f32 y = kit::centre_in(path.min.y, path.height(), icon);
        std::string_view rest = names;
        while (rest.size() > label.size()) {
            const auto part = rest.substr(0, rest.find(" / "));
            const f32 end = path.min.x + metrics.measure(kit::type_role::CONTROL, part).x;
            if (end + 2.0f * gap + icon > last) {
                break;
            }
            paint.text_in(kit::type_role::CONTROL, path, kit::colour_token::MUTED, part);
            paint.icon("chevron.down", {end + gap, y}, icon, kit::colour_token::MUTED, kit::icon_turn::QUARTER);
            path.min.x = end + 2.0f * gap + icon;
            rest.remove_prefix(part.size() + 3);
        }
        paint.icon("entity.prefab", {path.min.x, y}, icon, kit::colour_token::PREFAB);
        path.min.x += icon + gap;
        if (!path.empty()) {
            paint.text_in(kit::type_role::HEADING, path, kit::colour_token::STRONG, label);
        }
        (void) kit::tooltip(view.path);
    }

    void prefab_screen::draw_tree(
      editor_context &context,
      prefab_view &view,
      page &current,
      kit::panel_shell &shell
    ) {
        {
            const kit::disabled_scope locked;
            (void) shell.header_action("add", "action.add", PREFAB_READ_ONLY);
        }
        auto &cache = current.hierarchy;
        {
            const kit::id_scope scope(view.token);
            hierarchy_panel::draw_filter(cache, current.search, "find_part");
        }
        cache.refresh_if_dirty(view.scene, view.selection);
        const auto count = view.world.entity_count();
        shell.footer(std::format("{} {}", count, count == 1 ? "entity" : "entities"), "1 selected");
        if (!shell.begin_content()) {
            return;
        }
        const kit::id_scope scope(view.token);
        const auto icons = hierarchy_panel::lookup_icons(context);
        const auto rows = cache.rows();
        kit::tree_view tree("prefab_hierarchy", {.rows = rows.size(), .size = kit::available_size(), .keyed = true});
        while (tree.step()) {
            cache.refresh_labels(view.scene, view.selection, tree.first(), tree.last());
            for (usize i = tree.first(); i < tree.last(); ++i) {
                const auto &entry = rows[i];
                const bool nested = has_flag(entry.flags, hierarchy_row_flags::PREFAB_INSTANCE);
                kit::tree_row row = {};
                row.name = entry.nameId.view();
                if (row.name.empty()) {
                    row.name = "Unnamed";
                }
                row.key = entry.entity.to_u64();
                row.parent = entry.parent == NO_HIERARCHY_PARENT ? kit::NO_VIEW_ROW : entry.parent;
                row.depth = entry.depth;
                row.icon = hierarchy_panel::type_icon(&view.scene, entry, icons);
                row.iconSpace = true;
                row.hasChildren = has_flag(entry.flags, hierarchy_row_flags::HAS_CHILDREN);
                row.expanded = has_flag(entry.flags, hierarchy_row_flags::EXPANDED);
                row.selected = entry.entity == view.selected;
                row.dimmed = has_flag(entry.flags, hierarchy_row_flags::DISABLED);
                row.draggable = false;
                row.drops = kit::tree_drop_flags::NONE;
                const std::string children = row.hasChildren ? std::to_string(entry.children) : std::string{};
                row.count = children;
                if (nested) {
                    row.openHint = "Open Prefab";
                }
                tree.row(i, row);
            }
        }
        const auto &events = tree.events();
        if (events.select && events.select->row < rows.size()) {
            view.selected = rows[events.select->row].entity;
        }
        if (events.toggle && events.toggle->row < rows.size()) {
            cache.set_expanded(view.scene, rows[events.toggle->row].entity, events.toggle->expand);
        }
        if (events.activate && *events.activate < rows.size()) {
            view.selected = rows[*events.activate].entity;
            if (!view.selected.is_null()) {
                view.focus(view.selected);
            }
        }
        if (events.open && *events.open < rows.size()) {
            const auto *instance = view.world.get<const scene::prefab_instance>(rows[*events.open].entity);
            if (instance) {
                mOpen = instance->prefab.id();
            }
        }
    }

    void prefab_screen::draw_inspector(editor_context &context, prefab_view &view) {
        const auto &scene = view.scene;
        const auto entity = view.selected;
        const kit::id_scope target(entity.to_u64());
        kit::property_grid grid(inspector_panel::GRID_KEY, {.pinColumn = false});
        inspector_panel::draw_locked_header(
          grid, scene.is_enabled(entity), std::string(scene.name_of(entity).view()), PREFAB_READ_ONLY
        );
        if (kit::property_section section(grid, inspector_panel::ENTITY_SECTION_KEY, {.title = "Entity"});
          section.open()) {
            kit::property_row row(section, inspector_panel::LAYER_KEY, {.label = "Layer", .hint = PREFAB_READ_ONLY});
            const auto layer = inspector_panel::layer_name(context, scene.layer_of(entity));
            const kit::disabled_scope locked;
            (void) kit::dropdown("value", {
              .value = layer, .look = kit::dropdown_look::FIELD, .height = kit::control_height::TINY,
            }, row.line(0));
        }

        // Resolve only inside this copy. In particular a matching level guid is not a selectable target.
        const entity_name_fn lookup = [&scene](std::string_view text) -> std::optional<std::string> {
            const auto guid = core::uuid::parse(text);
            if (guid) {
                const auto found = scene.find_guid(*guid);
                if (!found.is_null()) {
                    return std::string(scene.name_of(found).view());
                }
            }
            return std::nullopt;
        };
        const auto assetName = inspector_panel::asset_labels(context);
        asset_part_source parts = {};
        parts.showLockedPicker = true;
        for (const auto id : access::components_of(view.world, entity)) {
            if (entity_level_component(scene, id)) {
                continue;
            }
            const auto &info = context.components().info(id);
            const auto type = access::component_name(context.components(), id);
            const auto title = display::component_title(type);
            kit::property_section_props props = {};
            props.title = title;
            props.icon = inspector_panel::icon_of(type);
            if (info.is_switchable()) {
                props.checked = view.world.is_component_enabled(entity, id);
                props.checkLabel = "Enabled";
                props.checkHint = PREFAB_READ_ONLY;
                props.checkDisabled = true;
            }
            kit::property_section section(grid, type, props);
            if (!section.open()) {
                continue;
            }
            std::vector<std::string> missing = {};
            auto value = access::read_component(scene, entity, id, &missing);
            if (!value.has_value()) {
                section.note(value.get_error().message(), kit::colour_token::ERR);
                continue;
            }
            property_values values = {};
            values.disableFields = true;
            property_walk walk = {};
            walk.values = &values;
            walk.basePath = type;
            walk.entityName = &lookup;
            walk.missingObjects = missing;
            walk.assetName = &assetName;
            walk.assetParts = &parts;
            walk.project = context.project() ? &context.project()->description() : nullptr;
            if (info.reflection != nullptr) {
                (void) mDrawers.draw_object(*info.reflection, value.value(), true, section, walk);
            } else if (value.value().root().size() != 0) {
                (void) mDrawers.draw_json(title, value.value(), true, section, walk);
            } else {
                section.note("No editable data.");
            }
        }
        kit::rect button = {};
        (void) inspector_panel::draw_add_button(grid, button, PREFAB_READ_ONLY);
    }

    void prefab_screen::draw_scene(editor_context &context, prefab_view &view, hierarchy_cache &cache) {
        mDrawn = true;
        mFirstPicture = false;
        const auto &tokens = kit::require_kit().tokens();
        auto &panel = mViewport;
        auto &eye = view.camera;
        eye.advance_axis_turn(kit::frame_seconds());
        kit::rect strip = {};
        panel.draw_options_strip(context, strip);
        const math::vec2 origin(strip.min.x, strip.max.y + tokens.px(kit::metric::LINE_WIDTH));
        const auto bottom = kit::layout_cursor() + kit::available_size();
        const auto size = glm::max(bottom - origin, math::vec2(1.0f));
        const auto area = kit::rect::at(origin, size);
        panel.mRectMin = origin;
        panel.mRectSize = size;
        panel.mPicture->set_rectangle(origin, size);
        const bool twoD = view.mode == editor_context::view_mode::TWO_D;
        if (view.writable) {
            context.set_viewport_aspect(size.x / size.y);
            const auto height = panel.mPicture->pixel_size().y;
            context.set_viewport_height(height, tokens.scale * (static_cast<f32>(height) / size.y));
        }
        if (!view.writable && !view.selected.is_null() &&
          view.scene.find_guid(view.selection.primary()) != view.selected) {
            const auto guid = view.scene.guid_of(view.selected).value_or(core::uuid{});
            view.selection.set(std::array{guid});
            view.selection.rebuild(view.scene);
        }
        panel.mItems->collect(context, true, panel.mBox != nullptr, true, true, &view);
        if (!view.writable) {
            panel.mItems->project(
              picture_clip_from_world(eye, size.x / size.y), view.flags.icons, twoD, view_range_of(eye),
              icon_scale_for(context, size.y, tokens.scale, &view)
            );
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // An environment or Skylight covers the neutral background wherever it renders.
        auto camera = make_editor_camera_view(view.camera, {}, false);
        apply_debug_view(camera, view.shading);
        camera.flags |= renderer::view_flags::KEEP_COVERAGE_ALPHA;
        if (view.writable) {
            panel.prepare_outline(context, camera);
        } else {
            const auto &ink = support::theme_roles(context).accent;
            const core::rgba8 colour{ink.r, ink.g, ink.b, 255};
            const f32 width = 2.0f * kit::require_kit().tokens().scale * kit::framebuffer_scale().x;
            const renderer::outline_member selected{view.selected.index, 1, view.selected.generation};
            if (!mOutline || mOutline->members.front() != selected || mOutline->width != width ||
              mOutline->colour != colour) {
                auto outline = std::make_shared<renderer::selection_outline>();
                outline->colour = colour;
                outline->width = width;
                outline->members.push_back(selected);
                mOutline = std::move(outline);
            }
            if (!view.selected.is_null()) {
                camera.outline = mOutline;
            }
        }
        if (!panel.mHoldPicture && panel.mPicture->render(context.renderer(), camera)) {
            context.submit_prefab_view();
        }
#endif
        (void) kit::painter::window().fill(area, kit::fill_token::VIEWPORT);
        panel.draw_grid(context, area);
        (void) kit::picture(viewport_panel::PICTURE_KEY, {
          .texture = panel.mPicture->shown_texture(), .backdrop = kit::picture_backdrop::NONE,
        }, area);
        if (view.writable) {
            const auto before = view.selection.primary();
            panel.draw_scene_tools(context, area);
            auto &tree = mPages.back()->tree;
            if (std::exchange(panel.mRequestRename, false)) {
                tree.begin_rename(context, view.scene.find_guid(panel.mMenuTarget));
            }
            if (panel.mSceneKeys && !kit::text_input_active() && !view.selection.empty()) {
                if (kit::key_chord_pressed(platform::key::DEL)) {
                    entity_menu::destroy_selection(context);
                } else if (kit::key_chord_pressed(platform::key::F2)) {
                    tree.begin_rename(context, view.scene.find_guid(view.selection.primary()));
                }
            }
            if (std::exchange(panel.mRequestReveal, false) || view.selection.primary() != before) {
                tree.reveal_created(context);
            }
            return;
        }
        panel.draw_scene_marks(context, area);
        panel.draw_selected_icons(context, area);
        const auto surface = kit::picture(viewport_panel::SURFACE_KEY, {
          .backdrop = kit::picture_backdrop::NONE, .input = kit::picture_input::SURFACE,
        }, area);
        const bool popup = kit::any_popup_open();
        using kit::mouse_button;
        if (!popup && surface.hovered && kit::mouse_clicked(mouse_button::LEFT)) {
            kit::focus_window();
            if (!twoD && has_flag(kit::modifiers_held(), platform::key_modifier_flags::ALT)) {
                panel.begin_orbit(context, false);
            } else {
                const auto uv = (kit::mouse_position().value_or(origin) - origin) / size;
                auto hit = panel.mItems->hit(uv, size);
                if (!hit) {
                    const auto ray = eye.screen_ray(uv, size.x / size.y);
                    const auto mesh = pick(ray, gather_pick_candidates(view.scene), pick_mode::MESH, {
                      .scene = &view.scene
                    });
                    if (mesh.hit) {
                        hit = mesh.guid;
                    }
                }
                if (hit) {
                    view.selected = view.scene.find_guid(*hit);
                    view.selection.set(std::array{*hit});
                    view.selection.rebuild(view.scene);
                    cache.reveal(view.scene, view.selected);
                }
            }
        }
        panel.handle_camera_input(context, surface.hovered, surface.held);
        if (!popup && !context.scene_flying() && !kit::text_input_active() && kit::window_focused() &&
            kit::key_pressed(platform::key::F, true)) {
            if (!view.selected.is_null()) {
                view.focus(view.selected);
            }
        }
        panel.draw_overlays(context, area, surface.hovered);
    }

}
