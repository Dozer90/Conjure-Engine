#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"

#include "conjure/core/clock.h"
#include "conjure/core/error.h"
#include "conjure/core/event.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/access_token.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "conjure/editor/undo_stack.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// command_dispatcher.h: the request pipeline of docs/design/04_editor.md 3.3.

using namespace conjure;
using namespace conjure::editor;

namespace {
    protocol_request request_of(std::string_view command, core::json::document args, u32 clientId, i64 id = 1) {
        protocol_request request = {};
        request.id = make_id(id);
        request.command = std::string(command);
        request.args = std::move(args);
        request.clientId = clientId;
        return request;
    }

    /// <summary>
    /// Registers "test.long_work": a command that is exempt from the timeout and leaves its reply in 'parked' for the
    /// case to answer.
    /// </summary>
    void add_long_work(command_registry &registry, const std::shared_ptr<async_reply> &parked) {
        command_descriptor work = {};
        work.name = "test.long_work";
        work.summary = "A stand-in that takes as long as the case wants.";
        work.argsSchema = R"({"type":"object"})";
        work.resultSchema = R"({"type":"object"})";
        work.flags = command_flags::ASYNC;
        work.owner = "test";
        work.handler = [parked](command_invocation &invocation) -> core::result<command_outcome> {
            invocation.reply.exempt_from_timeout();
            *parked = invocation.reply;
            return command_outcome{};
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(work)));
    }

    /// <summary>
    /// Registers "test.note": a mutating command that writes into 'seen' whether each run may go without an undo
    /// record. Its inverse is the command itself.
    /// </summary>
    void add_note(command_registry &registry, const std::shared_ptr<std::vector<bool>> &seen) {
        command_descriptor note = {};
        note.name = "test.note";
        note.summary = "Notes whether the request allows a run without an undo record.";
        note.argsSchema = R"({"type":"object"})";
        note.resultSchema = R"({"type":"object"})";
        note.flags = command_flags::MUTATES;
        note.owner = "test";
        note.handler = [seen](command_invocation &invocation) -> core::result<command_outcome> {
            seen->push_back(invocation.allowUnrecorded);
            command_outcome outcome = {};
            outcome.label = "Note";
            outcome.inverse = command_inverse{"test.note", core::json::document::object()};
            return outcome;
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(note)));
    }

    usize scene_changed_count(const editor_test::headless_editor &editor) {
        usize count = 0;
        for (const protocol_event &event : editor.events()) {
            if (event.name == "scene.changed") {
                ++count;
            }
        }
        return count;
    }

    std::filesystem::path script_file(const editor_test::headless_editor &editor, std::string_view name) {
        return editor.project_directory() / "assets" / "scripts" / std::filesystem::path(std::string(name));
    }

    core::json::document child(std::string_view command, core::json::document args) {
        return core::json::object({{"cmd", command}, {"args", args}});
    }

    /// <summary>
    /// Registers "test.blob" {bytes, grow?, fail?, asBatch?}: a scene edit that adds one to 'value', clears the
    /// selection and whose undo record holds a text of 'bytes'. Its inverse "test.blob_back" takes the one away, fails
    /// when told to, and its own record holds a text of 'grow' bytes. With asBatch the inverse is an editor.batch.
    /// </summary>
    void add_blob(
      command_registry &registry,
      const std::shared_ptr<i64> &value,
      command_flags extra = command_flags::NONE
    ) {
        command_descriptor blob = {};
        blob.name = "test.blob";
        blob.summary = "Adds one, with an undo record of the size asked for.";
        blob.argsSchema = R"({"type":"object","additionalProperties":true})";
        blob.resultSchema = R"({"type":"object"})";
        blob.flags = command_flags::MUTATES | extra;
        blob.owner = "test";
        blob.handler = [value](command_invocation &invocation) -> core::result<command_outcome> {
            ++*value;
            invocation.context.selection().clear();
            const std::string text(static_cast<usize>(invocation.args["bytes"].as_u64()), 'x');
            const core::json::document back = core::json::object({
              {"text", std::string_view(text)},
              {"grow", invocation.args["grow"].as_u64()},
              {"fail", invocation.args["fail"].as_bool()},
            });
            command_outcome outcome = {};
            outcome.label = "Blob";
            outcome.inverse = command_inverse{"test.blob_back", back};
            if (invocation.args["asBatch"].as_bool()) {
                const core::json::document commands = core::json::array({child("test.blob_back", back)});
                outcome.inverse = command_inverse{"editor.batch", core::json::object({{"commands", commands}})};
            }
            return outcome;
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(blob)));

        command_descriptor back = {};
        back.name = "test.blob_back";
        back.summary = "Takes the one of test.blob away.";
        back.argsSchema = R"({"type":"object","additionalProperties":true})";
        back.resultSchema = R"({"type":"object"})";
        back.flags = command_flags::MUTATES;
        back.owner = "test";
        back.handler = [value](command_invocation &invocation) -> core::result<command_outcome> {
            if (invocation.args["fail"].as_bool()) {
                return core::make_error(protocol_error_code::IO_ERROR, "it stays as it is");
            }
            --*value;
            const std::string text(static_cast<usize>(invocation.args["grow"].as_u64()), 'x');
            command_outcome outcome = {};
            outcome.label = "Blob back";
            outcome.inverse = command_inverse{"test.blob", core::json::object({{"text", std::string_view(text)}})};
            return outcome;
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(back)));
    }

    core::json::document blob_of(usize bytes) {
        return core::json::object({{"bytes", bytes}});
    }

    /// <summary>
    /// Sends the request with allowUnrecorded.
    /// </summary>
    protocol_response send_allowed(
      editor_test::headless_editor &editor,
      std::string_view command,
      core::json::document args
    ) {
        protocol_request request = request_of(command, std::move(args), editor.client_id());
        request.allowUnrecorded = true;
        std::optional<protocol_response> response = editor.context().dispatcher().dispatch(request);
        REQUIRE(response.has_value());
        return std::move(*response);
    }

    /// <summary>
    /// Sends the request as the editor's own UI does (client 0).
    /// </summary>
    protocol_response send_local(
      editor_test::headless_editor &editor,
      std::string_view command,
      core::json::document args
    ) {
        std::optional<protocol_response> response =
          editor.context().dispatcher().dispatch(request_of(command, std::move(args), 0));
        REQUIRE(response.has_value());
        return std::move(*response);
    }

    std::vector<std::string> undo_labels(editor_test::headless_editor &editor) {
        std::vector<std::string> labels = {};
        for (const undo_entry *entry : editor.context().undo().entries()) {
            labels.push_back(entry->label);
        }
        return labels;
    }

    constexpr std::string_view FULL_TOKEN = "tok-7f3a9c41";
    constexpr std::string_view INSPECT_TOKEN = "look-51d0e2b7";

    /// <summary>
    /// Sets both tokens, which gates every transport, and returns the server.
    /// </summary>
    protocol_server &gated_server(editor_test::headless_editor &editor) {
        protocol_server &server = editor.application().server();
        CONJURE_REQUIRE_OK(server.set_token(std::string(FULL_TOKEN)));
        CONJURE_REQUIRE_OK(server.set_inspect_token(std::string(INSPECT_TOKEN)));
        return server;
    }

    core::json::document hello_args(std::string_view token) {
        return core::json::object({{"token", token}, {"clientName", "dispatcher-test"}});
    }

    /// <summary>
    /// The records of the project's audit log, one parsed document per line. The editor is pumped once first:
    /// the records of a frame reach the file with that frame's flush.
    /// </summary>
    std::vector<core::json::document> audit_records(editor_test::headless_editor &editor) {
        editor.pump(1);
        return editor_test::read_json_lines(editor.project_directory() / ".conjure" / "ai_audit.log");
    }

    /// <summary>
    /// Renames the entity with the guid and returns the outcome of that change: the inverse renames it back, the
    /// replay is the request itself.
    /// </summary>
    [[nodiscard]] core::result<command_outcome> rename_entity(
      editor_context &context,
      std::string_view guid,
      std::string_view name
    ) {
        scene::scene &scene = context.scene();
        const std::optional<core::uuid> parsed = core::uuid::parse(guid);
        if (!parsed.has_value()) {
            return core::make_error(protocol_error_code::INTERNAL, "async rename received an invalid guid");
        }
        const ecs::entity entity = scene.find_guid(*parsed);
        if (entity.is_null()) {
            return core::make_error(protocol_error_code::INTERNAL, "async rename lost its entity");
        }
        const std::string previous = scene.name_of(entity).to_string();
        CONJURE_TRY(scene.set_name(entity, core::string_id(name)));
        command_outcome outcome = {};
        outcome.label = std::format("Rename to '{}'", name);
        outcome.result = core::json::object({{"name", name}});
        outcome.inverse = command_inverse{"entity.rename", core::json::object({{"entity", guid}, {"name", previous}})};
        return outcome;
    }

    /// <summary>
    /// A command the tests register that renames an entity asynchronously ({entity: guid, name}; ASYNC | MUTATES
    /// | SYNC_IN_BATCH plus 'extra'), the way the prefab commands change the scene once their asset has loaded
    /// (code sweep F736). It parks its reply, and answers inside its handler when the dispatcher requires that
    /// (unless set_answers_when_required(false)). finish() makes the change of a parked request and completes it.
    /// </summary>
    class async_rename {
        private:
            struct parked_request {
                async_reply reply = {};
                std::string guid = "";
                std::string name = "";
            };

            std::vector<parked_request> mParked = {};
            bool mAnswersWhenRequired = true;
            bool mFailsAtOnce = false;

        public:
            static constexpr std::string_view NAME = "test.async_rename";

            /// <summary>
            /// false: the handler parks its reply even where the dispatcher needs the answer at once.
            /// </summary>
            void set_answers_when_required(bool answers) noexcept {
                mAnswersWhenRequired = answers;
            }

            /// <summary>
            /// true: the handler fails its reply before returning, as a command refused up front does.
            /// </summary>
            void set_fails_at_once(bool fails) noexcept {
                mFailsAtOnce = fails;
            }

            void install(editor_context &context, command_flags extra = command_flags::NONE) {
                command_descriptor descriptor = {};
                descriptor.name = std::string(NAME);
                descriptor.argsSchema =
                  R"({"type":"object","properties":{"entity":{"type":"string"},"name":{"type":"string"}},)"
                  R"("required":["entity","name"]})";
                descriptor.flags = command_flags::ASYNC | command_flags::MUTATES | command_flags::SYNC_IN_BATCH |
                  command_flags::REQUIRES_SCENE | extra;
                descriptor.handler = [this](command_invocation &invocation) -> core::result<command_outcome> {
                    const std::string guid = std::string(invocation.args["entity"].as_string());
                    const std::string name = std::string(invocation.args["name"].as_string());
                    if (mFailsAtOnce) {
                        invocation.reply.fail(protocol_error_code::IO_ERROR, "the change could not be made");
                        return command_outcome{};
                    }
                    const bool required = invocation.context.dispatcher().requires_synchronous_completion();
                    if (required && mAnswersWhenRequired) {
                        CONJURE_TRY_ASSIGN(command_outcome renamed, rename_entity(invocation.context, guid, name));
                        invocation.reply.succeed_mutation(std::move(renamed));
                        return command_outcome{};
                    }
                    mParked.push_back(parked_request{invocation.reply, guid, name});
                    return command_outcome{};
                };
                CONJURE_REQUIRE_OK(context.registry().add(std::move(descriptor)));
            }

            [[nodiscard]] usize parked() const noexcept {
                return mParked.size();
            }

            [[nodiscard]] const async_reply &reply(usize index) const {
                REQUIRE(index < mParked.size());
                return mParked[index].reply;
            }

            void finish(editor_context &context, usize index) {
                REQUIRE(index < mParked.size());
                const parked_request &request = mParked[index];
                REQUIRE(request.reply.is_valid());
                core::result<command_outcome> renamed = rename_entity(context, request.guid, request.name);
                CONJURE_REQUIRE_OK(renamed);
                request.reply.succeed_mutation(std::move(renamed).value());
            }

            void fail(usize index) {
                REQUIRE(index < mParked.size());
                mParked[index].reply.fail(protocol_error_code::IO_ERROR, "the change could not be made");
            }
    };

    core::json::document rename_args(std::string_view guid, std::string_view name) {
        return core::json::object({{"entity", guid}, {"name", name}});
    }
}

TEST_SUITE("editor/command_dispatcher") {

    TEST_CASE("command_dispatcher - history reads plain arguments directly from the held step") {
        editor_test::headless_editor editor = {};
        command_descriptor inspect = {};
        inspect.name = "test.borrow";
        inspect.summary = "Reads the stored archive.";
        inspect.argsSchema = R"({"type":"object","additionalProperties":true})";
        inspect.resultSchema = R"({"type":"object"})";
        inspect.flags = command_flags::READ_ONLY;
        inspect.owner = "test";
        const auto args = core::json::object({{"archive", std::string(4096, 'a')}});
        const std::array<command_inverse, 1> undo = {command_inverse{"test.borrow", args}};
        const std::array<command_request, 1> redo = {command_request{"test.borrow", args}};
        const void *expected = nullptr;
        usize calls = 0;
        inspect.handler = [&](command_invocation &invocation) -> core::result<command_outcome> {
            const void *source = invocation.args["archive"].as_string().data();
            CHECK(source == expected);
            ++calls;
            return command_outcome{};
        };
        CONJURE_REQUIRE_OK(editor.context().registry().add(std::move(inspect)));
        expected = undo.front().args.root()["archive"].as_string().data();
        CONJURE_REQUIRE_OK(editor.context().dispatcher().dispatch_inverses(undo, 0));
        expected = redo.front().args.root()["archive"].as_string().data();
        CONJURE_REQUIRE_OK(editor.context().dispatcher().dispatch_replays(redo, 0));
        CHECK(calls == 2);
    }

    TEST_CASE("command_dispatcher - run_step collects the undo pair in the caller's entry") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Stepped");
        const usize entries = editor.context().undo().size();
        const u64 revision = editor.context().revision();
        undo_entry collected = {};
        command_request request = {};
        request.name = "entity.rename";
        request.args = core::json::object({{"entity", guid}, {"name", "Renamed"}});
        const core::result<core::json::document> renamed = editor.context().dispatcher().run_step(request, collected);
        CONJURE_REQUIRE_OK(renamed);
        CHECK(renamed.value().root()["guid"].as_string() == guid);
        REQUIRE(collected.undo.size() == 1);
        REQUIRE(collected.redo.size() == 1);
        CHECK(collected.undo[0].name == "entity.rename");
        // Nothing reached the stack; the step is a real edit otherwise.
        CHECK(editor.context().undo().size() == entries);
        CHECK(editor.context().revision() > revision);

        request.args = core::json::object({{"entity", guid}, {"name", "Again"}});
        CONJURE_REQUIRE_OK(editor.context().dispatcher().run_step(request, collected));
        CHECK(collected.undo.size() == 2);
        // A failed step appends nothing.
        command_request failing = {};
        failing.name = "entity.rename";
        failing.args = core::json::object({{"entity", "Nobody"}, {"name", "X"}});
        CONJURE_CHECK_ERROR(
          editor.context().dispatcher().run_step(failing, collected),
          protocol_error_code::ENTITY_NOT_FOUND
        );
        CHECK(collected.undo.size() == 2);
        // Commands that may not run inside a batch may not run as a step either.
        command_request playing = {};
        playing.name = "play.start";
        CONJURE_CHECK_ERROR(
          editor.context().dispatcher().run_step(playing, collected),
          protocol_error_code::INVALID_ARGS
        );
        CHECK(editor.context().play().is_editing());

        // Rolling back from the second step takes it back alone and trims the entry.
        editor.context().dispatcher().rollback_steps(collected, 1);
        CHECK(collected.undo.size() == 1);
        CHECK(collected.redo.size() == 1);
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "Renamed");
        editor.context().dispatcher().rollback_steps(collected, 5);
        CHECK(collected.undo.size() == 1);
        editor.context().dispatcher().rollback_steps(collected, 0);
        CHECK(collected.undo.empty());
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "Stepped");
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("command_dispatcher - a partial rollback keeps the next command's Undo label") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Before");
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        add_blob(editor.context().registry(), value);
        command_dispatcher &dispatcher = editor.context().dispatcher();
        command_dispatcher::batch_state batch = {};
        command_request blob = {};
        blob.name = "test.blob";
        blob.args = blob_of(4 * KIB);
        CONJURE_REQUIRE_OK(dispatcher.run_step(blob, batch));

        command_request rename = {};
        rename.name = "entity.rename";
        rename.args = core::json::object({{"entity", guid}, {"name", "Rolled back"}});
        CONJURE_REQUIRE_OK(dispatcher.run_step(rename, batch));
        rename.args = core::json::object({{"entity", "Nobody"}, {"name", "X"}});
        CONJURE_CHECK_ERROR(dispatcher.run_step(rename, batch), protocol_error_code::ENTITY_NOT_FOUND);
        dispatcher.rollback_steps(batch.entry, 1);
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "Before");
        CONJURE_REQUIRE_OK(dispatcher.run_step(blob, batch));

        // Only the last step fits, and only with its own name. The discarded rename occupied its slot.
        undo_stack &stack = editor.context().undo();
        stack.set_size_limit(6 * KIB);
        CONJURE_REQUIRE_OK(stack.begin_transaction(std::string(8 * KIB, 'x'), blob.clientId));
        dispatcher.commit_steps(std::move(batch));
        const core::result<undo_push> ended = stack.end_transaction(blob.clientId);
        CONJURE_REQUIRE_OK(ended);
        CHECK(ended.value() == undo_push::SPLIT);
        CHECK(undo_labels(editor) == std::vector<std::string>{"Blob"});
        CHECK(*value == 2);
    }

    TEST_CASE("command_dispatcher - a scene edit while playing names the entities it touched") {
        editor_test::headless_editor editor = {};
        const std::string moved = editor.create_entity("Moved");
        const std::string still = editor.create_entity("Still");
        (void) editor.ok("play.start");
        const u64 version = editor.context().play().marker_version();
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", moved}, {"position", core::json::array({1, 2, 3})}})
        );
        const core::json::document created = editor.ok("entity.create", core::json::object({{"name", "Spawned"}}));
        const std::string spawned = std::string(created.root()["guid"].as_string());
        // Batch children count too.
        const std::string batched = editor.create_entity("Batched");
        (void) editor.ok("editor.batch", core::json::object({{"commands", core::json::array({core::json::object({
          {"cmd", "entity.rename"},
          {"args", core::json::object({{"entity", batched}, {"name", "Renamed"}})},
        })})}}));
        const play_controller &play = editor.context().play();
        CHECK(play.touched_in_play(core::uuid::parse(moved).value()));
        CHECK(play.touched_in_play(core::uuid::parse(spawned).value()));
        CHECK(play.touched_in_play(core::uuid::parse(batched).value()));
        CHECK_FALSE(play.touched_in_play(core::uuid::parse(still).value()));
        CHECK(play.marker_version() > version);
        CHECK(std::is_sorted(play.touched_entities().begin(), play.touched_entities().end()));
        (void) editor.ok("play.stop");
        CHECK(play.touched_entities().empty());
        CHECK_FALSE(play.touched_in_play(core::uuid::parse(moved).value()));
    }

    TEST_CASE("command_dispatcher - an unknown command answers UNKNOWN_COMMAND with suggestions") {
        editor_test::headless_editor editor = {};
        const protocol_response response = editor.send("entity.craete", core::json::object({{"name", "x"}}));
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::UNKNOWN_COMMAND);
        const core::json::value suggestions = response.errorDetails.root()["didYouMean"];
        REQUIRE(suggestions.is_array());
        REQUIRE(suggestions.size() >= 1);
        CHECK(suggestions[0].as_string() == "entity.create");
        CHECK(response.id.root().as_i64() > 0);
    }

    TEST_CASE("regression - F102 an unknown command with a 1 MiB name answers at once with a truncated message") {
        editor_test::headless_editor editor = {};
        // U+65E5 is three bytes in UTF-8, so byte 128, where the echo is cut, falls inside a character.
        const std::string character = "\xE6\x97\xA5";
        std::string name = {};
        name.reserve(1024 * 1024 + character.size());
        while (name.size() < 1024 * 1024) {
            name += character;
        }
        const protocol_response response = editor.send(name, core::json::document::object());
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::UNKNOWN_COMMAND);
        const core::json::value suggestions = response.errorDetails.root()["didYouMean"];
        REQUIRE(suggestions.is_array());
        CHECK(suggestions.size() == 0);
        CHECK(response.errorMessage.size() < 200);
        CHECK(response.errorMessage.find(character + character) != std::string::npos);
        CHECK(response.errorMessage.find("...") != std::string::npos);
        // The cut lands on a character boundary: the response is still valid UTF-8 on the wire.
        const core::result<protocol_response> parsed = parse_response(serialise(response));
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().errorMessage == response.errorMessage);
    }

    TEST_CASE("command_dispatcher - an unknown child of editor.batch is named with a bounded echo") {
        editor_test::headless_editor editor = {};
        const std::string name(4096, 'z');
        const protocol_response response = editor.send(
          "editor.batch",
          core::json::object({{"commands", core::json::array({core::json::object({{"cmd", name}})})}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::UNKNOWN_COMMAND);
        CHECK(response.errorMessage.size() < 250);
    }

    TEST_CASE("command_dispatcher - schema violations are INVALID_ARGS before the handler runs") {
        editor_test::headless_editor editor = {};
        const u64 before = editor.context().revision();
        const protocol_response response = editor.send("entity.create", core::json::object({{"name", 12}}));
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(response.errorMessage.find("args.name") != std::string::npos);
        CHECK(editor.context().revision() == before);
        CHECK(editor.scene().world().entity_count() == 0);
    }

    TEST_CASE("command_dispatcher - preconditions answer SCENE_NOT_OPEN, PROJECT_NOT_OPEN and WRONG_PLAY_STATE") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.new", core::json::object({{"name", "s"}}));
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        CHECK(editor.fail("entity.create", core::json::object({{"name", "x"}})) == protocol_error_code::SCENE_NOT_OPEN);
        (void) editor.ok("scene.new", core::json::object({{"name", "s"}}));
        (void) editor.ok("play.start");
        const protocol_response response = editor.send("scene.new", core::json::object({{"name", "again"}}));
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(response.errorDetails.root()["state"].as_string() == "playing");
        CHECK(editor.fail("play.start") == protocol_error_code::WRONG_PLAY_STATE);
        (void) editor.ok("play.stop");
        CHECK(editor.fail("play.stop") == protocol_error_code::WRONG_PLAY_STATE);
    }

    TEST_CASE("command_dispatcher - a mutating command records undo, bumps the revision and emits events") {
        editor_test::headless_editor editor = {};
        editor.clear_events();
        const u64 before = editor.context().revision();
        const core::json::document result = editor.ok("entity.create", core::json::object({{"name", "x"}}));
        CHECK(result.root()["revision"].as_u64() == before + 1);
        CHECK(editor.context().undo().size() == 1);
        CHECK(editor.context().undo().entries().front()->label == "Create 'x'");
        CHECK(editor.saw_event("scene.changed"));
        bool executed = false;
        for (const protocol_event &event : editor.events()) {
            if (event.name == "command.executed") {
                executed = true;
                CHECK(event.data.root()["cmd"].as_string() == "entity.create");
                CHECK(event.data.root()["ok"].as_bool());
                CHECK(event.data.root()["clientId"].as_u64() == editor.client_id());
            }
        }
        CHECK_FALSE(executed);
        editor.context().events().set_subscriptions(
          editor.client_id(),
          default_subscriptions() | event_bit(editor_event::COMMAND_EXECUTED)
        );
        editor.clear_events();
        (void) editor.ok("editor.state");
        CHECK(editor.saw_event("command.executed"));
    }

    TEST_CASE("regression - F508 one history step bumps the revision once and emits one scene.changed, also for "
      "an editor.batch inverse") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("entity.create_many", core::json::object({{"count", 3}}));
        u64 before = editor.context().revision();
        editor.clear_events();
        const core::json::document undone = editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.context().revision() == before + 1);
        CHECK(undone.root()["revision"].as_u64() == before + 1);
        CHECK(scene_changed_count(editor) == 1);
        for (const protocol_event &event : editor.events()) {
            if (event.name == "scene.changed") {
                CHECK(event.data.root()["label"].as_string() == "Undo Create 3 entities");
                CHECK(event.data.root()["revision"].as_u64() == before + 1);
            }
        }
        editor.clear_events();
        (void) editor.ok("history.redo");
        CHECK(editor.scene().world().entity_count() == 3);
        CHECK(editor.context().revision() == before + 2);
        CHECK(scene_changed_count(editor) == 1);

        // entity.destroy_many's inverse is an editor.batch of restores: still one step, one revision, one event.
        const std::string first = editor.create_entity("first");
        const std::string second = editor.create_entity("second");
        (void) editor.ok("entity.destroy_many", core::json::object({{"entities", core::json::array({first, second})}}));
        before = editor.context().revision();
        editor.clear_events();
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 5);
        CHECK(editor.context().revision() == before + 1);
        CHECK(scene_changed_count(editor) == 1);
    }

    TEST_CASE("command_dispatcher - a read-only command does not touch the undo stack or the revision") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("x");
        const u64 before = editor.context().revision();
        const usize entries = editor.context().undo().size();
        (void) editor.ok("scene.info");
        (void) editor.ok("entity.find", core::json::object({{"name", "x"}}));
        CHECK(editor.context().revision() == before);
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("command_dispatcher - an asynchronous command defers and resolves on a later frame") {
        editor_test::headless_editor editor = {};
        command_dispatcher &dispatcher = editor.context().dispatcher();
        std::optional<protocol_response> captured = std::nullopt;
        const u32 client = editor.context().events().register_client({});
        editor.context().register_response_sink(client, [&captured](const protocol_response &response) {
            captured = response;
        });
        const std::optional<protocol_response> immediate =
          dispatcher.dispatch(request_of("editor.wait_frames", core::json::object({{"frames", 3}}), client, 77));
        CHECK_FALSE(immediate.has_value());
        CHECK(dispatcher.pending_count(client) == 1);
        CHECK(dispatcher.pending_count() == 1);
        editor.pump(1);
        CHECK_FALSE(captured.has_value());
        editor.pump(4);
        REQUIRE(captured.has_value());
        CHECK(captured->ok);
        CHECK(captured->id.root().as_i64() == 77);
        CHECK(captured->result.root()["frame"].as_u64() >= 3);
        CHECK(dispatcher.pending_count(client) == 0);
        editor.context().unregister_response_sink(client);
        editor.context().events().unregister_client(client);
    }

    TEST_CASE("command_dispatcher - owes_response holds from an asynchronous dispatch until its answer was taken") {
        // What the protocol server asks before it closes the client of standard input (#356).
        editor_test::headless_editor editor = {};
        command_dispatcher &dispatcher = editor.context().dispatcher();
        std::optional<protocol_response> captured = std::nullopt;
        const u32 client = editor.context().events().register_client({});
        editor.context().register_response_sink(client, [&captured](const protocol_response &response) {
            captured = response;
        });
        CHECK_FALSE(dispatcher.owes_response(client));
        (void) dispatcher.dispatch(request_of("editor.wait_frames", core::json::object({{"frames", 3}}), client, 5));
        // Owed to that client, and to no other.
        CHECK(dispatcher.owes_response(client));
        CHECK_FALSE(dispatcher.owes_response(client + 1));
        editor.pump(1);
        CHECK(dispatcher.owes_response(client));
        editor.pump(4);
        REQUIRE(captured.has_value());
        CHECK_FALSE(dispatcher.owes_response(client));
        // A request cancelled with its client is owed nothing either.
        (void) dispatcher.dispatch(request_of("editor.wait_frames", core::json::object({{"frames", 3}}), client, 6));
        CHECK(dispatcher.owes_response(client));
        dispatcher.cancel_client(client);
        CHECK_FALSE(dispatcher.owes_response(client));
        editor.context().unregister_response_sink(client);
        editor.context().events().unregister_client(client);
    }

    TEST_CASE("command_dispatcher - the ninth pending request of a client is BUSY") {
        editor_test::headless_editor editor = {};
        command_dispatcher &dispatcher = editor.context().dispatcher();
        const u32 client = editor.context().events().register_client({});
        for (u32 index = 0; index < command_dispatcher::DEFAULT_MAX_PENDING_PER_CLIENT; ++index) {
            CHECK_FALSE(dispatcher.dispatch(request_of(
              "editor.wait_frames",
              core::json::object({{"frames", 1000}}),
              client
            )).has_value());
        }
        const std::optional<protocol_response> ninth =
          dispatcher.dispatch(request_of("editor.wait_frames", core::json::object({{"frames", 1}}), client));
        REQUIRE(ninth.has_value());
        CHECK_FALSE(ninth->ok);
        CHECK(ninth->errorCode == protocol_error_code::BUSY);
        // Another client is unaffected.
        const u32 other = editor.context().events().register_client({});
        CHECK_FALSE(dispatcher.dispatch(request_of(
          "editor.wait_frames",
          core::json::object({{"frames", 1}}),
          other
        )).has_value());
        dispatcher.cancel_client(client);
        dispatcher.cancel_client(other);
        CHECK(dispatcher.pending_count() == 0);
        editor.context().events().unregister_client(client);
        editor.context().events().unregister_client(other);
    }

    TEST_CASE("command_dispatcher - a pending request past the deadline answers TIMEOUT") {
        editor_test::headless_editor editor = {};
        command_dispatcher &dispatcher = editor.context().dispatcher();
        dispatcher.set_async_timeout_seconds(0.0);
        CHECK(dispatcher.async_timeout_seconds() == doctest::Approx(0.0));
        const protocol_response response = editor.send("editor.wait_frames", core::json::object({{"frames", 100000}}));
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::TIMEOUT);
        CHECK(dispatcher.pending_count() == 0);
        dispatcher.set_async_timeout_seconds(30.0);
    }

    TEST_CASE("command_dispatcher - a request exempt from the timeout stays parked until it is answered") {
        // Declared first so it outlives the editor whose dispatcher reads it.
        core::manual_clock clock = {};
        editor_test::headless_editor editor = {};
        const std::shared_ptr<async_reply> parked = std::make_shared<async_reply>();
        add_long_work(editor.context().registry(), parked);
        command_dispatcher &dispatcher = editor.context().dispatcher();
        dispatcher.set_clock(&clock);
        dispatcher.set_async_timeout_seconds(10.0);
        editor_test::parked_client client(editor);
        editor_test::parked_client other(editor);
        REQUIRE_FALSE(client.dispatch("test.long_work").has_value());
        REQUIRE_FALSE(other.dispatch("editor.wait_frames", core::json::object({{"frames", 1000000}})).has_value());
        CHECK(dispatcher.has_request_without_timeout(client.client_id()));
        CHECK_FALSE(dispatcher.has_request_without_timeout(other.client_id()));

        clock.advance(1000.0);
        editor.pump(2);
        CHECK_FALSE(client.reply().has_value());
        // Every other request keeps its deadline.
        REQUIRE(other.reply().has_value());
        CHECK(other.reply()->errorCode == protocol_error_code::TIMEOUT);

        parked->succeed(core::json::object({{"done", true}}));
        CHECK_FALSE(dispatcher.has_request_without_timeout(client.client_id()));
        editor.pump(1);
        REQUIRE(client.reply().has_value());
        CHECK(client.reply()->ok);
        // Nothing on a reply that was answered.
        parked->exempt_from_timeout();
        dispatcher.set_clock(nullptr);
        dispatcher.set_async_timeout_seconds(30.0);
    }

    TEST_CASE("command_dispatcher - the time a file dialog is up does not count against a pending request (#316)") {
        // Declared first so it outlives the editor whose dispatcher reads it.
        core::manual_clock clock = {};
        editor_test::headless_editor editor = {};
        command_dispatcher &dispatcher = editor.context().dispatcher();
        dispatcher.set_clock(&clock);
        dispatcher.set_async_timeout_seconds(10.0);
        const u32 client = editor.context().events().register_client({});
        CHECK_FALSE(dispatcher.dispatch(request_of(
          "editor.wait_frames",
          core::json::object({{"frames", 1000000}}),
          client
        )).has_value());
        // A pick the person takes 15 s over passes the request's deadline; the editor's pick hook then extends the
        // deadlines by the time the dialog was up.
        clock.advance(15.0);
        dispatcher.extend_deadlines(15.0);
        std::vector<protocol_response> responses = {};
        dispatcher.resolve_completed(responses);
        CHECK(responses.empty());
        CHECK(dispatcher.pending_count(client) == 1);
        // Nothing else moves: 0 or less, and NaN, change no deadline.
        dispatcher.extend_deadlines(0.0);
        dispatcher.extend_deadlines(-100.0);
        dispatcher.extend_deadlines(std::numeric_limits<f64>::quiet_NaN());
        // The request's own 10 s still count once the dialog is gone.
        clock.advance(9.0);
        dispatcher.resolve_completed(responses);
        CHECK(responses.empty());
        clock.advance(1.5);
        dispatcher.resolve_completed(responses);
        REQUIRE(responses.size() == 1);
        CHECK(responses.front().errorCode == protocol_error_code::TIMEOUT);
        CHECK(dispatcher.pending_count() == 0);
        dispatcher.set_clock(nullptr);
        dispatcher.set_async_timeout_seconds(30.0);
        editor.context().events().unregister_client(client);
    }

    TEST_CASE("command_dispatcher - cancel_client drops the client's pending requests without a response") {
        editor_test::headless_editor editor = {};
        command_dispatcher &dispatcher = editor.context().dispatcher();
        int responses = 0;
        const u32 client = editor.context().events().register_client({});
        editor.context().register_response_sink(client, [&responses](const protocol_response &) {
            ++responses;
        });
        CHECK_FALSE(dispatcher.dispatch(request_of(
          "editor.wait_frames",
          core::json::object({{"frames", 2}}),
          client
        )).has_value());
        dispatcher.cancel_client(client);
        CHECK(dispatcher.pending_count(client) == 0);
        editor.pump(5);
        CHECK(responses == 0);
        editor.context().unregister_response_sink(client);
        editor.context().events().unregister_client(client);
    }

    TEST_CASE("regression - a synchronous completion is matched by ticket, not by the client and id") {
        editor_test::headless_editor editor = {};
        command_dispatcher &dispatcher = editor.context().dispatcher();
        // Client 0 always sends a null id: park a play.step, then let play.stop cancel it so a CANCELLED
        // response for (client 0, null id) sits in the completed queue.
        command_request start = {};
        start.name = "play.start";
        CONJURE_REQUIRE_OK(dispatcher.execute(start));
        command_request pause = {};
        pause.name = "play.pause";
        CONJURE_REQUIRE_OK(dispatcher.execute(pause));
        command_request step = {};
        step.name = "play.step";
        step.args = core::json::object({{"fixedSteps", 100000}});
        const core::result<core::json::document> stepped = dispatcher.execute(step);
        CONJURE_REQUIRE_OK(stepped);
        CHECK(dispatcher.pending_count(0) == 1);
        command_request stop = {};
        stop.name = "play.stop";
        CONJURE_REQUIRE_OK(dispatcher.execute(stop));
        CHECK(dispatcher.pending_count(0) == 0);
        // view.screenshot on the null device completes its reply inside the handler: the answer must be its own
        // NOT_AVAILABLE, never the cancelled step's response.
        command_request shot = {};
        shot.name = "view.screenshot";
        shot.args = core::json::object({{"path", (editor.project_directory() / "s.png").generic_string()}});
        CONJURE_CHECK_ERROR(dispatcher.execute(shot), protocol_error_code::NOT_AVAILABLE);
        // The cancelled step's response is still delivered on the next frame as a local response.
        std::vector<protocol_response> local = {};
        core::event_subscription token = dispatcher.on_local_response().subscribe([&local](
          const protocol_response &response
        ) {
            local.push_back(response);
        });
        editor.pump(1);
        REQUIRE(local.size() == 1);
        CHECK(local[0].errorCode == protocol_error_code::CANCELLED);
        token.release();
    }

    TEST_CASE("command_dispatcher - cancel_all completes every pending request with the given code") {
        editor_test::headless_editor editor = {};
        command_dispatcher &dispatcher = editor.context().dispatcher();
        std::vector<protocol_response> received = {};
        const u32 client = editor.context().events().register_client({});
        editor.context().register_response_sink(client, [&received](const protocol_response &response) {
            received.push_back(response);
        });
        CHECK_FALSE(dispatcher.dispatch(request_of(
          "editor.wait_frames",
          core::json::object({{"frames", 1000}}),
          client,
          5
        )).has_value());
        CHECK_FALSE(dispatcher.dispatch(request_of(
          "editor.wait_frames",
          core::json::object({{"frames", 1000}}),
          client,
          6
        )).has_value());
        dispatcher.cancel_all(protocol_error_code::CANCELLED, "test");
        CHECK(dispatcher.pending_count() == 0);
        editor.pump(1);
        REQUIRE(received.size() == 2);
        CHECK(received[0].errorCode == protocol_error_code::CANCELLED);
        CHECK(received[0].id.root().as_i64() == 5);
        CHECK(received[1].id.root().as_i64() == 6);
        CHECK(received[1].errorMessage.find("test") != std::string::npos);
        editor.context().unregister_response_sink(client);
        editor.context().events().unregister_client(client);
    }

    TEST_CASE("command_dispatcher - a handler sees allowUnrecorded, never in a batch or an undo or redo step") {
        editor_test::headless_editor editor = {};
        const std::shared_ptr<std::vector<bool>> seen = std::make_shared<std::vector<bool>>();
        add_note(editor.context().registry(), seen);
        protocol_request request = request_of("test.note", core::json::document::object(), editor.client_id());
        CHECK(editor.context().dispatcher().dispatch(request)->ok);
        request.allowUnrecorded = true;
        CHECK(editor.context().dispatcher().dispatch(request)->ok);
        command_request local = {};
        local.name = "test.note";
        local.allowUnrecorded = true;
        CONJURE_REQUIRE_OK(editor.context().dispatcher().execute(local));
        CHECK(*seen == std::vector<bool>{false, true, true});

        // The flag of the batch or of the history command does not reach what they run.
        seen->clear();
        core::json::document commands = core::json::document::array();
        commands.push_back(child("test.note", core::json::document::object()));
        for (protocol_request outer : {
               request_of("editor.batch", core::json::object({{"commands", commands}}), editor.client_id()),
               request_of("history.undo", core::json::document::object(), editor.client_id()),
               request_of("history.redo", core::json::document::object(), editor.client_id()),
             }) {
            CAPTURE(outer.command);
            outer.allowUnrecorded = true;
            CHECK(editor.context().dispatcher().dispatch(outer)->ok);
        }
        CHECK(*seen == std::vector<bool>{false, false, false});
    }

    TEST_CASE("regression - F756 a command whose undo record cannot fit is refused and changes nothing") {
        editor_test::headless_editor editor = {};
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        add_blob(editor.context().registry(), value);
        const std::vector<core::uuid> guids = {
          core::uuid::parse(editor.create_entity("first")).value(),
          core::uuid::parse(editor.create_entity("second")).value(),
        };
        undo_stack &stack = editor.context().undo();
        stack.set_byte_budget(64 * KIB);
        std::string_view limit = "";
        usize bytes = 0;
        usize limitBytes = 0;
        SUBCASE("above the memory of one step") {
            limit = "memory";
            bytes = 100 * KIB;
            limitBytes = 64 * KIB;
        }
        SUBCASE("above a smaller size limit") {
            stack.set_size_limit(32 * KIB);
            limit = "size";
            bytes = 40 * KIB;
            limitBytes = 32 * KIB;
        }
        editor.context().selection().set(guids);
        editor.context().set_scene_dirty(false);
        editor.clear_events();
        const std::vector<std::string> steps = undo_labels(editor);
        CHECK(steps.size() == 2);
        const u64 revision = editor.context().revision();

        const protocol_response refused = editor.send("test.blob", blob_of(bytes));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(refused.errorMessage.find("Nothing was changed.") != std::string::npos);
        const core::json::value details = refused.errorDetails.root();
        CHECK(details["label"].as_string() == "Blob");
        CHECK(details["limit"].as_string() == limit);
        CHECK(details["neededBytes"].as_u64() > bytes);
        CHECK(details["limitBytes"].as_u64() == limitBytes);
        CHECK(details["allowable"].as_bool());
        CHECK_FALSE(details["reason"].as_string().empty());

        CHECK(*value == 0);
        CHECK(undo_labels(editor) == steps);
        CHECK(editor.context().revision() == revision);
        CHECK(scene_changed_count(editor) == 0);
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor.context().selection().size() == 2);
        CHECK(editor.context().selection().primary() == guids.back());
        CHECK(editor.warnings("UNDO_HISTORY_RESET").empty());
    }

    TEST_CASE("command_dispatcher - with allowUnrecorded a command too large to undo runs and the history starts new") {
        editor_test::headless_editor editor = {};
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        add_blob(editor.context().registry(), value);
        (void) editor.create_entity("first");
        editor.context().undo().set_byte_budget(64 * KIB);
        // The flag changes nothing for a command that fits.
        const protocol_response small = send_allowed(editor, "test.blob", blob_of(10));
        REQUIRE(small.ok);
        CHECK_FALSE(small.result.root().contains("unrecorded"));
        CHECK(editor.context().undo().size() == 2);

        editor.clear_events();
        const u64 revision = editor.context().revision();
        const testing::log_capture logs = {};
        const protocol_response large = send_allowed(editor, "test.blob", blob_of(100 * KIB));
        REQUIRE(large.ok);
        CHECK(large.result.root()["unrecorded"].as_bool());
        CHECK(large.result.root()["revision"].as_u64() == revision + 1);
        CHECK(*value == 2);
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.context().scene_dirty());
        CHECK(scene_changed_count(editor) == 1);
        CHECK(logs.contains(core::log_level::WARN, "Blob: not recorded for undo."));
        const std::vector<protocol_event> warnings = editor.warnings("UNDO_HISTORY_RESET");
        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().data.root()["cmd"].as_string() == "test.blob");
    }

    TEST_CASE("command_dispatcher - a change too large to undo that cannot be put back stands and is told") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        add_blob(editor.context().registry(), value);
        (void) editor.create_entity("first");
        editor.context().undo().set_byte_budget(64 * KIB);
        editor.context().set_scene_dirty(false);
        editor.clear_events();
        const u64 revision = editor.context().revision();
        const protocol_response failed = editor.send(
          "test.blob", core::json::object({{"bytes", 100 * KIB}, {"fail", true}})
        );
        REQUIRE_FALSE(failed.ok);
        CHECK(failed.errorCode == protocol_error_code::INTERNAL);
        CHECK(failed.errorMessage.find("it stays as it is") != std::string::npos);
        CHECK(*value == 1);
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.context().scene_dirty());
        CHECK(editor.context().revision() == revision + 1);
        CHECK(scene_changed_count(editor) == 1);
        CHECK(editor.warnings("UNDO_HISTORY_RESET").size() == 1);
    }

    TEST_CASE("regression - #410 an oversized child whose inverse fails leaves the batch dirty") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const auto value = std::make_shared<i64>(0);
        add_blob(editor.context().registry(), value);
        editor.context().undo().set_byte_budget(64 * KIB);
        editor.context().set_scene_dirty(false);
        const auto commands = core::json::array({
          child("test.blob", blob_of(10)),
          child("test.blob", core::json::object({{"bytes", 100 * KIB}, {"fail", true}})),
        });
        const auto response = editor.send("editor.batch", core::json::object({{"commands", commands}}));
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INTERNAL);
        CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 1);
        REQUIRE(response.errorDetails.root()["batchUnchanged"].is_bool());
        CHECK_FALSE(response.errorDetails.root()["batchUnchanged"].as_bool());
        CHECK(editor.context().scene_dirty());
        CHECK(editor.context().undo().size() == 0);
        CHECK(*value == 1);
    }

    TEST_CASE("editor.batch - a child too large to undo fails the batch, with or without allowUnrecorded") {
        editor_test::headless_editor editor = {};
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        add_blob(editor.context().registry(), value);
        (void) editor.create_entity("first");
        editor.context().undo().set_byte_budget(64 * KIB);
        bool atomic = true;
        bool asBatch = false;
        SUBCASE("atomic") {
        }
        SUBCASE("the inverse of the child is itself a batch") {
            asBatch = true;
        }
        SUBCASE("not atomic: the other children stand") {
            atomic = false;
        }
        const core::json::document commands = core::json::array({
          child("test.blob", blob_of(10)),
          child("test.blob", blob_of(10)),
          child("test.blob", core::json::object({{"bytes", 100 * KIB}, {"asBatch", asBatch}})),
        });
        const core::json::document args = core::json::object({{"commands", commands}, {"atomic", atomic}});
        for (const bool allowed : {false, true}) {
            CAPTURE(allowed);
            *value = 0;
            const usize steps = editor.context().undo().size();
            const protocol_response response = allowed ? send_allowed(editor, "editor.batch", args) :
              editor.send("editor.batch", args);
            CHECK(response.ok == !atomic);
            // Put back once. A batch that collected what takes the put-back back would make the change again.
            CHECK(*value == (atomic ? 0 : 2));
            CHECK(editor.context().undo().size() == (atomic ? steps : steps + 1));
            if (atomic) {
                CHECK(response.errorCode == protocol_error_code::UNDO_TOO_LARGE);
                CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 2);
                CHECK_FALSE(response.errorDetails.root()["allowable"].as_bool(true));
            }
        }
    }

    TEST_CASE("command_dispatcher - a group too large for one step is recorded as one step per command") {
        editor_test::headless_editor editor = {};
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        add_blob(editor.context().registry(), value);
        (void) editor.create_entity("first");
        editor.context().undo().set_byte_budget(64 * KIB);
        const core::json::document blob = blob_of(30 * KIB);
        const testing::log_capture logs = {};
        SUBCASE("a batch") {
            const core::json::document commands = core::json::array({
              child("test.blob", blob), child("test.blob", blob), child("test.blob", blob),
            });
            (void) editor.ok("editor.batch", core::json::object({{"label", "Blobs"}, {"commands", commands}}));
        }
        SUBCASE("a transaction") {
            (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Blobs"}}));
            for (usize index = 0; index < 3; ++index) {
                (void) editor.ok("test.blob", blob);
            }
            (void) editor.ok("editor.end_transaction");
        }
        SUBCASE("a transaction its client left open") {
            editor_test::parked_client client(editor);
            CHECK(client.dispatch("editor.begin_transaction", core::json::object({{"label", "Blobs"}}))->ok);
            for (usize index = 0; index < 3; ++index) {
                CHECK(client.dispatch("test.blob", blob)->ok);
            }
            editor.context().dispatcher().cancel_client(client.client_id());
        }
        CHECK(undo_labels(editor) == std::vector<std::string>{"Blobs (2 of 3)", "Blobs (3 of 3)"});
        const std::vector<protocol_event> warnings = editor.warnings("UNDO_STEP_SPLIT");
        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().data.root()["message"].as_string().find("The first 1 of 3") != std::string_view::npos);
        CHECK(logs.contains(core::log_level::WARN, "one step per command"));
        (void) editor.ok("history.undo");
        CHECK(*value == 2);
    }

    TEST_CASE("regression - F756 a group whose command no longer fits says that the earlier history went") {
        editor_test::headless_editor editor = {};
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        add_blob(editor.context().registry(), value);
        (void) editor.create_entity("first");
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Blobs"}}));
        (void) editor.ok("test.blob", blob_of(40 * KIB));
        editor.context().undo().set_size_limit(16 * KIB);
        editor.clear_events();
        const testing::log_capture logs = {};
        (void) editor.ok("editor.end_transaction");
        CHECK(editor.context().undo().size() == 0);
        CHECK(logs.contains(core::log_level::WARN, "The undo history starts again from there"));
        CHECK(editor.warnings("UNDO_STEP_SPLIT").size() == 1);
        CHECK(editor.warnings("UNDO_HISTORY_RESET").size() == 1);
    }

    TEST_CASE("command_dispatcher - the notes of a scene share one copy of its selection until that changes") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("first");
        const std::string second = editor.create_entity("second");
        command_dispatcher &dispatcher = editor.context().dispatcher();
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({first})}}));
        editor.context().set_scene_dirty(false);
        const auto selection_of = [](const std::string &guid) {
            // The primary comes once more at the end: set() takes the last one for it.
            return std::vector<core::uuid>(2, core::uuid::parse(guid).value());
        };
        const scene_note before = dispatcher.note_scene();
        CHECK_FALSE(before.dirty);
        CHECK(*before.selection == selection_of(first));
        editor.context().set_scene_dirty(true);
        const scene_note edited = dispatcher.note_scene();
        CHECK(edited.dirty);
        CHECK(edited.selection == before.selection);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({second})}}));
        const scene_note selected = dispatcher.note_scene();
        CHECK(*selected.selection == selection_of(second));
        CHECK(*before.selection == selection_of(first));
    }

    TEST_CASE("command_dispatcher - an unrecorded command inside a transaction leaves it open and empty") {
        editor_test::headless_editor editor = {};
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        add_blob(editor.context().registry(), value);
        (void) editor.create_entity("first");
        undo_stack &stack = editor.context().undo();
        stack.set_byte_budget(64 * KIB);
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Blobs"}}));
        (void) editor.ok("test.blob", blob_of(10));
        REQUIRE(send_allowed(editor, "test.blob", blob_of(100 * KIB)).ok);
        CHECK(stack.size() == 0);
        REQUIRE(stack.has_transaction(editor.client_id()));
        CHECK(stack.transaction_of(editor.client_id())->undo.empty());
        (void) editor.ok("test.blob", blob_of(10));
        (void) editor.ok("editor.end_transaction");
        REQUIRE(stack.size() == 1);
        CHECK(stack.entries().front()->undo.size() == 1);
        (void) editor.ok("history.undo");
        CHECK(*value == 2);
    }

    TEST_CASE("history.undo - a step is never refused for its size") {
        editor_test::headless_editor editor = {};
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        add_blob(editor.context().registry(), value);
        editor.context().undo().set_byte_budget(64 * KIB);
        // The record of the undo itself, which nobody keeps, would be too large.
        (void) editor.ok("test.blob", core::json::object({{"bytes", 10}, {"grow", 100 * KIB}}));
        CHECK(*value == 1);
        (void) editor.ok("history.undo");
        CHECK(*value == 0);
        (void) editor.ok("history.redo");
        CHECK(*value == 1);
        CHECK(editor.context().undo().size() == 1);
    }

    TEST_CASE("command_dispatcher - an asynchronous mutation too large to undo is put back at its completion") {
        editor_test::headless_editor editor = {};
        async_rename command = {};
        command.install(editor.context());
        const std::string guid = editor.create_entity("Before");
        editor_test::parked_client client(editor);
        CHECK_FALSE(client.dispatch(async_rename::NAME, rename_args(guid, "After")).has_value());
        editor.context().undo().set_byte_budget(1);
        const u64 revision = editor.context().revision();
        command.finish(editor.context(), 0);
        const protocol_response answered = client.wait();
        REQUIRE_FALSE(answered.ok);
        CHECK(answered.errorCode == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(editor.context().revision() == revision);
        const ecs::entity entity = editor.scene().find_guid(core::uuid::parse(guid).value());
        REQUIRE_FALSE(entity.is_null());
        CHECK(editor.scene().name_of(entity).to_string() == "Before");
    }

    TEST_CASE("command_dispatcher - a change of the UI too large to undo raises the window's question") {
        editor_test::headless_editor editor = {};
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        (void) editor.create_entity("first");
        undo_stack &stack = editor.context().undo();
        stack.set_byte_budget(64 * KIB);
        editor.context().set_unrecorded_prompt_enabled(true);
        usize bytes = 100 * KIB;
        u64 neededSizeMib = 0;
        bool deletes = false;
        SUBCASE("above the memory of one step, which no setting raises") {
        }
        SUBCASE("above the size limit") {
            stack.set_size_limit(32 * KIB);
            bytes = 40 * KIB;
            neededSizeMib = 1;
        }
        SUBCASE("a little above a size limit of whole MiB") {
            stack.set_byte_budget(4 * MIB);
            stack.set_size_limit(2 * MIB);
            bytes = 2 * MIB;
            neededSizeMib = 3;
        }
        SUBCASE("a delete") {
            deletes = true;
        }
        add_blob(editor.context().registry(), value, deletes ? command_flags::DELETES : command_flags::NONE);
        editor.context().set_scene_dirty(false);
        protocol_request request = request_of("test.blob", blob_of(bytes), 0);
        request.coalesceKey = 7;
        const std::optional<protocol_response> refused = editor.context().dispatcher().dispatch(request);
        REQUIRE(refused.has_value());
        CHECK_FALSE(refused->ok);
        CHECK(refused->asked);
        // Nothing has been changed while it asks.
        CHECK(*value == 0);
        CHECK(stack.size() == 1);
        CHECK_FALSE(editor.context().scene_dirty());
        const std::optional<unrecorded_request> &asked = editor.context().unrecorded_prompt();
        REQUIRE(asked.has_value());
        CHECK(asked->label == "Blob");
        CHECK(asked->reason == refused->errorDetails.root()["reason"].as_string());
        CHECK(asked->neededSizeMib == neededSizeMib);
        CHECK(asked->deletes == deletes);
        CHECK(asked->request.command == "test.blob");
        CHECK(asked->request.args == request.args);
        CHECK(asked->request.coalesceKey == 7);
        CHECK_FALSE(asked->request.allowUnrecorded);

        // Dismissed, it leaves everything as it was.
        editor.context().dismiss_unrecorded_prompt();
        CHECK_FALSE(editor.context().unrecorded_prompt().has_value());
        CHECK_FALSE(editor.context().take_unrecorded_prompt().has_value());
        CHECK(*value == 0);
        CHECK(stack.size() == 1);

        // Continued, the same request runs without a record.
        CHECK(send_local(editor, "test.blob", blob_of(bytes)).asked);
        const std::optional<protocol_request> allowed = editor.context().take_unrecorded_prompt();
        REQUIRE(allowed.has_value());
        CHECK_FALSE(editor.context().unrecorded_prompt().has_value());
        CHECK(allowed->allowUnrecorded);
        const std::optional<protocol_response> ran = editor.context().dispatcher().dispatch(*allowed);
        REQUIRE(ran.has_value());
        REQUIRE(ran->ok);
        CHECK(ran->result.root()["unrecorded"].as_bool());
        CHECK(*value == 1);
        CHECK(stack.size() == 0);
    }

    TEST_CASE("command_dispatcher - only a refused request of a window's own UI that may run raises the question") {
        editor_test::headless_editor editor = {};
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        add_blob(editor.context().registry(), value);
        editor.context().undo().set_byte_budget(64 * KIB);
        editor.context().set_unrecorded_prompt_enabled(true);
        protocol_response answer = {};
        SUBCASE("a protocol client's request") {
            answer = editor.send("test.blob", blob_of(100 * KIB));
        }
        SUBCASE("a child of the UI's batch") {
            const core::json::document commands = core::json::array({child("test.blob", blob_of(100 * KIB))});
            answer = send_local(editor, "editor.batch", core::json::object({{"commands", commands}}));
        }
        SUBCASE("a session nobody answers in") {
            editor.context().set_unrecorded_prompt_enabled(false);
            answer = send_local(editor, "test.blob", blob_of(100 * KIB));
        }
        SUBCASE("another refusal") {
            answer = send_local(editor, "test.no_such_command", core::json::document::object());
        }
        CHECK_FALSE(answer.ok);
        CHECK_FALSE(answer.asked);
        CHECK_FALSE(editor.context().unrecorded_prompt().has_value());
        CHECK(*value == 0);
    }

    TEST_CASE("command_dispatcher - with the question turned off the UI's change runs at once, a delete still asks") {
        editor_test::headless_editor editor = {};
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        bool isAsked = false;
        SUBCASE("a change") {
            add_blob(editor.context().registry(), value);
        }
        SUBCASE("a delete") {
            add_blob(editor.context().registry(), value, command_flags::DELETES);
            isAsked = true;
        }
        (void) editor.create_entity("first");
        editor.context().undo().set_byte_budget(64 * KIB);
        editor.context().user_settings().warnUnrecorded = false;
        // Somebody else's request, and one of a session that could not have asked, are still refused.
        CHECK(send_local(editor, "test.blob", blob_of(100 * KIB)).errorCode == protocol_error_code::UNDO_TOO_LARGE);
        editor.context().set_unrecorded_prompt_enabled(true);
        CHECK(editor.fail("test.blob", blob_of(100 * KIB)) == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(*value == 0);
        CHECK(editor.context().undo().size() == 1);

        const testing::log_capture logs = {};
        const protocol_response answer = send_local(editor, "test.blob", blob_of(100 * KIB));
        CHECK(answer.ok == !isAsked);
        CHECK(answer.asked == isAsked);
        CHECK(editor.context().unrecorded_prompt().has_value() == isAsked);
        CHECK(*value == (isAsked ? 0 : 1));
        CHECK(editor.context().undo().size() == (isAsked ? 1 : 0));
        CHECK(logs.contains(core::log_level::WARN, "Blob: not recorded for undo.") == !isAsked);
    }

    TEST_CASE("command_dispatcher - a command that finds no undo room after its wait is asked about like one refused "
      "at its dispatch (#395)") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        context.set_unrecorded_prompt_enabled(true);
        std::vector<async_reply> parked = {};
        usize ran = 0;
        command_descriptor late = {};
        late.name = "test.late_blob";
        late.flags = command_flags::ASYNC | command_flags::MUTATES;
        late.handler = [&parked](command_invocation &invocation) -> core::result<command_outcome> {
            parked.push_back(invocation.reply);
            return command_outcome{};
        };
        CONJURE_REQUIRE_OK(context.registry().add(std::move(late)));
        // What such a command does when its wait is over: it asks for undo room before it changes anything, with an
        // invocation of its own that says what the request allowed.
        const auto finish = [&](const async_reply &reply, u32 clientId) {
            const core::json::document none = core::json::document::object();
            command_invocation later{context, none.root(), clientId, reply, {}};
            later.allowUnrecorded = reply.allows_unrecorded();
            undo_size size = {};
            size.memory = context.undo().memory_budget() + 1;
            const core::result<undo_keeping> keeping = context.dispatcher().reserve_undo(later, "Late Blob", size);
            if (!keeping.has_value()) {
                REQUIRE(keeping.get_error().is(protocol_error_code::UNDO_TOO_LARGE));
                reply.fail(
                  protocol_error_code::UNDO_TOO_LARGE,
                  std::string(keeping.get_error().message()),
                  std::move(later.errorDetails)
                );
                return;
            }
            REQUIRE(keeping.value() == undo_keeping::UNRECORDED);
            ++ran;
            command_outcome outcome = {};
            outcome.label = "Late Blob";
            outcome.unrecorded = true;
            outcome.unrecordedReason = later.unrecordedReason;
            reply.succeed_mutation(std::move(outcome));
        };

        SUBCASE("the window's own request: the question is raised, and Continue runs it without a record") {
            const core::json::document args = core::json::document::object();
            REQUIRE_FALSE(context.dispatcher().dispatch(request_of("test.late_blob", args, 0)).has_value());
            REQUIRE(parked.size() == 1);
            CHECK_FALSE(parked[0].allows_unrecorded());
            REQUIRE_FALSE(context.unrecorded_prompt().has_value());
            finish(parked[0], 0);
            CHECK(ran == 0);
            const std::optional<unrecorded_request> &asked = context.unrecorded_prompt();
            REQUIRE(asked.has_value());
            CHECK(asked->label == "Late Blob");
            CHECK(asked->request.command == "test.late_blob");
            CHECK_FALSE(asked->request.allowUnrecorded);
            // The reply is answered: it allows nothing any more.
            CHECK_FALSE(parked[0].allows_unrecorded());

            const std::optional<protocol_request> allowed = context.take_unrecorded_prompt();
            REQUIRE(allowed.has_value());
            CHECK(allowed->allowUnrecorded);
            REQUIRE_FALSE(context.dispatcher().dispatch(*allowed).has_value());
            REQUIRE(parked.size() == 2);
            CHECK(parked[1].allows_unrecorded());
            finish(parked[1], 0);
            CHECK(ran == 1);
            CHECK_FALSE(context.unrecorded_prompt().has_value());
        }
        SUBCASE("a client's request gets the refusal with its details, and nobody is asked") {
            editor_test::parked_client client(editor);
            REQUIRE_FALSE(client.dispatch("test.late_blob").has_value());
            REQUIRE(parked.size() == 1);
            CHECK_FALSE(parked[0].allows_unrecorded());
            finish(parked[0], client.client_id());
            const protocol_response answered = client.wait();
            REQUIRE_FALSE(answered.ok);
            CHECK(answered.errorCode == protocol_error_code::UNDO_TOO_LARGE);
            CHECK(answered.errorDetails.root()["allowable"].as_bool());
            CHECK_FALSE(answered.asked);
            CHECK_FALSE(context.unrecorded_prompt().has_value());
            CHECK(ran == 0);
        }
    }

    TEST_CASE("command_dispatcher - the question about a change stays until it is answered or its project goes") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const std::shared_ptr<i64> value = std::make_shared<i64>(0);
        add_blob(context.registry(), value);
        const std::string guid = editor.create_entity("first");
        context.undo().set_byte_budget(1);
        context.set_unrecorded_prompt_enabled(true);
        REQUIRE(send_local(editor, "entity.destroy", core::json::object({{"entity", guid}})).asked);
        const std::string label = context.unrecorded_prompt()->label;

        // A second one is only refused, and a client that clears the history does not take the first away.
        const protocol_response second = send_local(editor, "test.blob", blob_of(100));
        CHECK(second.errorCode == protocol_error_code::UNDO_TOO_LARGE);
        CHECK_FALSE(second.asked);
        (void) editor.ok("history.clear");
        REQUIRE(context.unrecorded_prompt().has_value());
        CHECK(context.unrecorded_prompt()->label == label);

        SUBCASE("a scene opened meanwhile: the request was not meant for it") {
            (void) editor.ok("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
            const std::optional<protocol_request> allowed = context.take_unrecorded_prompt();
            REQUIRE(allowed.has_value());
            CHECK(context.dispatcher().dispatch(*allowed)->errorCode == protocol_error_code::STALE_STATE);
        }
        SUBCASE("another project") {
            const std::filesystem::path other = editor.project_directory() / "second";
            editor_test::write_project(other, "second");
            editor.trust_project(other);
            (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}, {"discard", true}}));
            editor.pump(1);
            REQUIRE(context.project()->description().name == "second");
            CHECK_FALSE(context.unrecorded_prompt().has_value());
            CHECK(context.unrecorded_prompt_enabled());
        }
    }

    TEST_CASE("command_dispatcher - the question also takes a refusal that comes at an asynchronous completion") {
        editor_test::headless_editor editor = {};
        async_rename command = {};
        command.install(editor.context());
        const std::string guid = editor.create_entity("Before");
        editor.context().set_unrecorded_prompt_enabled(true);
        std::vector<protocol_response> local = {};
        const core::event_subscription token = editor.context().dispatcher().on_local_response().subscribe(
          [&local](const protocol_response &response) {
              local.push_back(response);
          }
        );
        const protocol_request request = request_of(async_rename::NAME, rename_args(guid, "After"), 0);
        REQUIRE_FALSE(editor.context().dispatcher().dispatch(request).has_value());
        editor.context().undo().set_byte_budget(1);
        const testing::log_capture logs = {};
        command.finish(editor.context(), 0);
        editor.pump(1);
        REQUIRE(local.size() == 1);
        CHECK(local.front().errorCode == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(local.front().asked);
        REQUIRE(editor.context().unrecorded_prompt().has_value());
        CHECK(editor.context().unrecorded_prompt()->request.command == async_rename::NAME);
        CHECK_FALSE(logs.contains(core::log_level::WARN, "failed"));
    }

    TEST_CASE("command_dispatcher - execute runs a request in process for the local client") {
        editor_test::headless_editor editor = {};
        command_request request = {};
        request.name = "entity.create";
        request.args = core::json::object({{"name", "local"}});
        const core::result<core::json::document> result = editor.context().dispatcher().execute(request);
        CONJURE_REQUIRE_OK(result);
        CHECK_FALSE(result.value().root()["guid"].as_string().empty());
        command_request bad = {};
        bad.name = "entity.create";
        bad.args = core::json::object({{"name", 1}});
        CONJURE_CHECK_ERROR(editor.context().dispatcher().execute(bad), protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().undo().entries().front()->clientId == 0);
    }

    TEST_CASE("command_dispatcher - a failing handler leaves no undo entry and no revision change") {
        editor_test::headless_editor editor = {};
        const u64 before = editor.context().revision();
        CHECK(editor.fail(
          "entity.destroy",
          core::json::object({{"entity", "Missing/Path"}})
        ) == protocol_error_code::ENTITY_NOT_FOUND);
        CHECK(editor.context().revision() == before);
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("command_dispatcher - a mutation while playing is executed but not recorded, with one warning") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("keep");
        (void) editor.ok("play.start");
        editor.clear_events();
        (void) editor.create_entity("transient");
        (void) editor.create_entity("transient2");
        CHECK(editor.context().undo().frozen());
        CHECK(editor.context().undo().size() == 1);
        int warnings = 0;
        for (const protocol_event &event : editor.events()) {
            if (event.name == "warning" && event.data.root()["code"].as_string() == "UNRECORDED_PLAY_EDIT") {
                ++warnings;
            }
        }
        CHECK(warnings == 1);
        (void) editor.ok("play.stop");
        CHECK(editor.scene().world().entity_count() == 1);
    }

    TEST_CASE("regression - code sweep F089 a file command run while playing is kept and undoable after play.stop") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("keep");
        const usize historyBefore = editor.context().undo().size();
        const std::filesystem::path file = script_file(editor, "Live.cs");
        (void) editor.ok("play.start");
        editor.clear_events();
        (void) editor.ok("script.write", editor_test::script_write_args("Live.cs", "// written while playing"));

        // Neither on the frozen stack nor dropped: the play controller holds it until play.stop.
        CHECK(editor.context().undo().frozen());
        CHECK(editor.context().undo().size() == historyBefore);
        CHECK(editor.context().play().kept_file_edits() == 1);
        CHECK(editor.fail("history.undo") == protocol_error_code::WRONG_PLAY_STATE);
        REQUIRE(std::filesystem::is_regular_file(file));
        // The warning names the edit that persists, and nothing claims that play.stop discards it.
        const std::vector<protocol_event> kept = editor.warnings("PLAY_FILE_EDIT");
        REQUIRE(kept.size() == 1);
        CHECK(kept[0].data.root()["cmd"].as_string() == "script.write");
        CHECK(kept[0].data.root()["message"].as_string().find("File changes during play") != std::string_view::npos);
        CHECK(editor.warnings("UNRECORDED_PLAY_EDIT").empty());

        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["fileChanges"].as_u64() == 1);
        CHECK(stopped.root()["state"].as_string() == "editing");
        // play.stop restores the scene, not the file.
        CHECK(std::filesystem::is_regular_file(file));
        CHECK(editor.context().play().kept_file_edits() == 0);
        REQUIRE(editor.context().undo().size() == historyBefore + 1);
        const undo_entry *entry = editor.context().undo().entries().back();
        CHECK(entry->label == "File changes during play");
        CHECK(entry->label == play_controller::FILE_EDITS_LABEL);
        CHECK(entry->undo.size() == 1);
        CHECK(entry->redo.size() == 1);
        CHECK(entry->clientId == editor.client_id());

        const core::json::document undone = editor.ok("history.undo");
        CHECK(undone.root()["labels"][0].as_string() == "File changes during play");
        CHECK_FALSE(std::filesystem::exists(file));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == "// written while playing");
        CHECK(editor.scene().world().entity_count() == 1);
    }

    TEST_CASE("regression - code sweep F089 a batch run while playing keeps its file commands, not its scene edits") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path first = script_file(editor, "First.cs");
        const std::filesystem::path second = script_file(editor, "Second.cs");
        const std::filesystem::path folder = editor.project_directory() / "assets" / "from_batch";
        (void) editor.ok("play.start");
        editor.clear_events();
        (void) editor.ok(
          "editor.batch",
          core::json::object({
            {"commands",
             core::json::array({
               child("entity.create", core::json::object({{"name", "InBatch"}})),
               child("script.write", editor_test::script_write_args("First.cs", "// first")),
               child("asset.create_folder", core::json::object({{"path", "from_batch"}})),
             })},
          })
        );
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.context().play().kept_file_edits() == 2);
        // One warning for the file edits, naming the first, and one for the scene edit that will be discarded.
        const std::vector<protocol_event> kept = editor.warnings("PLAY_FILE_EDIT");
        REQUIRE(kept.size() == 1);
        CHECK(kept[0].data.root()["cmd"].as_string() == "script.write");
        CHECK(editor.warnings("UNRECORDED_PLAY_EDIT").size() == 1);
        // A command outside the batch joins the same entry, and the session warns only once.
        (void) editor.ok("script.write", editor_test::script_write_args("Second.cs", "// second"));
        CHECK(editor.warnings("PLAY_FILE_EDIT").size() == 1);

        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 3);
        CHECK(editor.scene().world().entity_count() == 0);
        REQUIRE(editor.context().undo().size() == 1);
        const undo_entry *entry = editor.context().undo().entries().back();
        CHECK(entry->label == play_controller::FILE_EDITS_LABEL);
        REQUIRE(entry->redo.size() == 3);
        CHECK(entry->redo[0].name == "script.write");
        CHECK(entry->redo[1].name == "asset.create_folder");
        CHECK(entry->redo[2].name == "script.write");
        CHECK(std::filesystem::is_regular_file(first));
        CHECK(std::filesystem::is_regular_file(second));
        CHECK(std::filesystem::is_directory(folder));

        // One step takes all three back, newest first, and one step brings them back.
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK_FALSE(std::filesystem::exists(first));
        CHECK_FALSE(std::filesystem::exists(second));
        CHECK_FALSE(std::filesystem::exists(folder));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(first) == "// first");
        CHECK(editor_test::read_text_file(second) == "// second");
        CHECK(std::filesystem::is_directory(folder));
    }

    TEST_CASE("regression - code sweep F089 a batch that rolls back while playing keeps no file edit") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path rolledBack = script_file(editor, "RolledBack.cs");
        const std::filesystem::path survivor = script_file(editor, "Survivor.cs");
        const core::json::document missing = child(
          "entity.rename",
          core::json::object({{"entity", "Missing/Path"}, {"name", "x"}})
        );
        (void) editor.ok("play.start");
        editor.clear_events();
        const protocol_response atomic = editor.send(
          "editor.batch",
          core::json::object({
            {"commands",
             core::json::array({
               child("script.write", editor_test::script_write_args("RolledBack.cs", "// gone again")),
               missing,
             })},
          })
        );
        REQUIRE_FALSE(atomic.ok);
        CHECK(atomic.errorDetails.root()["failedIndex"].as_i64() == 1);
        // The rollback undid the write through its inverse, so there is nothing left to undo later.
        CHECK_FALSE(std::filesystem::exists(rolledBack));
        CHECK(editor.context().play().kept_file_edits() == 0);
        CHECK(editor.warnings("PLAY_FILE_EDIT").empty());

        // Without atomic the child that succeeded stands, and so does its inverse.
        (void) editor.ok(
          "editor.batch",
          core::json::object({
            {"atomic", false},
            {"commands",
             core::json::array({
               child("script.write", editor_test::script_write_args("Survivor.cs", "// stays")),
               missing,
             })},
          })
        );
        CHECK(std::filesystem::is_regular_file(survivor));
        CHECK(editor.context().play().kept_file_edits() == 1);

        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 1);
        REQUIRE(editor.context().undo().size() == 1);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(survivor));
    }

    TEST_CASE("history - the scene is clean only on returning to its saved edit") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto guid = editor.create_entity("Original");
        const auto rename = [&](std::string_view name) {
            auto request = request_of("entity.rename", rename_args(guid, name), editor.client_id());
            request.coalesceKey = 17;
            const auto response = context.dispatcher().dispatch(request);
            REQUIRE(response.has_value());
            REQUIRE(response->ok);
        };
        rename("Saved");
        (void) editor.ok("scene.save");
        const usize saved = context.undo().cursor();
        REQUIRE_FALSE(context.scene_dirty());
        SUBCASE("paste and undo clear the close prompt") {
            const auto copy = editor.ok("entity.copy", core::json::object({{"entities", core::json::array({guid})}}));
            (void) editor.ok("entity.paste", core::json::object({{"document", copy}}));
            REQUIRE(context.scene_dirty());
            (void) editor.ok("history.undo");
            CHECK_FALSE(context.scene_dirty());
            (void) editor.ok("scene.close");
        }
        SUBCASE("the same drag key cannot overwrite Save and both directions cross it") {
            rename("Later");
            REQUIRE(context.undo().cursor() == saved + 1);
            (void) editor.ok("history.undo");
            CHECK_FALSE(context.scene_dirty());
            (void) editor.ok("history.undo");
            CHECK(context.scene_dirty());
            (void) editor.ok("history.redo");
            CHECK_FALSE(context.scene_dirty());
            (void) editor.ok("history.redo");
            CHECK(context.scene_dirty());
        }
        SUBCASE("the saved row is lost on a different branch at the same depth") {
            (void) editor.ok("history.undo");
            rename("Other");
            REQUIRE(context.undo().cursor() == saved);
            (void) editor.ok("history.undo");
            (void) editor.ok("history.redo");
            CHECK(context.scene_dirty());
        }
        SUBCASE("a file step and temporary Play edits keep the document clean") {
            (void) editor.ok("asset.create_folder", core::json::object({{"path", "textures"}}));
            (void) editor.ok("play.start");
            (void) editor.create_entity("Temporary");
            (void) editor.ok("play.stop");
            CHECK_FALSE(context.scene_dirty());
            rename("Later");
            (void) editor.ok("history.undo");
            CHECK_FALSE(context.scene_dirty());
            (void) editor.ok("history.undo");
            CHECK_FALSE(context.scene_dirty());
        }
        SUBCASE("the start of an opened file ceases to match after an eviction") {
            (void) editor.ok("scene.open", core::json::object({{"path", context.scene_path()}}));
            context.undo().set_max_depth(1);
            (void) editor.create_entity("First");
            (void) editor.ok("history.undo");
            CHECK_FALSE(context.scene_dirty());
            (void) editor.ok("history.redo");
            (void) editor.create_entity("Second");
            (void) editor.ok("history.undo");
            CHECK(context.scene_dirty());
        }
        SUBCASE("cleared and unrecordable edits stay dirty through later undo") {
            SUBCASE("clear") {
                (void) editor.ok("history.clear");
            }
            SUBCASE("unrecorded") {
                const auto value = std::make_shared<i64>(0);
                add_blob(context.registry(), value);
                context.undo().set_byte_budget(64 * KIB);
                REQUIRE(send_allowed(editor, "test.blob", blob_of(100 * KIB)).ok);
                CHECK(*value == 1);
            }
            CHECK(context.scene_dirty());
            (void) editor.create_entity("Next");
            (void) editor.ok("history.undo");
            CHECK(context.scene_dirty());
            (void) editor.ok("scene.save");
            CHECK_FALSE(context.scene_dirty());
        }
    }

    TEST_CASE("regression - code sweep F473 file commands, their undo and redo leave a saved scene clean") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Saved");
        (void) editor.ok("scene.save");
        REQUIRE_FALSE(editor.context().scene_dirty());
        // Outside assets://, so the import copies it and records the copy.
        (void) editor_test::write_tiny_png(editor.project_directory() / "plain.png");
        const usize before = editor.context().undo().size();

        // Every one is ON_DISK: recorded for undo, bumping the revision, and not a change to the scene.
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"startup_scene", "scenes/test.scene.json"}})}})
        );
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "textures"}}));
        (void) editor.ok(
          "asset.import",
          core::json::object({{"source", "plain.png"}, {"destination", "textures/plain.png"}})
        );
        (void) editor.ok("asset.delete", core::json::object({{"asset", "textures/plain.png"}}));
        (void) editor.ok("script.write", editor_test::script_write_args("Mover.cs", "class Mover {}"));
        CHECK(editor.context().undo().size() == before + 5);
        CHECK_FALSE(editor.context().scene_dirty());

        // Undo of the script, then of asset.delete, which runs asset.restore: the file is back, the scene clean.
        (void) editor.ok("history.undo", core::json::object({{"count", 2}}));
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "textures" / "plain.png"));
        CHECK_FALSE(editor.context().scene_dirty());
        (void) editor.ok("history.undo", core::json::object({{"count", 3}}));
        CHECK_FALSE(editor.context().scene_dirty());
        (void) editor.ok("history.redo", core::json::object({{"count", 5}}));
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "textures" / "plain.png"));
        CHECK_FALSE(editor.context().scene_dirty());

        // A scene edit still marks the scene, and so does its undo once the scene is saved again.
        (void) editor.create_entity("Edited");
        CHECK(editor.context().scene_dirty());
        (void) editor.ok("scene.save");
        (void) editor.ok("history.undo");
        CHECK(editor.context().scene_dirty());
    }

    TEST_CASE("regression - code sweep F089 the warning of a scene edit while playing says which edits persist") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        editor.clear_events();
        (void) editor.create_entity("transient");
        const std::vector<protocol_event> warnings = editor.warnings("UNRECORDED_PLAY_EDIT");
        REQUIRE(warnings.size() == 1);
        const std::string_view message = warnings[0].data.root()["message"].as_string();
        CHECK(message.find("scene edit") != std::string_view::npos);
        CHECK(message.find("on_disk") != std::string_view::npos);
        CHECK(message.find("File changes during play") != std::string_view::npos);
        // It names the commands whose edits persist, read from the registry, and only those.
        const std::array<std::string_view, 4> keptCommands = {
            "asset.delete", "prefab.apply", "project.set_settings", "script.write",
        };
        for (const std::string_view kept : keptCommands) {
            CHECK_MESSAGE(message.find(kept) != std::string_view::npos, kept);
        }
        const std::array<std::string_view, 4> otherCommands = {
            "entity.create", "prefab.create", "scene.save", "asset.list",
        };
        for (const std::string_view other : otherCommands) {
            CHECK_MESSAGE(message.find(other) == std::string_view::npos, other);
        }
        // A scene edit is not a file edit: nothing is kept for play.stop, and nothing is pushed there.
        CHECK(editor.warnings("PLAY_FILE_EDIT").empty());
        CHECK(editor.context().play().kept_file_edits() == 0);
        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 0);
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.scene().world().entity_count() == 0);
    }

    TEST_CASE("command_dispatcher - a file command that records nothing is not kept while playing") {
        editor_test::headless_editor editor = {};
        // Registering a file that already lives under assets:// has nothing to undo (skipRecording).
        const std::filesystem::path inPlace = editor_test::write_tiny_png(
          editor.project_directory() / "assets" / "textures" / "in_place.png"
        );
        (void) editor.ok("play.start");
        editor.clear_events();
        const core::json::document imported = editor.ok(
          "asset.import",
          core::json::object({{"source", "textures/in_place.png"}})
        );
        CHECK_FALSE(imported.root()["copied"].as_bool());
        CHECK(editor.context().play().kept_file_edits() == 0);
        CHECK(editor.warnings("PLAY_FILE_EDIT").empty());
        CHECK(editor.warnings("UNRECORDED_PLAY_EDIT").empty());
        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 0);
        CHECK(editor.context().undo().size() == 0);
        CHECK(std::filesystem::is_regular_file(inPlace));
    }

    TEST_CASE("regression - code sweep F187 an inspect-only client's command is refused before anything of it is "
              "looked at") {
        editor_test::headless_editor editor = {};
        (void) gated_server(editor);
        editor_test::loopback_session session(editor);
        CHECK(session.ok("session.hello", hello_args(INSPECT_TOKEN)).root()["access"].as_string() == "inspect");
        const u64 revision = editor.context().revision();
        protocol_response response = {};

        SUBCASE("a mutation with good arguments") {
            response = session.request("entity.create", core::json::object({{"name", "Intruder"}}));
        }
        SUBCASE("a mutation with arguments the schema would refuse: UNAUTHORISED, not INVALID_ARGS") {
            response = session.request("entity.create", core::json::object({{"name", 5}}));
        }
        SUBCASE("a command whose play state is wrong: UNAUTHORISED, not WRONG_PLAY_STATE") {
            response = session.request("play.pause");
        }
        SUBCASE("a command that changes no scene but is not read_only") {
            response = session.request("selection.clear");
        }
        SUBCASE("a file written anywhere on disk") {
            response = session.request("view.screenshot", core::json::object({{"path", "shot.png"}}));
        }
        SUBCASE("a batch, even one of read_only children") {
            core::json::document commands = core::json::document::array();
            commands.push_back(child("scene.info", core::json::document::object()));
            response = session.request("editor.batch", core::json::object({{"commands", commands}}));
        }
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::UNAUTHORISED);
        CHECK(response.errorDetails.root()["required"].as_string() == "full_control");
        CHECK(response.errorDetails.root()["granted"].as_string() == "inspect");
        CHECK(response.errorMessage.find("read_only") != std::string::npos);
        CHECK(response.errorMessage.find(FULL_TOKEN) == std::string::npos);
        CHECK(response.errorMessage.find(INSPECT_TOKEN) == std::string::npos);
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().dispatcher().pending_count() == 0);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "shot.png"));
        // The client stays, and still gets what its token opens.
        CHECK(session.client().is_connected());
        CHECK(session.ok("scene.info").root().contains("entityCount"));
    }

    TEST_CASE("command_dispatcher - an inspect-only client's editor.quit is refused at once, also while an export "
              "runs") {
        // Held until the export ended, it would run after its client had left, when nothing says what it may do.
        editor_test::headless_editor editor = {};
        (void) gated_server(editor);
        editor_test::loopback_session session(editor);
        (void) session.ok("session.hello", hello_args(INSPECT_TOKEN));
        const std::shared_ptr<bool> running = std::make_shared<bool>(false);
        editor.context().set_export_cancel_flag(running);
        CHECK(session.request("editor.quit").errorCode == protocol_error_code::UNAUTHORISED);
        CHECK(
          session.request("project.open", core::json::object({{"path", "elsewhere"}})).errorCode ==
          protocol_error_code::UNAUTHORISED
        );
        CHECK(session.request("project.close").errorCode == protocol_error_code::UNAUTHORISED);
        CHECK_FALSE(editor.application().has_pending_project_open());
        CHECK_FALSE(editor.application().is_quit_requested());
        // A full-control client's quit waits, and the audit log has it from the moment it was accepted.
        (void) session.ok("session.hello", hello_args(FULL_TOKEN));
        protocol_request request = {};
        request.id = make_id(77);
        request.command = "editor.quit";
        session.client().send_raw(serialise(request) + "\n");
        editor.pump(2);
        CHECK_FALSE(editor.application().is_quit_requested());
        const std::vector<core::json::document> records = audit_records(editor);
        REQUIRE_FALSE(records.empty());
        CHECK(records.back().root()["cmd"].as_string() == "editor.quit");
        CHECK(records.back().root()["async"].as_bool(false));
    }

    TEST_CASE("command_dispatcher - an inspect-only client learns that a command is unknown, as any client does") {
        editor_test::headless_editor editor = {};
        (void) gated_server(editor);
        editor_test::loopback_session session(editor);
        (void) session.ok("session.hello", hello_args(INSPECT_TOKEN));
        const protocol_response response = session.request("entity.craete");
        CHECK(response.errorCode == protocol_error_code::UNKNOWN_COMMAND);
        CHECK(response.errorDetails.root()["didYouMean"].size() >= 1);
    }

    TEST_CASE("command_dispatcher - an inspect-only client runs the read_only commands, asynchronous ones included") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Watched");
        (void) editor.ok("script.write", editor_test::script_write_args("Watcher.cs", "class Watcher {}"));
        (void) gated_server(editor);
        editor_test::loopback_session session(editor);
        (void) session.ok("session.hello", hello_args(INSPECT_TOKEN));

        CHECK(session.ok("entity.find", core::json::object({{"name", "Watched"}})).root()["total"].as_u64() == 1);
        CHECK(session.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "Watched");
        CHECK(session.ok("script.read", core::json::object({{"path", "Watcher.cs"}})).root()["source"].as_string()
              == "class Watcher {}");
        CHECK(session.ok("editor.wait_frames", core::json::object({{"frames", 2}})).root().contains("frame"));
        CHECK(session.ok("session.ping").root().contains("revision"));
        // Its own subscriptions are its own business.
        (void) session.ok("session.subscribe", core::json::object({{"events", core::json::document::array()}}));

        SUBCASE("script.read does not reach the token files: its paths end inside assets/") {
            const protocol_response outside = session.request(
              "script.read",
              core::json::object({{"path", "../.conjure/ai_token"}})
            );
            CHECK(outside.errorCode == protocol_error_code::INVALID_ARGS);
        }
        SUBCASE("the full-control token raises the client, and the inspect token lowers it again") {
            const core::json::document raised = session.ok("session.hello", hello_args(FULL_TOKEN));
            CHECK(raised.root()["access"].as_string() == "full_control");
            (void) session.ok("entity.rename", core::json::object({{"entity", guid}, {"name", "Renamed"}}));
            const core::json::document lowered = session.ok("session.hello", hello_args(INSPECT_TOKEN));
            CHECK(lowered.root()["access"].as_string() == "inspect");
            const protocol_response refused = session.request(
              "entity.rename",
              core::json::object({{"entity", guid}, {"name", "Again"}})
            );
            CHECK(refused.errorCode == protocol_error_code::UNAUTHORISED);
            // A wrong token in between is refused by the handler and changes nothing.
            const protocol_response wrong = session.request("session.hello", hello_args("wrong"));
            CHECK(wrong.errorCode == protocol_error_code::UNAUTHORISED);
            CHECK_FALSE(wrong.errorDetails.root().contains("required"));
            CHECK(session.ok("session.ping").root().contains("frame"));
            CHECK(session.request("history.undo").errorCode == protocol_error_code::UNAUTHORISED);
        }
    }

    TEST_CASE("command_dispatcher - the editor's own clients have full control whatever tokens are set") {
        editor_test::headless_editor editor = {};
        (void) gated_server(editor);
        // The fixture's client has no transport: the UI, an --exec run and an editor.exec_file task are like it.
        CHECK(editor.ok("session.hello").root()["access"].as_string() == "full_control");
        CHECK(editor.ok("session.hello", hello_args(INSPECT_TOKEN)).root()["access"].as_string() == "full_control");
        (void) editor.create_entity("Made in process");
        CHECK(editor.scene().world().entity_count() == 1);
        // The UI's client 0 as well.
        command_request request = {};
        request.name = "entity.create";
        request.args = core::json::object({{"name", "Made by the UI"}});
        CONJURE_REQUIRE_OK(editor.context().dispatcher().execute(request));
        CHECK(editor.scene().world().entity_count() == 2);
    }

    TEST_CASE("regression - code sweep F187 session.hello does not log a client name that holds a token") {
        editor_test::headless_editor editor = {};
        (void) gated_server(editor);
        editor_test::loopback_session session(editor);
        // The line in question is an INFO; the fixture's editor logs from WARN up.
        const editor_test::info_log_scope infoLogging = {};
        // The token in the wrong argument as well as in the right one.
        (void) session.ok(
          "session.hello",
          core::json::object({{"token", INSPECT_TOKEN}, {"clientName", std::format("agent {}", FULL_TOKEN)}})
        );
        CHECK_FALSE(editor.log().contains(FULL_TOKEN));
        CHECK_FALSE(editor.log().contains(INSPECT_TOKEN));
        CHECK_FALSE(editor.log().contains("says hello"));
        (void) session.ok("session.hello", core::json::object({{"token", INSPECT_TOKEN}, {"clientName", "agent"}}));
        CHECK(editor.log().contains(core::log_level::INFO, "says hello as 'agent' (inspect access)"));
    }

    TEST_CASE("regression - code sweep F187 a command name that holds a token is not passed on in command.executed") {
        editor_test::headless_editor editor = {};
        (void) gated_server(editor);
        // The fixture's own client listens the way another connected client would.
        const u64 everything = default_subscriptions() | event_bit(editor_event::COMMAND_EXECUTED);
        editor.context().events().set_subscriptions(editor.client_id(), everything);
        editor_test::loopback_session session(editor);
        (void) session.ok("session.hello", hello_args(FULL_TOKEN));
        editor.clear_events();

        // A hello sent as one text: the token sits in what the editor takes for the command name.
        const protocol_response slip = session.request(std::format("session.hello {}", INSPECT_TOKEN));
        CHECK(slip.errorCode == protocol_error_code::UNKNOWN_COMMAND);
        (void) session.ok("session.ping");

        std::vector<std::string> names = {};
        for (const protocol_event &event : editor.events()) {
            CAPTURE(event.name);
            CHECK(serialise(event).find(INSPECT_TOKEN) == std::string::npos);
            CHECK(serialise(event).find(FULL_TOKEN) == std::string::npos);
            if (event.name == "command.executed") {
                names.emplace_back(event.data.root()["cmd"].as_string());
            }
        }
        // The slip is still announced, without what was slipped; every other name is passed on as it is.
        REQUIRE(names.size() == 2);
        CHECK(names[0] == audit_log::TOKEN_MARK);
        CHECK(names[1] == "session.ping");
        CHECK_FALSE(editor.log().contains(INSPECT_TOKEN));
    }

    TEST_CASE("regression - code sweep F187 every request of a transport client reaches the audit log, the editor's "
              "own requests do not") {
        editor_test::headless_editor editor = {};
        (void) gated_server(editor);
        const std::filesystem::path log = editor.project_directory() / ".conjure" / "ai_audit.log";
        // The editor's own client is not a protocol client: no record, and not even a file.
        (void) editor.create_entity("Made in process");
        editor.pump(1);
        CHECK_FALSE(std::filesystem::exists(log));

        editor_test::loopback_session session(editor);
        const u32 id = session.client().client_id();
        (void) session.ok("session.hello", hello_args(INSPECT_TOKEN));
        (void) session.ok("scene.info");
        CHECK(session.request("entity.create", core::json::object({{"name", "Refused"}})).errorCode
              == protocol_error_code::UNAUTHORISED);
        (void) session.ok("session.hello", hello_args(FULL_TOKEN));
        const std::string guid = std::string(
          session.ok("entity.create", core::json::object({{"name", "Recorded"}})).root()["guid"].as_string()
        );
        CHECK(session.request("entity.create", core::json::object({{"name", 5}})).errorCode
              == protocol_error_code::INVALID_ARGS);
        CHECK(session.request("entity.craete").errorCode == protocol_error_code::UNKNOWN_COMMAND);
        (void) session.ok("editor.wait_frames", core::json::object({{"frames", 1}}));
        // An atomic batch whose second child fails: both children are recorded, the rollback is not a request.
        core::json::document commands = core::json::document::array();
        commands.push_back(child("entity.create", core::json::object({{"name", "In a batch"}})));
        commands.push_back(child(
          "entity.rename",
          core::json::object({{"entity", "00000000-0000-4000-8000-000000000001"}, {"name", "Nobody"}})
        ));
        CHECK_FALSE(session.request("editor.batch", core::json::object({{"commands", commands}})).ok);
        // history.undo dispatches the recorded inverse: one record, for the request the client sent.
        (void) session.ok("history.undo");
        (void) editor.ok("scene.info");

        const std::vector<core::json::document> records = audit_records(editor);
        struct expected_record {
            std::string_view command = "";
            std::string_view access = "";
            std::string_view error = "";
            bool async = false;
            bool batch = false;
        };
        const std::array<expected_record, 13> expected = {
            expected_record{"session.hello", "inspect", "", false, false},
            expected_record{"scene.info", "inspect", "", false, false},
            expected_record{"entity.create", "inspect", "UNAUTHORISED", false, false},
            expected_record{"session.hello", "full_control", "", false, false},
            expected_record{"entity.create", "full_control", "", false, false},
            expected_record{"entity.create", "full_control", "INVALID_ARGS", false, false},
            expected_record{"entity.craete", "full_control", "UNKNOWN_COMMAND", false, false},
            expected_record{"editor.wait_frames", "full_control", "", true, false},
            expected_record{"editor.wait_frames", "full_control", "", false, false},
            expected_record{"entity.create", "full_control", "", false, true},
            expected_record{"entity.rename", "full_control", "ENTITY_NOT_FOUND", false, true},
            expected_record{"editor.batch", "full_control", "ENTITY_NOT_FOUND", false, false},
            expected_record{"history.undo", "full_control", "", false, false},
        };
        REQUIRE(records.size() == expected.size());
        for (usize index = 0; index < expected.size(); ++index) {
            CAPTURE(index);
            const core::json::value record = records[index].root();
            CHECK(record["cmd"].as_string() == expected[index].command);
            CHECK(record["access"].as_string() == expected[index].access);
            CHECK(record["clientId"].as_u64() == id);
            CHECK(record["transport"].as_string() == "loopback");
            CHECK(record["ok"].as_bool(false) == expected[index].error.empty());
            CHECK(record["error"].as_string() == expected[index].error);
            CHECK(record["async"].as_bool(false) == expected[index].async);
            CHECK(record["batch"].as_bool(false) == expected[index].batch);
            CHECK(record["time"].as_string().size() == 20);
        }
        CHECK(records[7].root()["asyncId"].as_string().size() == 36);
        CHECK_FALSE(records[7].root().contains("outcome"));
        CHECK(records[8].root()["asyncId"].as_string() == records[7].root()["asyncId"].as_string());
        CHECK(records[8].root()["outcome"].as_bool(false));
        CHECK(records[8].root()["args"].size() == 0);
        // What was done is on record, the tokens that were presented are not.
        CHECK(records[4].root()["args"]["name"].as_string() == "Recorded");
        CHECK(records[0].root()["args"]["token"].as_string() == audit_log::WITHHELD);
        CHECK(records[0].root()["args"]["clientName"].as_string() == "dispatcher-test");
        const std::string text = editor_test::read_text_file(log);
        CHECK(text.find(FULL_TOKEN) == std::string::npos);
        CHECK(text.find(INSPECT_TOKEN) == std::string::npos);
        CHECK(editor.scene().world().entity_count() == 1);
        CHECK(guid.size() == 36);
    }

    TEST_CASE("command_dispatcher - audit links out of order replies with repeated client ids without reply text") {
        editor_test::headless_editor editor = {};
        protocol_server &server = gated_server(editor);
        const auto parked = std::make_shared<async_reply>();
        add_long_work(editor.context().registry(), parked);
        editor_test::loopback_session session(editor);
        (void) session.ok("session.hello", hello_args(FULL_TOKEN));
        const u32 client = session.client().client_id();
        command_dispatcher &dispatcher = editor.context().dispatcher();
        const protocol_request request = request_of("test.long_work", core::json::document::object(), client, 99);
        REQUIRE_FALSE(dispatcher.dispatch(request).has_value());
        const async_reply first = *parked;
        REQUIRE_FALSE(dispatcher.dispatch(request).has_value());
        REQUIRE(server.accept_hello(client, INSPECT_TOKEN));
        parked->fail(protocol_error_code::IO_ERROR, "secret reason");
        first.succeed(core::json::object({{"text", "secret result"}}));
        server.audit().flush();

        const std::filesystem::path path = server.audit().file();
        const auto records = editor_test::read_json_lines(path);
        REQUIRE(records.size() == 5);
        CHECK(records[1].root()["asyncId"].as_string() != records[2].root()["asyncId"].as_string());
        for (usize start : {1u, 2u}) {
            const core::json::value accepted = records[start].root();
            const core::json::value outcome = records[5 - start].root();
            CHECK(accepted["asyncId"].as_string().size() == 36);
            CHECK(accepted["async"].as_bool(false));
            CHECK(outcome["asyncId"].as_string() == accepted["asyncId"].as_string());
            CHECK(outcome["outcome"].as_bool(false));
            CHECK(outcome["ok"].as_bool(false) == (start == 1));
            CHECK(outcome["cmd"].as_string() == "test.long_work");
            CHECK(outcome["access"].as_string() == "full_control");
            CHECK(outcome["clientId"].as_u64() == client);
            CHECK(outcome["transport"].as_string() == "loopback");
            CHECK_FALSE(outcome.contains("id"));
            CHECK_FALSE(outcome.contains("result"));
        }
        CHECK(records[3].root()["error"].as_string() == "IO_ERROR");
        CHECK_FALSE(records[4].root().contains("error"));
        CHECK(editor_test::read_text_file(path).find("secret ") == std::string::npos);
    }

    TEST_CASE("command_dispatcher - cancellation and timeout each close an audit link exactly once") {
        editor_test::headless_editor editor = {};
        protocol_server &server = gated_server(editor);
        editor_test::loopback_session session(editor);
        (void) session.ok("session.hello", hello_args(FULL_TOKEN));
        const u32 client = session.client().client_id();
        command_dispatcher &dispatcher = editor.context().dispatcher();
        const std::filesystem::path path = server.audit().file();
        dispatcher.set_async_timeout_seconds(0.0);
        REQUIRE_FALSE(dispatcher.dispatch(request_of(
          "editor.wait_frames", core::json::object({{"frames", 1000}}), client
        )).has_value());

        std::string_view reason = "CANCELLED";
        SUBCASE("timeout") {
            std::vector<protocol_response> responses = {};
            dispatcher.resolve_completed(responses);
            reason = "TIMEOUT";
        }
        SUBCASE("client left") {
            dispatcher.cancel_client(client);
        }
        SUBCASE("pending work cancelled") {
            dispatcher.cancel_all(protocol_error_code::CANCELLED, "the editor stopped");
        }
        SUBCASE("server stopped first") {
            server.stop();
        }
        // Check before a second cancellation could hide a missed outcome.
        server.audit().flush();
        const auto records = editor_test::read_json_lines(path);
        REQUIRE(records.size() == 3);
        CHECK(records[1].root()["asyncId"].as_string().size() == 36);
        CHECK(records[2].root()["asyncId"].as_string() == records[1].root()["asyncId"].as_string());
        CHECK(records[2].root()["outcome"].as_bool(false));
        CHECK_FALSE(records[2].root()["ok"].as_bool(true));
        CHECK(records[2].root()["error"].as_string() == reason);
        dispatcher.cancel_all(protocol_error_code::CANCELLED, "closing");
        server.stop();
        CHECK(editor_test::read_json_lines(path).size() == 3);
    }

    TEST_CASE("command_dispatcher - a late audit outcome stays in the original project") {
        editor_test::headless_editor editor = {};
        protocol_server &server = gated_server(editor);
        editor_test::loopback_session session(editor);
        (void) session.ok("session.hello", hello_args(FULL_TOKEN));
        const std::filesystem::path original = server.audit().file();
        const auto parked = std::make_shared<async_reply>();
        add_long_work(editor.context().registry(), parked);
        REQUIRE_FALSE(editor.context().dispatcher().dispatch(request_of(
          "test.long_work", core::json::document::object(), session.client().client_id()
        )).has_value());
        server.set_project_root(editor.project_directory() / "elsewhere");
        SUBCASE("the log is still there") {
            parked->succeed(core::json::document::object());
            const auto records = editor_test::read_json_lines(original);
            REQUIRE(records.size() == 3);
            CHECK(records[2].root()["asyncId"].as_string() == records[1].root()["asyncId"].as_string());
            CHECK(records[2].root()["outcome"].as_bool(false));
            CHECK(records[2].root()["ok"].as_bool(false));
        }
        SUBCASE("a removed log stays gone") {
            REQUIRE(std::filesystem::remove(original));
            parked->succeed(core::json::document::object());
            CHECK_FALSE(std::filesystem::exists(original));
        }
        server.audit().flush();
        CHECK_FALSE(std::filesystem::exists(server.audit().file()));
    }

    TEST_CASE("command_dispatcher - async refusal in the handler leaves just one synchronous audit record") {
        editor_test::headless_editor editor = {};
        (void) gated_server(editor);
        async_rename command = {};
        command.install(editor.context());
        command.set_fails_at_once(true);
        const std::string guid = editor.create_entity("Before");
        editor_test::loopback_session session(editor);
        (void) session.ok("session.hello", hello_args(FULL_TOKEN));
        const protocol_response response = session.request(async_rename::NAME, rename_args(guid, "After"));
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        const auto records = audit_records(editor);
        REQUIRE(records.size() == 2);
        CHECK(records[1].root()["error"].as_string() == "IO_ERROR");
        CHECK_FALSE(records[1].root().contains("asyncId"));
        CHECK_FALSE(records[1].root().contains("async"));
    }

    TEST_CASE("regression - code sweep F736 an asynchronous mutation is recorded, dirties the scene and bumps the "
              "revision when it completes, not when it is dispatched") {
        editor_test::headless_editor editor = {};
        async_rename command = {};
        command.install(editor.context());
        const std::string guid = editor.create_entity("Before");
        editor_test::parked_client client(editor);
        (void) editor.ok("scene.save");
        REQUIRE_FALSE(editor.context().scene_dirty());
        const u64 revision = editor.context().revision();
        const usize entries = editor.context().undo().size();
        editor.clear_events();

        CHECK_FALSE(client.dispatch(async_rename::NAME, rename_args(guid, "After")).has_value());
        REQUIRE(command.parked() == 1);
        editor.pump(2);
        // Parked: nothing of the change happened yet, so nothing of its bookkeeping either.
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().size() == entries);
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(scene_changed_count(editor) == 0);
        CHECK_FALSE(client.reply().has_value());

        command.finish(editor.context(), 0);
        const protocol_response answered = client.wait();
        REQUIRE(answered.ok);
        CHECK(answered.result.root()["name"].as_string() == "After");
        CHECK(answered.result.root()["revision"].as_u64() == revision + 1);
        CHECK(editor.context().revision() == revision + 1);
        REQUIRE(editor.context().undo().size() == entries + 1);
        CHECK(editor.context().undo().entries().back()->label == "Rename to 'After'");
        CHECK(editor.context().undo().entries().back()->clientId == client.client_id());
        CHECK(editor.context().scene_dirty());
        REQUIRE(scene_changed_count(editor) == 1);
        for (const protocol_event &event : editor.events()) {
            if (event.name == "scene.changed") {
                CHECK(event.data.root()["cmd"].as_string() == async_rename::NAME);
                CHECK(event.data.root()["revision"].as_u64() == revision + 1);
            }
        }

        // The undo entry holds the inverse and, as the replay, the request with its args.
        (void) editor.ok("history.undo");
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "Before");
        (void) editor.ok("history.redo");
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "After");
        // The redo replayed the command inside the step, where it answered synchronously.
        CHECK(command.parked() == 1);
    }

    TEST_CASE("command_dispatcher - an asynchronous mutation that fails or is no longer pending records nothing") {
        editor_test::headless_editor editor = {};
        async_rename command = {};
        command.install(editor.context());
        const std::string guid = editor.create_entity("Before");
        editor_test::parked_client client(editor);
        const u64 revision = editor.context().revision();
        const usize entries = editor.context().undo().size();

        SUBCASE("a failed completion") {
            CHECK_FALSE(client.dispatch(async_rename::NAME, rename_args(guid, "After")).has_value());
            command.fail(0);
            const protocol_response answered = client.wait();
            CHECK_FALSE(answered.ok);
            CHECK(answered.errorCode == protocol_error_code::IO_ERROR);
        }
        SUBCASE("a request that timed out") {
            editor.context().dispatcher().set_async_timeout_seconds(0.0);
            CHECK_FALSE(client.dispatch(async_rename::NAME, rename_args(guid, "After")).has_value());
            const protocol_response answered = client.wait();
            CHECK(answered.errorCode == protocol_error_code::TIMEOUT);
            // The handler's reply is dead: completing it is ignored and records nothing.
            CHECK_FALSE(command.reply(0).is_valid());
            command.reply(0).succeed_mutation(command_outcome{});
        }
        SUBCASE("a client that disconnected") {
            CHECK_FALSE(client.dispatch(async_rename::NAME, rename_args(guid, "After")).has_value());
            editor.context().dispatcher().cancel_client(client.client_id());
            CHECK_FALSE(command.reply(0).is_valid());
            command.reply(0).succeed_mutation(command_outcome{});
            editor.pump(1);
            CHECK_FALSE(client.reply().has_value());
        }
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().size() == entries);
        CHECK(editor.context().dispatcher().pending_count() == 0);
    }

    TEST_CASE("command_dispatcher - an asynchronous mutation completed inside its handler is recorded at once") {
        editor_test::headless_editor editor = {};
        async_rename command = {};
        command.install(editor.context());
        const std::string guid = editor.create_entity("Before");
        const u64 revision = editor.context().revision();
        const usize entries = editor.context().undo().size();
        const core::json::document batch = core::json::object({
          {"label", "Renames"},
          {"commands", core::json::array({
            child(async_rename::NAME, rename_args(guid, "One")),
            child(async_rename::NAME, rename_args(guid, "Two")),
          })},
        });

        SUBCASE("inside a batch: the children join the batch's single entry") {
            const core::json::document result = editor.ok(
              "editor.batch",
              core::json::document::from_value(batch.root())
            );
            CHECK(result.root()["count"].as_u64() == 2);
            CHECK(result.root()["results"][1]["result"]["name"].as_string() == "Two");
            CHECK(command.parked() == 0);
            REQUIRE(editor.context().undo().size() == entries + 1);
            CHECK(editor.context().undo().entries().back()->label == "Renames");
            CHECK(editor.context().undo().entries().back()->undo.size() == 2);
            (void) editor.ok("history.undo");
            CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() ==
              "Before");
        }
        SUBCASE("a batch that rolls back undoes the completed child") {
            core::json::document failing = core::json::document::from_value(batch.root());
            core::json::document commands = core::json::array({
              child(async_rename::NAME, rename_args(guid, "One")),
              child(
                "entity.rename",
                core::json::object({{"entity", core::uuid::generate().to_string()}, {"name", "x"}})
              ),
            });
            failing.set("commands", commands);
            CHECK(editor.fail("editor.batch", std::move(failing)) == protocol_error_code::ENTITY_NOT_FOUND);
            CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() ==
              "Before");
            CHECK(editor.context().undo().size() == entries);
        }
        SUBCASE("a coalesce key merges two completions into one entry") {
            editor_test::parked_client client(editor);
            const std::array<std::string_view, 2> names = {"One", "Two"};
            for (const std::string_view name : names) {
                CAPTURE(name);
                protocol_request request = request_of(
                  async_rename::NAME,
                  rename_args(guid, name),
                  client.client_id()
                );
                request.coalesceKey = 99;
                CHECK_FALSE(editor.context().dispatcher().dispatch(request).has_value());
                command.finish(editor.context(), command.parked() - 1);
                CHECK(client.wait().ok);
            }
            CHECK(editor.context().undo().size() == entries + 1);
            CHECK(editor.context().revision() == revision + 2);
        }
        SUBCASE("an open transaction of the client takes the completion") {
            (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Grouped"}}));
            protocol_request request = request_of(async_rename::NAME, rename_args(guid, "One"), editor.client_id());
            CHECK_FALSE(editor.context().dispatcher().dispatch(request).has_value());
            command.finish(editor.context(), 0);
            editor.pump(1);
            CHECK(editor.context().undo().size() == entries);
            (void) editor.ok("editor.end_transaction");
            REQUIRE(editor.context().undo().size() == entries + 1);
            CHECK(editor.context().undo().entries().back()->label == "Grouped");
        }
    }

    TEST_CASE("regression - code sweep F736 an asynchronous command that does not answer inside a batch or an undo "
              "step is INTERNAL and its late completion is ignored") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        async_rename command = {};
        command.set_answers_when_required(false);
        command.install(editor.context());
        const std::string guid = editor.create_entity("Before");
        const usize entries = editor.context().undo().size();
        const core::json::document batch = core::json::object({
          {"commands", core::json::array({child(async_rename::NAME, rename_args(guid, "One"))})},
        });
        CHECK(editor.fail("editor.batch", core::json::document::from_value(batch.root())) ==
          protocol_error_code::INTERNAL);
        REQUIRE(command.parked() == 1);
        CHECK_FALSE(command.reply(0).is_valid());
        CHECK(editor.context().dispatcher().pending_count() == 0);
        command.reply(0).succeed_mutation(command_outcome{});
        CHECK(editor.context().undo().size() == entries);
        CHECK(editor.log().contains(core::log_level::ERR, "did not complete inside its handler"));
    }

    TEST_CASE("regression - code sweep F736 only a parked request counts toward a client's pending cap: a batch "
              "child, a redo and an answer inside the handler pass, a ninth parked request is BUSY") {
        editor_test::headless_editor editor = {};
        async_rename command = {};
        command.install(editor.context());
        const std::string guid = editor.create_entity("Before");
        command_dispatcher &dispatcher = editor.context().dispatcher();
        editor_test::parked_client client(editor);
        // An undo entry of the command, made by this client, for the redo below.
        CHECK_FALSE(client.dispatch(async_rename::NAME, rename_args(guid, "Recorded")).has_value());
        command.finish(editor.context(), 0);
        REQUIRE(client.wait().ok);
        const usize finished = command.parked();
        for (u32 index = 0; index < command_dispatcher::DEFAULT_MAX_PENDING_PER_CLIENT; ++index) {
            CHECK_FALSE(client.dispatch(async_rename::NAME, rename_args(guid, "Parked")).has_value());
        }
        REQUIRE(dispatcher.pending_count(client.client_id()) == command_dispatcher::DEFAULT_MAX_PENDING_PER_CLIENT);

        SUBCASE("a ninth request its handler leaves parked is BUSY and its reply is dropped") {
            const std::optional<protocol_response> ninth =
              client.dispatch(async_rename::NAME, rename_args(guid, "Ninth"));
            REQUIRE(ninth.has_value());
            CHECK(ninth->errorCode == protocol_error_code::BUSY);
            REQUIRE(command.parked() == finished + command_dispatcher::DEFAULT_MAX_PENDING_PER_CLIENT + 1);
            CHECK_FALSE(command.reply(command.parked() - 1).is_valid());
        }
        SUBCASE("a request whose handler answers at once is not refused") {
            command.set_fails_at_once(true);
            const std::optional<protocol_response> answered =
              client.dispatch(async_rename::NAME, rename_args(guid, "AtOnce"));
            REQUIRE(answered.has_value());
            CHECK(answered->errorCode == protocol_error_code::IO_ERROR);
            command.set_fails_at_once(false);
        }
        SUBCASE("a batch child, which must answer inside its handler") {
            const core::json::document batch = core::json::object({
              {"commands", core::json::array({child(async_rename::NAME, rename_args(guid, "InBatch"))})},
            });
            const std::optional<protocol_response> answered =
              client.dispatch("editor.batch", core::json::document::from_value(batch.root()));
            REQUIRE(answered.has_value());
            CHECK_MESSAGE(answered->ok, answered->errorMessage);
            CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() ==
              "InBatch");
        }
        SUBCASE("the redo of the client's entry, which replays the command inside the step") {
            const std::optional<protocol_response> undone = client.dispatch("history.undo");
            REQUIRE(undone.has_value());
            REQUIRE_MESSAGE(undone->ok, undone->errorMessage);
            const std::optional<protocol_response> redone = client.dispatch("history.redo");
            REQUIRE(redone.has_value());
            CHECK_MESSAGE(redone->ok, redone->errorMessage);
            CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() ==
              "Recorded");
        }
        CHECK(dispatcher.pending_count(client.client_id()) == command_dispatcher::DEFAULT_MAX_PENDING_PER_CLIENT);
        dispatcher.cancel_client(client.client_id());
    }

    TEST_CASE("command_dispatcher - an asynchronous mutation completed while playing follows the play rules") {
        editor_test::headless_editor editor = {};
        async_rename command = {};
        SUBCASE("a scene edit is not recorded and warns once") {
            command.install(editor.context());
        }
        SUBCASE("a file edit is kept for play.stop") {
            command.install(editor.context(), command_flags::ON_DISK);
        }
        const std::string guid = editor.create_entity("Before");
        const bool onDisk = has_command_flag(
          *editor.context().registry().find(async_rename::NAME),
          command_flags::ON_DISK
        );
        const usize entries = editor.context().undo().size();
        (void) editor.ok("play.start");
        editor.clear_events();
        editor_test::parked_client client(editor);
        CHECK_FALSE(client.dispatch(async_rename::NAME, rename_args(guid, "Playing")).has_value());
        command.finish(editor.context(), 0);
        CHECK(client.wait().ok);
        CHECK(editor.context().undo().size() == entries);
        CHECK(editor.context().play().kept_file_edits() == (onDisk ? 1u : 0u));
        CHECK(editor.warnings("UNRECORDED_PLAY_EDIT").size() == (onDisk ? 0u : 1u));
        CHECK(editor.warnings("PLAY_FILE_EDIT").size() == (onDisk ? 1u : 0u));
    }

    TEST_CASE("command_dispatcher - complete_mutation of a command that does not mutate asserts and answers plainly") {
        editor_test::headless_editor editor = {};
        async_reply parked = {};
        command_descriptor descriptor = {};
        descriptor.name = "test.async_plain";
        descriptor.flags = command_flags::ASYNC;
        descriptor.handler = [&parked](command_invocation &invocation) -> core::result<command_outcome> {
            parked = invocation.reply;
            return command_outcome{};
        };
        CONJURE_REQUIRE_OK(editor.context().registry().add(std::move(descriptor)));
        editor_test::parked_client client(editor);
        const u64 revision = editor.context().revision();
        CHECK_FALSE(client.dispatch("test.async_plain").has_value());
        command_outcome outcome = {};
        outcome.result = core::json::object({{"value", 3}});
        CONJURE_CHECK_ASSERTS(parked.succeed_mutation(std::move(outcome)));
        const protocol_response answered = client.wait();
        CHECK(answered.ok);
        CHECK(answered.result.root()["value"].as_i64() == 3);
        CHECK(editor.context().revision() == revision);
    }

    TEST_CASE(
      "command_dispatcher - a request of the local UI is logged with its command when it fails later, not at once"
    ) {
        editor_test::headless_editor editor = {};
        async_rename command = {};
        command.install(editor.context());
        const std::string guid = editor.create_entity("Before");
        command_request request = {};
        request.name = std::string(async_rename::NAME);
        request.args = rename_args(guid, "After");
        SUBCASE("a request that fails after its handler returned") {
            const core::result<core::json::document> parked = editor.context().dispatcher().execute(request);
            CONJURE_REQUIRE_OK(parked);
            REQUIRE(command.parked() == 1);
            CHECK_FALSE(editor.log().contains(core::log_level::WARN, "ui: test.async_rename failed"));
            command.fail(0);
            CHECK(editor.log().contains(
              core::log_level::WARN,
              "ui: test.async_rename failed: the change could not be made"
            ));
        }
        SUBCASE("a request that fails inside its handler is left to the caller") {
            // execute() returns that failure, and ui::support::run_command logs it: a second line here would log
            // one failure twice.
            command.set_fails_at_once(true);
            const testing::log_capture failing = {};
            const core::result<core::json::document> failed = editor.context().dispatcher().execute(request);
            CONJURE_CHECK_ERROR(failed, protocol_error_code::IO_ERROR);
            CHECK(command.parked() == 0);
            CHECK_FALSE(failing.contains(core::log_level::WARN, "ui: test.async_rename failed"));
            command.set_fails_at_once(false);
        }
        // Any other client hears the failure in its response instead.
        const testing::log_capture later = {};
        editor_test::parked_client client(editor);
        CHECK_FALSE(client.dispatch(async_rename::NAME, rename_args(guid, "Other")).has_value());
        REQUIRE(command.parked() > 0);
        command.fail(command.parked() - 1);
        CHECK(client.wait().errorCode == protocol_error_code::IO_ERROR);
        CHECK_FALSE(later.contains(core::log_level::WARN, "ui: test.async_rename failed"));
    }
}
