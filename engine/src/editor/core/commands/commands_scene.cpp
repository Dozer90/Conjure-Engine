#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"
#include "editor/core/scene_autosave.h"

#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/reflection_path.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/hash.h"
#include "conjure/core/string_utils.h"
#include "conjure/scene/scene_manager.h"
#include "engine/scene_gravity.h"
#include "conjure/scene/scene_serializer.h"

#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// scene.* (docs/design/04_editor.md 4.4): new, open, save, close, info, query, hierarchy and settings.

namespace conjure::editor::support {

    void register_scene_file(editor_context &context, std::string_view path) {
        assets::asset_database *database = context.asset_database();
        if (database == nullptr || database->find_by_path(path).has_value()) {
            return;
        }
        const core::result<assets::asset_id> added = database->add_file(path);
        if (!added.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "scene file '{}' was not registered as an asset: {}",
              path,
              added.get_error().message()
            );
            return;
        }
        if (context.engine_context().jobs == nullptr) {
            return;
        }
        const std::array<assets::asset_id, 1> ids = {added.value()};
        const core::result<assets::import_report> imported = database->import(ids, *context.engine_context().jobs);
        // The scene file itself is saved; only its asset record lags behind, so this is worth a warning, not a
        // failed save.
        if (!imported.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "scene file '{}' was registered but its import failed: {}",
              path,
              imported.get_error().message()
            );
            return;
        }
        if (imported.value().sourcesFailed > 0) {
            const std::vector<assets::import_failure> &failures = imported.value().failures;
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "scene file '{}' was registered but its import failed: {}",
              path,
              failures.empty() ? std::string_view("no reason given") : std::string_view(failures.front().message)
            );
        }
    }

    namespace {
        constexpr u32 MAX_HIERARCHY_DEPTH_ARG = 64;

        /// <summary>
        /// INVALID_ARGS for a path argument that normalise_scene_path() cannot turn into a scene path inside a
        /// mount.
        /// </summary>
        core::error not_a_scene_path(std::string_view pathText) {
            return invalid_args(std::format("args.path: '{}' is not a scene path inside a mount", pathText));
        }

        core::result<command_outcome> scene_new(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            const std::string_view pathText = string_or(invocation.args, "path", "");
            const std::string path = editor_context::normalise_scene_path(pathText);
            if (path.empty() && !core::str::trim(pathText).empty()) {
                return not_a_scene_path(pathText);
            }
            // Keep interrupted clients and their labels across a change of scene (F509).
            CONJURE_TRY(require_no_transaction(invocation, "scene.new"));
            CONJURE_TRY(require_clean_or_discard(invocation));
            context.scene_manager().unload_all();
            auto settings = context.scene().settings();
            if (settings.erase(engine::detail::SCENE_GRAVITY)) {
                context.scene().set_settings(std::move(settings));
            }
            context.scene().set_name(name);
            context.undo().start_new();
            context.selection().clear();
            context.set_scene_state(true, path);
            context.events().emit(editor_event::SCENE_LOADED, core::json::object({{"path", path}, {"name", name}}));
            command_outcome outcome = {};
            outcome.label = std::format("New scene '{}'", name);
            outcome.result = core::json::object({{"path", path}, {"name", name}});
            return outcome;
        }

        core::result<command_outcome> scene_open(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            const std::string path = editor_context::normalise_scene_path(pathText);
            if (path.empty()) {
                return not_a_scene_path(pathText);
            }
            if (!context.filesystem().exists(path)) {
                // A file that is not there, not an asset reference that failed to resolve: scene.open reads the
                // file system, so a scene the database has not registered yet opens too.
                return path_not_found(std::format("no scene file at '{}'", path));
            }
            CONJURE_TRY(require_no_transaction(invocation, "scene.open"));
            CONJURE_TRY(require_clean_or_discard(invocation));
            const core::result<scene::scene_id> loaded =
              context.scene_manager().load_file(
                context.filesystem(),
                path,
                scene::load_mode::REPLACE,
                scene::older_scenes::TIED
              );
            if (!loaded.has_value()) {
                // The path argument named an existing file, so a malformed, too deep or too new scene is a fault
                // of the file's content (IO_ERROR), not of the request (INVALID_ARGS).
                protocol_error_code code = classify_error(loaded.get_error());
                if (code == protocol_error_code::INVALID_ARGS) {
                    code = protocol_error_code::IO_ERROR;
                }
                return core::make_error(
                  code,
                  std::format("cannot load '{}': {}", path, loaded.get_error().to_string())
                );
            }
            context.undo().start_new();
            context.selection().clear();
            context.set_scene_state(true, path);
            context.events().emit(
              editor_event::SCENE_LOADED,
              core::json::object({{"path", path}, {"name", std::string(context.scene().name())}})
            );
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"path", path},
              {"name", std::string(context.scene().name())},
              {"entityCount", context.world().entity_count()},
            });
            return outcome;
        }

        core::result<void> save_to(editor_context &context, std::string &path) {
            auto *autosave = scene_autosave::get(context);
            std::optional<std::pair<u64, u64>> written = std::nullopt;     // the digest and size of the text
            if (autosave && autosave->recovered()) {
                CONJURE_TRY(autosave->save_recovered(context, path));
            } else {
                CONJURE_TRY(prepare_asset_write(context, path));
                // The text says what the entities show and what the scene's text kept beside them. What stays
                // beside the scene from now on is kept only once the file holds that text.
                std::shared_ptr<const scene::scene_text> kept = nullptr;
                const core::result<std::string> text = context.write_scene(&kept);
                if (!text.has_value()) {
                    return io_error(std::format("cannot save '{}': {}", path, text.get_error().message()));
                }
                const core::result<void> saved =
                  context.filesystem().write_file_atomic(path, std::as_bytes(std::span(text.value())));
                if (!saved.has_value()) {
                    return io_error(std::format("cannot save '{}': {}", path, saved.get_error().message()));
                }
                context.keep_scene_text(std::move(kept));
                const std::span<const std::byte> bytes = std::as_bytes(std::span(text.value()));
                written = std::pair<u64, u64>(core::hash::fnv1a64(bytes), bytes.size());
            }
            register_scene_file(context, path);
            set_first_startup_scene(context, path);
            release_unreferenced_assets(context);
            const bool renamed = path != context.scene_path();
            context.set_scene_path(path);
            context.undo().mark_saved();
            if (written.has_value()) {
                // The file is the person's from here on: History never writes a step's record of it over it.
                context.note_scene_saved(path, written->first, written->second);
            }
            if (renamed) {
                scene_autosave::set_loaded_path(context, path);
            }
            if (autosave) {
                autosave->reset_scene(context);
            }
            return core::result<void>::success();
        }

        core::result<command_outcome> scene_save(command_invocation &invocation) {
            editor_context &context = invocation.context;
            if (context.scene_path().empty()) {
                return invalid_args("the scene has no path yet: use scene.save_as");
            }
            std::string path = context.scene_path();
            CONJURE_TRY(save_to(context, path));
            command_outcome outcome = {};
            outcome.label = "Save scene";
            outcome.result = core::json::object({{"path", path}});
            return outcome;
        }

        core::result<command_outcome> scene_save_as(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            std::string path = editor_context::normalise_scene_path(pathText);
            if (path.empty()) {
                return not_a_scene_path(pathText);
            }
            CONJURE_TRY(save_to(context, path));
            command_outcome outcome = {};
            outcome.label = "Save scene as";
            outcome.result = core::json::object({{"path", path}});
            return outcome;
        }

        core::result<command_outcome> scene_close(command_invocation &invocation) {
            editor_context &context = invocation.context;
            if (!context.has_scene()) {
                return core::make_error(protocol_error_code::SCENE_NOT_OPEN, "no scene is open");
            }
            CONJURE_TRY(require_no_transaction(invocation, "scene.close"));
            CONJURE_TRY(require_clean_or_discard(invocation));
            context.scene_manager().unload_all();
            context.undo().start_new();
            context.selection().clear();
            context.set_scene_state(false, "");
            command_outcome outcome = {};
            outcome.result = core::json::object({{"closed", true}});
            return outcome;
        }

        // Match Scene.ActivePath. An additive load leaves the oldest record active. After an unload,
        // the world's name can still belong to the scene that left, so take both fields from one record.
        core::json::document playing_scene(editor_context &context) {
            const auto loaded = context.scene_manager().loaded_scenes();
            if (loaded.empty()) {
                return core::json::object({{"path", ""}, {"name", ""}});
            }
            const auto &active = loaded.front();
            std::string path = active.path;
            if (path.empty() && !active.asset.is_null()) {
                const auto *database = context.asset_database();
                if (database != nullptr) {
                    path = database->asset_path_of(active.asset).value_or("");
                }
                if (path.empty()) {
                    path = active.asset.to_string();
                }
            }
            return core::json::object({{"path", path}, {"name", active.name}});
        }

        core::result<command_outcome> scene_info(command_invocation &invocation) {
            editor_context &context = invocation.context;
            const scene::scene &scene = context.scene();
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"path", std::string_view(context.scene_path())},
              {"name", std::string(scene.name())},
              {"entityCount", scene.world().entity_count()},
              {"rootCount", scene.roots().size()},
              {"structureVersion", scene.structure_version()},
              {"dirty", context.scene_dirty()},
              {"revision", context.revision()},
              {"settings", scene.settings()},
            });
            if (!context.play().is_editing()) {
                outcome.result.set("playing", playing_scene(context));
            }
            return outcome;
        }

        core::result<std::vector<ecs::component_id>> resolve_types(
          command_invocation &invocation,
          const core::json::value &names
        ) {
            std::vector<ecs::component_id> ids = {};
            if (!names.is_valid()) {
                return ids;
            }
            for (const core::json::value name : names) {
                CONJURE_TRY_ASSIGN(
                  const ecs::component_id id,
                  access::resolve_component_type(
                    invocation.context.components(),
                    name.as_string(),
                    &invocation.errorDetails
                  )
                );
                ids.push_back(id);
            }
            return ids;
        }

        core::result<command_outcome> scene_query(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            const ecs::world &world = scene.world();
            CONJURE_TRY_ASSIGN(
              const std::vector<ecs::component_id> with,
              resolve_types(invocation, invocation.args["with"])
            );
            CONJURE_TRY_ASSIGN(
              const std::vector<ecs::component_id> without,
              resolve_types(invocation, invocation.args["without"])
            );
            CONJURE_TRY_ASSIGN(const u32 limit, u32_or(invocation.args, "limit", 1000));
            CONJURE_TRY_ASSIGN(const u32 offset, u32_or(invocation.args, "offset", 0));

            struct field_request {
                std::string path = "";
                ecs::component_id component = {};
                field_ref reference = {};
            };
            std::vector<field_request> fields = {};
            for (const core::json::value pathValue : invocation.args["fields"]) {
                CONJURE_TRY_ASSIGN(const reflection_path path, reflection_path::parse(pathValue.as_string()));
                CONJURE_TRY_ASSIGN(
                  const ecs::component_id id,
                  access::resolve_component_type(context.components(), path.component(), &invocation.errorDetails)
                );
                CONJURE_TRY_ASSIGN(field_ref reference, path.resolve(access::reflection_of(context.components(), id)));
                fields.push_back(field_request{std::string(pathValue.as_string()), id, std::move(reference)});
            }

            std::vector<ecs::entity> ordered = {};
            scene::scene_serializer::collect_hierarchy_order(scene, ordered);
            core::json::document rows = core::json::document::array();
            u32 total = 0;
            for (const ecs::entity entity : ordered) {
                bool matches = true;
                for (const ecs::component_id id : with) {
                    if (!world.has_raw(entity, id)) {
                        matches = false;
                        break;
                    }
                }
                for (const ecs::component_id id : without) {
                    if (matches && world.has_raw(entity, id)) {
                        matches = false;
                        break;
                    }
                }
                if (!matches) {
                    continue;
                }
                ++total;
                if (total <= offset || rows.root().size() >= limit) {
                    continue;
                }
                core::json::document row = entity_summary(scene, entity);
                core::json::document values = core::json::document::object();
                for (const field_request &field : fields) {
                    if (!world.has_raw(entity, field.component)) {
                        values.set_null(field.path);
                        continue;
                    }
                    core::result<core::json::document> component = access::read_component(
                      scene,
                      entity,
                      field.component
                    );
                    if (!component.has_value()) {
                        values.set_null(field.path);
                        continue;
                    }
                    core::result<core::json::document> value = read_at(component.value().root(), field.reference);
                    if (value.has_value()) {
                        values.set(field.path, value.value());
                    } else {
                        values.set_null(field.path);
                    }
                }
                row.set("fields", values);
                rows.push_back(row);
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({{"rows", rows}, {"total", total}});
            return outcome;
        }

        core::json::document describe_node(scene::scene &scene, ecs::entity entity, u32 depth, u32 maxDepth) {
            core::json::document node = entity_summary(scene, entity);
            node.set("enabled", scene.is_enabled(entity));
            core::json::document children = core::json::document::array();
            if (depth < maxDepth) {
                for (const ecs::entity child : scene.tree().children_of(entity)) {
                    children.push_back(describe_node(scene, child, depth + 1, maxDepth));
                }
            }
            node.set("children", children);
            node.set("childCount", scene.tree().children_of(entity).size());
            return node;
        }

        core::result<command_outcome> scene_get_hierarchy(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(u32 depth, u32_or(invocation.args, "depth", MAX_HIERARCHY_DEPTH_ARG));
            depth = std::min(depth, MAX_HIERARCHY_DEPTH_ARG);
            core::json::document roots = core::json::document::array();
            if (invocation.args.contains("root")) {
                CONJURE_TRY_ASSIGN(const ecs::entity root, resolve_entity(invocation, invocation.args["root"]));
                roots.push_back(describe_node(scene, root, 0, depth));
            } else {
                for (const scene::root_entry &root : scene.roots()) {
                    roots.push_back(describe_node(scene, root.entity, 0, depth));
                }
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({{"roots", roots}, {"entityCount", scene.world().entity_count()}});
            return outcome;
        }

        core::result<command_outcome> scene_set_settings(command_invocation &invocation) {
            editor_context &context = invocation.context;
            const core::json::value settings = invocation.args["settings"];
            if (!settings.is_object()) {
                return invalid_args("args.settings: expected an object");
            }
            core::json::document previous = context.scene().settings();
            core::json::document next = bool_or(invocation.args, "replace", false)
              ? core::json::document::from_value(settings)
              : previous;
            if (!bool_or(invocation.args, "replace", false) && !next.merge_patch(settings)) {
                return internal("merging the scene settings failed");
            }
            const auto gravity = next.root()[engine::detail::SCENE_GRAVITY];
            if (!invocation.takingBack && settings.contains(engine::detail::SCENE_GRAVITY) && gravity.is_valid()
              && !engine::detail::scene_gravity(gravity).has_value()) {
                return invalid_args("conjure.physics.gravity needs three numbers with magnitude at most 1000 m/s²");
            }
            context.set_scene_settings(std::move(next));
            command_outcome outcome = {};
            outcome.label = "Scene settings";
            outcome.result = core::json::object({{"settings", context.scene().settings()}});
            outcome.inverse = command_inverse{"scene.set_settings", core::json::object({
              {"settings", previous},
              {"replace", true},
            })};
            return outcome;
        }
    }

    void register_scene_commands(command_registry &registry) {
        add_command(
          registry,
          make_command(
            "scene.new",
            "Create Scene",
            "Replaces the open scene with an empty one. A scene with unsaved changes is refused unless discard is "
            "true, which drops them.",
            R"({"type":"object","properties":{"name":{"type":"string"},"path":{"type":"string"},)"
            R"("discard":{"type":"boolean"}},"required":["name"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"name":{"type":"string"}}})",
            command_flags::MUTATES | command_flags::NO_UNDO | command_flags::REQUIRES_PROJECT |
              command_flags::EDITING_ONLY |
              command_flags::NOT_IN_BATCH,
            &scene_new
          )
        );
        add_command(
          registry,
          make_command(
            "scene.open",
            "Open Scene",
            "Loads a scene file (asset path or path relative to assets://) in place of the open one. A scene with "
            "unsaved changes is refused unless discard is true, which drops them.",
            R"({"type":"object","properties":{"path":{"type":"string"},"discard":{"type":"boolean"}},)"
            R"("required":["path"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"entityCount":{"type":"integer"}}})",
            command_flags::REQUIRES_PROJECT | command_flags::EDITING_ONLY | command_flags::NOT_IN_BATCH,
            &scene_open
          )
        );
        add_command(
          registry,
          make_command(
            "scene.save",
            "Save Scene",
            "Writes the open scene to its path. Editing state only: while playing, the scene holds the play "
            "session's state, which play.stop discards. A scene whose path is in the engine's or a module's "
            "read-only content is READ_ONLY_MOUNT. The first saved scene in the project's assets becomes the "
            "startup scene if none is set. A project file that can't be written warns and leaves the scene saved.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"path":{"type":"string"}}})",
            command_flags::MUTATES | command_flags::NO_UNDO | command_flags::REQUIRES_SCENE |
              command_flags::EDITING_ONLY,
            &scene_save
          )
        );
        add_command(
          registry,
          make_command(
            "scene.save_as",
            "Save Scene As",
            "Writes the open scene to a new path, which becomes its path. Editing state only, like scene.save. A "
            "path in the engine's or a module's read-only content is READ_ONLY_MOUNT. The same startup scene "
            "rule as scene.save applies.",
            R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"]})",
            R"({"type":"object","properties":{"path":{"type":"string"}}})",
            command_flags::MUTATES | command_flags::NO_UNDO | command_flags::REQUIRES_SCENE |
              command_flags::EDITING_ONLY,
            &scene_save_as
          )
        );
        add_command(
          registry,
          make_command(
            "scene.close",
            "Close Scene",
            "Closes the open scene (discard: true drops unsaved changes).",
            R"({"type":"object","properties":{"discard":{"type":"boolean"}}})",
            R"({"type":"object","properties":{"closed":{"type":"boolean"}}})",
            command_flags::EDITING_ONLY | command_flags::NOT_IN_BATCH,
            &scene_close
          )
        );
        add_command(
          registry,
          make_command(
            "scene.info",
            "Get Scene Details",
            "The path is the file open for editing. During Play, including a pause, playing gives the active "
            "game scene's path and name, both empty if no scene is loaded. Also reports the scene name, "
            "entity count, structure version, dirty flag, and settings.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"path":{"type":"string"},"playing":{"type":"object",)"
            R"("properties":{"path":{"type":"string"},"name":{"type":"string"}},"required":["path","name"]}},)"
            R"("additionalProperties":true})",
            command_flags::REQUIRES_SCENE | command_flags::READ_ONLY,
            &scene_info
          )
        );
        add_command(
          registry,
          make_command(
            "scene.query",
            "Find Entities by Component",
            "Entities carrying every 'with' type and none of the 'without' types, with the asked field values.",
            R"({"type":"object","properties":{"with":{"type":"array","items":{"type":"string"}},)"
            R"("without":{"type":"array","items":{"type":"string"}},"fields":{"type":"array",)"
            R"("items":{"type":"string"}},)"
            R"("limit":{"type":"integer","minimum":1},"offset":{"type":"integer","minimum":0}}})",
            R"({"type":"object","properties":{"rows":{"type":"array"},"total":{"type":"integer"}}})",
            command_flags::REQUIRES_SCENE | command_flags::READ_ONLY,
            &scene_query
          )
        );
        add_command(
          registry,
          make_command(
            "scene.get_hierarchy",
            "Get Scene Hierarchy",
            "The scene tree as nested {guid, name, children} nodes.",
            R"({"type":"object","properties":{"root":{"type":"string"},"depth":{"type":"integer","minimum":0}}})",
            R"({"type":"object","properties":{"roots":{"type":"array"},"entityCount":{"type":"integer"}}})",
            command_flags::REQUIRES_SCENE | command_flags::READ_ONLY,
            &scene_get_hierarchy
          )
        );
        add_command(
          registry,
          make_command(
            "scene.set_settings",
            "Change Scene Settings",
            "Merges members into the scene settings (ambient, gravity, ...).",
            R"({"type":"object","properties":{"settings":{"type":"object","additionalProperties":true},)"
            R"("replace":{"type":"boolean"}},"required":["settings"]})",
            R"({"type":"object","properties":{"settings":{"type":"object","additionalProperties":true},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &scene_set_settings
          )
        );
    }
}
