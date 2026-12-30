#include "editor/ui/skylight_rows.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/property_help.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/number_math.h"
#include "editor/ui/panels/inspector_selection.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/volume_rows.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/property_drawer.h"

#include "conjure/core/json/document.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/uuid.h"

#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "engine/subsystems/renderer_components.h"
#endif

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::editor::ui {
    namespace {
        struct sky_row {
            std::string_view field = {};
            std::string_view label = {};
            std::string_view heading = {};
        };

        constexpr sky_row SKY_ROWS[] = {
            {"sunSize", "Size", "Sun"},
            {"glow", "Glow"},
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
            {"dayClock", "Day clock", "Day"},
            {"dayLength", "Day length"},
        };

        // The sun is local +Y. Along its orbit its height is up.y * cos(t) + along.y * sin(t).
        // At a vertical axis the height is constant, so use world +Z as the noon direction.
        [[nodiscard]] std::optional<f32> sky_hour(math::quat rotation) {
            const f32 length = glm::length(rotation);
            if (!std::isfinite(length) || length <= 1.0e-6f) {
                return std::nullopt;
            }
            rotation /= length;
            const auto up = rotation * math::vec3(0.0f, 1.0f, 0.0f);
            const auto along = rotation * math::vec3(0.0f, 0.0f, 1.0f);
            const f32 phase = up.y * up.y + along.y * along.y < 1.0e-12f ?
              std::atan2(-along.z, up.z) : std::atan2(-along.y, up.y);
            return std::fmod(12.0f + phase * (12.0f / math::PI), 24.0f);
        }

        struct sky_target {
            ecs::entity entity = {};
            f32 desired = 0.0f;
        };

        // This hour is derived from a world pose, so there is no stored field for property_edit
        // to patch. Resolve every expression before turning even the first selected parent.
        class sky_hours final : public kit::typed_text_reader {
            private:
                const scene::scene &mScene;
                const inspector_values &mSelection;
                const kit::number_field_props &mProps;
                std::vector<sky_target> &mTargets;

            public:
                sky_hours(
                  const scene::scene &scene,
                  const inspector_values &selection,
                  const kit::number_field_props &props,
                  std::vector<sky_target> &targets
                ) : mScene(scene), mSelection(selection), mProps(props), mTargets(targets) {}

                [[nodiscard]] bool read(const kit::typed_text &typed) override {
                    for (const auto &guid : mSelection.objects) {
                        const auto entity = mScene.find_guid(guid);
                        const auto pose = mScene.world_transform_of(entity);
                        const auto own = pose ? sky_hour(pose->rotation) : std::nullopt;
                        const auto next = own ? kit::detail::typed_number(typed.text, *own, mProps) : std::nullopt;
                        if (!next || !std::isfinite(*next)) {
                            return false;
                        }
                        mTargets.push_back({entity, *next});
                    }
                    return true;
                }
        };
    }

    void skylight_rows::draw_time(
      editor_context &context,
      kit::property_section &section,
      std::string_view scope,
      inspector_values *selection,
      bool &refused
    ) {
        const auto &scene = context.scene();
        const auto selected = selection ? std::span<const core::uuid>(selection->objects) : context.selection().guids();
        std::optional<f32> primary = std::nullopt;
        bool mixed = false;
        for (const auto &guid : selected) {
            const auto world = scene.world_transform_of(scene.find_guid(guid));
            if (!world) {
                refused = false;
                section.note("Time of day needs a Transform.", kit::colour_token::WARNING);
                return;
            }
            const auto hour = sky_hour(world->rotation);
            if (!hour) {
                refused = false;
                section.note("Repair the rotation to set the time of day.");
                return;
            }
            mixed = mixed || (primary && std::abs(*primary - *hour) > 0.0001f);
            if (!primary || guid == context.selection().primary()) {
                primary = hour;
            }
        }
        if (!primary) {
            return;
        }
        const kit::property_row row(section, "/timeOfDay", {
          .label = "Time of day",
          .hint = "Turns the object. Noon is the highest point, or towards +Z if the axis is vertical.",
        });
        const kit::id_scope target(scope);
        const kit::number_field_props props = {
          .minimum = 0.0, .maximum = 24.0,
          .marks = mixed ? kit::field_mark_flags::MIXED : kit::field_mark_flags::NONE,
          .unit = "h", .rounded = true,
        };
        f32 shown = *primary;
        std::vector<sky_target> targets = {};
        if (selection != nullptr) {
            // Like a stored number, show a multi-drag as a draft and write once on release.
            auto &draft = selection->draft;
            auto &kitContext = kit::require_kit();
            constexpr std::string_view PATH = "/timeOfDay";
            if (draft.path == PATH) {
                if (draft.frame + 1 == kitContext.frame()) {
                    shown = draft.value.root().as_f32();
                } else {
                    draft = {};
                }
            }
            sky_hours reader(scene, *selection, props, targets);
            kitContext.edits().read_typed(&reader);
            const auto edit = kit::number_field("value", shown, props, row.line(0));
            kitContext.edits().read_typed(nullptr);
            if (edit.refused || edit.cancelled || !std::isfinite(shown)) {
                refused = edit.refused || !std::isfinite(shown);
                if (draft.path == PATH) {
                    draft = {};
                }
                return;
            }
            if (!edit.committed) {
                if (edit.changed || draft.path == PATH) {
                    draft = {std::string(PATH), {}, kitContext.frame(), {}};
                    (void) draft.value.set_pointer("", shown);
                }
                return;
            }
            draft = {};
            refused = false;
            if (!mixed && shown == *primary) {
                return;
            }
        } else {
            const auto edit = kit::number_field("value", shown, props, row.line(0));
            if (edit.refused || !std::isfinite(shown)) {
                refused = true;
                return;
            }
            if (edit.committed || edit.cancelled) {
                refused = false;
            }
            if (shown == *primary) {
                return;
            }
        }
        if (targets.empty()) {
            for (const auto &guid : selected) {
                targets.push_back({scene.find_guid(guid), shown});
            }
        }

        // Keep the warning on this selection until the edit succeeds or the user cancels.
        refused = true;
        if (targets.size() != selected.size()) {
            return;
        }

        // Resolve parents first. If a selected ancestor turns, use its proposed pose when
        // finding the child's noon. Send only local rotations, together in one Undo entry.
        const auto &tree = scene.tree();
        std::stable_sort(targets.begin(), targets.end(), [&](const sky_target &a, const sky_target &b) {
            return tree.depth_of(a.entity) < tree.depth_of(b.entity);
        });
        std::map<u64, math::quat> turns = {};
        auto sets = core::json::document::array();
        for (const auto &[entity, desired] : targets) {
            const auto *pose = scene.world().get<const scene::local_transform>(entity);
            const auto guid = scene.guid_of(entity);
            if (pose == nullptr || !guid) {
                return;
            }
            const auto local = pose->rotation;
            auto world = local;
            auto parent = tree.parent_of(entity);
            for (u32 depth = 0; depth < scene::MAX_HIERARCHY_DEPTH && !parent.is_null(); ++depth) {
                const auto turn = turns.find(parent.to_u64());
                if (turn != turns.end()) {
                    world = turn->second * world;
                } else {
                    // A grouping object without a Transform contributes identity, just as on read.
                    const auto *ancestor = scene.world().get<const scene::local_transform>(parent);
                    if (ancestor != nullptr) {
                        world = ancestor->rotation * world;
                    }
                }
                parent = tree.parent_of(parent);
            }
            if (!parent.is_null()) {
                return;
            }
            const auto hour = sky_hour(world);
            if (!hour) {
                return;
            }
            const auto turn = glm::angleAxis((desired - *hour) * (math::PI / 12.0f), math::vec3(1.0f, 0.0f, 0.0f));
            const auto rotation = glm::normalize(local * turn);
            turns.emplace(entity.to_u64(), rotation);
            sets.push_back(core::json::object({
              {"entity", guid->to_string()}, {"path", "transform.rotation"},
              {"value", editor::support::quat_json(rotation)},
            }));
        }
        const auto result = support::run_command(context, "component.set_many", core::json::object({{"sets", sets}}),
          support::coalesce_key(scope, "transform.rotation"));
        refused = !result.has_value();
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
            } else if (row.field == "dayLength") {
                context.numberUnit = "min";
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
