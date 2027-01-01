#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"
#include "editor/core/scene_view_items.h"
#include "editor/core/view_range.h"

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/entity_ref.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/picker.h"
#include "conjure/editor/screenshot_service.h"

#include "conjure/core/math/ray.h"
#include "conjure/ecs/world.h"

#include <format>
#include <optional>
#include <utility>
#include <vector>

// view.* (docs/design/04_editor.md 3.8, 3.10, 4.4, 7): the editor camera lives in core, so set_camera, focus
// and pick work headless; screenshots need a device (NOT_AVAILABLE on the null rhi) and are PNG or lossless JPEG
// XL files; debug_draw's flags are the editor context's, which the Scene panel draws (its grid, bounds and
// colliders: 04b 3.16.12, code sweep F519); set_debug_view sets the editor context's shading mode, which the Scene
// panel draws in (apply_debug_view) and view.debug_view reports, and a screenshot names its own (debugView).

namespace conjure::editor::support {

    namespace {
        core::result<command_outcome> view_screenshot(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(screenshot_request request, screenshot_service::parse_request(invocation.args));
            request.path = project_relative_path(context, std::move(request.path));
            if (!context.screenshots().available()) {
                if (context.offscreen()) {
                    // The session already runs off-screen, so the message names only what is missing (F653).
                    return not_available(
                      "view.screenshot: this session renders on the null device; start it again with "
                      "--software-adapter for a software device, or with a window"
                    );
                }
                return not_available(
                  "view.screenshot needs a real device: run with --offscreen --software-adapter or a window"
                );
            }
            if (request.camera != "editor" && request.camera != "game") {
                // An entity by guid, path or name: it must be live and carry a camera, and the service always
                // receives its guid.
                CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["camera"]));
                const core::result<ecs::component_id> cameraType =
                  access::resolve_component_type(context.components(), "camera", nullptr);
                if (cameraType.has_value() && !context.scene().world().has_raw(entity, cameraType.value())) {
                    return core::make_error(
                      protocol_error_code::COMPONENT_NOT_FOUND,
                      "args.camera: the entity has no camera component"
                    );
                }
                CONJURE_TRY_ASSIGN(request.camera, guid_string(context.scene(), entity));
            }
            context.screenshots().request(request, invocation.reply);
            return command_outcome{};
        }

        core::result<command_outcome> view_set_camera(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY(context.camera().apply_json(invocation.args));
            command_outcome outcome = {};
            outcome.result = context.camera().to_json();
            return outcome;
        }

        /// <summary>
        /// Sets "zoom": the 2D view's zoom in percent (100 at the orthographic height view.set_mode 2d sets, the cursor
        /// chip's figure), null in 3D, which has no such zoom.
        /// </summary>
        void set_zoom(core::json::document &result, editor_context &context) {
            if (context.current_view_mode() != editor_context::view_mode::TWO_D) {
                result.set_null("zoom");
                return;
            }
            result.set("zoom", static_cast<f64>(context.camera().orthographic_zoom()) * 100.0);
        }

        core::result<command_outcome> view_get_camera(command_invocation &invocation) {
            command_outcome outcome = {};
            outcome.result = invocation.context.camera().to_json();
            outcome.result.set("autoFar", invocation.context.camera().automatic_far());
            outcome.result.set(
              "mode",
              invocation.context.current_view_mode() == editor_context::view_mode::TWO_D ? "2d" : "3d"
            );
            set_zoom(outcome.result, invocation.context);
            return outcome;
        }

        core::result<command_outcome> view_focus(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            math::aabb bounds = {};
            // Every branch frames whole subtrees: render bounds when a subtree has them, otherwise a 1 m box
            // around each of its entities (subtree_bounds_or_boxes), so a parent without render bounds still
            // covers its children.
            if (invocation.args.contains("entity")) {
                CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
                bounds = subtree_bounds_or_boxes(scene, entity).bounds;
            } else if (invocation.args.contains("entities")) {
                CONJURE_TRY_ASSIGN(
                  const std::vector<ecs::entity> entities,
                  entity_ref::resolve_many(invocation.args["entities"], scene, &invocation.errorDetails)
                );
                if (entities.empty()) {
                    return invalid_args("args.entities: expected at least one entity");
                }
                for (const ecs::entity entity : entities) {
                    bounds.expand(subtree_bounds_or_boxes(scene, entity).bounds);
                }
            } else {
                // The selection, or the whole scene.
                for (const core::uuid &guid : context.selection().guids()) {
                    const ecs::entity entity = scene.find_guid(guid);
                    if (entity.is_null()) {
                        continue;
                    }
                    bounds.expand(subtree_bounds_or_boxes(scene, entity).bounds);
                }
                if (!bounds.is_valid()) {
                    for (const scene::root_entry &root : scene.roots()) {
                        bounds.expand(subtree_bounds_or_boxes(scene, root.entity).bounds);
                    }
                }
                if (!bounds.is_valid()) {
                    bounds.min = math::vec3(-1.0f);
                    bounds.max = math::vec3(1.0f);
                }
            }
            if (bounds.min == bounds.max) {
                bounds.min -= math::vec3(0.5f);
                bounds.max += math::vec3(0.5f);
            }
            context.camera().focus(bounds);
            command_outcome outcome = {};
            outcome.result = context.camera().to_json();
            outcome.result.set("bounds", aabb_json(bounds));
            return outcome;
        }

        core::result<command_outcome> view_pick(command_invocation &invocation) {
            editor_context &context = invocation.context;
            const core::json::value &args = invocation.args;
            math::ray ray = {};
            math::vec2 uv = {};
            f32 aspect = context.viewport_aspect();
            if (args.contains("origin") || args.contains("direction")) {
                CONJURE_TRY_ASSIGN(ray.origin, read_vec3(args["origin"], "args.origin"));
                CONJURE_TRY_ASSIGN(ray.direction, read_vec3(args["direction"], "args.direction"));
                const f32 length = glm::length(ray.direction);
                if (length <= 1.0e-6f) {
                    return invalid_args("args.direction: a zero direction is not a ray");
                }
                ray.direction /= length;
            } else {
                CONJURE_TRY_ASSIGN(const f32 x, f32_or(args, "x", 0.5f));
                CONJURE_TRY_ASSIGN(const f32 y, f32_or(args, "y", 0.5f));
                if (x < 0.0f || x > 1.0f || y < 0.0f || y > 1.0f) {
                    return invalid_args("args.x / args.y: expected normalised viewport coordinates in 0..1");
                }
                // Without an aspect the ray matches what the viewport panel shows (16:9 headless).
                CONJURE_TRY_ASSIGN(aspect, f32_or(args, "aspect", aspect));
                if (aspect <= 0.0f) {
                    return invalid_args("args.aspect: expected a positive ratio");
                }
                uv = math::vec2(x, y);
                ray = context.camera().screen_ray(uv, aspect);
            }
            pick_mode mode = pick_mode::MESH;
            if (args.contains("mode")) {
                const std::optional<pick_mode> parsed = parse_pick_mode(string_or(args, "mode", ""));
                if (!parsed.has_value()) {
                    return invalid_args("args.mode: expected \"mesh\", \"bounds\" or \"physics\"");
                }
                mode = *parsed;
            }
            CONJURE_TRY_ASSIGN(const f32 maxDistance, f32_or(args, "maxDistance", 1.0e6f));
            if (maxDistance <= 0.0f) {
                return invalid_args("args.maxDistance: expected a positive distance");
            }
            scene::scene &scene = context.scene();
            pick_context pickContext = {};
            pickContext.scene = &scene;
            pickContext.jobs = context.engine_context().jobs;
            pickContext.maxDistance = maxDistance;
            if (mode == pick_mode::PHYSICS) {
                if (context.editing_prefab()) {
                    return not_available("Return to the scene to pick physics bodies.");
                }
                CONJURE_TRY_ASSIGN(pickContext.physics, context.query_physics());
                if (pickContext.physics == nullptr) {
                    return not_available("mode \"physics\" needs the physics world");
                }
            }
            auto candidates = gather_pick_candidates(scene);
            // A screen click can fall through the icon pass to an emitter's framing box.
            // Match the mark's range there too. Explicit world rays have their own distance.
            if (!args.contains("origin") && mode != pick_mode::PHYSICS && !context.camera().is_orthographic()) {
                const auto ids = pick_component_ids(scene);
                std::optional<view_range> range = {};
                if (ids.emitter.is_valid()) {
                    std::erase_if(candidates, [&](const pick_candidate &candidate) {
                        if (!scene.world().mask_of(candidate.entity).test(ids.emitter)) {
                            return false;
                        }
                        auto parts = ids;
                        if (screen_sprite(scene.world(), ids, candidate.entity)) {
                            parts.sprite = {};
                        }
                        const auto box = find_pick_box(scene, parts, candidate.entity);
                        if (!box || box->drawn) {
                            return false;
                        }
                        if (!range) {
                            fit_editor_view(context);
                            range = view_range_of(context.camera());
                        }
                        return !range->reaches(box->origin);
                    });
                }
            }
            // A picture covers the start of the ray and has no world normal. Explicit rays and physics
            // queries are always about the world, including a mesh on the same entity as a picture.
            const auto screen = !args.contains("origin") && mode != pick_mode::PHYSICS ?
              pick_screen(scene, uv, aspect, context.viewport_height()) : screen_hit{};
            const pick_result picked = screen.guid.is_null() ? pick(ray, candidates, mode, pickContext) :
              pick_result{.guid = screen.guid, .point = ray.origin, .normal = math::vec3(0.0f), .hit = true};
            core::json::document result = picked.to_json();
            result.set("mode", to_string(mode));
            result.set("candidates", candidates.size() + screen.screenOnly);
            result.set(
              "ray",
              core::json::object({{"origin", vec3_json(ray.origin)}, {"direction", vec3_json(ray.direction)}})
            );
            if (picked.hit) {
                const ecs::entity entity = scene.find_guid(picked.guid);
                if (!entity.is_null()) {
                    result.set("entity", entity_summary(scene, entity));
                }
            }
            command_outcome outcome = {};
            outcome.result = std::move(result);
            return outcome;
        }

        core::json::document mode_json(editor_context &context) {
            core::json::document result = core::json::object({
              {"mode", context.current_view_mode() == editor_context::view_mode::TWO_D ? "2d" : "3d"},
              {"orthographic", context.camera().is_orthographic()},
            });
            set_zoom(result, context);
            return result;
        }

        core::result<command_outcome> view_mode(command_invocation &invocation) {
            command_outcome outcome = {};
            outcome.result = mode_json(invocation.context);
            return outcome;
        }

        core::result<command_outcome> view_set_mode(command_invocation &invocation) {
            editor_context &context = invocation.context;
            const std::string_view mode = string_or(invocation.args, "mode", "");
            if (mode == "3d") {
                context.set_view_mode(editor_context::view_mode::THREE_D);
                context.camera().set_orthographic(false);
            } else if (mode == "2d") {
                // Down the Z axis at the target, orthographic, at the 2D view's zoom of 100 %.
                context.set_view_mode(editor_context::view_mode::TWO_D);
                context.camera().set_orthographic(true);
                context.camera().set_orthographic_height(editor_camera::DEFAULT_ORTHOGRAPHIC_HEIGHT);
                const math::vec3 target = context.camera().target_2d();
                context.camera().set_look_at(math::vec3(target.x, target.y, target.z + 10.0f), target);
            } else {
                return invalid_args("args.mode: expected \"3d\" or \"2d\"");
            }
            command_outcome outcome = {};
            outcome.result = mode_json(context);
            return outcome;
        }

        core::result<command_outcome> view_debug_view(command_invocation &invocation) {
            command_outcome outcome = {};
            outcome.result = core::json::object({{"mode", to_string(invocation.context.current_shading_mode())}});
            return outcome;
        }

        core::result<command_outcome> view_set_debug_view(command_invocation &invocation) {
            editor_context &context = invocation.context;
            const std::optional<editor_context::shading_mode> mode =
              parse_shading_mode(string_or(invocation.args, "mode", ""));
            if (!mode.has_value()) {
                return invalid_args("args.mode: expected \"lit\" or \"ambient_occlusion\"");
            }
            context.set_shading_mode(*mode);
            command_outcome outcome = {};
            outcome.result = core::json::object({{"mode", to_string(*mode)}});
            return outcome;
        }

        core::json::document debug_json(const editor_context::debug_draw_flags &flags) {
            return core::json::object({
              {"physics", flags.physics},
              {"icons", flags.icons},
              {"bounds", flags.bounds},
              {"grid", flags.grid},
              {"gizmos", flags.gizmos},
              {"info", flags.info},
            });
        }

        core::result<command_outcome> view_debug_draw(command_invocation &invocation) {
            editor_context &context = invocation.context;
            // Client zero is the local panel. A protocol caller needs a viewport in the session.
            if (invocation.clientId != 0 && context.is_headless() && !context.offscreen()) {
                return not_available("debug drawing needs a viewport: run with a window or --offscreen");
            }
            editor_context::debug_draw_flags &flags = context.debug_draw();
            const core::json::value &args = invocation.args;
            if (args.contains("physics")) {
                flags.physics = bool_or(args, "physics", flags.physics);
            }
            if (args.contains("icons")) {
                flags.icons = bool_or(args, "icons", flags.icons);
            }
            if (args.contains("bounds")) {
                flags.bounds = bool_or(args, "bounds", flags.bounds);
            }
            if (args.contains("grid")) {
                flags.grid = bool_or(args, "grid", flags.grid);
            }
            if (args.contains("gizmos")) {
                flags.gizmos = bool_or(args, "gizmos", flags.gizmos);
            }
            if (args.contains("info")) {
                flags.info = bool_or(args, "info", flags.info);
            }
            command_outcome outcome = {};
            outcome.result = debug_json(flags);
            return outcome;
        }
    }

    void register_view_commands(command_registry &registry) {
        const std::string entityRef = std::string(ENTITY_REF_SCHEMA);
        // Only the input accepts null. Replies always carry a numeric far plane.
        const std::string cameraProperties =
          R"("position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},)"
          R"("target":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"fov":{"type":"number"},)"
          R"("orthographic":{"type":"boolean"},"orthographicHeight":{"type":"number"},"near":{"type":"number"},)";
        const std::string cameraStart = R"({"type":"object","properties":{)" + cameraProperties;
        const std::string cameraArgs = cameraStart + R"("far":{"type":["number","null"]}}})";
        const std::string cameraReply = cameraStart + R"("far":{"type":"number"})";
        const std::string cameraSchema = cameraReply + "}}";
        const std::string getCameraSchema = cameraReply +
          R"(,"autoFar":{"type":"boolean"},"mode":{"type":"string"},"zoom":{"type":["number","null"]}}})";
        const std::string debugViewSchema =
          R"({"type":"object","properties":{"mode":{"type":"string","enum":["lit","ambient_occlusion"]}}})";
        const std::string modeSchema =
          R"({"type":"object","properties":{"mode":{"type":"string"},"orthographic":{"type":"boolean"},)"
          R"("zoom":{"type":["number","null"]}}})";
        add_command(
          registry,
          make_command(
            "view.screenshot",
            "Take Screenshot",
            "Renders width x height pixels through the chosen camera after waitFrames frames and writes a PNG, or a "
            "lossless JPEG XL when format is \"jxl\" or the path ends in .jxl (a relative path is relative to the "
            "project root). debugView (default \"lit\") is the picture's own shading, whatever view.set_debug_view "
            "set for the Scene panel: \"ambient_occlusion\" shows the ambient-occlusion term alone as grey. Camera "
            "is \"editor\" (the default), \"game\", or an entity. \"game\" frames the picture to the project's "
            "window.aspect_ratio, black bars filling the rest. While a game runs, a \"game\" or entity picture also "
            "shows the game UI that is on screen, laid out for the picture's own size, inside any bars. Set gameUi "
            "to false for the scene alone. The \"editor\" camera and debug views other than \"lit\" never show "
            "the game UI over the scene. A \"game\" picture of a running game whose scene has no enabled camera is "
            "the game UI alone, at the game UI surface's size (not width x height; the reply gives the captured "
            "size). With gameUi false, or with no game UI on screen, that request answers COMPONENT_NOT_FOUND. "
            "A request answers STALE_STATE when its camera goes while it waits. The game UI alone also does so "
            "when the game stops, its UI stops painting, or the Game panel is hidden.",
            R"({"type":"object","properties":{"path":{"type":"string"},"width":{"type":"integer","minimum":1},)"
            R"("height":{"type":"integer","minimum":1},"camera":{"type":"string"},)"
            R"("gameUi":{"type":"boolean","default":true,)"
            R"("description":"Draw the game UI that is on screen over a \"game\" or entity camera's picture while )"
            R"(a game runs. False draws the scene alone, which needs a camera. No effect with camera \"editor\" )"
            R"(or a debug view other than \"lit\"."},)"
            R"("format":{"type":"string","enum":["png","jxl"]},)"
            R"("debugView":{"type":"string","enum":["lit","ambient_occlusion"]},)"
            R"("waitFrames":{"type":"integer","minimum":0}},"required":["path"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"width":{"type":"integer"},)"
            R"("height":{"type":"integer"},"frame":{"type":"integer"},)"
            R"("format":{"type":"string","enum":["png","jxl"]}}})",
            command_flags::ASYNC,
            &view_screenshot
          )
        );
        add_command(
          registry,
          make_command(
            "view.set_camera",
            "Move Scene Camera",
            "Moves the editor camera: position, target, vertical fov (degrees, 0 < fov < 180), orthographic mode and "
            "planes. In perspective far is a distance from the camera, and an object that reaches across it is drawn "
            "whole; an orthographic view measures far straight ahead and cuts there. A number for far fixes the "
            "limit. Send null to fit the scene again.",
            cameraArgs,
            cameraSchema,
            command_flags::NONE,
            &view_set_camera
          )
        );
        add_command(
          registry,
          make_command(
            "view.get_camera",
            "Get Scene Camera",
            "The editor camera (fov in degrees), the view's mode, and in 2d its zoom in percent (100 at the "
            "orthographic height view.set_mode 2d sets; null in 3d). When autoFar is true, far is the default "
            "limit. Sending that number fixes it. Restore automatic fitting with far set to null. In perspective far "
            "is a distance from the camera, and an object that reaches across it is drawn whole; an orthographic view "
            "measures far straight ahead and cuts there.",
            std::string(EMPTY_SCHEMA),
            getCameraSchema,
            command_flags::READ_ONLY,
            &view_get_camera
          )
        );
        add_command(
          registry,
          make_command(
            "view.focus",
            "Focus Scene View",
            "Frames an entity's subtree, several entities, the selection or the whole scene.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"entities":{{"type":"array","items":{}}}}}}})",
              entityRef,
              entityRef
            ),
            ANY_OBJECT_SCHEMA.data(),
            command_flags::REQUIRES_SCENE,
            &view_focus
          )
        );
        add_command(
          registry,
          make_command(
            "view.pick",
            "Pick Entity",
            "Picks the entity under a normalised viewport position (x, y with the editor camera) or along a world ray; "
            "mode mesh (triangles), bounds or physics.",
            R"({"type":"object","properties":{"x":{"type":"number"},"y":{"type":"number"},"aspect":{"type":"number"},)"
            R"("origin":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},)"
            R"("direction":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},)"
            R"("mode":{"type":"string","enum":["mesh","bounds","physics"]},"maxDistance":{"type":"number"}}})",
            R"({"type":"object","properties":{"hit":{"type":"boolean"},"guid":{"type":"string"},)"
            R"("point":{"type":"array"},)"
            R"("normal":{"type":"array"},"distance":{"type":"number"}},"additionalProperties":true})",
            command_flags::REQUIRES_SCENE | command_flags::READ_ONLY,
            &view_pick
          )
        );
        add_command(
          registry,
          make_command(
            "view.mode",
            "Get View Mode",
            "The viewport projection mode (3d or 2d), and in 2d its zoom in percent (null in 3d).",
            std::string(EMPTY_SCHEMA),
            modeSchema,
            command_flags::READ_ONLY,
            &view_mode
          )
        );
        add_command(
          registry,
          make_command(
            "view.set_mode",
            "Change View Mode",
            "Switches the viewport between the 3d orbit camera and the 2d orthographic camera, which looks down the "
            "z axis at the target at a zoom of 100 % (an orthographic height of 10).",
            R"({"type":"object","properties":{"mode":{"type":"string","enum":["3d","2d"]}},"required":["mode"]})",
            modeSchema,
            command_flags::NONE,
            &view_set_mode
          )
        );
        add_command(
          registry,
          make_command(
            "view.debug_view",
            "Get Debug View",
            "The shading mode set for the Scene panel (editor state): \"lit\" or \"ambient_occlusion\" (the "
            "ambient-occlusion term alone as grey). The Scene panel draws in it, and a screenshot takes its own "
            "debugView (default \"lit\").",
            std::string(EMPTY_SCHEMA),
            debugViewSchema,
            command_flags::READ_ONLY,
            &view_debug_view
          )
        );
        add_command(
          registry,
          make_command(
            "view.set_debug_view",
            "Change Debug View",
            "Sets the shading mode for the Scene panel (editor state, no undo): \"lit\" or \"ambient_occlusion\" "
            "(the ambient-occlusion term alone as grey, white where nothing occludes, without shadows: for tuning "
            "SSAO). The Scene panel draws in it (its Shaded menu sends this command), and a screenshot takes its own "
            "debugView (default \"lit\").",
            R"({"type":"object","properties":{"mode":{"type":"string","enum":["lit","ambient_occlusion"]}},)"
            R"("required":["mode"]})",
            debugViewSchema,
            command_flags::NONE,
            &view_set_debug_view
          )
        );
        add_command(
          registry,
          make_command(
            "view.debug_draw",
            "Change Scene Overlays",
            "Toggles the Scene view's own overlays, drawn in the Scene panel alone, never in the Game view, a game "
            "or any screenshot (the editor camera's included): the collision shapes (physics), each entity's bounds, "
            "the grid, icons (for lights, cameras, and sound sources, with the shape of each light and camera), the "
            "gizmos (the transform gizmo and the game camera's frame; the selection outline stays), and the info "
            "readouts (the stats card and the cursor chip). Grid, icons, and gizmos start on, the rest off; "
            "only the flags given change. NOT_AVAILABLE headless without --offscreen.",
            R"({"type":"object","properties":{"physics":{"type":"boolean"},"bounds":{"type":"boolean"},)"
            R"("icons":{"type":"boolean"},)"
            R"("grid":{"type":"boolean"},"gizmos":{"type":"boolean"},"info":{"type":"boolean"}}})",
            R"({"type":"object","properties":{"physics":{"type":"boolean"},"bounds":{"type":"boolean"},)"
            R"("icons":{"type":"boolean"},)"
            R"("grid":{"type":"boolean"},"gizmos":{"type":"boolean"},"info":{"type":"boolean"}}})",
            command_flags::NONE,
            &view_debug_draw
          )
        );
    }
}
