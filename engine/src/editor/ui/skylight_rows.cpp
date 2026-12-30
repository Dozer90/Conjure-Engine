#include "editor/ui/skylight_rows.h"

#include "editor/core/property_help.h"
#include "editor/ui/volume_rows.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/kit_context.h"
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

#include <algorithm>
#include <cmath>
#include <format>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {
    namespace {
        struct sky_row {
            std::string_view field = {};
            std::string_view label = {};
            std::string_view heading = {};
        };

        constexpr sky_row SKY_ROWS[] = {
            {"sunSize", "Size", "Sun"},
            {"colour", "Colour"},
            {"strength", "Strength"},
            {"shadows", "Shadows"},
            {"air", "Air", "Atmosphere"},
            {"haze", "Haze"},
            {"ozone", "Ozone"},
            {"groundColour", "Ground colour"},
            {"horizonOffset", "Horizon offset"},
            {"planetRadius", "Planet radius"},
            {"nightColour", "Colour", "Night"},
            {"nightStrength", "Strength"},
        };
    }

    f32 skylight_rows::label_width() {
        const auto &current = kit::require_kit();
        f32 widest = 0.0f;
        for (const auto &row : SKY_ROWS) {
            widest = std::max(widest, current.metrics().measure(kit::type_role::BODY, row.label).x);
        }
        // Leave half a pixel for the divider's rounding at the current scale.
        return std::ceil((widest + 0.5f) / current.tokens().scale);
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
        for (const auto &row : SKY_ROWS) {
            const auto *field = type.find_field(row.field);
            if (field == nullptr || field->attributes.hidden) {
                continue;
            }
            if (!row.heading.empty()) {
                volume_rows::heading(*walk.section, row.heading);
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
        return changed;
    }
}
