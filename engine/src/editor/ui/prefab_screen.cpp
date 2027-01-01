#include "editor/ui/prefab_screen.h"

#include "editor/core/component_access.h"
#include "editor/core/prefab_view.h"
#include "editor/core/scene_view.h"
#include "editor/core/scene_view_items.h"
#include "editor/ui/display_text.h"
#include "editor/ui/panels/inspector_selection.h"
#include "editor/ui/scene_picture.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/picker.h"
#include "conjure/editor/play_controller.h"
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

    bool prefab_menu_notice(const editor_context &context) {
        if (!context.viewed_prefab()) {
            return false;
        }
        (void) kit::menu_item("prefab_reason", {.label = PREFAB_READ_ONLY, .enabled = false});
        kit::menu_separator();
        return true;
    }

    void request_prefab_view(editor_context &context, const core::uuid &id) {
        auto &imports = context.imports();
        const auto *current = context.viewed_prefab();
        const u64 token = current ? current->token : 0;
        const auto open = [&context, id, token, meant = context.moment()] {
            const auto *view = context.viewed_prefab();
            if (context.moment() != meant || (view ? view->token : 0) != token) {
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

    bool prefab_screen::begin(editor_context &context) {
        auto &view = *context.viewed_prefab();
        const bool changed = mPages.empty() || !mPages.back() || mPages.back()->token != view.token;
        if (changed) {
            release(context);
        }
        mPages.resize(context.prefab_depth());
        auto &current = mPages.back();
        if (!current || current->token != view.token) {
            current = std::make_unique<page>();
            current->token = view.token;
            current->hierarchy.set_expanded(view.scene, view.root, true);
        }
        mDrawn = false;
        mOpen = {};
        mBack = !mHadPopup && !kit::any_popup_open() && !kit::text_input_active() && !context.scene_flying() &&
          kit::key_pressed(platform::key::ESCAPE);
        return changed;
    }

    void prefab_screen::draw(editor_context &context, std::string_view name, kit::panel_shell &shell) {
        auto *view = context.viewed_prefab();
        auto &current = *mPages.back();
        if (!view || view->token != current.token) {
            return;     // Assets already opened the next document. Begin its panels together next frame.
        }
        if (name == "viewport") {
            const kit::id_scope scope(view->token);
            draw_path(*view);
            draw_scene(context, *view, current.hierarchy);
        } else if (name == "hierarchy") {
            draw_tree(*view, current, shell);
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
                (void) kit::empty_state("prefab_locked", {.text = PREFAB_READ_ONLY});
            }
        }
    }

    void prefab_screen::release(editor_context &context) {
        mViewport.end_navigation(context);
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
        if (mBack) {
            context.leave_prefab();
        } else if (!mOpen.is_null()) {
            request_prefab_view(context, mOpen);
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
          .text = view.fromModel ? "Read-only. Exporting the model again replaces this prefab." : "Read-only.",
          .colour = kit::colour_token::MUTED,
          .align = kit::text_align::RIGHT,
        };
        const f32 note = std::min(kit::measure(readOnly, metrics, tokens).x, path.width() * 0.5f);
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
        const f32 width = metrics.measure(kit::type_role::HEADING, view.name).x;
        const f32 last = path.max.x - width - icon - gap;
        const f32 y = kit::centre_in(path.min.y, path.height(), icon);
        std::string_view names = view.path;
        while (names.size() > view.name.size()) {
            const auto part = names.substr(0, names.find(" / "));
            const f32 end = path.min.x + metrics.measure(kit::type_role::CONTROL, part).x;
            if (end + 2.0f * gap + icon > last) {
                break;
            }
            paint.text_in(kit::type_role::CONTROL, path, kit::colour_token::MUTED, part);
            paint.icon("chevron.down", {end + gap, y}, icon, kit::colour_token::MUTED, kit::icon_turn::QUARTER);
            path.min.x = end + 2.0f * gap + icon;
            names.remove_prefix(part.size() + 3);
        }
        paint.icon("entity.prefab", {path.min.x, y}, icon, kit::colour_token::PREFAB);
        path.min.x += icon + gap;
        if (!path.empty()) {
            paint.text_in(kit::type_role::HEADING, path, kit::colour_token::STRONG, view.name);
        }
        (void) kit::tooltip(view.path);
    }

    void prefab_screen::draw_tree(prefab_view &view, page &current, kit::panel_shell &shell) {
        {
            const kit::disabled_scope locked;
            (void) shell.header_action("add", "action.add", PREFAB_READ_ONLY);
        }
        auto &cache = current.hierarchy;
        {
            const kit::id_scope scope(view.token);
            kit::toolbar_strip strip("prefab_filter", kit::strip_size::SUB);
            const auto &tokens = kit::require_kit().tokens();
            const auto area = strip.bounds().inset(tokens.px(kit::metric::PAD_SEARCH),
              (strip.bounds().height() - tokens.px(kit::metric::CONTROL_HEIGHT)) * 0.5f);
            const kit::search_field_props props = {.placeholder = "Search entities", .live = true};
            if (kit::search_field("find_part", current.search, props, area).changed) {
                cache.set_filter(current.search);
            }
        }
        cache.refresh_if_dirty(view.scene, view.selection);
        const auto count = view.world.entity_count();
        shell.footer(std::format("{} {}", count, count == 1 ? "entity" : "entities"), "1 selected");
        if (!shell.begin_content()) {
            return;
        }
        const kit::id_scope scope(view.token);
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
                row.icon = nested ? "entity.prefab" : "entity.group";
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
            view.focus(view.selected);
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
        {
            const kit::disabled_scope locked;
            kit::toolbar_strip header("part", kit::strip_size::MAIN);
            (void) kit::checkbox(inspector_panel::ENABLED_KEY, {
              .checked = scene.is_enabled(entity), .name = "Enabled"
            });
            (void) kit::tooltip(PREFAB_READ_ONLY);
            const auto &tokens = kit::require_kit().tokens();
            const auto side = tokens.px(kit::metric::CONTROL_HEIGHT);
            const f32 width = std::max(1.0f, header.bounds().width() - 2.0f * side -
              2.0f * tokens.px(kit::metric::PAD_CONTROL) - 2.0f * tokens.px(kit::metric::GAP_HEADER));
            std::string name(scene.name_of(entity).view());
            (void) kit::text_field(inspector_panel::NAME_KEY, name, {
              .role = kit::type_role::TITLE, .height = kit::field_height::REGULAR,
              .marks = kit::field_mark_flags::READ_ONLY, .width = width,
            });
            (void) kit::tooltip(PREFAB_READ_ONLY);
            (void) kit::icon_button(inspector_panel::SETTINGS_KEY, {.icon = "action.more", .label = "Settings"});
            (void) kit::tooltip(PREFAB_READ_ONLY);
        }

        kit::property_grid grid(inspector_panel::GRID_KEY, {.pinColumn = false});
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
        const asset_name_fn assetName = [&context](std::string_view text) -> std::optional<std::string> {
            const auto *database = context.asset_database();
            const auto id = core::uuid::parse(text);
            if (database && id) {
                if (const auto record = database->find(*id)) {
                    return record->relativePath;
                }
            }
            return std::nullopt;
        };
        for (const auto id : access::components_of(view.world, entity)) {
            if (entity_level_component(scene, id)) {
                continue;
            }
            const auto &info = context.components().info(id);
            const auto type = access::component_name(context.components(), id);
            const auto title = display::component_title(type);
            kit::property_section_props props = {};
            props.title = title;
            if (id == scene.ids().localTransform) {
                props.icon = "component.transform";
            }
            if (info.is_switchable()) {
                props.tag = view.world.is_component_enabled(entity, id) ? "Enabled" : "Disabled";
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
            walk.project = context.project() ? &context.project()->description() : nullptr;
            if (info.reflection != nullptr) {
                (void) mDrawers.draw_object(*info.reflection, value.value(), true, section, walk);
            } else if (value.value().root().size() != 0) {
                (void) mDrawers.draw_json(title, value.value(), true, section, walk);
            } else {
                section.note("No editable data.");
            }
        }
        const kit::disabled_scope locked;
        (void) kit::button(inspector_panel::ADD_COMPONENT_KEY, {
          .label = "Add Component", .icon = "action.add", .look = kit::button_look::DASHED,
          .height = kit::control_height::LARGE, .iconSize = kit::metric::ICON_SMALL, .fill = true,
        });
        (void) kit::tooltip(PREFAB_READ_ONLY);
    }

    void prefab_screen::draw_scene(editor_context &context, prefab_view &view, hierarchy_cache &cache) {
        mDrawn = true;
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
        const auto guid = view.scene.guid_of(view.selected).value_or(core::uuid{});
        if (view.selection.primary() != guid) {
            view.selection.set(std::array{guid});
            view.selection.rebuild(view.scene);
        }
        panel.mItems->collect(context, true, false, true, true, &view);
        panel.mItems->project(
          picture_clip_from_world(eye, size.x / size.y), view.flags.icons, twoD, view_range_of(eye),
          icon_scale_for(context, size.y, tokens.scale, &view)
        );
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // An environment or Skylight covers the neutral background wherever it renders.
        auto camera = make_editor_camera_view(view.camera, {}, false);
        apply_debug_view(camera, view.shading);
        camera.flags |= renderer::view_flags::KEEP_COVERAGE_ALPHA;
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
        camera.outline = mOutline;
        if (panel.mPicture->render(context.renderer(), camera)) {
            context.submit_prefab_view();
        }
#endif
        (void) kit::painter::window().fill(area, kit::fill_token::VIEWPORT);
        panel.draw_grid(context, area);
        (void) kit::picture(viewport_panel::PICTURE_KEY, {
          .texture = panel.mPicture->shown_texture(), .backdrop = kit::picture_backdrop::NONE,
        }, area);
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
                    cache.reveal(view.scene, view.selected);
                }
            }
        }
        panel.handle_camera_input(context, surface.hovered, surface.held);
        if (!popup && !context.scene_flying() && !kit::text_input_active() && kit::window_focused() &&
            kit::key_pressed(platform::key::F, true)) {
            view.focus(view.selected);
        }
        panel.draw_overlays(context, area, surface.hovered);
    }

}
