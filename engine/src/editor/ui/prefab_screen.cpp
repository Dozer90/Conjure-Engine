#include "editor/ui/prefab_screen.h"

#include "editor/core/prefab_view.h"
#include "editor/core/scene_view.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/picker.h"
#include "conjure/editor/play_controller.h"

#include "conjure/platform/key.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"

#include <algorithm>
#include <cmath>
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

    prefab_screen::prefab_screen() : mPicture("Prefab") {}

    prefab_screen::~prefab_screen() = default;

    void prefab_screen::draw(editor_context &context) {
        auto &view = *context.viewed_prefab();
        mPages.resize(context.prefab_depth());
        auto &pageState = mPages.back();
        if (!pageState || pageState->token != view.token) {
            pageState = std::make_unique<page>();
            pageState->token = view.token;
            pageState->hierarchy.set_expanded(view.scene, view.root, true);
        }

        const kit::screen screen("Prefab###prefab_view", {.margin = 8.0f});
        if (!screen.visible()) {
            return;
        }
        const kit::id_scope scope(view.token);
        const auto &kit = kit::require_kit();
        const kit::button_props back = {.label = "Back"};
        const auto top = kit::layout_cursor();
        const auto width = kit::available_width();
        const auto size = kit::measure(back, kit.metrics(), kit.tokens());
        const bool leave = kit::button("prefab_back", back);
        if (leave || (!kit::any_popup_open() && kit::key_pressed(platform::key::ESCAPE))) {
            context.leave_prefab();
            return;
        }
        {
            const kit::layout_guard line;
            const auto x = size.x + kit.tokens().px(kit::metric::GAP_HEADER);
            if (width > x) {
                kit::label(
                  {.text = view.path, .role = kit::type_role::HEADING},
                  kit::rect::at(top + math::vec2(x, 0.0f), {width - x, size.y})
                );
                (void) kit::tooltip(view.path);
            }
        }
        kit::label({
          .text = view.fromModel ? "Read-only. Exporting the model again replaces this prefab." : "Read-only.",
          .colour = kit::colour_token::MUTED
        });
        core::uuid next = {};
        {
            kit::split_view split("prefab_columns", {.width = 260.0f});
            if (split.first_width() >= 1.0f) {
                next = draw_tree(view, pageState->hierarchy, split.first_width());
            }
            split.second();
            draw_scene(context, view, pageState->hierarchy);
        }
        if (!next.is_null()) {
            request_prefab_view(context, next);
        }
    }

    core::uuid prefab_screen::draw_tree(prefab_view &view, hierarchy_cache &cache, f32 width) {
        kit::label({.text = "Hierarchy", .role = kit::type_role::HEADING});
        cache.refresh_if_dirty(view.scene, mEmpty);
        const auto rows = cache.rows();
        kit::tree_view tree("prefab_hierarchy", {.rows = rows.size(), .size = {width, 0.0f}, .keyed = true});
        while (tree.step()) {
            cache.refresh_labels(view.scene, mEmpty, tree.first(), tree.last());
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
                return instance->prefab.id();
            }
        }
        return {};
    }

    void prefab_screen::draw_scene(editor_context &context, prefab_view &view, hierarchy_cache &cache) {
        kit::label({.text = "Scene", .role = kit::type_role::HEADING});
        const auto origin = kit::layout_cursor();
        const auto size = glm::max(kit::available_size(), math::vec2(1.0f));
        mPicture.set_rectangle(origin, size);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // An environment or Skylight covers the neutral background wherever it renders.
        auto camera = make_editor_camera_view(view.camera, {}, false);
        camera.background = {92, 92, 92, 255};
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
        if (mPicture.render(context.renderer(), camera)) {
            context.submit_prefab_view();
        }
#else
        (void) context;
#endif
        const auto surface = kit::picture(
          "prefab_picture", {.texture = mPicture.shown_texture(), .input = kit::picture_input::SURFACE},
          kit::rect::at(origin, size)
        );
        if (kit::any_popup_open()) {
            return;
        }
        if (kit::key_pressed(platform::key::F)) {
            view.focus(view.selected);
        }
        if (!surface.hovered && !surface.held) {
            return;
        }
        using kit::mouse_button;
        auto &eye = view.camera;
        const auto delta = kit::mouse_delta();
        const bool alt = has_flag(kit::modifiers_held(), platform::key_modifier_flags::ALT);
        if (alt && (kit::mouse_dragging(mouse_button::LEFT) || kit::mouse_dragging(mouse_button::RIGHT))) {
            constexpr f32 RADIANS_PER_PIXEL = 0.005f;
            eye.orbit(-delta.x * RADIANS_PER_PIXEL, delta.y * RADIANS_PER_PIXEL);
        } else if (kit::mouse_dragging(mouse_button::MIDDLE)) {
            eye.pan(math::vec2(-delta.x, delta.y) * eye.world_units_per_pixel(size.y));
        } else if (!alt && surface.hovered && kit::mouse_clicked(mouse_button::LEFT)) {
            const auto uv = (kit::mouse_position().value_or(origin) - origin) / size;
            const auto ray = eye.screen_ray(uv, size.x / size.y);
            const auto hit = pick(ray, gather_pick_candidates(view.scene), pick_mode::MESH, {.scene = &view.scene});
            if (hit.hit) {
                view.selected = view.scene.find_guid(hit.guid);
                cache.reveal(view.scene, view.selected);
            }
        }
        if (const f32 wheel = kit::mouse_wheel(); wheel != 0.0f) {
            eye.zoom(std::pow(0.9f, wheel));
        }
    }
}
