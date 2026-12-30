#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"

#include "conjure/editor/entity_ref.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/reflection_path.h"

#include "conjure/core/string_id.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_host.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// play.* (docs/design/04_editor.md 3.7, D9): the play controller does the work; the commands only map
// arguments and answer with describe(). play.persist / play.unpersist / play.persisted manage the pins of
// play-mode persist (D16, 3.13); play.stop applies them and answers what it applied.

namespace conjure::editor::support {

    void script_availability::describe(core::json::document &result) const {
        result.set("scriptHost", host);
        result.set("nonRunningScripts", nonRunning);
    }

    namespace {
        // The script store also holds sets in undo archives. Count only attachments in the live world.
        template <typename Component, typename Visit>
        void visit_script_holders(const ecs::world &world, ecs::component_id id, const Visit &visit) {
            for (const ecs::archetype *owner : world.archetypes()) {
                if (!owner->has(id)) {
                    continue;
                }
                for (u32 chunk = 0; chunk < owner->chunk_count(); ++chunk) {
                    const auto *column = static_cast<const Component *>(owner->chunk_column(chunk, id));
                    const u32 count = owner->chunk_entity_count(chunk);
                    for (u32 row = 0; row < count; ++row) {
                        visit(column[row]);
                    }
                }
            }
        }

        // Without a runtime the archive reader preserves the entire script component as unknown JSON.
        script_availability unresolved_scripts(const ecs::world &world) {
            constexpr std::string_view SCRIPT_NAME = "conjure.scripting.script_component";
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            static_assert(SCRIPT_NAME == scripting::SCRIPT_COMPONENT_NAME);
#endif
            script_availability result = {};
            const auto id = world.registry().find(core::string_id(ecs::UNRESOLVED_COMPONENTS_NAME));
            visit_script_holders<ecs::unresolved_components>(world, id, [&](const auto &saved) {
                for (const auto &entry : saved.entries) {
                    if (entry.name != SCRIPT_NAME) {
                        continue;
                    }
                    const auto component = core::json::document::parse(entry.json);
                    if (!component.has_value()) {
                        continue;
                    }
                    const auto scripts = component.value().root()["scripts"];
                    if (scripts.is_array()) {
                        result.nonRunning += scripts.size();
                    }
                }
            });
            return result;
        }
    }

    script_availability check_scripts(editor_context &context) {
        if (context.engine().context().world == nullptr) {
            return {};
        }
        const ecs::world &world = context.world();
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        const scripting::script_runtime *runtime = context.scripting();
        if (runtime == nullptr || runtime->world() != &world || !runtime->script_component_id().is_valid()) {
            return unresolved_scripts(world);
        }
        script_availability result = {};
        result.host = scripting::to_string(runtime->backend());
        const ecs::component_id id = runtime->script_component_id();
        // A deliberately selected null host can be ready and know classes, but cannot execute game code.
        const bool runs = runtime->backend() == scripting::script_backend::DOTNET && context.can_run_scripts() &&
          runtime->is_assembly_loaded();
        visit_script_holders<scripting::script_component>(world, id, [&](const auto &component) {
            const scripting::script_set *set = runtime->store().find(component.setHandle);
            if (set == nullptr) {
                return;
            }
            for (const scripting::script_entry &entry : set->entries) {
                if (!runs || runtime->classes().find(entry.classHash) == nullptr) {
                    ++result.nonRunning;
                }
            }
        });
        return result;
#else
        return unresolved_scripts(world);
#endif
    }

    namespace {
        core::result<command_outcome> play_start(command_invocation &invocation) {
            script_availability scripts = {};
            const auto preflight = [&invocation, &scripts]() -> core::result<void> {
                scripts = check_scripts(invocation.context);
                if (bool_or(invocation.args, "requireScripts", false) && scripts.nonRunning != 0) {
                    scripts.describe(invocation.errorDetails);
                    return not_available(std::format(
                      "play.start: {} script(s) cannot run with host {}. Check the .NET host and loaded classes.",
                      scripts.nonRunning,
                      scripts.host
                    ));
                }
                return core::result<void>::success();
            };
            release_unreferenced_assets(invocation.context);
            auto &play = invocation.context.play();
            std::optional<core::json::document> placed = {};
            if (bool_or(invocation.args, "fromHere", false)) {
                CONJURE_TRY_ASSIGN(placed, play.start_from_here(preflight));
            } else {
                CONJURE_TRY(play.start_checked(preflight));
            }
            command_outcome outcome = {};
            outcome.result = play.describe();
            if (placed) {
                outcome.result.set("placed", *placed);
            }
            scripts.describe(outcome.result);
            return outcome;
        }

        core::result<command_outcome> play_stop(command_invocation &invocation) {
            play_controller &play = invocation.context.play();
            // Read before the stop: it moves the kept file edits into the undo stack.
            const usize fileChanges = play.kept_file_edits();
            CONJURE_TRY(play.stop(play_stop_mode::APPLY_PINS));
            command_outcome outcome = {};
            outcome.result = play.describe();
            outcome.result.set("fileChanges", fileChanges);
            const core::json::document persisted = play.last_persist_report().to_json();
            for (const core::json::member member : persisted.root().members()) {
                outcome.result.set(member.key, member.item);
            }
            return outcome;
        }

        core::result<command_outcome> play_pause(command_invocation &invocation) {
            CONJURE_TRY(invocation.context.play().pause());
            command_outcome outcome = {};
            outcome.result = invocation.context.play().describe();
            return outcome;
        }

        core::result<command_outcome> play_resume(command_invocation &invocation) {
            CONJURE_TRY(invocation.context.play().resume());
            command_outcome outcome = {};
            outcome.result = invocation.context.play().describe();
            return outcome;
        }

        core::result<command_outcome> play_step(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const u32 fixedSteps, u32_or(invocation.args, "fixedSteps", 1));
            if (fixedSteps == 0 || fixedSteps > engine::MAX_SCALED_FIXED_STEPS) {
                return invalid_args(
                  std::format("args.fixedSteps: expected 1..{}", engine::MAX_SCALED_FIXED_STEPS)
                );
            }
            CONJURE_TRY(invocation.context.play().step(fixedSteps, invocation.reply));
            return command_outcome{};
        }

        core::result<command_outcome> play_state(command_invocation &invocation) {
            command_outcome outcome = {};
            outcome.result = invocation.context.play().describe();
            return outcome;
        }

        /// <summary>
        /// The pins as a JSON array (the persist.changed event carries the same).
        /// </summary>
        [[nodiscard]] core::json::document pin_list(const play_controller &play) {
            core::json::document entries = core::json::document::array();
            for (const persist_entry &entry : play.persisted().entries()) {
                entries.push_back(to_json(entry));
            }
            return entries;
        }

        core::result<command_outcome> play_persist(command_invocation &invocation) {
            persist_request request = {};
            CONJURE_TRY_ASSIGN(request.entity, resolve_entity(invocation, invocation.args["entity"]));
            request.component = std::string(string_or(invocation.args, "component", ""));
            request.path = std::string(string_or(invocation.args, "path", ""));
            request.children = bool_or(invocation.args, "children", false);
            request.clientId = invocation.clientId;
            play_controller &play = invocation.context.play();
            CONJURE_TRY_ASSIGN(const persist_pin_result pinned, play.pin(request));
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"entries", pin_list(play)},
              {"entry", to_json(pinned.entry)},
              {"added", pinned.added},
              {"promoted", pinned.promoted},
              {"subsumed", pinned.subsumed},
            });
            return outcome;
        }

        core::result<command_outcome> play_unpersist(command_invocation &invocation) {
            persist_unpin_request request = {};
            const core::json::value entity = invocation.args["entity"];
            if (entity.is_string()) {
                // A guid names a pin even when its entity was destroyed during play; a path needs a live entity.
                request.entity = core::uuid::parse(entity.as_string());
                if (!request.entity.has_value()) {
                    CONJURE_TRY_ASSIGN(const ecs::entity resolved, resolve_entity(invocation, entity));
                    CONJURE_TRY_ASSIGN(request.entity, entity_ref::guid_of(invocation.context.scene(), resolved));
                }
            }
            request.component = std::string(string_or(invocation.args, "component", ""));
            request.path = std::string(string_or(invocation.args, "path", ""));
            request.all = bool_or(invocation.args, "all", false);
            play_controller &play = invocation.context.play();
            CONJURE_TRY_ASSIGN(const usize removed, play.unpin(request));
            command_outcome outcome = {};
            outcome.result = core::json::object({{"entries", pin_list(play)}, {"removed", removed}});
            return outcome;
        }

        /// <summary>
        /// The pinned value of a FIELD or COMPONENT pin inside a component's JSON; null when there is none.
        /// </summary>
        [[nodiscard]] core::json::document pinned_part(
          const core::result<core::json::document> &component,
          const persist_entry &entry
        ) {
            if (!component.has_value()) {
                return core::json::document::from_value(core::json::value());
            }
            if (entry.scope == persist_scope::COMPONENT) {
                return component.value();
            }
            field_ref reference = {};
            reference.pointer = entry.pointer;
            reference.path = entry.path;
            core::result<core::json::document> field = read_at(component.value().root(), reference);
            if (!field.has_value()) {
                return core::json::document::from_value(core::json::value());
            }
            return std::move(field).value();
        }

        core::result<command_outcome> play_persisted(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            play_controller &play = context.play();
            const scene::scene_snapshot *snapshot = play.snapshot();
            core::json::document entries = core::json::document::array();
            for (const persist_entry &entry : play.persisted().entries()) {
                core::json::document item = to_json(entry);
                const ecs::entity entity = scene.find_guid(entry.entity);
                item.set("name", entity.is_null() ? std::string() : scene.name_of(entity).to_string());
                item.set("alive", !entity.is_null());
                item.set("inSnapshot", snapshot != nullptr && snapshot->contains(entry.entity));
                // Who changed what it keeps last in play: a command's origin, the game, or none (play_edit_log.h).
                item.set("changedBy", to_string(play.changed_by(entry)));
                if (entry.scope == persist_scope::ENTITY) {
                    item.set_null("current");
                    item.set_null("before");
                    entries.push_back(item);
                    continue;
                }
                const ecs::component_id id = context.components().find(core::string_id(entry.component));
                core::result<core::json::document> live = core::make_error(
                  protocol_error_code::ENTITY_NOT_FOUND,
                  "the entity is gone"
                );
                if (!entity.is_null() && id.is_valid()) {
                    live = access::read_component(scene, entity, id);
                }
                core::result<core::json::document> before = play.snapshot_component_json(entry.entity, entry.component);
                // A running script's "started" and "created" flags are runtime state, not values play changed: the
                // snapshot's form never carries them, and the value play.stop keeps drops them too.
                if (live.has_value()) {
                    strip_script_runtime_state(entry.component, live.value());
                }
                if (before.has_value()) {
                    strip_script_runtime_state(entry.component, before.value());
                }
                if (const auto enabled = play.pin_enabled(entry, false)) {
                    item.set("enabled", *enabled);
                }
                if (const auto enabled = play.pin_enabled(entry, true)) {
                    item.set("beforeEnabled", *enabled);
                }
                item.set("current", pinned_part(live, entry));
                item.set("before", entry.play_only_script() ? core::json::document::from_value(core::json::value()) :
                  pinned_part(before, entry.at_start()));
                entries.push_back(item);
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({{"entries", entries}});
            return outcome;
        }
    }

    void register_play_commands(command_registry &registry) {
        // The simulation clocks belong to the play session (play_controller.h); profiler.frame_stats reports the
        // engine's clocks under two of the same names.
        const std::string stateProperties =
          R"("state":{"type":"string","enum":["editing","playing","paused"]},)"
          R"("frame":{"type":"integer","description":"the engine frame, engine_time.frameIndex"},)"
          R"("simulationFrame":{"type":"integer","description":"frames simulated in this play session"},)"
          R"("simulationTime":{"type":"number","description":"simulated seconds of this play session: fixed )"
          R"(steps only, so it stops while paused"},)"
          R"("fixedStepIndex":{"type":"integer","description":"fixed steps run in this play session"})";
        const std::string stateDescription =
          R"("description":"play.start sets the session clocks to 0; while editing they keep the values of the )"
          R"(session that ended last")";
        const std::string stateSchema = std::format(
          R"({{"type":"object","properties":{{{}}},{}}})",
          stateProperties,
          stateDescription
        );
        const std::string skippedSchema =
          R"({"type":"array","description":"pins whose value was not applied","items":{"type":"object",)"
          R"("properties":{"entity":{"type":"string"},"component":{"type":"string"},"path":{"type":"string"},)"
          R"("reason":{"type":"string","description":"ENTITY_DESTROYED, COMPONENT_REMOVED, PATH_NOT_FOUND, )"
          R"(REFERENCE_NOT_PERSISTED, RESTORE_FAILED or the error code of the command that failed"},)"
          R"("message":{"type":"string"}}}})";
        // play.stop adds the file changes of the session it ended (D21) and what it did with the pins (D16).
        const std::string stopSchema = std::format(
          R"({{"type":"object","properties":{{{},"fileChanges":{{"type":"integer","description":"on_disk )"
          R"(commands that ran in the ended play session; when not 0 they are now the undo entry '{}'"}},)"
          R"("applied":{{"type":"integer","description":"pins whose value play.stop applied"}},)"
          R"("skipped":{},"undoLabel":{{"type":"string","description":"the undo entry of the applied pins, )"
          R"('Persist from play (N)'; empty when nothing changed"}}}},{}}})",
          stateProperties,
          play_controller::FILE_EDITS_LABEL,
          skippedSchema,
          stateDescription
        );
        const std::string entrySchema =
          R"({"type":"object","properties":{"entity":{"type":"string"},)"
          R"("scope":{"type":"string","enum":["field","component","entity"]},)"
          R"("component":{"type":"string","description":"registered name; empty for an entity pin"},)"
          R"("path":{"type":"string","description":"field pins: the path, the registered name first"},)"
          R"("children":{"type":"boolean"},"clientId":{"type":"integer","description":"who pinned it, 0 = the UI"},)"
          R"("pinnedAtFrame":{"type":"integer"}}})";
        const std::string listSchema = std::format(R"({{"type":"array","items":{}}})", entrySchema);
        add_command(
          registry,
          make_command(
            "play.start",
            "Start Play",
            "Snapshots the scene and runs the simulation (EDITING -> PLAYING); the undo stack is frozen until "
            "play.stop: a scene edit is executed without being recorded, an on_disk command (a file change) is kept "
            "for play.stop. Starts the game UI first (the project's ui.registry; its STARTUP instances exist before "
            "any OnCreate); a registry that names no asset answers ASSET_NOT_FOUND and one that cannot be read or is "
            "not a registry answers IO_ERROR, the editor still editing. play.stop stops the game UI after OnDestroy. "
            "With the .NET script host it answers BUSY while a script.compile runs and STALE_STATE, naming the files, "
            "when the scripts changed since they were compiled or the build was not loaded. Without a .NET SDK and "
            "without loaded scripts it starts without them and says so in the log. requireScripts refuses with "
            "NOT_AVAILABLE before Play if any attachment lacks a working .NET host or class. The count is taken "
            "before callbacks run. fromHere (default false) places the selected or only active Character Controller "
            "where the Scene view aims. Without one, select one dynamic Rigid Body with a solid collider and no "
            "joints to start it there in its own rotation. Otherwise the game camera starts there. Returns placed "
            "with kind character, rigid_body or camera. An ambiguous or unsafe start refuses Play. Stop restores "
            "the original unless you pin changes.",
            R"({"type":"object","properties":{"requireScripts":{"type":"boolean"},"fromHere":{"type":"boolean"}}})",
            std::format(
              R"({{"type":"object","properties":{{{},"scriptHost":{{"type":"string"}},)"
              R"("nonRunningScripts":{{"type":"integer"}},"placed":{{"type":"object","properties":{{)"
              R"("guid":{{"type":"string"}},"name":{{"type":"string"}},"kind":{{"type":"string"}}}}}}}},{}}})",
              stateProperties,
              stateDescription
            ),
            command_flags::REQUIRES_SCENE | command_flags::EDITING_ONLY | command_flags::NOT_IN_BATCH |
              command_flags::RUNS_PROJECT_CODE,
            &play_start
          )
        );
        add_command(
          registry,
          make_command(
            "play.stop",
            "Stop Play",
            "Stops the simulation and restores the scene snapshot taken by play.start (guids preserved), which "
            "discards the scene edits made while playing. The file changes made while playing (on_disk commands) "
            "stay on disk and become one undo entry, 'File changes during play'; fileChanges counts them. The values "
            "pinned with play.persist are read before the restore and applied after it as one more undo entry, "
            "undoLabel; applied counts them and skipped says why the others were not. A script's anti-aliasing "
            "override (Rendering.AntiAliasing) ends with the session.",
            std::string(EMPTY_SCHEMA),
            stopSchema,
            command_flags::REQUIRES_SCENE | command_flags::PLAYING_ONLY | command_flags::NOT_IN_BATCH,
            &play_stop
          )
        );
        add_command(
          registry,
          make_command(
            "play.pause",
            "Pause Play",
            "PLAYING -> PAUSED: the fixed loop stops, UPDATE systems flagged RUNS_WHILE_PAUSED still run.",
            std::string(EMPTY_SCHEMA),
            stateSchema,
            command_flags::REQUIRES_SCENE | command_flags::PLAYING_ONLY,
            &play_pause
          )
        );
        add_command(
          registry,
          make_command(
            "play.resume",
            "Resume Play",
            "PAUSED -> PLAYING.",
            std::string(EMPTY_SCHEMA),
            stateSchema,
            command_flags::REQUIRES_SCENE | command_flags::PLAYING_ONLY,
            &play_resume
          )
        );
        add_command(
          registry,
          make_command(
            "play.step",
            "Step Forward",
            "PAUSED only: the next frame advances fixedSteps fixed steps of unscaled time at the time scale (at "
            "TimeScale 0.5 four steps run two, a fraction carries to the next play.step, at 0 none run) and answers "
            "once that frame ran.",
            std::format(
              R"({{"type":"object","properties":{{"fixedSteps":{{"type":"integer","minimum":1,"maximum":{}}}}}}})",
              engine::MAX_SCALED_FIXED_STEPS
            ),
            stateSchema,
            command_flags::ASYNC | command_flags::REQUIRES_SCENE | command_flags::PLAYING_ONLY,
            &play_step
          )
        );
        add_command(
          registry,
          make_command(
            "play.state",
            "Get Play State",
            "The play state, engine frame and the clocks of the play session: simulation frames, simulated time "
            "and fixed steps.",
            std::string(EMPTY_SCHEMA),
            stateSchema,
            command_flags::READ_ONLY,
            &play_state
          )
        );
        add_command(
          registry,
          make_command(
            "play.persist",
            "Keep Play Changes",
            "Pins a value so play.stop keeps it (PLAYING or PAUSED): no component and no path pins the entity "
            "(children: its subtree too), a component pins it whole, a path pins one field. The value is read at "
            "play.stop, not now. A pin on an entity created during play is promoted to the entity, one inside a "
            "component added during play to the component (promoted); a pin a wider one covers changes nothing "
            "(added false). Pins are not undoable and end with the play session.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},)"
              R"("component":{{"type":"string","description":"a component type name: pins the whole component"}},)"
              R"("path":{{"type":"string","description":"a property path as component.set takes it: pins one )"
              R"(field"}},"children":{{"type":"boolean","description":"entity pins only: the subtree as well"}}}},)"
              R"("required":["entity"]}})",
              ENTITY_REF_SCHEMA
            ),
            std::format(
              R"({{"type":"object","properties":{{"entries":{},"entry":{},)"
              R"("added":{{"type":"boolean"}},"promoted":{{"type":"boolean"}},)"
              R"("subsumed":{{"type":"integer","description":"narrower pins the new one replaced"}}}}}})",
              listSchema,
              entrySchema
            ),
            command_flags::REQUIRES_SCENE | command_flags::PLAYING_ONLY,
            &play_persist
          )
        );
        add_command(
          registry,
          make_command(
            "play.unpersist",
            "Stop Keeping Play Changes",
            "Removes pins (PLAYING or PAUSED): the entity's entity pin, its pin of a component or of a path, every "
            "pin of the entity with all, or every pin with all alone. Narrower pins a removed one replaced do not "
            "come back.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"component":{{"type":"string"}},)"
              R"("path":{{"type":"string"}},"all":{{"type":"boolean"}}}}}})",
              ENTITY_REF_SCHEMA
            ),
            std::format(
              R"({{"type":"object","properties":{{"entries":{},"removed":{{"type":"integer"}}}}}})",
              listSchema
            ),
            command_flags::REQUIRES_SCENE | command_flags::PLAYING_ONLY,
            &play_unpersist
          )
        );
        add_command(
          registry,
          make_command(
            "play.persisted",
            "List Kept Changes",
            "The pins of the play session (PLAYING or PAUSED) with the entity's name, whether it is alive and existed "
            "before play, who changed what it keeps last in play (changedBy), and for field and component pins the "
            "value now (current) and when play started (before). Switchable component and script section pins also "
            "report enabled and beforeEnabled.",
            std::string(EMPTY_SCHEMA),
            std::format(
              R"({{"type":"object","properties":{{"entries":{{"type":"array","items":{{"type":"object",)"
              R"("properties":{{"entity":{{"type":"string"}},"name":{{"type":"string"}},)"
              R"("scope":{{"type":"string","enum":["field","component","entity"]}},"component":{{"type":"string"}},)"
              R"("path":{{"type":"string"}},"children":{{"type":"boolean"}},"clientId":{{"type":"integer"}},)"
              R"("pinnedAtFrame":{{"type":"integer"}},"alive":{{"type":"boolean"}},)"
              R"("inSnapshot":{{"type":"boolean","description":"false: created during play"}},)"
              R"("changedBy":{{"type":"string","enum":["none","editor","inspector","gizmo","client","game"],)"
              R"("description":"who changed what the pin keeps last in play: the origin of the latest command (the )"
              R"(editor's UI, its Inspector or a gizmo drag, a protocol client) while the value still holds what it )"
              R"(left, else the running game; none while nothing changed it"}},)"
              R"("enabled":{{"type":"boolean"}},"beforeEnabled":{{"type":"boolean"}},)"
              R"("current":{{"description":"the pinned value now; null for entity pins"}},)"
              R"("before":{{"description":"the pinned value when play started; null for entity pins and )"
              R"(entities created during play"}}}}}}}}}}}})"
            ),
            command_flags::REQUIRES_SCENE | command_flags::PLAYING_ONLY,
            &play_persisted
          )
        );
    }
}
