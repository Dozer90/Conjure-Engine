#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"
#include "editor/core/commands/command_support.h"

#include <array>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// editor.batch and the transaction commands (docs/design/04_editor.md 3.4, D8).

using namespace conjure;
using namespace conjure::editor;

namespace {
    core::json::document create(std::string_view name) {
        return core::json::object({{"cmd", "entity.create"}, {"args", core::json::object({{"name", name}})}});
    }

    core::json::document rename_missing() {
        return core::json::object({
          {"cmd", "entity.rename"},
          {"args", core::json::object({{"entity", "Nobody/Here"}, {"name", "x"}})},
        });
    }
}

TEST_SUITE("editor/batch_command") {

    TEST_CASE("editor.batch - several mutations become one undo entry") {
        editor_test::headless_editor editor = {};
        const core::json::document result = editor.ok(
          "editor.batch",
          core::json::object({
            {"label", "Three"},
            {"commands", core::json::array({create("a"), create("b"), create("c")})},
          })
        );
        REQUIRE(result.root()["results"].size() == 3);
        CHECK(result.root()["results"][0]["ok"].as_bool());
        CHECK(editor.scene().world().entity_count() == 3);
        REQUIRE(editor.context().undo().size() == 1);
        CHECK(editor.context().undo().entries().front()->label == "Three");
        CHECK(editor.context().undo().entries().front()->undo.size() == 3);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().world().entity_count() == 3);
    }

    TEST_CASE("editor.batch - an atomic batch rolls back when the third child fails") {
        editor_test::headless_editor editor = {};
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const core::json::document failing = core::json::object({
          {"cmd", "entity.destroy"},
          {"args", core::json::object({{"entity", "Nobody/Here"}})},
        });
        const protocol_response response = editor.send(
          "editor.batch",
          core::json::object({{"commands", core::json::array({create("a"), create("b"), failing})}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 2);
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.context().undo().size() == 0);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
    }

    TEST_CASE("regression - #410 a rolled back entity batch restores the unsaved mark and announces the scene") {
        editor_test::headless_editor editor = {};
        bool dirty = false;
        SUBCASE("clean scene") {
        }
        SUBCASE("unsaved scene") {
            dirty = true;
        }
        editor.context().set_scene_dirty(dirty);
        editor.clear_events();
        const protocol_response response = editor.send(
          "editor.batch",
          core::json::object({{"commands", core::json::array({create("Gone"), rename_missing()})}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 1);
        CHECK(response.errorDetails.root()["batchUnchanged"].as_bool());
        CHECK(editor.context().scene_dirty() == dirty);
        CHECK(editor.scene().world().entity_count() == 0);
        usize announcements = 0;
        for (const protocol_event &event : editor.events()) {
            if (event.name == "scene.changed" && event.data.root()["cmd"].as_string() == "editor.batch") {
                ++announcements;
                CHECK(event.data.root()["revision"].as_u64() == editor.context().revision());
            }
        }
        CHECK(announcements == 1);
    }

    TEST_CASE("regression - #410 a failed inverse prevents a batch from claiming every change was taken back") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const auto file = editor.project_directory() / "project.cnjr";
        const auto before = editor_test::read_text_file(file);
        std::optional<editor_test::replace_blocker> blocker = std::nullopt;
        auto &events = editor.context().events();
        const u32 listener = events.register_client([&](const protocol_event &event) {
            if (!blocker && event.name == "scene.changed" && event.data.root()["cmd"].as_string() ==
              "project.set_settings") {
                blocker.emplace(file);
            }
        });
        const auto settings = core::json::object({{"window", core::json::object({{"width", 1013}})}});
        const auto edit = core::json::object({
          {"cmd", "project.set_settings"}, {"args", core::json::object({{"settings", settings}})},
        });
        const protocol_response response = editor.send(
          "editor.batch", core::json::object({{"commands", core::json::array({edit, rename_missing()})}})
        );
        events.unregister_client(listener);
        REQUIRE(blocker.has_value());
        if (!blocker->active()) {
            return;
        }
        // The inverse that failed is an error: people have to know that the file still holds the change.
        CHECK(editor.log().contains(core::log_level::ERR, "editor.batch rollback: 'project.set_settings' failed"));
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 1);
        REQUIRE(response.errorDetails.root()["batchUnchanged"].is_bool());
        CHECK_FALSE(response.errorDetails.root()["batchUnchanged"].as_bool());
        CHECK(editor_test::read_text_file(file) != before);
    }

    TEST_CASE("regression - #410 a failed child's partial write survives a successful earlier inverse") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "partial.json";
        command_descriptor fault = {};
        fault.name = "test.partial_write";
        fault.flags = command_flags::MUTATES | command_flags::ON_DISK;
        fault.handler = [file](command_invocation &invocation) -> core::result<command_outcome> {
            const auto partial = core::json::object({{"first", 1}});
            CONJURE_TRY(partial.write_file(file, true));
            // The second write failed and the handler could not undo its first one.
            support::tell_history(invocation, false);
            return support::io_error("could not restore partial.json");
        };
        CONJURE_REQUIRE_OK(editor.context().registry().add(std::move(fault)));
        const auto fail = core::json::object({{"cmd", "test.partial_write"}});
        const auto response = editor.send(
          "editor.batch", core::json::object({{"commands", core::json::array({create("first"), fail})}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["failedIndex"].as_u64() == 1u);
        REQUIRE(response.errorDetails.root()["unchanged"].is_bool());
        CHECK_FALSE(response.errorDetails.root()["unchanged"].as_bool());
        REQUIRE(response.errorDetails.root()["batchUnchanged"].is_bool());
        CHECK_FALSE(response.errorDetails.root()["batchUnchanged"].as_bool());
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.context().undo().size() == 0);
        const auto partial = core::json::document::parse_file(file);
        CONJURE_REQUIRE_OK(partial);
        CHECK(partial.value().root()["first"].as_u64() == 1u);
    }

    TEST_CASE("regression - #410 history.clear counts as a lasting change even without MUTATES") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Retained");
        REQUIRE(editor.context().undo().size() == 1);
        const auto clear = core::json::object({{"cmd", "history.clear"}});
        const auto response = editor.send(
          "editor.batch", core::json::object({{"commands", core::json::array({clear, rename_missing()})}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 1);
        REQUIRE(response.errorDetails.root()["batchUnchanged"].is_bool());
        CHECK_FALSE(response.errorDetails.root()["batchUnchanged"].as_bool());
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("regression - #410 reads, views and selection do not count as lasting batch changes") {
        editor_test::headless_editor editor = {};
        const auto mode = core::json::object({
          {"cmd", "view.set_mode"}, {"args", core::json::object({{"mode", "2d"}})}
        });
        const auto clear = core::json::object({{"cmd", "selection.clear"}});
        const auto read = core::json::object({{"cmd", "history.list"}});
        const auto response = editor.send(
          "editor.batch",
          core::json::object({{"commands", core::json::array({mode, clear, read, rename_missing()})}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 3);
        CHECK(response.errorDetails.root()["batchUnchanged"].as_bool());
    }

    TEST_CASE("regression - #410 a blocked delete reports its own recovery to an ordinary batch") {
        editor_test::headless_editor editor = {};
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets/textures/kept.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "textures/kept.png"}}));
        const auto before = editor_test::read_text_file(file);
        const auto remove = core::json::object({
          {"cmd", "asset.delete"}, {"args", core::json::object({{"asset", "textures/kept.png"}})},
        });
        const editor_test::replace_blocker blocker(file);
        if (!blocker.active()) {
            return;
        }
        const auto response = editor.send(
          "editor.batch", core::json::object({{"commands", core::json::array({create("first"), remove})}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["failedIndex"].as_u64() == 1u);
        CHECK(response.errorDetails.root()["unchanged"].as_bool());
        CHECK(response.errorDetails.root()["batchUnchanged"].as_bool());
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(editor.scene().world().entity_count() == 0);
    }

    TEST_CASE("editor.batch - a non-atomic batch continues past failures and reports each result") {
        editor_test::headless_editor editor = {};
        const core::json::document failing = core::json::object({
          {"cmd", "entity.destroy"},
          {"args", core::json::object({{"entity", "Nobody/Here"}})},
        });
        const core::json::document result = editor.ok(
          "editor.batch",
          core::json::object({{"atomic", false}, {"commands", core::json::array({create("a"), failing, create("c")})}})
        );
        REQUIRE(result.root()["results"].size() == 3);
        CHECK(result.root()["results"][0]["ok"].as_bool());
        CHECK_FALSE(result.root()["results"][1]["ok"].as_bool());
        CHECK(result.root()["results"][1]["error"]["code"].as_string() == "ENTITY_NOT_FOUND");
        CHECK(result.root()["results"][2]["ok"].as_bool());
        CHECK(editor.scene().world().entity_count() == 2);
        CHECK(editor.context().undo().size() == 1);
    }

    TEST_CASE("editor.batch - asynchronous and non-batchable children are rejected up front") {
        editor_test::headless_editor editor = {};
        const core::json::document wait = core::json::object({
          {"cmd", "editor.wait_frames"},
          {"args", core::json::object({{"frames", 1}})},
        });
        protocol_response response = editor.send(
          "editor.batch",
          core::json::object({{"commands", core::json::array({create("a"), wait})}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 1);
        CHECK(editor.scene().world().entity_count() == 0);

        const core::json::document nested = core::json::object({
          {"cmd", "editor.batch"},
          {"args", core::json::object({{"commands", core::json::array({create("x")})}})},
        });
        response = editor.send("editor.batch", core::json::object({{"commands", core::json::array({nested})}}));
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);

        const core::json::document unknown = core::json::object({
          {"cmd", "entity.nope"},
          {"args", core::json::document::object()},
        });
        response = editor.send("editor.batch", core::json::object({{"commands", core::json::array({unknown})}}));
        REQUIRE_FALSE(response.ok);
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.fail(
          "editor.batch",
          core::json::object({{"commands", "nope"}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("editor.begin_transaction / end_transaction - group commands of one client into one entry") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Grouped"}}));
        (void) editor.create_entity("one");
        (void) editor.create_entity("two");
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.fail("editor.begin_transaction") == protocol_error_code::INVALID_REQUEST);
        (void) editor.ok("editor.end_transaction");
        REQUIRE(editor.context().undo().size() == 1);
        CHECK(editor.context().undo().entries().front()->label == "Grouped");
        CHECK(editor.fail("editor.end_transaction") == protocol_error_code::INVALID_REQUEST);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
    }

    TEST_CASE("editor.begin_transaction - other writers split a group in edit order and preserve its label") {
        editor_test::headless_editor editor = {};
        editor_test::parked_client other(editor);
        auto &stack = editor.context().undo();
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Tools"}}));
        (void) editor.create_entity("first");
        REQUIRE(other.dispatch("editor.state", core::json::document::object())->ok);
        CHECK(stack.size() == 0);
        const auto batch = core::json::object({
          {"commands", core::json::array({create("middle")})}, {"label", "Other"}
        });
        REQUIRE(other.dispatch("editor.batch", batch)->ok);
        REQUIRE(stack.size() == 2);
        CHECK_FALSE(stack.has_open_transaction());
        CHECK(stack.entries()[0]->label == "Tools");
        CHECK(stack.entries()[1]->label == "Other");
        (void) editor.create_entity("last");
        (void) editor.create_entity("last too");
        CHECK(stack.has_open_transaction());
        (void) editor.ok("editor.end_transaction");
        REQUIRE(stack.size() == 3);
        CHECK(stack.entries()[2]->label == "Tools");
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 2);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 1);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().world().entity_count() == 1);
    }

    TEST_CASE("editor.begin_transaction - a local drag takes priority and other clients can read and retry") {
        editor_test::headless_editor editor = {};
        auto &stack = editor.context().undo();
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Agent"}}));
        (void) editor.create_entity("first");
        CONJURE_REQUIRE_OK(stack.begin_transaction("Drag", 0));
        protocol_request local = {};
        local.command = "entity.create";
        local.args = core::json::object({{"name", "local"}});
        local.clientId = 0;
        REQUIRE(editor.context().dispatcher().dispatch(local)->ok);
        REQUIRE(stack.size() == 1);
        CHECK(stack.entries().front()->label == "Agent");
        (void) editor.ok("editor.state");
        const auto args = core::json::object({{"name", "retry"}});
        CHECK(editor.fail("entity.create", args) == protocol_error_code::BUSY);
        const auto batch = core::json::object({{"commands", core::json::array({create("another")})}});
        CHECK(editor.fail("editor.batch", batch) == protocol_error_code::BUSY);
        CHECK(editor.scene().world().entity_count() == 2);
        CONJURE_REQUIRE_OK(editor.context().end_transaction(0));
        (void) editor.ok("entity.create", args);
        (void) editor.ok("editor.end_transaction");
        REQUIRE(stack.size() == 3);
        CHECK(stack.entries()[1]->label == "Drag");
        CHECK(stack.entries()[2]->label == "Agent");
        CHECK(editor.scene().world().entity_count() == 3);
    }

    TEST_CASE("regression - F086 an atomic batch rolls back while playing") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("keep");
        (void) editor.ok("play.start");
        const usize before = editor.scene().world().entity_count();
        const protocol_response response = editor.send(
          "editor.batch",
          core::json::object({{"commands", core::json::array({create("InBatch"), rename_missing()})}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 1);
        CHECK(editor.scene().world().entity_count() == before);
        const core::json::document found = editor.ok("entity.find", core::json::object({{"name", "InBatch"}}));
        CHECK(found.root()["total"].as_u64() == 0);
        (void) editor.ok("play.stop");
        CHECK(editor.context().undo().size() == 1);
    }

    TEST_CASE("regression - F086 an inverse editor.batch that fails during undo rolls back and records nothing") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("keep");
        const usize entries = editor.context().undo().size();
        command_inverse inverse = {};
        inverse.name = "editor.batch";
        inverse.args = core::json::object({{"commands", core::json::array({create("Ghost"), rename_missing()})}});
        const core::result<void> undone = editor.context().dispatcher().dispatch_inverses(
          std::span<const command_inverse>(&inverse, 1),
          editor.client_id()
        );
        CHECK_FALSE(undone.has_value());
        const core::json::document found = editor.ok("entity.find", core::json::object({{"name", "Ghost"}}));
        CHECK(found.root()["total"].as_u64() == 0);
        CHECK(editor.scene().world().entity_count() == 1);
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("editor.begin_transaction - local Undo splits the only group and a client waits for a held edit") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Agent"}}));
        (void) editor.create_entity("First");
        REQUIRE(context.undo().can_undo_locally());
        protocol_request request = {};
        request.command = "history.undo";
        REQUIRE(context.dispatcher().dispatch(request)->ok);
        CHECK(editor.scene().world().entity_count() == 0);
        request.command = "history.redo";
        REQUIRE(context.dispatcher().dispatch(request)->ok);
        CHECK(editor.scene().world().entity_count() == 1);
        context.set_value_drag(true);
        CHECK(editor.fail("history.undo") == protocol_error_code::BUSY);
        CHECK(editor.fail("scene.close", core::json::object({{"discard", true}})) == protocol_error_code::BUSY);
        CHECK(editor.fail("history.redo") == protocol_error_code::BUSY);
        CHECK(editor.fail("history.clear") == protocol_error_code::BUSY);
        CHECK(editor.fail("scene.open", core::json::object({
          {"path", "scenes/test"}, {"discard", true}
        })) == protocol_error_code::BUSY);
        CHECK(editor.fail("selection.set", core::json::object({
          {"entities", core::json::array({})}
        })) == protocol_error_code::BUSY);
        CHECK(editor.fail("selection.box", core::json::object({
          {"from", core::json::array({0, 0})}, {"to", core::json::array({1, 1})}
        })) == protocol_error_code::BUSY);
        CHECK(editor.fail("selection.clear") == protocol_error_code::BUSY);
        context.set_value_drag(false);
        (void) editor.create_entity("Last");
        (void) editor.ok("editor.end_transaction");
        REQUIRE(context.undo().size() == 2);
        CHECK(context.undo().entries().back()->label == "Agent");
    }

    TEST_CASE("editor.begin_transaction - an interrupted label survives Close and Clear") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Keep Me"}}));
        (void) editor.create_entity("First");
        protocol_request request = {};
        SUBCASE("Clear") {
            request.command = "history.clear";
        }
        SUBCASE("Close") {
            request.command = "scene.close";
            request.args = core::json::object({{"discard", true}});
        }
        REQUIRE(editor.context().dispatcher().dispatch(request)->ok);
        if (request.command == "scene.close") {
            (void) editor.ok("scene.new", core::json::object({{"name", "Next"}}));
        }
        (void) editor.create_entity("After");
        (void) editor.ok("editor.end_transaction");
        REQUIRE(editor.context().undo().size() == 1);
        CHECK(editor.context().undo().entries().front()->label == "Keep Me");
    }

    TEST_CASE("regression - F156 history.undo, redo and clear are INVALID_REQUEST while a transaction is open") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("a");
        (void) editor.create_entity("b");
        (void) editor.ok("history.undo");
        REQUIRE(editor.context().undo().size() == 2);
        REQUIRE(editor.context().undo().cursor() == 1);
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Open"}}));
        CHECK(editor.fail("history.undo") == protocol_error_code::INVALID_REQUEST);
        CHECK(editor.fail("history.redo") == protocol_error_code::INVALID_REQUEST);
        CHECK(editor.fail("history.clear") == protocol_error_code::INVALID_REQUEST);
        CHECK(editor.context().undo().size() == 2);
        CHECK(editor.context().undo().cursor() == 1);
        (void) editor.ok("editor.end_transaction");
        CHECK(editor.context().undo().size() == 2);
        CHECK(editor.context().undo().cursor() == 1);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().world().entity_count() == 2);
    }

    TEST_CASE("regression - code sweep F509 a new, opened or closed scene is refused while a transaction is open") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Before");
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/kept.scene.json"}}));
        const u32 other = editor.context().events().register_client({});
        u32 owner = editor.client_id();
        SUBCASE("the sender's own") {
        }
        SUBCASE("another client's") {
            owner = other;
        }
        const auto send_as_owner = [&](std::string_view command, core::json::document args) {
            protocol_request request = {};
            request.command = std::string(command);
            request.args = std::move(args);
            request.clientId = owner;
            const std::optional<protocol_response> answer = editor.context().dispatcher().dispatch(request);
            REQUIRE(answer.has_value());
            return answer->ok;
        };
        REQUIRE(send_as_owner("editor.begin_transaction", core::json::object({{"label", "Grouped"}})));
        REQUIRE(send_as_owner("entity.create", core::json::object({{"name", "Inside"}})));
        const u64 generation = editor.context().scene_generation();
        const std::array<std::pair<std::string_view, core::json::document>, 3> commands = {{
          {"scene.new", core::json::object({{"name", "Other"}, {"discard", true}})},
          {"scene.open", core::json::object({{"path", "scenes/kept.scene.json"}, {"discard", true}})},
          {"scene.close", core::json::object({{"discard", true}})},
        }};
        for (const auto &[command, args] : commands) {
            CAPTURE(command);
            const protocol_response refused = editor.send(command, args);
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_REQUEST);
            CHECK(
              refused.errorMessage == std::format("{} is refused while a transaction is open; end it first", command)
            );
        }
        CHECK(editor.context().scene_generation() == generation);
        CHECK(editor.scene().world().entity_count() == 2);
        CHECK(editor.context().undo().size() == 1);

        // The group ends as if nobody had asked, and the scene can go then.
        CHECK(send_as_owner("editor.end_transaction", core::json::document::object()));
        CHECK(editor.context().undo().size() == 2);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 1);
        for (const auto &[command, args] : commands) {
            CAPTURE(command);
            CHECK(editor.send(command, args).ok);
        }
        editor.context().events().unregister_client(other);
    }

    TEST_CASE("editor.batch - inside an open transaction the batch joins the transaction entry") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Outer"}}));
        (void) editor.ok(
          "editor.batch",
          core::json::object({{"commands", core::json::array({create("a"), create("b")})}})
        );
        (void) editor.create_entity("c");
        (void) editor.ok("editor.end_transaction");
        REQUIRE(editor.context().undo().size() == 1);
        CHECK(editor.context().undo().entries().front()->undo.size() == 3);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
    }
}
