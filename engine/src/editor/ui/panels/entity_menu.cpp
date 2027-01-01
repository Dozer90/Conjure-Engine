#include "editor/ui/panels/entity_menu.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/commands/starting_objects.h"
#include "editor/core/component_access.h"
#include "editor/core/prefab_view.h"
#include "editor/core/view_placement.h"
#include "editor/ui/object_clipboard.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/string_utils.h"
#include "conjure/ecs/entity.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_serializer.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::editor::ui::entity_menu {

    namespace {
        using roots = std::vector<ecs::entity>;

        // A folded row, or a row outside the current filter, still belongs to the selection.
        [[nodiscard]] roots selected_roots(editor_context &context) {
            auto &selection = context.selection();
            const auto &scene = context.scene();
            selection.rebuild(scene);
            roots result = {};
            if (selection.empty()) {
                return result;
            }
            if (selection.size() == 1) {
                return {scene.find_guid(selection.primary())};
            }
            roots order = {};
            scene::scene_serializer::collect_hierarchy_order(scene, order);
            for (const ecs::entity entity : order) {
                if (!selection.contains(entity)) {
                    continue;
                }
                ecs::entity parent = scene.tree().parent_of(entity);
                while (!parent.is_null() && !selection.contains(parent)) {
                    parent = scene.tree().parent_of(parent);
                }
                if (parent.is_null()) {
                    result.push_back(entity);
                }
            }
            return result;
        }

        [[nodiscard]] core::json::document create_args(core::uuid parent, math::vec3 position) {
            auto args = core::json::object({{"name", "Entity"}});
            if (!parent.is_null()) {
                args.set("parent", parent.to_string());
            }
            if (position != math::vec3(0.0f)) {
                const auto pose = core::json::object({{"position", editor::support::vec3_json(position)}});
                args.set("components", core::json::object({{"transform", pose}}));
            }
            return args;
        }

        void select_created(editor_context &context, std::span<const core::uuid> guids) {
            context.selection().set(guids);
            context.selection().rebuild(context.scene());
        }

        [[nodiscard]] bool same_pose(
          const math::mat4 &basis,
          const math::mat4 &local,
          const math::mat4 &world
        ) {
            const math::mat4 moved = basis * local;
            for (int column = 0; column < 4; ++column) {
                // Turning a long axis can leave roundoff even in entries that should be zero.
                const f32 length = column < 3 ? glm::length(math::vec3(world[column])) : 0.0f;
                for (int row = 0; row < 4; ++row) {
                    f32 magnitude = length;
                    if (column == 3) {
                        // A small world position can be the difference of large parent and child offsets.
                        for (int term = 0; term < 4; ++term) {
                            magnitude += std::abs(basis[term][row] * local[3][term]);
                        }
                    }
                    const f32 error = std::abs(moved[column][row] - world[column][row]);
                    if (!std::isfinite(error) || !std::isfinite(magnitude) ||
                      error > 1.0e-5f * std::max(1.0f, magnitude)) {
                        return false;
                    }
                }
            }
            return true;
        }

        struct child_pose {
            core::uuid guid = {};
            math::transform local = {};
            math::mat4 world = math::mat4(1.0f);
        };

        // Work in the first root's parent space. The mean commutes with its affine transform, even if a
        // shared ancestor is singular. Only a move between branches needs an inverse or a decomposition.
        core::result<core::uuid> group(
          editor_context &context,
          const roots &selected,
          command_dispatcher::batch_state &batch
        ) {
            const auto &scene = context.scene();
            const auto &tree = scene.tree();
            const auto first = selected.front();
            const auto parent = tree.parent_of(first);
            const auto parentGuid = parent.is_null() ? core::uuid{} : scene.guid_of(parent).value_or(core::uuid{});
            const auto basis = view_placement::world_matrix(scene, parent);
            if (!basis.has_value() || (!parent.is_null() && parentGuid.is_null())) {
                return editor::support::invalid_args("The parent is missing its transform or identity.");
            }
            std::vector<child_pose> children = {};
            math::vec3 centre(0.0f);
            const u32 childDepth = static_cast<u32>(tree.depth_of(first)) + 1;
            for (const auto entity : selected) {
                if (childDepth + tree.subtree_height(entity) >= scene::MAX_HIERARCHY_DEPTH) {
                    return editor::support::invalid_args("Adding a parent would exceed the hierarchy depth limit.");
                }
                const auto guid = scene.guid_of(entity);
                const auto local = scene.local_transform_of(entity);
                const auto world = view_placement::world_matrix(scene, entity);
                if (!guid || !local || !world) {
                    return editor::support::invalid_args("A selected object is missing its transform or identity.");
                }
                child_pose child = {*guid, *local, *world};
                if (tree.parent_of(entity) != parent) {
                    const f32 determinant = glm::determinant(*basis);
                    if (!std::isfinite(determinant) || determinant == 0.0f) {
                        return editor::support::invalid_args("A singular parent cannot preserve the world pose.");
                    }
                    child.local = math::transform::from_matrix(glm::inverse(*basis) * *world);
                }
                // A loaded pose can contain a finite non-unit quaternion. Check the rotation set_parent will
                // store, since normalising the old one during the move could change its matrix.
                const auto stored = scene::storable_rotation(child.local.rotation);
                if (!stored.has_value()) {
                    return editor::support::invalid_args("The world pose has an unusable rotation.");
                }
                child.local.rotation = *stored;
                children.push_back(child);
                centre += (child.local.position - centre) / static_cast<f32>(children.size());
            }
            math::transform offset = {};
            offset.position = centre;
            const math::mat4 grouped = *basis * offset.to_matrix();
            for (auto &child : children) {
                child.local.position -= centre;
                if (!same_pose(grouped, child.local.to_matrix(), child.world)) {
                    return editor::support::invalid_args(
                      "Cannot keep the world pose. Check for shear or an extreme scale in the selected branches."
                    );
                }
            }

            // Inserting before the first root shifts the old indices. Each step records its own current index,
            // so reversing the moves and finally deleting the empty group restores the exact sibling order.
            auto args = create_args(parentGuid, centre);
            args.set("index", editor::support::tree_position(scene, first));
            auto &dispatcher = context.dispatcher();
            CONJURE_TRY_ASSIGN(const auto made, dispatcher.run_step({"entity.create", std::move(args)}, batch));
            const auto id = core::uuid::parse(made.root()["guid"].as_string());
            if (!id.has_value()) {
                return editor::support::invalid_args("The new parent has no identity.");
            }
            for (const auto &child : children) {
                auto move = core::json::object({
                  {"entity", child.guid.to_string()}, {"parent", id->to_string()}, {"keepWorld", false},
                  {"localTransform", editor::support::transform_json(child.local)},
                });
                CONJURE_TRY(dispatcher.run_step({"entity.set_parent", std::move(move)}, batch));
            }
            return *id;
        }

        // A step announces its edit immediately. Only after every scene inverse succeeds may observers
        // see the original saved mark again. No files or independent operations belong to these batches.
        struct scene_start {
            scene_note note = {};
            u64 revision = 0;

            explicit scene_start(editor_context &context) :
              note(context.dispatcher().note_scene()),
              revision(context.revision()) {
            }
        };

        void roll_back(editor_context &context, const undo_entry &entry, const scene_start &before) {
            if (entry.undo.empty()) {
                return;
            }
            // One announcement per recorded step. If put_back itself failed on an oversized child, it
            // announced a change with no inverse. Deleting the new parent could now delete that child.
            if (context.revision() != before.revision + entry.undo.size()) {
                CONJURE_LOG_ERROR(LOG_EDITOR, "Could not roll back {} after an unrecorded change.", entry.label);
                return;
            }
            const auto restored = context.dispatcher().dispatch_inverses(entry.undo, entry.clientId);
            if (restored.has_value()) {
                if (context.scene_dirty() != before.note.dirty) {
                    context.set_scene_dirty(before.note.dirty);
                }
                context.selection().set(*before.note.selection);
            } else {
                context.set_scene_dirty(true);
                CONJURE_LOG_ERROR(
                  LOG_EDITOR, "Could not roll back {}. {}", entry.label, restored.get_error().message()
                );
            }
            context.selection().rebuild(context.scene());
            const auto label = std::format(
              "{} {}", entry.label, restored.has_value() ? "cancelled" : "rollback failed"
            );
            const u64 revision = context.bump_revision();
            context.events().emit(
              editor_event::SCENE_CHANGED,
              core::json::object({{"revision", revision}, {"label", label}, {"cmd", "editor.batch"}})
            );
        }

        constexpr std::string_view TOO_LARGE = "The change exceeds the Undo budget.";

        // The label names the step in the Undo history ("Edit selected objects"). In a sentence it goes on in
        // small letters.
        void warn_refused(std::string_view label, std::string_view reason) {
            std::string action(label);
            if (!action.empty()) {
                action.front() = core::str::to_lower(action.front());
            }
            CONJURE_LOG_WARN(LOG_EDITOR, "Cannot {}. {}", action, reason);
        }

        // A command that is too large to undo tells its client to send it by itself, which nobody at the editor can do.
        void warn_refused(std::string_view label, const core::error &reason) {
            const bool large = classify_error(reason) == protocol_error_code::UNDO_TOO_LARGE;
            warn_refused(label, large ? TOO_LARGE : std::string_view(reason.message()));
        }

        [[nodiscard]] bool finish(
          editor_context &context,
          command_dispatcher::batch_state &batch,
          const scene_start &before,
          std::span<const core::uuid> created
        ) {
            if (!context.undo().frozen() && !context.undo().fits(undo_stack::size_of(batch.entry))) {
                roll_back(context, batch.entry, before);
                if (created.size() > 1) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "These copies exceed the Undo budget. Duplicate fewer at a time.");
                } else {
                    warn_refused(batch.entry.label, TOO_LARGE);
                }
                return false;
            }
            context.dispatcher().commit_steps(std::move(batch));
            if (!created.empty()) {
                select_created(context, created);
            }
            return true;
        }

        [[nodiscard]] bool create_parent(editor_context &context) {
            const auto selected = selected_roots(context);
            if (selected.empty()) {
                return false;
            }
            const editor_context::editing_work work(context);
            const scene_start before(context);
            command_dispatcher::batch_state batch = {};
            batch.entry.label = "Create parent";
            const auto result = group(context, selected, batch);
            if (!result.has_value()) {
                roll_back(context, batch.entry, before);
                warn_refused(batch.entry.label, result.get_error());
                return false;
            }
            return finish(context, batch, before, std::array{result.value()});
        }
    }

    bool edit_selection(
      editor_context &context,
      std::string_view label,
      std::span<const command_request> steps,
      script_removal *removeScript
    ) {
        if (steps.empty()) {
            return false;
        }
        if (removeScript != nullptr && std::ranges::any_of(removeScript->targets, [](const auto &target) {
            return target.identity == 0;
        })) {
            warn_refused(label, "The script has gone away.");
            return false;
        }
        const editor_context::editing_work work(context);
        const scene_start before(context);
        command_dispatcher::batch_state batch = {};
        batch.entry.label = label;
        batch.removeScript = removeScript;
        for (const auto &step : steps) {
            const auto result = context.dispatcher().run_step(step, batch);
            if (!result.has_value()) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                if (removeScript != nullptr) {
                    // The JSON inverse alone cannot tell which of two identical copies survived.
                    for (const auto &beforeSet : removeScript->removed) {
                        if (auto *set = context.scripting()->store().find(beforeSet.handle)) {
                            set->restoringEntry = beforeSet.place;
                        }
                    }
                }
#endif
                roll_back(context, batch.entry, before);
                warn_refused(label, result.get_error());
                return false;
            }
        }
        return finish(context, batch, before, {});
    }

    bool create_and_select(editor_context &context, core::json::document args) {
        const auto made = support::run_command(context, "entity.create", std::move(args));
        if (made.has_value()) {
            const auto guid = core::uuid::parse(made.value().root()["guid"].as_string());
            if (guid.has_value()) {
                select_created(context, std::array{*guid});
                return true;
            }
        }
        return false;
    }

    bool create(editor_context &context, core::uuid parent, math::vec3 position) {
        return create_and_select(context, create_args(parent, position));
    }

    bool draw_kinds(editor_context &context, core::uuid parent, std::optional<math::vec3> position, bool lift) {
        bool created = false;
        const auto drawItem = [&](const editor::support::starting_object &object) {
            if (kit::menu_item(object.name, {.label = object.name, .enabled = object.unavailable.empty()})) {
                auto args = core::json::object({{"kind", object.kind}});
                if (position.has_value() || parent.is_null()) {
                    auto point = position.value_or(math::vec3(0.0f));
                    if (lift) {
                        point.y += object.lift;
                    }
                    args.set("position", editor::support::vec3_json(point));
                } else {
                    args.set("parent", parent.to_string());
                }
                created = create_and_select(context, std::move(args));
            }
            if (!object.unavailable.empty()) {
                kit::tooltip(object.unavailable);
            }
        };
        for (const auto group : {"Shape", "Light"}) {
            const kit::menu menu(group, {.label = group});
            if (menu.open()) {
                for (const auto &object : editor::support::STARTING_OBJECTS) {
                    if (object.group == group) {
                        drawItem(object);
                    }
                }
            }
        }
        for (const auto &object : editor::support::STARTING_OBJECTS) {
            if (object.group.empty()) {
                drawItem(object);
            }
        }
        return created;
    }

    bool select_copy(editor_context &context, const core::json::document &answer) {
        const auto copy = core::uuid::parse(answer.root()["guids"][0].as_string());
        if (!copy.has_value() || !context.has_scene() || context.scene().find_guid(*copy).is_null()) {
            return false;
        }
        select_created(context, std::array{*copy});
        return true;
    }

    bool includes_root(editor_context &context) {
        const auto *draft = context.editing_prefab();
        return draft && context.selection().contains(context.scene().guid_of(draft->root).value());
    }

    bool duplicate(editor_context &context) {
        if (includes_root(context)) {
            return false;
        }
        const auto selected = selected_roots(context);
        if (selected.empty()) {
            return false;
        }
        // The ordinary dispatcher can ask before a copy too large to undo. A batch cannot continue
        // unrecorded: undoing its earlier copies may still be necessary if a later one fails.
        if (selected.size() == 1) {
            const auto guid = editor::support::guid_or_empty(context.scene(), selected.front());
            auto args = core::json::object({{"entity", guid}});
            const auto result = support::run_command(context, "entity.duplicate", std::move(args));
            return result.has_value() && select_copy(context, result.value());
        }
        const editor_context::editing_work work(context);
        const scene_start before(context);
        command_dispatcher::batch_state batch = {};
        batch.entry.label = "Duplicate";
        std::vector<core::uuid> copies = {};
        for (const auto entity : selected) {
            auto args = core::json::object({{"entity", editor::support::guid_or_empty(context.scene(), entity)}});
            const auto result = context.dispatcher().run_step({"entity.duplicate", std::move(args)}, batch);
            if (!result.has_value()) {
                roll_back(context, batch.entry, before);
                if (result.get_error().is(protocol_error_code::UNDO_TOO_LARGE)) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR, "A copy is too large to undo. Duplicate one object at a time to see your options."
                    );
                } else {
                    CONJURE_LOG_WARN(LOG_EDITOR, "Cannot duplicate. {}", result.get_error().message());
                }
                return false;
            }
            const auto copy = core::uuid::parse(result.value().root()["guids"][0].as_string());
            if (!copy.has_value()) {
                roll_back(context, batch.entry, before);
                CONJURE_LOG_WARN(LOG_EDITOR, "The copy has no identity.");
                return false;
            }
            copies.push_back(*copy);
        }
        return finish(context, batch, before, copies);
    }

    void destroy_selection(editor_context &context, core::uuid menuTarget) {
        if (includes_root(context)) {
            return;
        }
        // Keep the menu's fallback for an empty selection. If a game removed the entire selection, never
        // redirect the delete to a different entity. One dead guid would also reject a whole mixed selection.
        selection_set &selection = context.selection();
        const bool useMenuTarget = selection.empty() && !menuTarget.is_null();
        selection.rebuild(context.scene());
        if (selection.empty() && !useMenuTarget) {
            return;
        }
        core::json::document guids = core::json::document::array();
        for (const core::uuid &guid : selection.guids()) {
            guids.push_back(guid.to_string());
        }
        if (useMenuTarget) {
            guids.push_back(menuTarget.to_string());
        }
        support::fire_command(context, "entity.destroy_many", core::json::object({{"entities", guids}}));
    }

    void draw_camera_action(editor_context &context, ecs::entity openedFor, ecs::entity current) {
        std::string_view reason = {};
        if (!context.has_scene()) {
            reason = "Open a scene first.";
        } else if (context.safe_mode()) {
            reason = "Leave Safe Mode to move a camera.";
        } else if (!context.play().is_editing()) {
            reason = "Stop Play to move a camera.";
        } else if (current != openedFor) {
            reason = "The camera changed. Open the menu again.";
        }
        std::optional<view_placement::camera_pose> pose = {};
        std::string problem = {};
        if (reason.empty()) {
            const auto placement = view_placement::camera_from_view(context, openedFor);
            if (placement.has_value()) {
                pose = placement.value();
            } else {
                problem = placement.get_error().message();
                reason = problem;
            }
        }
        const bool pressed = kit::menu_item("camera_to_view", {
          .label = "Set Game Camera to This View", .enabled = reason.empty(),
        });
        if (!reason.empty()) {
            (void) kit::tooltip(reason);
            return;
        }
        const auto guid = context.scene().guid_of(openedFor);
        if (!guid) {
            return;
        }
        const auto name = context.scene().name_of(openedFor).view();
        (void) kit::tooltip(std::format("Moves {}", name.empty() ? guid->to_string() : name));
        if (!pressed || pose->unchanged) {
            return;
        }
        const auto id = guid->to_string();
        auto sets = core::json::document::array();
        const auto add = [&](std::string_view path, const core::json::init_value &value) {
            sets.push_back(core::json::object({{"entity", id}, {"path", path}, {"value", value}}));
        };
        add("transform.position", editor::support::vec3_json(pose->local.position));
        add("transform.rotation", editor::support::quat_json(pose->local.rotation));
        add("camera.cameraData.projection", pose->orthographic ? "ORTHOGRAPHIC" : "PERSPECTIVE");
        add(pose->orthographic ? "camera.cameraData.orthographicHeight" : "camera.cameraData.verticalFovRadians",
          pose->lens);
        // This placement promises one Undo, even if the user switched off the unrecorded-edit question.
        const editor_context::editing_work work(context);
        const scene_start before(context);
        command_dispatcher::batch_state batch = {};
        batch.entry.label = "Set Game Camera to This View";
        const auto result = context.dispatcher().run_step(
          {"component.set_many", core::json::object({{"sets", sets}})}, batch
        );
        if (!result.has_value()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "Cannot set the game camera. {}", result.get_error().message());
            return;
        }
        (void) finish(context, batch, before, {});
    }

    menu_result draw(
      editor_context &context,
      core::uuid target,
      ecs::entity camera,
      u64 clipboard,
      std::optional<math::vec3> position,
      bool lift
    ) {
        const auto &scene = context.scene();
        const ecs::entity entity = scene.find_guid(target);
        if (entity.is_null() || !scene.contains(entity)) {
            kit::close_current_popup();
            return {};
        }
        const std::string guid = target.to_string();
        menu_result result = {};
        const bool protectedRoot = includes_root(context) ||
          (context.editing_prefab() && entity == context.editing_prefab()->root);
        {
            const kit::menu menu("create", {.label = "Create"});
            if (menu.open()) {
                if (kit::menu_item("create_parent", {.label = "Parent", .enabled = !protectedRoot})) {
                    result.created = create_parent(context);
                }
                if (kit::menu_item("create_child", {.label = "Child"})) {
                    result.created = create(context, target);
                }
                if (draw_kinds(context, target, position, lift)) {
                    result.created = true;
                }
            }
        }
        if (entity == camera) {
            result.paste = object_clipboard::draw_menu(context, clipboard, target);
        }
        if (kit::menu_item("duplicate", {.label = "Duplicate", .shortcut = "Ctrl+D", .enabled = !protectedRoot})) {
            result.created = duplicate(context);
        }
        result.rename = kit::menu_item("rename", {.label = "Rename", .shortcut = "F2"});
        if (kit::menu_item("focus", {.label = "Focus", .shortcut = "F"})) {
            support::fire_command(context, "view.focus", core::json::object({{"entity", guid}}));
        }
        if (view_placement::has_camera(context, entity)) {
            draw_camera_action(context, camera, entity);
        }
        if (!scene.tree().parent_of(entity).is_null() && kit::menu_item("move_to_root", {.label = "Move to root"})) {
            support::fire_command(
              context,
              "entity.set_parent",
              core::json::object({{"entity", guid}, {"parent", nullptr}})
            );
        }
        kit::menu_separator();
        if (kit::menu_item("delete", {
            .label = "Delete", .shortcut = "Del", .emphasis = kit::tone::ERR, .enabled = !protectedRoot
        })) {
            destroy_selection(context, target);
        }
        return result;
    }
}
