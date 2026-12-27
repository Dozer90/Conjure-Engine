#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/protocol/loopback_transport.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/ai_session_panel.h"
#include "editor/core/protocol/stdio_transport.h"
#include "editor/kit/typography.h"
#include "editor/ui/panels/session_actions.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

// ai_session_panel.h: an in-process agent session through the loopback transport, drawn with the widget kit (04b
// 3.16.11 phase 4): requests and replies as expandable actions, the raw transcript, the server state, the tab's
// connected dot, and the enforcement sweep.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    /// <summary>
    /// update() and one kit frame of the panel in a window pinned at the origin, 900 x 400.
    /// </summary>
    void draw(
      editor_test::headless_editor &editor,
      ai_session_panel &panel,
      imgui_frame_scope &scope,
      f32 width = 900.0f
    ) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(width, 400.0f), ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    void frames(editor_test::headless_editor &editor, ai_session_panel &panel, imgui_frame_scope &scope, int count) {
        for (int frame = 0; frame < count; ++frame) {
            draw(editor, panel, scope);
        }
    }

    /// <summary>
    /// The text ImGui's clipboard hooks hold in this test's context (capture_clipboard installs them).
    /// </summary>
    std::string sClipboard = {};

    void capture_clipboard() {
        sClipboard.clear();
        ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
        platform.Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) {
            sClipboard = text != nullptr ? text : "";
        };
        platform.Platform_GetClipboardTextFn = [](ImGuiContext *) {
            return sClipboard.c_str();
        };
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    [[nodiscard]] std::vector<kit::record_item> items_of(kit::widget_kind kind) {
        std::vector<kit::record_item> found = {};
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kind) {
                found.push_back(item);
            }
        }
        return found;
    }

    [[nodiscard]] bool label_holds(std::string_view text) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LABEL && record().text_of(item).find(text) != std::string_view::npos) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool transcript_holds(const ai_session_panel &panel, std::string_view text) {
        for (const transcript_line &line : panel.transcript()) {
            if (line.text.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// Types a text into the request field: activated, then the characters, its edit left open.
    /// </summary>
    void type_request(
      editor_test::headless_editor &editor,
      ai_session_panel &panel,
      imgui_frame_scope &scope,
      std::string_view text
    ) {
        const kit::record_item *field = record().find("##" + std::string(ai_session_panel::REQUEST_KEY));
        REQUIRE(field != nullptr);
        ImGui::ActivateItemByID(field->id);
        frames(editor, panel, scope, 2);
        ImGui::GetIO().AddInputCharactersUTF8(std::string(text).c_str());
        frames(editor, panel, scope, 2);
    }

    void press(editor_test::headless_editor &editor, ai_session_panel &panel, imgui_frame_scope &scope, ImGuiKey key) {
        ImGui::GetIO().AddKeyEvent(key, true);
        draw(editor, panel, scope);
        ImGui::GetIO().AddKeyEvent(key, false);
        draw(editor, panel, scope);
    }
}

TEST_SUITE("editor/ui/panels/ai_session_panel") {

    TEST_CASE("ai_session_panel - names and paths are snapshots from when the request was sent") {
        editor_test::headless_editor editor = {};
        const std::string lamp = editor.create_entity("Lamp");
        session_actions actions = {};
        actions.send(editor.context(), R"({"cmd":"scene.open","args":{"path":"assets://rooms/main.scene.json"}})");
        actions.send(editor.context(), R"({"cmd":"component.set","args":{"entity":")" + lamp +
          R"(","path":"light.intensity","value":2}})");
        (void) editor.ok("entity.rename", core::json::object({{"entity", lamp}, {"name", "Desk"}}));
        actions.send(editor.context(), R"({"cmd":"entity.get","args":{"entity":")" + lamp + R"("}})");
        (void) editor.ok("entity.destroy", core::json::object({{"entity", lamp}}));
        actions.send(editor.context(), R"({"cmd":"entity.get","args":{"entity":")" + lamp + R"("}})");
        REQUIRE(actions.rows.size() == 4);
        CHECK(actions.rows[0].title == "Open Scene");
        CHECK(actions.rows[0].subject == "main");
        CHECK(actions.rows[1].title == "Change Component Value");
        CHECK(actions.rows[1].subject == "Lamp > Light > Intensity");
        CHECK(actions.rows[2].subject == "Desk");
        CHECK(actions.rows[3].subject == "Unknown Entity");
        actions.send(editor.context(), R"({"cmd":"entity.find","args":{"component":"conjure.renderer.light"}})");
        CHECK(actions.rows.back().subject == "Light");
    }

    TEST_CASE("ai_session_panel - asset UUIDs show the name and a missing asset stays readable") {
        editor_test::headless_editor editor = {};
        const auto made = editor.ok("asset.create_material", core::json::object({{"path", "Brick"}}));
        const std::string id(made.root()["uuid"].as_string());
        REQUIRE_FALSE(id.empty());
        session_actions actions = {};
        actions.send(editor.context(), R"({"cmd":"asset.info","args":{"asset":")" + id + R"("}})");
        actions.send(editor.context(), R"({"cmd":"asset.info","args":{"asset":)"
          R"("ad00fa94-dec5-471a-aec0-f122970c1942"}})");
        CHECK(actions.rows.front().subject.find("Brick") != std::string::npos);
        CHECK(actions.rows.back().subject == "Unknown Asset");
    }

    TEST_CASE("ai_session_panel - string and integer ids pair in place across events and unsolicited answers") {
        editor_test::headless_editor editor = {};
        session_actions actions = {};
        const auto info = core::log_level::INFO;
        actions.send(editor.context(), R"({"id":1,"cmd":"not.installed"})");
        actions.send(editor.context(), R"({"id":"1","cmd":"session.ping"})");
        actions.send(editor.context(), R"({"id":1,"cmd":"editor.state"})");
        REQUIRE(actions.rows.size() == 3);
        const u64 key = actions.rows[1].key;
        actions.rows[1].open = true;
        actions.receive(R"({"event":"log","id":1,"data":{"message":"Hello"}})", info);
        actions.receive(R"({"id":5,"ok":true})", info);
        CHECK(actions.rows[0].pending);
        CHECK(actions.rows[1].pending);
        actions.receive(R"({"id":"1","ok":true})", info);
        REQUIRE(actions.rows.size() == 5);
        CHECK(actions.rows[1].open);
        CHECK(actions.rows[1].key == key);
        CHECK_FALSE(actions.rows[1].pending);
        CHECK(actions.rows[0].title == "not.installed");
        CHECK(actions.rows[0].pending);
        CHECK(actions.rows[3].subject == "log > Hello");
        CHECK(actions.rows[4].title == "Unmatched Reply");
        actions.receive(R"({"id":1,"ok":false,"error":{"message":"Missing"}})", core::log_level::ERR);
        CHECK(actions.rows[0].failure == "Missing");
        CHECK(actions.rows[2].pending);
        actions.disconnect();
        CHECK_FALSE(actions.rows[2].pending);
        CHECK_FALSE(actions.rows[2].failure.empty());
    }

    TEST_CASE("ai_session_panel - a command file keeps the number run beside its success and failure counts") {
        editor_test::headless_editor editor = {};
        session_actions actions = {};
        actions.send(editor.context(), R"({"cmd":"editor.exec_file","args":{"path":"demo.json"}})");
        actions.receive(R"({"ok":true,"result":{"executed":3,"succeeded":2,"failed":1}})", core::log_level::INFO);
        const auto &row = actions.rows.front();
        CHECK(row.title == "Run Command File");
        CHECK(row.subject == "demo.json");
        CHECK(row.status == "2 succeeded, 3 run");
        CHECK(row.failure == "1 failed");
    }

    TEST_CASE("ai_session_panel - batches show each reply and distinguish refusal from rollback") {
        editor_test::headless_editor editor = {};
        session_actions actions = {};
        const auto err = core::log_level::ERR;
        actions.send(editor.context(), R"({"cmd":"editor.batch","args":{"commands":[)"
          R"({"cmd":"entity.create","args":{"name":"Door"}},{"cmd":"component.add","args":{"entity":"Door"}},)"
          R"({"cmd":"entity.find"}]}})");
        const auto &row = actions.rows.front();
        CHECK(row.title == "3 Commands in One Step");
        REQUIRE(row.children.size() == 3);
        CHECK(row.children[0].subject == "Door");
        SUBCASE("a partial success carries the actual nested replies") {
            actions.receive(R"({"ok":true,"result":{"results":[{"ok":true},{"ok":false,)"
              R"("error":{"message":"Missing"}},{"ok":true}],"count":3}})", core::log_level::INFO);
            CHECK(row.status == "2 succeeded,");
            CHECK(row.failure == "1 failed");
            CHECK(row.children[1].failure == "Missing");
            CHECK(row.children[1].received.text == R"({"ok":false,"error":{"message":"Missing"}})");
            CHECK(row.children[2].received.text == R"({"ok":true})");
        }
        SUBCASE("an atomic rollback reports what ran without inventing a reply") {
            actions.receive(R"({"ok":false,"error":{"message":"Missing","details":{"failedIndex":1,)"
              R"("batchUnchanged":true}}})", err);
            CHECK(row.children[0].status == "Rolled back");
            CHECK(row.children[0].received.text.empty());
            CHECK(row.children[1].failure == "Missing");
            CHECK(row.children[2].status == "Not run");
        }
        SUBCASE("a rollback the editor could not confirm") {
            actions.receive(R"({"ok":false,"error":{"message":"Missing","details":{"failedIndex":1,)"
              R"("batchUnchanged":false}}})", err);
            CHECK(row.children[0].failure == "Rollback unconfirmed");
        }
        SUBCASE("preflight rejected the second child before the first ran") {
            actions.receive(R"({"ok":false,"error":{"message":"Missing","details":{"failedIndex":1}}})", err);
            CHECK(row.children[0].status == "Not run");
            CHECK(row.children[1].failure == "Missing");
            CHECK(row.children[2].status == "Not run");
        }
        SUBCASE("a lost connection settles the step and each command in it") {
            actions.disconnect();
            CHECK(row.failure == "Disconnected before reply");
            for (const auto &child : row.children) {
                CHECK(child.outcome() == "No reply");
            }
        }
        CHECK_FALSE(row.pending);
        for (const auto &child : row.children) {
            CHECK_FALSE(child.pending);
        }
    }

    TEST_CASE("ai_session_panel - constructs closed and disconnected") {
        ai_session_panel panel = {};
        CHECK(panel.title() == "AI Session");
        CHECK_FALSE(panel.is_open());
        CHECK_FALSE(panel.is_connected());
        CHECK(panel.sent_count() == 0);
        CHECK(panel.transcript().empty());
    }

    TEST_CASE("ai_session_panel - send connects through the server and the response lands in the transcript") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.send(editor.context(), "editor.state");
        CHECK(panel.is_connected());
        CHECK(panel.sent_count() == 1);
        editor.pump(2);
        panel.update(editor.context());
        bool sawResponse = false;
        for (const transcript_line &line : panel.transcript()) {
            const bool state = line.text.find("\"ok\":true") != std::string::npos &&
              line.text.find("playState") != std::string::npos;
            if (state) {
                sawResponse = true;
                CHECK(line.kind == ai_session_panel::RESPONSE_KIND);
                CHECK(line.level == core::log_level::INFO);
            }
        }
        CHECK(sawResponse);
        // The request itself, built from the shorthand, is a sent line.
        CHECK(panel.transcript().front().kind == ai_session_panel::PANEL_KIND);
        bool sawRequest = false;
        for (const transcript_line &line : panel.transcript()) {
            sawRequest = sawRequest || (line.kind == ai_session_panel::SENT_KIND &&
              line.text == R"({"id":1,"cmd":"editor.state","args":{}})");
        }
        CHECK(sawRequest);
        panel.send(editor.context(), R"({"id":"raw","cmd":"session.ping"})");
        editor.pump(2);
        panel.update(editor.context());
        CHECK(transcript_holds(panel, "\"id\":\"raw\""));
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(panel.transcript().size() <= ai_session_panel::MAX_TRANSCRIPT_LINES);
    }

    TEST_CASE("regression - panels share the server's loopback transport instead of adding one per connection") {
        editor_test::headless_editor editor = {};
        protocol_server &server = editor.application().server();
        const usize before = server.transport_count();
        ai_session_panel first = {};
        first.send(editor.context(), "session.ping");
        CHECK(server.transport_count() == before + 1);
        {
            ai_session_panel second = {};
            second.send(editor.context(), "session.ping");
            CHECK(server.transport_count() == before + 1);
            editor.pump(2);
            second.update(editor.context());
            CHECK(second.is_connected());
        }
        // The second panel disconnected on destruction; a new one reconnects through the same transport.
        editor.pump(2);
        ai_session_panel third = {};
        third.send(editor.context(), "session.ping");
        editor.pump(2);
        third.update(editor.context());
        CHECK(third.is_connected());
        CHECK(server.transport_count() == before + 1);
        first.update(editor.context());
        CHECK(first.is_connected());
    }

    TEST_CASE("regression - with an AI token set the panel says hello before its first command") {
        editor_test::headless_editor editor = {};
        CONJURE_REQUIRE_OK(editor.application().server().set_token("secret"));
        REQUIRE(editor.application().server().token() == "secret");
        ai_session_panel panel = {};
        panel.send(editor.context(), "editor.state");
        CHECK(panel.sent_count() == 1);
        editor.pump(2);
        panel.update(editor.context());
        CHECK(panel.is_connected());
        bool sawState = false;
        bool sawHello = false;
        for (const transcript_line &line : panel.transcript()) {
            CAPTURE(line.text);
            sawState = sawState || (
              line.text.find("\"ok\":true") != std::string::npos && line.text.find("playState") != std::string::npos
            );
            sawHello = sawHello || line.text.find("ai_session_panel.hello") != std::string::npos;
            CHECK(line.text.find("UNAUTHORISED") == std::string::npos);
            CHECK(line.text.find("secret") == std::string::npos);
            CHECK(line.level != core::log_level::ERR);
        }
        CHECK(sawState);
        CHECK(sawHello);
    }

    TEST_CASE("ai_session_panel - with only an inspect-only token set the panel still has full control") {
        editor_test::headless_editor editor = {};
        protocol_server &server = editor.application().server();
        // The explicit inspect token gates the loopback; the panel is the user at the editor, not an
        // inspect-only client, and presents the full-control token the server generated.
        CONJURE_REQUIRE_OK(server.set_inspect_token("look-51d0e2"));
        const std::string generated = server.token();
        REQUIRE(generated.size() == ACCESS_TOKEN_LENGTH);
        ai_session_panel panel = {};
        panel.send(editor.context(), R"({"id":7,"cmd":"entity.create","args":{"name":"From the panel"}})");
        editor.pump(2);
        panel.update(editor.context());
        CHECK(panel.is_connected());
        bool sawFullControl = false;
        for (const transcript_line &line : panel.transcript()) {
            CAPTURE(line.text);
            sawFullControl = sawFullControl || line.text.find(R"("access":"full_control")") != std::string::npos;
            CHECK(line.text.find("UNAUTHORISED") == std::string::npos);
            CHECK(line.text.find(generated) == std::string::npos);
            CHECK(line.text.find("look-51d0e2") == std::string::npos);
        }
        CHECK(sawFullControl);
        CHECK(editor.scene().world().entity_count() == 1);
    }

    TEST_CASE("ai_session_panel - names the agents the status bar counts apart from every connection") {
        // One stdio agent and the panel's own loopback connection: the status bar says "1 client", and the panel says
        // so too instead of counting itself in.
        editor_test::headless_editor editor = {};
        protocol_server *original = editor.context().server();
        event_broadcaster events = {};
        protocol_server server(events);
        editor.context().set_server(&server);
        loopback_client own = server.local_loopback().connect();
        std::istringstream input = {};
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        REQUIRE(server.agent_count() == 1);
        REQUIRE(server.client_count() == 2);
        ai_session_panel panel = {};
        panel.set_open(true);
        {
            imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
            editor_test::ui_kit uiKit;
            frames(editor, panel, scope, 2);
            // Each count with its noun as people read it (the v10 images: "1 agent(s), 2 connection(s)").
            CHECK(label_holds("1 agent"));
            CHECK_FALSE(label_holds("2 connections"));
            const auto *status = record().find("session_status");
            REQUIRE(status != nullptr);
            scope.set_mouse(status->bounds.centre(), false);
            frames(editor, panel, scope, 40);
            CHECK(label_holds("2 connections, no token"));
            CHECK_FALSE(label_holds("(s)"));
            CHECK_FALSE(label_holds("client"));
            // The agent goes: none of them, one connection left.
            for (u32 id = 1; id < 64; ++id) {
                if (const client_state *client = server.client(id);
                    client != nullptr && client->kind == transport_kind::STDIO) {
                    server.disconnect(id);
                }
            }
            server.poll(requests);
            REQUIRE(server.agent_count() == 0);
            REQUIRE(server.client_count() == 1);
            frames(editor, panel, scope, 2);
            CHECK(label_holds("0 agents"));
            CHECK(label_holds("1 connection, no token"));
            CHECK_FALSE(label_holds("(s)"));
        }
        own.disconnect();
        editor.context().set_server(original);
    }

    TEST_CASE("ai_session_panel - the transcript is capped") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        for (usize index = 0; index < ai_session_panel::MAX_TRANSCRIPT_LINES + 20; ++index) {
            panel.send(editor.context(), "session.ping");
        }
        editor.pump(3);
        panel.update(editor.context());
        CHECK(panel.transcript().size() == ai_session_panel::MAX_TRANSCRIPT_LINES);
    }

    TEST_CASE("regression - code sweep F187 the panel opens with session.hello, so a mistyped first line is "
      "answered instead of ending the session") {
        editor_test::headless_editor editor = {};
        REQUIRE(editor.application().server().token().empty());
        ai_session_panel panel = {};
        // The very first thing typed is not a request: the server would disconnect a client that opened with it.
        panel.send(editor.context(), "{not a request");
        editor.pump(2);
        panel.update(editor.context());
        CHECK(panel.is_connected());
        bool sawHelloAnswer = false;
        bool sawParseError = false;
        for (const transcript_line &line : panel.transcript()) {
            CAPTURE(line.text);
            const bool hello = line.text.find("ai_session_panel.hello") != std::string::npos;
            sawHelloAnswer = sawHelloAnswer || (hello && line.text.find("\"ok\":true") != std::string::npos);
            sawParseError = sawParseError || line.text.find("PARSE_ERROR") != std::string::npos;
            // Without a token to present, the hello is not announced as carrying one.
            CHECK(line.text.find("token hidden") == std::string::npos);
        }
        CHECK(sawHelloAnswer);
        CHECK(sawParseError);

        panel.send(editor.context(), "session.ping");
        editor.pump(2);
        panel.update(editor.context());
        CHECK(panel.is_connected());
        bool sawPing = false;
        for (const transcript_line &line : panel.transcript()) {
            const bool answered = line.text.find("\"ok\":true") != std::string::npos;
            sawPing = sawPing || (answered && line.text.find("\"frame\"") != std::string::npos);
        }
        CHECK(sawPing);
    }

    TEST_CASE("ai_session_panel - its tab's connected dot shows while an agent is connected, not for a loopback") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        const auto dot = [&]() {
            kit::panel_chrome chrome("AI Session", "ai_session");
            kit::panel_shell shell(chrome);
            panel.decorate(editor.context(), shell);
            return chrome.decoration().statusDot;
        };
        protocol_server *original = editor.context().server();
        editor.context().set_server(nullptr);
        CHECK_FALSE(dot());
        event_broadcaster events = {};
        protocol_server server(events);
        editor.context().set_server(&server);
        // The panel's own in-process connection is no agent.
        loopback_client own = server.local_loopback().connect();
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        REQUIRE(server.agent_count() == 0);
        CHECK_FALSE(dot());
        std::istringstream input = {};
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        server.poll(requests);
        REQUIRE(server.agent_count() == 1);
        CHECK(dot());
        own.disconnect();
        editor.context().set_server(original);
    }

    TEST_CASE("ai_session_panel - classify_received reads a line's kind and level") {
        // A response: INFO, or ERR when it failed.
        transcript_line line = ai_session_panel::classify_received(R"({"id":1,"ok":true,"result":{}})");
        CHECK(line.kind == ai_session_panel::RESPONSE_KIND);
        CHECK(line.level == core::log_level::INFO);
        CHECK(line.text == R"({"id":1,"ok":true,"result":{}})");
        line = ai_session_panel::classify_received(
          R"({"id":2,"ok":false,"error":{"code":"INVALID_ARGS","message":"m","details":{}}})"
        );
        CHECK(line.kind == ai_session_panel::RESPONSE_KIND);
        CHECK(line.level == core::log_level::ERR);
        // An event: a warning is WARN, a log event takes its record's level, any other INFO.
        line = ai_session_panel::classify_received(R"({"event":"warning","seq":1,"frame":2,"data":{}})");
        CHECK(line.kind == ai_session_panel::EVENT_KIND);
        CHECK(line.level == core::log_level::WARN);
        line = ai_session_panel::classify_received(R"({"event":"log","seq":1,"frame":2,"data":{"level":"ERROR"}})");
        CHECK(line.kind == ai_session_panel::EVENT_KIND);
        CHECK(line.level == core::log_level::ERR);
        line = ai_session_panel::classify_received(R"({"event":"log","seq":1,"frame":2,"data":{"level":"debug"}})");
        CHECK(line.level == core::log_level::DEBUG);
        // A level that names no record's (OFF) or none at all: INFO.
        line = ai_session_panel::classify_received(R"({"event":"log","data":{"level":"OFF"}})");
        CHECK(line.level == core::log_level::INFO);
        line = ai_session_panel::classify_received(R"({"event":"log","data":{"level":7}})");
        CHECK(line.level == core::log_level::INFO);
        line = ai_session_panel::classify_received(R"({"event":"selection.changed","data":{}})");
        CHECK(line.kind == ai_session_panel::EVENT_KIND);
        CHECK(line.level == core::log_level::INFO);
        // A line that is no JSON object: a response, as it came.
        line = ai_session_panel::classify_received("not json at all");
        CHECK(line.kind == ai_session_panel::RESPONSE_KIND);
        CHECK(line.level == core::log_level::INFO);
        CHECK(line.text == "not json at all");
        line = ai_session_panel::classify_received("[1,2]");
        CHECK(line.kind == ai_session_panel::RESPONSE_KIND);
    }

    TEST_CASE("ai_session_panel - a failed request's response is an ERROR line of the transcript, drawn in error") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        panel.send(editor.context(), "entity.get {\"entity\":\"Nobody\"}");
        editor.pump(2);
        frames(editor, panel, scope, 2);
        const std::vector<kit::record_item> lines = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(lines.size() == 2);
        const auto &response = panel.transcript().back();
        CHECK(response.text.find("\"ok\":false") != std::string::npos);
        CHECK(response.level == core::log_level::ERR);
        CHECK(lines.back().text == kit::colour_token::ERR);
        const std::string_view action = record().text_of(lines.back());
        CHECK(action.find("Get Entity Nobody") != std::string_view::npos);
        CHECK(action.find("no entity 'Nobody'") != std::string_view::npos);
        CHECK(action.find("\"ok\"") == std::string_view::npos);
    }

    TEST_CASE("ai_session_panel - hovering a cut subject shows the whole action and follows its reply") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        panel.send(editor.context(), R"(entity.get {"entity":"South Entrance Ceiling Lantern"})");
        const auto narrow = [&] {
            draw(editor, panel, scope, 240.0f);
        };
        narrow();
        narrow();
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE_FALSE(rows.empty());
        // The painter records the entire subject even when it ellipsises it. Nothing fits after it.
        REQUIRE(record().text_of(rows.back()).ends_with("Get Entity South Entrance Ceiling Lantern"));
        scope.set_mouse(rows.back().bounds.centre(), false);
        for (int frame = 0; frame < 40; ++frame) {
            narrow();
        }
        CHECK(label_holds("Get Entity South Entrance Ceiling Lantern Running"));
        editor.pump(2);
        narrow();
        narrow();
        CHECK_FALSE(label_holds("Lantern Running"));
        CHECK(label_holds("Get Entity South Entrance Ceiling Lantern no entity 'South Entrance Ceiling Lantern'"));
    }

    TEST_CASE("ai_session_panel - hovering a fully visible single-line error does not repeat it") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        panel.send(editor.context(), R"(entity.get {"entity":"Nobody"})");
        editor.pump(2);
        frames(editor, panel, scope, 3);
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE_FALSE(rows.empty());
        REQUIRE(record().text_of(rows.back()).find("no entity 'Nobody'") != std::string_view::npos);
        scope.set_mouse(rows.back().bounds.centre(), false);
        frames(editor, panel, scope, 40);
        CHECK_FALSE(label_holds("no entity 'Nobody'"));
    }

    TEST_CASE("ai_session_panel - Enter in the request field sends it, clears it and keeps the keyboard there") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        type_request(editor, panel, scope, "session.ping");
        CHECK(panel.sent_count() == 0);
        press(editor, panel, scope, ImGuiKey_Enter);
        CHECK(panel.sent_count() == 1);
        CHECK(transcript_holds(panel, R"("cmd":"session.ping")"));
        // The field is empty and edited again: the next request is typed at once.
        frames(editor, panel, scope, 2);
        const kit::record_item *item = record().find("##" + std::string(ai_session_panel::REQUEST_KEY));
        REQUIRE(item != nullptr);
        CHECK(ImGui::GetActiveID() == item->id);
        ImGui::GetIO().AddInputCharactersUTF8("editor.state");
        frames(editor, panel, scope, 2);
        press(editor, panel, scope, ImGuiKey_Enter);
        CHECK(panel.sent_count() == 2);
    }

    TEST_CASE("regression - phase4a panels-2 a request past 1 KiB is typed and pasted whole, and sent whole") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        capture_clipboard();
        frames(editor, panel, scope, 2);
        // Typed: 1500 bytes, past the 1 KiB a kit field otherwise holds.
        const std::string typed = R"({"id":7,"cmd":"session.ping","args":{"pad":")" + std::string(1440, 'x') + R"("}})";
        REQUIRE(typed.size() > 1024);
        type_request(editor, panel, scope, typed);
        press(editor, panel, scope, ImGuiKey_Enter);
        REQUIRE(panel.sent_count() == 1);
        CHECK(panel.transcript().back().text == typed);
        // Pasted: 2 KiB at once with Ctrl+V.
        const std::string pasted =
          R"({"id":8,"cmd":"session.ping","args":{"pad":")" + std::string(2000, 'y') + R"("}})";
        sClipboard = pasted;
        frames(editor, panel, scope, 2);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_V, true);
        draw(editor, panel, scope);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_V, false);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
        frames(editor, panel, scope, 2);
        press(editor, panel, scope, ImGuiKey_Enter);
        REQUIRE(panel.sent_count() == 2);
        CHECK(panel.transcript().back().text == pasted);
    }

    TEST_CASE("regression - phase4a panels-3 a response taller than a tooltip is copied whole from its line's menu") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        capture_clipboard();
        frames(editor, panel, scope, 2);
        // A request whose id is 10 KB: the response carries it back, a line of over 10 KB.
        const std::string id(10240, 'z');
        panel.send(editor.context(), R"({"id":")" + id + R"(","cmd":"session.ping"})");
        editor.pump(2);
        frames(editor, panel, scope, 3);
        const transcript_line &response = panel.transcript().back();
        REQUIRE(response.kind == ai_session_panel::RESPONSE_KIND);
        REQUIRE(response.text.size() > 10240);
        // Its line is the last row: the right button there opens its menu, whose Copy line copies it whole.
        const std::vector<kit::record_item> rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE_FALSE(rows.empty());
        const math::vec2 point = rows.back().bounds.centre();
        scope.set_mouse(point, false);
        draw(editor, panel, scope);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw(editor, panel, scope);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frames(editor, panel, scope, 2);
        const kit::record_item *copy = record().find(ai_session_panel::COPY_LINE_ITEM);
        REQUIRE(copy != nullptr);
        CHECK(record().text_of(*copy) == "Copy line");
        ImGui::ActivateItemByID(copy->id);
        frames(editor, panel, scope, 2);
        CHECK(sClipboard == response.text);
        CHECK(record().find(ai_session_panel::COPY_LINE_ITEM) == nullptr);
    }

    TEST_CASE("ai_session_panel - Send sends the typed request, and with nothing typed it sends nothing") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const kit::record_item *send = record().find(ai_session_panel::SEND_KEY);
        REQUIRE(send != nullptr);
        ImGui::ActivateItemByID(send->id);
        frames(editor, panel, scope, 2);
        CHECK(panel.sent_count() == 0);
        type_request(editor, panel, scope, "session.ping");
        // A click elsewhere ends the edit (committing the text), as the pointer going to Send does.
        ImGui::ClearActiveID();
        frames(editor, panel, scope, 2);
        ImGui::ActivateItemByID(record().find(ai_session_panel::SEND_KEY)->id);
        frames(editor, panel, scope, 2);
        CHECK(panel.sent_count() == 1);
        editor.pump(2);
        frames(editor, panel, scope, 2);
        CHECK(transcript_holds(panel, R"("ok":true)"));
    }

    TEST_CASE("ai_session_panel - without a protocol server it says so and its strip is disabled") {
        editor_test::headless_editor editor = {};
        protocol_server *original = editor.context().server();
        editor.context().set_server(nullptr);
        ai_session_panel panel = {};
        panel.set_open(true);
        {
            imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
            editor_test::ui_kit uiKit;
            frames(editor, panel, scope, 2);
            CHECK(record().find(ai_session_panel::NO_SERVER_KEY) != nullptr);
            CHECK(record().find(ai_session_panel::TRANSCRIPT_KEY) == nullptr);
            const kit::record_item *send = record().find(ai_session_panel::SEND_KEY);
            REQUIRE(send != nullptr);
            CHECK(has_flag(send->state, kit::item_state_flags::DISABLED));
            CHECK(label_holds("No protocol server"));
        }
        // send() says why nothing went.
        panel.send(editor.context(), "session.ping");
        CHECK(panel.sent_count() == 0);
        REQUIRE_FALSE(panel.transcript().empty());
        CHECK(panel.transcript().back().kind == ai_session_panel::PANEL_KIND);
        CHECK(panel.transcript().back().level == core::log_level::WARN);
        editor.context().set_server(original);
    }

    TEST_CASE("ai_session_panel - the transcript follows its newest line while it is at the bottom") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        for (int index = 0; index < 60; ++index) {
            panel.send(editor.context(), "session.ping");
        }
        frames(editor, panel, scope, 3);
        const kit::record_item *list = record().find(ai_session_panel::TRANSCRIPT_KEY);
        REQUIRE(list != nullptr);
        const ImGuiWindow *lines = nullptr;
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->ChildId == list->id && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                lines = window;
            }
        }
        REQUIRE(lines != nullptr);
        REQUIRE(lines->ScrollMax.y > 0.0f);
        CHECK(lines->Scroll.y == doctest::Approx(lines->ScrollMax.y));
        // The responses arrive below and the list keeps to its newest line.
        editor.pump(2);
        frames(editor, panel, scope, 3);
        CHECK(lines->Scroll.y == doctest::Approx(lines->ScrollMax.y));
        const std::vector<kit::record_item> rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE_FALSE(rows.empty());
        CHECK(record().text_of(rows.back()).ends_with("Ping Editor"));
        CHECK(panel.transcript().back().kind == ai_session_panel::RESPONSE_KIND);
        CHECK(panel.transcript().back().text.find("\"ok\":true") != std::string::npos);
    }

    TEST_CASE("ai_session_panel - the action opens two separate boxes at 860 and 420 px and stays open on reopen") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        f32 width = 860.0f;
        const auto frame = [&] {
            draw(editor, panel, scope, width);
        };
        panel.send(editor.context(), "session.ping");
        editor.pump(2);
        frame();
        frame();
        frame();
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 2);
        CHECK(rows.back().bounds.height() == 24.0f);
        CHECK(rows.back().bounds.min.y == rows.front().bounds.max.y);
        CHECK(record().text_of(rows.back()).ends_with("Ping Editor"));
        CHECK(record().find("copy_sent") == nullptr);
        const auto at = rows.back().bounds.centre();
        editor_ui_test::drag_with_mouse(at, at, frame);
        const auto checkBoxes = [&] {
            const auto *sent = record().find("sent");
            const auto *received = record().find("received");
            REQUIRE(sent != nullptr);
            REQUIRE(received != nullptr);
            CHECK(sent->bounds.max.x + 10.0f == doctest::Approx(received->bounds.min.x));
            CHECK(sent->bounds.width() == doctest::Approx(received->bounds.width()));
            CHECK(received->bounds.max.x < width);
            CHECK(sent->bounds.width() > 140.0f);
            CHECK(record().text_of(*sent).starts_with("Sent"));
            CHECK(record().text_of(*received).starts_with("Received"));
            CHECK(record().find("copy_sent") != nullptr);
            CHECK(record().find("copy_received") != nullptr);
        };
        checkBoxes();
        width = 420.0f;
        frame();
        frame();
        checkBoxes();
        panel.set_open(false);
        frame();
        panel.set_open(true);
        frame();
        frame();
        checkBoxes();
    }

    TEST_CASE("ai_session_panel - a closing brace follows the last scalar on its own preview line") {
        std::string_view request = {};
        SUBCASE("number") {
            request = R"({"cmd":"session.ping","id":5})";
        }
        SUBCASE("boolean") {
            request = R"({"cmd":"session.ping","allowUnrecorded":true})";
        }
        // Text leaves vertices only with the real fonts, found before the project folder becomes the current one.
        const std::filesystem::path folders[] = {editor_test::bundled_font_folder()};
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const auto &applied = uiKit.kit().applied_theme();
        REQUIRE(applied.has_value());
        CONJURE_REQUIRE_OK(uiKit.kit().type().try_rebuild(*applied, 1.0f, folders));
        uiKit.kit().set_metrics(nullptr);
        panel.send(editor.context(), request);
        frames(editor, panel, scope, 3);
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE_FALSE(rows.empty());
        ImGui::ActivateItemByID(rows.back().id);
        frames(editor, panel, scope, 3);

        const auto *sent = record().find("sent");
        const auto *list = record().find(ai_session_panel::TRANSCRIPT_KEY);
        REQUIRE(sent != nullptr);
        REQUIRE(list != nullptr);
        REQUIRE(record().text_of(*sent).ends_with("}"));
        const ImGuiWindow *window = nullptr;
        for (const ImGuiWindow *child : ImGui::GetCurrentContext()->Windows) {
            if (child->ChildId == list->id && (child->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                window = child;
            }
        }
        REQUIRE(window != nullptr);
        // Only the closing brace has punctuation ink below the last value. Allow for different glyph descenders.
        const auto &tokens = uiKit.kit().tokens();
        const auto scalar = editor_test::drawn_in(window, tokens.colour(kit::colour_token::WARNING), sent->bounds);
        const auto marks = editor_test::drawn_in(window, tokens.colour(kit::colour_token::BODY_TEXT), sent->bounds);
        REQUIRE_FALSE(scalar.empty());
        REQUIRE_FALSE(marks.empty());
        CHECK(marks.max.y > scalar.max.y + 10.0f);
    }

    TEST_CASE("ai_session_panel - running action keeps its open state and copies both full payloads after reply") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        capture_clipboard();
        const std::string request = R"({"id":")" + std::string(10240, 'q') + R"(","cmd":"session.ping"})";
        panel.send(editor.context(), request);
        frames(editor, panel, scope, 3);
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 2);
        CHECK(record().text_of(rows.back()).ends_with("Ping Editor Running"));
        ImGui::ActivateItemByID(rows.back().id);
        frames(editor, panel, scope, 3);
        const auto *waiting = record().find("copy_received");
        REQUIRE(waiting != nullptr);
        CHECK(has_flag(waiting->state, kit::item_state_flags::DISABLED));
        const auto *sent = record().find("copy_sent");
        REQUIRE(sent != nullptr);
        ImGui::ActivateItemByID(sent->id);
        frames(editor, panel, scope, 2);
        CHECK(sClipboard == request);
        editor.pump(2);
        frames(editor, panel, scope, 3);
        const auto completed = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(completed.size() == rows.size());
        CHECK(completed.back().id == rows.back().id);
        CHECK(completed.back().bounds.min.y == rows.back().bounds.min.y);
        CHECK(record().text_of(completed.back()).ends_with("Ping Editor"));
        const auto *received = record().find("received");
        REQUIRE(received != nullptr);
        CHECK(record().text_of(*received).find("...") != std::string_view::npos);
        CHECK(record().text_of(*received).size() < request.size());
        const auto *copy = record().find("copy_received");
        REQUIRE(copy != nullptr);
        ImGui::ActivateItemByID(copy->id);
        frames(editor, panel, scope, 2);
        REQUIRE(panel.transcript().back().text.size() > 10240);
        CHECK(sClipboard == panel.transcript().back().text);
    }

    TEST_CASE("ai_session_panel - the connection action never copies the token") {
        editor_test::headless_editor editor = {};
        CONJURE_REQUIRE_OK(editor.application().server().set_token("secret"));
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        capture_clipboard();
        panel.send(editor.context(), "session.ping");
        editor.pump(2);
        frames(editor, panel, scope, 3);
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 2);
        CHECK(record().text_of(rows.front()).ends_with("Agent Connected"));
        ImGui::ActivateItemByID(rows.front().id);
        frames(editor, panel, scope, 3);
        const auto *copy = record().find("copy_sent");
        REQUIRE(copy != nullptr);
        ImGui::ActivateItemByID(copy->id);
        frames(editor, panel, scope, 2);
        CHECK(sClipboard.find("session.hello") != std::string::npos);
        CHECK(sClipboard.find("(hidden)") != std::string::npos);
        CHECK(sClipboard.find("secret") == std::string::npos);
    }

    TEST_CASE("ai_session_panel - a named batch opens to its own commands with no steady frame allocations") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        panel.send(editor.context(), R"(editor.batch {"label":"Make Door","atomic":false,"commands":[)"
          R"({"cmd":"entity.create","args":{"name":"Door"}},{"cmd":"entity.get","args":{"entity":"Nobody"}}]})");
        editor.pump(2);
        frames(editor, panel, scope, 4);
        CONJURE_CHECK_NO_ALLOCATIONS(draw(editor, panel, scope));
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 2);
        CHECK(record().text_of(rows.back()).ends_with("Make Door 1 succeeded, 1 failed"));
        ImGui::ActivateItemByID(rows.back().id);
        frames(editor, panel, scope, 3);
        const auto opened = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(opened.size() == 4);
        CHECK(record().text_of(opened[2]) == "Add New Entity to Scene Door");
        CHECK(opened[3].text == kit::colour_token::ERR);
        ImGui::ActivateItemByID(opened[3].id);
        frames(editor, panel, scope, 4);
        REQUIRE(record().find("sent") != nullptr);
        CHECK(record().text_of(*record().find("sent")).find("entity.get") != std::string_view::npos);
        CONJURE_CHECK_NO_ALLOCATIONS(draw(editor, panel, scope));
    }

    TEST_CASE("ai_session_panel - new requests and eviction preserve a partially visible action being read") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        for (usize index = 0; index < ai_session_panel::MAX_TRANSCRIPT_LINES; ++index) {
            panel.send(editor.context(), "session.ping");
        }
        frames(editor, panel, scope, 4);
        const auto *list = record().find(ai_session_panel::TRANSCRIPT_KEY);
        REQUIRE(list != nullptr);
        ImGuiWindow *window = nullptr;
        for (ImGuiWindow *child : ImGui::GetCurrentContext()->Windows) {
            if (child->ChildId == list->id && (child->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                window = child;
            }
        }
        REQUIRE(window != nullptr);
        ImGui::SetScrollY(window, 251.0f);
        frames(editor, panel, scope, 2);
        const auto before = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE_FALSE(before.empty());
        CHECK(before.front().bounds.min.y < window->Pos.y);
        CHECK(before.front().bounds.max.y > window->Pos.y);
        panel.send(editor.context(), "editor.state");
        frames(editor, panel, scope, 2);
        const auto after = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE_FALSE(after.empty());
        CHECK(after.front().id == before.front().id);
        CHECK(after.front().bounds.min.y == before.front().bounds.min.y);
    }

    TEST_CASE("ai_session_panel - a right click in either former column gap opens the action's menu") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        capture_clipboard();
        panel.send(editor.context(), "session.ping");
        editor.pump(2);
        frames(editor, panel, scope, 3);
        const auto lines = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(lines.size() == 2);
        // Exercise the very same pointer positions as the former level and kind grip centres.
        const auto &tokens = uiKit.kit().tokens();
        const auto columns = kit::arrange_log_line(lines.back().bounds, false, uiKit.kit().metrics(), tokens);
        for (const f32 edge : {columns.level.max.x, columns.category.max.x}) {
            CAPTURE(edge);
            const math::vec2 gap(edge + 0.5f * tokens.px(kit::metric::GAP_LOG), lines.back().bounds.centre().y);
            scope.set_mouse(gap, false);
            frames(editor, panel, scope, 2);
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            draw(editor, panel, scope);
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            frames(editor, panel, scope, 2);
            const kit::record_item *copy = record().find(ai_session_panel::COPY_LINE_ITEM);
            REQUIRE(copy != nullptr);
            sClipboard.clear();
            ImGui::ActivateItemByID(copy->id);
            frames(editor, panel, scope, 2);
            CHECK(sClipboard == panel.transcript().back().text);
            CHECK(record().find(ai_session_panel::COPY_LINE_ITEM) == nullptr);
        }
    }

    TEST_CASE("ai_session_panel - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        ai_session_panel panel = {};
        panel.set_open(true);
        panel.send(editor.context(), "session.ping");
        panel.send(editor.context(), "entity.get {\"entity\":\"Nobody\"}");
        editor.pump(2);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            for (const f32 scale : {1.0f, 1.5f}) {
                CAPTURE(name);
                CAPTURE(scale);
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                draw(editor, panel, scope);
                probe.reset();
                draw(editor, panel, scope);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.stock_labels().empty());
                CHECK(probe.kit_items() > 0);
                CHECK(uiKit.kit().canary_warnings() == 0);
            }
        }
    }
}
