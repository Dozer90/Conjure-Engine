#include "editor/ui/skylight_rows.h"

#include "editor/core/property_help.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/ui/property_drawer.h"

#include "conjure/core/json/document.h"
#include "conjure/core/reflect/type_info.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/ecs/world.h"
    #include "conjure/scene/components.h"
    #include "conjure/scene/scene.h"
    #include "engine/subsystems/renderer_components.h"
#endif

#include <format>
#include <span>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {
    namespace {
        struct sky_row {
            std::string_view field = {};
            std::string_view label = {};
        };

        constexpr sky_row SUN_ROWS[] = {
            {"sunSize", "Sun size"}, {"colour", "Colour"}, {"strength", "Strength"}
        };
        constexpr sky_row SHADOW_ROWS[] = {{"shadows", "Cast shadows"}};
        constexpr sky_row ATMOSPHERE_ROWS[] = {
            {"air", "Air"},
            {"haze", "Haze"},
            {"ozone", "Ozone"},
            {"groundColour", "Ground colour"},
            {"horizonOffset", "Horizon offset"},
            {"planetRadius", "Planet radius"},
            {"nightColour", "Night colour"},
            {"nightStrength", "Night strength"},
        };
    }

    void skylight_rows::draw_source(editor_context &context, kit::property_section &section) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // Match extraction. Saved IDs precede objects without IDs, then the entity index breaks ties.
        auto &scene = context.scene();
        ecs::entity source = ecs::NULL_ENTITY;
        core::uuid best = {};
        scene.world().view<const renderer::skylight_component, const scene::render_world_transform,
          ecs::maybe<const scene::guid>>()
          .without<scene::disabled>()
          .without<scene::inactive>()
          .for_each([&](ecs::entity entity, const renderer::skylight_component &,
                        const scene::render_world_transform &, const scene::guid *guid) {
              const auto id = guid ? guid->value : core::uuid{};
              const bool earlier = id.is_null() != best.is_null() ? !id.is_null() :
                (id != best ? id < best : entity.index < source.index);
              if (source.is_null() || earlier) {
                  source = entity;
                  best = id;
              }
          });
        if (!source.is_null()) {
            const auto name = scene.name_of(source).view();
            const auto note = std::format("{} overrides the sky picture.", name.empty() ? "Unnamed Skylight" : name);
            section.note(note, kit::colour_token::BODY_TEXT);
            (void) kit::tooltip(note + " Turn off all Skylights to see the picture.");
        }
#else
        (void) context;
        (void) section;
#endif
    }

    bool property_drawer_registry::draw_skylight_rows(
      const core::reflect::type_info &type,
      core::json::document &object,
      bool readOnly,
      field_walk &walk
    ) const {
        // A heading is presentation only. Keep the actual member pointers for multi-edit, Reset and Persist.
        bool changed = false;
        const auto drawRows = [&](std::span<const sky_row> rows) {
            for (const auto &row : rows) {
                const auto *field = type.find_field(row.field);
                if (field == nullptr || field->attributes.hidden) {
                    continue;
                }
                property_draw_context context = {};
                context.field = field;
                context.label = row.label;
                if (row.field == "planetRadius") {
                    context.numberUnit = "km";
                }
                context.help = help::field_text(type, *field);
                context.readOnly = readOnly || field->attributes.readOnly;
                const auto mark = walk.enter_member(field->name);
                const auto current = object.root()[field->name];
                auto value = core::json::document::from_value(current);
                if (!current.is_valid() && field->kind == core::reflect::field_kind::F32) {
                    (void) value.set_pointer("", 0.0f);
                }
                if (draw_leaf(field->kind, std::move(context), value, walk, field)) {
                    object.set(field->name, value);
                    changed = true;
                }
                walk.leave(mark);
            }
        };
        const auto group = [&](std::string_view label, std::span<const sky_row> rows) {
            kit::property_group_props props = {};
            props.category = true;
            props.label = label;
            for (const auto &row : rows) {
                const auto mark = walk.enter_member(row.field);
                props.revealChild = props.revealChild || walk.section->revealing(walk.pointer);
                const auto status = walk.marks_of(type.find_field(row.field), false);
                if (status.marks.changedByPlay) {
                    props.marks.changedByPlay = true;
                    props.changeLabel = status.changeLabel;
                }
                walk.leave(mark);
            }
            kit::property_group heading(*walk.section, label, props);
            if (heading.open()) {
                drawRows(rows);
            }
        };
        drawRows(SUN_ROWS);
        group("Shadows", SHADOW_ROWS);
        group("Atmosphere", ATMOSPHERE_ROWS);
        return changed;
    }
}
