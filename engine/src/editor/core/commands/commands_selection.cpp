#include "editor/core/box_precision.h"
#include "editor/core/box_select.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/scene_view_items.h"

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/entity_ref.h"
#include "conjure/editor/selection_set.h"

#include "conjure/engine/engine_context.h"

#include <cmath>
#include <format>
#include <limits>
#include <utility>

// selection.* (docs/design/04_editor.md 4.4): the selection is guid based; the context emits selection.changed
// from the set's on_changed event, so the commands only mutate it.

namespace conjure::editor::support {

    namespace {
        core::json::document describe_selection(editor_context &context) {
            scene::scene &scene = context.scene();
            core::json::document entities = core::json::document::array();
            for (const core::uuid &guid : context.selection().guids()) {
                const ecs::entity entity = scene.find_guid(guid);
                if (!entity.is_null()) {
                    entities.push_back(entity_summary(scene, entity));
                }
            }
            // The {guids, primary} the selection.changed event carries (primary null when nothing is selected),
            // plus the summaries and the count.
            core::json::document result = context.selection_payload();
            result.set("entities", entities);
            result.set("count", context.selection().size());
            return result;
        }

        core::result<command_outcome> selection_get(command_invocation &invocation) {
            command_outcome outcome = {};
            outcome.result = describe_selection(invocation.context);
            return outcome;
        }

        core::result<command_outcome> selection_set_command(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            const core::json::value list = invocation.args["entities"];
            if (!list.is_array()) {
                return invalid_args("args.entities: expected an array of guids or paths");
            }
            CONJURE_TRY_ASSIGN(
              const std::vector<ecs::entity> entities,
              entity_ref::resolve_many(list, scene, &invocation.errorDetails)
            );
            std::vector<core::uuid> guids = {};
            guids.reserve(entities.size());
            for (const ecs::entity entity : entities) {
                CONJURE_TRY_ASSIGN(const core::uuid guid, entity_ref::guid_of(scene, entity));
                guids.push_back(guid);
            }
            const std::string_view mode = string_or(invocation.args, "mode", "replace");
            if (mode == "replace") {
                context.selection().set(guids);
            } else if (mode == "add") {
                context.selection().add(guids);
            } else if (mode == "remove") {
                context.selection().remove(guids);
            } else {
                return invalid_args("args.mode: expected \"replace\", \"add\" or \"remove\"");
            }
            context.selection().rebuild(scene);
            command_outcome outcome = {};
            outcome.result = describe_selection(context);
            return outcome;
        }

        /// <summary>
        /// A corner of the box: [x, y] in the view, each from 0 to 1.
        /// </summary>
        core::result<math::vec2> read_corner(const core::json::value &args, std::string_view name) {
            const core::json::value corner = args[name];
            // What is no number, or none an f32 holds, is not in the view either.
            constexpr f32 NOWHERE = std::numeric_limits<f32>::quiet_NaN();
            const bool pair = corner.is_array() && corner.size() == 2;
            const math::vec2 point = pair ? math::vec2(corner[0].as_f32(NOWHERE), corner[1].as_f32(NOWHERE))
                                          : math::vec2(NOWHERE);
            if (!(point.x >= 0.0f && point.x <= 1.0f && point.y >= 0.0f && point.y <= 1.0f)) {
                return invalid_args(std::format("args.{}: expected [x, y] in the view, each from 0 to 1", name));
            }
            return point;
        }

        core::result<command_outcome> selection_box(command_invocation &invocation) {
            editor_context &context = invocation.context;
            const core::json::value &args = invocation.args;
            box_area area = {};
            CONJURE_TRY_ASSIGN(area.from, read_corner(args, "from"));
            CONJURE_TRY_ASSIGN(area.to, read_corner(args, "to"));
            // The schema holds both to their names.
            const std::optional<box_mode> mode = parse_box_mode(string_or(args, "mode", "replace"));
            const std::string_view fallback = to_string(context.user_settings().boxSelection);
            const std::optional<box_selection> style = parse_box_selection(string_or(args, "style", fallback));
            if (!mode.has_value() || !style.has_value()) {
                return invalid_args("args.mode or args.style: not one of the names in the command's schema");
            }
            CONJURE_TRY_ASSIGN(const f32 aspect, f32_or(args, "aspect", context.viewport_aspect()));
            if (aspect <= 0.0f) {
                return invalid_args("args.aspect: expected a positive ratio");
            }
            const bool requested = args["precise"].as_bool(context.user_settings().preciseIntersect);
            const bool precise = precise_intersect(*style, requested);
            u32 height = 0;
            CONJURE_TRY_ASSIGN(height, u32_or(args, "viewportHeight", context.viewport_height()));
            usize candidates = 0;
            std::vector<core::uuid> taken = {};
            if (precise) {
                const f32 width = std::round(aspect * static_cast<f32>(height));
                if (!(width >= 1.0f && width <= 16384.0f)) {
                    return invalid_args("args.aspect and viewportHeight must give a width of 1 to 16384 pixels");
                }
            }
            scene_view_items items = {};
            items.collect(context, false, precise, true, false, context.editing_prefab());
            const box_view view = box_view_of(context.camera(), aspect, height);
            items.project(view.clipFromWorld, context.debug_draw().icons,
              context.current_view_mode() == editor_context::view_mode::TWO_D, view.range,
              icon_scale_for(context, static_cast<f32>(height), context.viewport_scale(), context.editing_prefab()));
            if (precise) {
                candidates = items.candidates(items.targets().size());
                box_frame_cache frames = {};
                const box_precision query = {view, area, height, context.assets(), &frames,
                  context.engine_context().jobs,
                  context.editing_prefab() ? nullptr : context.engine_context().spritePlaybacks};
                taken = query.select(context.scene(), items.targets(), items.marks());
            } else {
                const auto ordinary = gather_box_candidates(context.scene());
                candidates = items.candidates(ordinary.size());
                taken = box_select(ordinary, view, area, *style, items.marks());
            }
            context.selection().set(selection_after_box(context.selection(), taken, *mode));
            context.selection().rebuild(context.scene());
            core::json::document picked = core::json::document::array();
            for (const core::uuid &guid : taken) {
                picked.push_back(guid.to_string());
            }
            command_outcome outcome = {};
            outcome.result = describe_selection(context);
            outcome.result.set("picked", picked);
            outcome.result.set("style", to_string(*style));
            outcome.result.set("precise", precise);
            if (precise) {
                outcome.result.set("viewportHeight", height);
            }
            outcome.result.set("candidates", candidates);
            return outcome;
        }

        core::result<command_outcome> selection_clear(command_invocation &invocation) {
            invocation.context.selection().clear();
            command_outcome outcome = {};
            outcome.result = describe_selection(invocation.context);
            return outcome;
        }
    }

    void register_selection_commands(command_registry &registry) {
        const std::string entityRef = std::string(ENTITY_REF_SCHEMA);
        const std::string resultSchema =
          R"({"type":"object","properties":{"guids":{"type":"array"},"entities":{"type":"array"},)"
          R"("count":{"type":"integer"},"primary":{"type":["string","null"]}}})";
        add_command(
          registry,
          make_command(
            "selection.get",
            "Get Selection",
            "The selected entities.",
            std::string(EMPTY_SCHEMA),
            resultSchema,
            command_flags::REQUIRES_SCENE | command_flags::READ_ONLY,
            &selection_get
          )
        );
        add_command(
          registry,
          make_command(
            "selection.set",
            "Change Selection",
            "Replaces, extends or reduces the selection.",
            std::format(
              R"({{"type":"object","properties":{{"entities":{{"type":"array","items":{}}},)"
              R"("mode":{{"type":"string","enum":["replace","add","remove"]}}}},"required":["entities"]}})",
              entityRef
            ),
            resultSchema,
            command_flags::REQUIRES_SCENE,
            &selection_set_command
          )
        );
        add_command(
          registry,
          make_command(
            "selection.box",
            "Select in Box",
            "Selects with a box in the Scene view, as a drag with the Select tool does: from and to are opposite "
            "corners in normalised viewport coordinates (0, 0 top left, 1, 1 bottom right; from is where the drag "
            "begins), seen by the editor camera at the panel's aspect unless aspect is given. style: intersect takes "
            "what the box touches but not what fills all of it, origin what has its origin in it, encompass what lies "
            "in it whole; the user's preference by default. mode replace, add (Shift) or toggle (Ctrl). Takes what a "
            "click can pick, things hidden behind others too, and in an orthographic view cameras and lights at any "
            "depth. All styles take shown icon centres. For intersect, precise overrides preciseIntersect. "
            "It tests triangles and visible pixels. viewportHeight is in pixels, defaulting to the last "
            "Scene height or 720 headless. Supply the screenshot height for corners read from a screenshot. "
            "A precise result reports the viewportHeight used. Width follows aspect. picked lists what the box took.",
            R"({"type":"object","properties":{"from":{"type":"array","items":{"type":"number"},"minItems":2,)"
            R"("maxItems":2},"to":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},)"
            R"("style":{"type":"string","enum":["intersect","origin","encompass"]},)"
            R"("precise":{"type":"boolean"},"viewportHeight":{"type":"integer","minimum":1,"maximum":16384},)"
            R"("mode":{"type":"string","enum":["replace","add","toggle"]},"aspect":{"type":"number"}},)"
            R"("required":["from","to"]})",
            R"({"type":"object","properties":{"guids":{"type":"array"},"entities":{"type":"array"},)"
            R"("count":{"type":"integer"},"primary":{"type":["string","null"]},"picked":{"type":"array"},)"
            R"("style":{"type":"string"},"precise":{"type":"boolean"},"viewportHeight":{"type":"integer"},)"
            R"("candidates":{"type":"integer"}}})",
            command_flags::REQUIRES_SCENE,
            &selection_box
          )
        );
        add_command(
          registry,
          make_command(
            "selection.clear",
            "Clear Selection",
            "Empties the selection.",
            std::string(EMPTY_SCHEMA),
            resultSchema,
            command_flags::REQUIRES_SCENE,
            &selection_clear
          )
        );
    }
}
