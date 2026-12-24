#include "conjure/testing/doctest.h"

#include "draw_test_support.h"
#include "editor_test_support.h"
#include "picture_test_support.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"

#include "kit/support/kit_test_support.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/status_bar.h"
#include "editor/core/net/socket.h"
#include "editor/core/protocol/stdio_transport.h"
#include "editor/core/protocol/tcp_transport.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// status_bar.h: the fixed strip along the bottom, drawn with the widget kit's status strip (04b 3.16.3 E34): the AI
// port with its dot and its clients leading while a transport is open, then from the right the build with the backend
// and GPU, and the frame rate; no AI segment at all while no transport is open (3.16.12), and no state, scene, unsaved
// changes or pins text (editor UX round 2, item 17); its texts in every AI state, its look and the enforcement sweep.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    constexpr std::string_view DOT = " \xc2\xb7 ";

    void draw_bar(editor_test::headless_editor &editor, status_bar &bar, imgui_frame_scope &scope) {
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            bar.draw(editor.context());
        }
        scope.end_frame();
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    /// <summary>
    /// The last frame's label with this text; nullptr when none.
    /// </summary>
    [[nodiscard]] const kit::record_item *label_of(std::string_view text) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LABEL && record().text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The last frame's labels that speak of the AI protocol: the AI port segment (any text starting "AI", "AI off"
    /// included), and the old AI state's "Ready" and "Connected", which editor UX round 2, item 17 removed: counted, so
    /// one coming back shows.
    /// </summary>
    [[nodiscard]] usize ai_labels() {
        usize count = 0;
        for (const kit::record_item &item : record().items()) {
            if (item.kind != kit::widget_kind::LABEL) {
                continue;
            }
            const std::string_view text = record().text_of(item);
            if (core::str::starts_with(text, "AI") || text == "Ready" || text == "Connected") {
                ++count;
            }
        }
        return count;
    }

    [[nodiscard]] ImGuiWindow *bar_window() {
        ImGuiWindow *window = ImGui::FindWindowByName(status_bar::WINDOW_NAME);
        REQUIRE(window != nullptr);
        return window;
    }

    /// <summary>
    /// Polls the server with editor_test::step_until until it counts 'agents' agents; false when it did not within
    /// editor_test::PACED_WAIT_TIMEOUT_SECONDS. A connect, a session.hello or a close crosses the operating system's
    /// socket layer and reaches the server on the system's own time, so the wait is bounded by time, not by attempts
    /// (code sweep FT2).
    /// </summary>
    [[nodiscard]] bool poll_until_agents(protocol_server &server, usize agents) {
        std::vector<protocol_request> requests = {};
        return editor_test::step_until(
          [&server, &requests]() { server.poll(requests); },
          [&server, agents]() { return server.agent_count() == agents; }
        );
    }

    /// <summary>
    /// A connection to the server's TCP port, as a separate process would make it, that has said nothing yet.
    /// </summary>
    [[nodiscard]] net::socket_handle connect_socket(u16 port) {
        core::result<net::socket_handle> client = net::connect_loopback(port);
        REQUIRE_MESSAGE(client.has_value(), testing::describe_error(client));
        return std::move(client).value();
    }

    void send_text(const net::socket_handle &socket, std::string_view text) {
        usize sent = 0;
        const std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(text.data()), text.size());
        REQUIRE(net::send(socket, bytes, sent) == net::io_status::OK);
        REQUIRE(sent == text.size());
    }

    /// <summary>
    /// The session.hello line that presents 'token'.
    /// </summary>
    [[nodiscard]] std::string hello_line(std::string_view token) {
        return std::format(R"({{"id":1,"cmd":"session.hello","args":{{"token":"{}"}}}})", token) + "\n";
    }

    /// <summary>
    /// An agent connected over TCP to the server's port that opened its session with the server's full-control
    /// token: a TCP client always presents a token, and is an agent only from its valid session.hello.
    /// </summary>
    [[nodiscard]] net::socket_handle connect_agent(const protocol_server &server) {
        REQUIRE_FALSE(server.token().empty());
        net::socket_handle socket = connect_socket(server.bound_port());
        send_text(socket, hello_line(server.token()));
        return socket;
    }

    /// <summary>
    /// The 'nth' label from the left drawn in the status bar's last frame (its leading segments come first).
    /// </summary>
    [[nodiscard]] const kit::record_item *nth_label(usize nth) {
        std::vector<const kit::record_item *> labels = {};
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LABEL) {
                labels.push_back(&item);
            }
        }
        std::sort(labels.begin(), labels.end(), [](const kit::record_item *left, const kit::record_item *right) {
            return left->bounds.min.x < right->bounds.min.x;
        });
        return nth < labels.size() ? labels[nth] : nullptr;
    }
}

TEST_SUITE("editor/ui/status_bar") {

    TEST_CASE("status_bar - starts empty and has no height without a kit context, 24 then 36 px with one") {
        status_bar bar = {};
        for (usize index = 0; index < static_cast<usize>(status_segment::COUNT); ++index) {
            CHECK(bar.segment(static_cast<status_segment>(index)).empty());
        }
        CHECK(bar.segment(status_segment::COUNT).empty());
        CHECK_FALSE(bar.listening());
        CHECK(bar.agents() == 0);
        CHECK_FALSE(bar.online());
        CHECK(status_bar::height() == 0.0f);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        CHECK(status_bar::height() == 24.0f);
        const theme *midnight = find_builtin_theme("Midnight");
        REQUIRE(midnight != nullptr);
        uiKit.kit().apply_theme(*midnight, 1.5f);
        CHECK(status_bar::height() == 36.0f);
    }

    TEST_CASE("status_bar - counts the imports the start put off, and names a large file before its turn") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        editor.context().imports().set_clock(&busy);
        imgui_frame_scope scope(math::vec2(1024.0f, 600.0f));
        editor_test::ui_kit uiKit;
        status_bar bar = {};
        draw_bar(editor, bar, scope);
        CHECK(bar.segment(status_segment::IMPORTS).empty());
        CHECK(record().count(kit::widget_kind::LABEL) == 2);
        editor_test::write_large_png(editor.project_directory() / "assets" / "maps" / "city.png");
        editor_test::put_off_pictures(editor, 3);
        draw_bar(editor, bar, scope);
        CHECK(bar.segment(status_segment::IMPORTS) == "Importing 0 of 4");
        const kit::record_item *label = nth_label(0);
        REQUIRE(label != nullptr);
        CHECK(record().text_of(*label) == "Importing 0 of 4");
        editor.pump(2);
        draw_bar(editor, bar, scope);
        CHECK(bar.segment(status_segment::IMPORTS).starts_with("Importing 2 of 4"));
        REQUIRE(editor_test::pump_until(editor, [&editor]() {
            return !editor.context().imports().large_source().empty();
        }));
        draw_bar(editor, bar, scope);
        CHECK(bar.segment(status_segment::IMPORTS).ends_with(" of 4: city.png (16 MB)"));
        REQUIRE(editor_test::pump_until(editor, [&editor]() {
            return !editor.context().imports().running();
        }));
        draw_bar(editor, bar, scope);
        CHECK(bar.segment(status_segment::IMPORTS).empty());
        CHECK(record().count(kit::widget_kind::LABEL) == 2);
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("status_bar - no scene, unsaved or pins text in any state") {
        // editor UX round 2, item 17: replaces "reports the scene and its unsaved changes and the pins while playing,
        // not the play state" and "names a scene without a file and says when there is none".
        // editor UX round 2, item 17: the scene segment (its name and ", unsaved changes"; "No scene", "Untitled"),
        // the pins segment ("N changes persist on Stop") and the AI state ("Ready", "Connected") are gone; the play
        // state was never repeated here (the toolbar's lit play controls show it). Without a scene, with a saved
        // scene, with unsaved changes, and in every play state with pins.
        const auto check_no_state_text = [](status_bar &bar) {
            for (usize index = 0; index < static_cast<usize>(status_segment::COUNT); ++index) {
                const std::string_view text = bar.segment(static_cast<status_segment>(index));
                CAPTURE(text);
                for (const std::string_view banned : {
                  "scene", "unsaved", "persist", "No scene", "Untitled", "level_one", "Ready", "Connected", "Editing",
                  "Playing", "Paused",
                }) {
                    CHECK(text.find(banned) == std::string_view::npos);
                }
            }
            // Drawn: the build and the frame rate alone (the test editor runs no protocol server).
            CHECK(record().count(kit::widget_kind::LABEL) == 2);
            CHECK(ai_labels() == 0);
            CHECK(label_of(bar.segment(status_segment::BUILD)) != nullptr);
            CHECK(label_of(bar.segment(status_segment::FPS)) != nullptr);
        };
        imgui_frame_scope scope(math::vec2(1024.0f, 600.0f));
        editor_test::ui_kit uiKit;
        {
            editor_test::headless_editor_options options = {};
            options.withScene = false;
            editor_test::headless_editor editor(options);
            status_bar bar = {};
            draw_bar(editor, bar, scope);
            check_no_state_text(bar);
            (void) editor.ok("scene.new", core::json::object({{"name", "level_one"}}));
            draw_bar(editor, bar, scope);
            check_no_state_text(bar);
            (void) editor.ok("scene.new", core::json::object({{"name", ""}}));
            draw_bar(editor, bar, scope);
            check_no_state_text(bar);
        }
        editor_test::headless_editor editor = {};
        status_bar bar = {};
        (void) editor.ok("scene.save");
        draw_bar(editor, bar, scope);
        check_no_state_text(bar);
        const std::string guid = editor.create_entity("Pinned");
        const std::string other = editor.create_entity("Other");
        REQUIRE(editor.context().scene_dirty());
        draw_bar(editor, bar, scope);
        check_no_state_text(bar);
        (void) editor.ok("play.start");
        draw_bar(editor, bar, scope);
        check_no_state_text(bar);
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", other}}));
        draw_bar(editor, bar, scope);
        check_no_state_text(bar);
        (void) editor.ok("play.pause");
        draw_bar(editor, bar, scope);
        check_no_state_text(bar);
        (void) editor.ok("play.stop");
        draw_bar(editor, bar, scope);
        check_no_state_text(bar);
    }

    TEST_CASE("status_bar - the AI segment shows only while the port is open, leading with its dot") {
        // editor UX round 2, item 17: the AI port segment leads the bar (from the left padding, its 7 px online dot
        // then GAP_CHECK before the text) only while a transport is open; nothing leads otherwise. A stdio agent
        // counts as an open port (DESIGN 9, item 18), and needs no socket.
        event_broadcaster events = {};
        protocol_server server(events);
        editor_test::headless_editor editor = {};
        std::istringstream input = {};
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        status_bar bar = {};
        imgui_frame_scope scope(math::vec2(1024.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto nothing_leads = [&]() {
            CHECK(bar.segment(status_segment::AI_PORT).empty());
            CHECK_FALSE(bar.online());
            CHECK(ai_labels() == 0);
            CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) == 0);
            // The first label from the left is the build, a trailing segment: nothing at the left padding.
            const kit::record_item *first = nth_label(0);
            REQUIRE(first != nullptr);
            CHECK(record().text_of(*first) == bar.segment(status_segment::BUILD));
            CHECK(first->bounds.min.x > 10.0f + 16.0f);
        };
        // No server, then a server whose stdio client has not come yet: closed.
        draw_bar(editor, bar, scope);
        nothing_leads();
        editor.context().set_server(&server);
        draw_bar(editor, bar, scope);
        nothing_leads();
        // Open: the segment leads with its dot.
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        REQUIRE(server.agent_count() == 1);
        draw_bar(editor, bar, scope);
        CHECK(bar.online());
        const kit::record_item *leading = nth_label(0);
        REQUIRE(leading != nullptr);
        CHECK(record().text_of(*leading) == "AI stdio, 1 client");
        CHECK(leading->bounds.min.x == doctest::Approx(10.0f + 7.0f + 5.0f));
        CHECK(ai_labels() == 1);
        CHECK(record().count(kit::widget_kind::LABEL) == 3);
        CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) > 0);
        // Closed again (standard input ended): the segment and its dot go.
        server.poll(requests);
        REQUIRE(server.agent_count() == 0);
        draw_bar(editor, bar, scope);
        nothing_leads();
        editor.context().set_server(nullptr);
    }

    TEST_CASE("status_bar - reports the AI port, the build configuration with the GPU, and the frame rate and time") {
        editor_test::headless_editor editor = {};
        status_bar bar = {};
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::FPS) == "-- fps");
        editor.pump(3);
        bar.refresh(editor.context());
        // The test editor runs no protocol server: no AI segment exists (editor UX round 2, item 17: no AI state
        // segment, the port segment alone carries the agents).
        CHECK(bar.segment(status_segment::AI_PORT).empty());
        CHECK_FALSE(bar.listening());
        CHECK_FALSE(bar.online());
        const std::string_view build = bar.segment(status_segment::BUILD);
        CHECK(core::str::starts_with(build, CONJURE_CONFIGURATION_NAME));
        CHECK(build.find(DOT) != std::string_view::npos);
        const std::string_view fps = bar.segment(status_segment::FPS);
        CHECK(fps.find(" fps") != std::string_view::npos);
        CHECK(core::str::ends_with(fps, " ms"));
        CHECK(fps.find(DOT) != std::string_view::npos);
        CHECK_FALSE(core::str::starts_with(fps, "--"));
    }

    TEST_CASE("status_bar - with the AI port off and no agent there is no AI segment at all, not even AI off") {
        // The owner: "If that was not active, it would not appear" (3.16.12). Without a protocol server, and with one
        // that has no transport (no TCP port, no stdio agent).
        event_broadcaster events = {};
        protocol_server server(events);
        editor_test::headless_editor editor = {};
        status_bar bar = {};
        imgui_frame_scope scope(math::vec2(1024.0f, 600.0f));
        editor_test::ui_kit uiKit;
        for (const bool withServer : {false, true}) {
            CAPTURE(withServer);
            editor.context().set_server(withServer ? &server : nullptr);
            draw_bar(editor, bar, scope);
            CHECK(bar.segment(status_segment::AI_PORT).empty());
            CHECK_FALSE(bar.listening());
            CHECK(bar.agents() == 0);
            CHECK_FALSE(bar.online());
            // Drawn: the build and the frame rate, and nothing of the AI protocol, its dot included (editor UX round
            // 2, item 17: no scene segment either).
            CHECK(ai_labels() == 0);
            CHECK(label_of("AI off") == nullptr);
            CHECK(record().count(kit::widget_kind::LABEL) == 2);
            CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) == 0);
        }
        editor.context().set_server(nullptr);
    }

    TEST_CASE("status_bar - reports the port the AI protocol server listens on, leading with its dot") {
        // editor UX round 2, item 17: renamed from "..., Ready before an agent connects": no AI state segment.
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        // The server outlives the editor that points at it.
        event_broadcaster events = {};
        protocol_server server(events);
        editor_test::headless_editor editor = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0})));
        REQUIRE(server.bound_port() != 0);
        editor.context().set_server(&server);
        status_bar bar = {};
        bar.refresh(editor.context());
        const std::string ai = std::format("AI port {}", server.bound_port());
        CHECK(bar.segment(status_segment::AI_PORT) == ai);
        CHECK(bar.listening());
        CHECK(bar.agents() == 0);
        CHECK(bar.online());
        // Listening, the port segment leads the bar with the online dot (editor UX round 2, item 17: no "Ready" and
        // no scene segment before it).
        imgui_frame_scope scope(math::vec2(1024.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_bar(editor, bar, scope);
        const kit::record_item *port = label_of(ai);
        REQUIRE(port != nullptr);
        CHECK(port->bounds.min.x == doctest::Approx(10.0f + 7.0f + 5.0f));
        CHECK(port->text == kit::colour_token::STATUS_TEXT);
        CHECK(port->role == kit::type_role::CAPTION);
        CHECK(label_of("Ready") == nullptr);
        CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) > 0);
        // A server whose transports are gone listens on nothing: no AI segment at all, nothing leads.
        server.stop();
        draw_bar(editor, bar, scope);
        CHECK(bar.segment(status_segment::AI_PORT).empty());
        CHECK_FALSE(bar.listening());
        CHECK_FALSE(bar.online());
        CHECK(ai_labels() == 0);
        const kit::record_item *leading = nth_label(0);
        REQUIRE(leading != nullptr);
        CHECK(record().text_of(*leading) == bar.segment(status_segment::BUILD));
        CHECK(leading->bounds.min.x > 10.0f + 16.0f);
        CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) == 0);
        editor.context().set_server(nullptr);
    }

    TEST_CASE("status_bar - the port counts the TCP agents as they come and go") {
        // editor UX round 2, item 17: renamed from "Connected while TCP agents are connected, ...", and no AI state
        // checks: no AI state segment, the port segment alone carries the agents.
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        CONJURE_REQUIRE_OK(net::initialise());
        {
            event_broadcaster events = {};
            protocol_server server(events);
            editor_test::headless_editor editor = {};
            CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0})));
            const u16 port = server.bound_port();
            REQUIRE(port != 0);
            editor.context().set_server(&server);
            status_bar bar = {};
            const std::string ai = std::format("AI port {}", port);

            std::optional<net::socket_handle> first = connect_agent(server);
            REQUIRE(poll_until_agents(server, 1));
            bar.refresh(editor.context());
            CHECK(bar.segment(status_segment::AI_PORT) == ai + ", 1 client");
            CHECK(bar.agents() == 1);
            CHECK(bar.online());

            std::optional<net::socket_handle> second = connect_agent(server);
            std::optional<net::socket_handle> third = connect_agent(server);
            REQUIRE(poll_until_agents(server, 3));
            bar.refresh(editor.context());
            CHECK(bar.segment(status_segment::AI_PORT) == ai + ", 3 clients");

            // Drawn: the port segment leads, carrying the count after its online dot (editor UX round 2, item 17: no
            // "Connected" before it).
            imgui_frame_scope scope(math::vec2(1024.0f, 600.0f));
            editor_test::ui_kit uiKit;
            draw_bar(editor, bar, scope);
            const kit::record_item *counted = label_of(ai + ", 3 clients");
            REQUIRE(counted != nullptr);
            CHECK(counted->bounds.min.x == doctest::Approx(10.0f + 7.0f + 5.0f));
            CHECK(label_of("Connected") == nullptr);
            CHECK(label_of("Ready") == nullptr);
            CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) > 0);

            // One leaves: still connected, one fewer counted.
            first.reset();
            REQUIRE(poll_until_agents(server, 2));
            draw_bar(editor, bar, scope);
            CHECK(bar.segment(status_segment::AI_PORT) == ai + ", 2 clients");
            second.reset();
            REQUIRE(poll_until_agents(server, 1));
            draw_bar(editor, bar, scope);
            CHECK(bar.segment(status_segment::AI_PORT) == ai + ", 1 client");
            // The last one leaves: the bare port, the only AI label (editor UX round 2, item 17: no "Ready" beside it).
            third.reset();
            REQUIRE(poll_until_agents(server, 0));
            draw_bar(editor, bar, scope);
            CHECK(bar.segment(status_segment::AI_PORT) == ai);
            CHECK(label_of(ai) != nullptr);
            CHECK(ai_labels() == 1);
            editor.context().set_server(nullptr);
        }
        net::shutdown_sockets();
    }

    TEST_CASE("status_bar - a dropped agent connection leaves the count, and the bar shows the bare port") {
        // editor UX round 2, item 17: renamed from "..., and the bar returns to Ready": no AI state segment, so the
        // agent count stands for "Connected" and the bare port for "Ready".
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        CONJURE_REQUIRE_OK(net::initialise());
        {
            event_broadcaster events = {};
            protocol_server server(events);
            editor_test::headless_editor editor = {};
            CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0})));
            editor.context().set_server(&server);
            status_bar bar = {};
            std::optional<net::socket_handle> agent = connect_agent(server);
            REQUIRE(poll_until_agents(server, 1));
            bar.refresh(editor.context());
            REQUIRE(bar.agents() == 1);
            // The agent goes away halfway through a request, without a word: a crashed or killed agent process.
            send_text(*agent, R"({"id":2,"cmd":"edit)");
            agent.reset();
            REQUIRE(poll_until_agents(server, 0));
            bar.refresh(editor.context());
            CHECK(bar.segment(status_segment::AI_PORT) == std::format("AI port {}", server.bound_port()));
            CHECK(bar.agents() == 0);
            editor.context().set_server(nullptr);
        }
        net::shutdown_sockets();
    }

    TEST_CASE("status_bar - with --ai-token a silent connection is not counted until its session.hello succeeds") {
        // editor UX round 2, item 17: renamed from "... stays Ready until ...", and no AI state checks: no AI state
        // segment, the port segment's client count alone shows the agent.
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        CONJURE_REQUIRE_OK(net::initialise());
        {
            event_broadcaster events = {};
            protocol_server server(events);
            CONJURE_REQUIRE_OK(server.set_token("secret"));
            editor_test::headless_editor editor = {};
            CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0})));
            const std::string ai = std::format("AI port {}", server.bound_port());
            editor.context().set_server(&server);
            status_bar bar = {};
            // A port scanner, a health probe or a stuck client: connected, but it can issue no command.
            net::socket_handle silent = connect_socket(server.bound_port());
            // The operating system completes the loopback handshake on its own time: polled until the server accepted
            // the silent client, bounded by time (code sweep FT2).
            std::vector<protocol_request> requests = {};
            (void) editor_test::step_until(
              [&server, &requests]() { server.poll(requests); },
              [&server]() { return server.client_count() != 0; }
            );
            REQUIRE(server.client_count() == 1);
            bar.refresh(editor.context());
            CHECK(bar.agents() == 0);
            CHECK(bar.segment(status_segment::AI_PORT) == ai);

            // Its hello carries the token: now it is an agent.
            send_text(silent, hello_line("secret"));
            REQUIRE(poll_until_agents(server, 1));
            bar.refresh(editor.context());
            CHECK(bar.segment(status_segment::AI_PORT) == ai + ", 1 client");
            silent.close();
            REQUIRE(poll_until_agents(server, 0));
            editor.context().set_server(nullptr);
        }
        net::shutdown_sockets();
    }

    TEST_CASE("status_bar - a stdio agent without the TCP server shows as AI stdio, 1 client") {
        // editor UX round 2, item 17: renamed from "... is Connected through AI stdio, 1 client", and no AI state
        // checks: no AI state segment, the port segment alone carries the agent.
        event_broadcaster events = {};
        protocol_server server(events);
        editor_test::headless_editor editor = {};
        std::istringstream input = {};
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        REQUIRE(server.bound_port() == 0);
        editor.context().set_server(&server);
        status_bar bar = {};
        // Before the first poll the stdio client is not there yet: no AI segment.
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::AI_PORT).empty());
        CHECK_FALSE(bar.online());
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        REQUIRE(server.agent_count() == 1);
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::AI_PORT) == "AI stdio, 1 client");
        CHECK_FALSE(bar.listening());
        CHECK(bar.online());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_bar(editor, bar, scope);
        // editor UX round 2, item 17: one AI label, the port segment (no "Connected").
        CHECK(label_of("Connected") == nullptr);
        CHECK(label_of("AI stdio, 1 client") != nullptr);
        CHECK(ai_labels() == 1);
        CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) > 0);
        // Standard input ended (the agent quit): the next poll closes the client and the AI segment goes.
        server.poll(requests);
        REQUIRE(server.agent_count() == 0);
        draw_bar(editor, bar, scope);
        CHECK(bar.segment(status_segment::AI_PORT).empty());
        CHECK(ai_labels() == 0);
        CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) == 0);
        editor.context().set_server(nullptr);
    }

    TEST_CASE("status_bar - the in-process AI session client is not an agent") {
        event_broadcaster events = {};
        protocol_server server(events);
        editor_test::headless_editor editor = {};
        editor.context().set_server(&server);
        loopback_client panel = server.local_loopback().connect();
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        REQUIRE(server.client_count() == 1);
        status_bar bar = {};
        bar.refresh(editor.context());
        CHECK(bar.agents() == 0);
        // editor UX round 2, item 17: no AI state segment to check, the port segment alone.
        CHECK(bar.segment(status_segment::AI_PORT).empty());
        CHECK_FALSE(bar.online());
        panel.disconnect();
        editor.context().set_server(nullptr);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("status_bar - names the graphics backend and the GPU adapter the editor renders with") {
        editor_test::picture_editor editor = {};
        status_bar bar = {};
        bar.refresh(editor.context());
        const std::string expected = std::format("{}{}Null{}Conjure Null Device", CONJURE_CONFIGURATION_NAME, DOT, DOT);
        CHECK(bar.segment(status_segment::BUILD) == expected);
    }
#endif

    TEST_CASE("status_bar - is a fixed 24 px strip along the bottom that draws its segments as kit labels") {
        editor_test::headless_editor editor = {};
        status_bar bar = {};
        imgui_frame_scope scope(math::vec2(1024.0f, 600.0f));
        // Without a kit context it refreshes its texts and paints nothing.
        draw_bar(editor, bar, scope);
        // editor UX round 2, item 17: the build segment stands for the removed scene segment as the text refreshed.
        CHECK_FALSE(bar.segment(status_segment::BUILD).empty());
        CHECK(ImGui::FindWindowByName(status_bar::WINDOW_NAME) == nullptr);

        editor_test::ui_kit uiKit;
        draw_bar(editor, bar, scope);
        const ImGuiWindow *window = bar_window();
        CHECK(window->Pos.x == doctest::Approx(0.0f));
        CHECK(window->Size.x == doctest::Approx(1024.0f));
        CHECK(window->Size.y == doctest::Approx(24.0f));
        CHECK(window->Pos.y + window->Size.y == doctest::Approx(600.0f));
        CHECK((window->Flags & ImGuiWindowFlags_NoDocking) != 0);
        CHECK((window->Flags & ImGuiWindowFlags_NoNav) != 0);
        CHECK(window->DockNode == nullptr);
        const kit::record_item *strip = record().find(status_bar::STRIP_KEY);
        REQUIRE(strip != nullptr);
        CHECK(strip->kind == kit::widget_kind::CONTAINER);

        // Trailing segments end at the right padding, 16 apart. Without a protocol server there is no AI segment, and
        // (editor UX round 2, item 17) no scene segment: nothing leads, and the build is the first trailing segment.
        const kit::record_item *build = label_of(bar.segment(status_segment::BUILD));
        const kit::record_item *fps = label_of(bar.segment(status_segment::FPS));
        REQUIRE(build != nullptr);
        REQUIRE(fps != nullptr);
        CHECK(record().count(kit::widget_kind::LABEL) == 2);
        CHECK(ai_labels() == 0);
        CHECK(fps->bounds.max.x == doctest::Approx(1024.0f - 10.0f));
        CHECK(fps->bounds.min.x == doctest::Approx(build->bounds.max.x + 16.0f));
        // The colours: the status text; the numbers in the monospace role.
        CHECK(build->text == kit::colour_token::STATUS_TEXT);
        CHECK(fps->text == kit::colour_token::STATUS_TEXT);
        CHECK(fps->role == kit::type_role::MONO_SMALL);
        CHECK(build->role == kit::type_role::CAPTION);
        // editor UX round 2, item 17: no pins segment in any state, a value pinned or not.
        const std::string guid = editor.create_entity("Pinned");
        draw_bar(editor, bar, scope);
        const usize labels = record().count(kit::widget_kind::LABEL);
        (void) editor.ok("play.start");
        draw_bar(editor, bar, scope);
        CHECK(record().count(kit::widget_kind::LABEL) == labels);
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}}));
        draw_bar(editor, bar, scope);
        CHECK(record().count(kit::widget_kind::LABEL) == labels);
        CHECK(label_of("1 change persists on Stop") == nullptr);
        (void) editor.ok("play.stop");
        // Without an ImGui frame nothing is drawn, and nothing breaks.
        bar.draw(editor.context());
    }

    TEST_CASE("status_bar - refreshing and drawing again allocate nothing once the texts have their capacity") {
        // Without a protocol server, then with an agent connected (the client count in the text).
        event_broadcaster events = {};
        protocol_server server(events);
        editor_test::headless_editor editor = {};
        std::istringstream input = {};
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        REQUIRE(server.agent_count() == 1);
        status_bar bar = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        for (const bool withServer : {false, true}) {
            CAPTURE(withServer);
            editor.context().set_server(withServer ? &server : nullptr);
            for (int frame = 0; frame < 4; ++frame) {
                draw_bar(editor, bar, scope);
            }
            CHECK(bar.segment(status_segment::AI_PORT) == (withServer ? "AI stdio, 1 client" : ""));
            scope.begin_frame();
            CONJURE_CHECK_NO_ALLOCATIONS(bar.refresh(editor.context()));
            scope.end_frame();
            CONJURE_CHECK_NO_ALLOCATIONS(draw_bar(editor, bar, scope));
        }
        (void) editor.ok("play.stop");
        editor.context().set_server(nullptr);
    }

    TEST_CASE("status_bar - the theme's status chrome fills the strip and its text colours draw the segments") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        status_bar bar = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        uiKit.load_fonts(directory.path() / "fonts");
        editor.pump(3);
        draw_bar(editor, bar, scope);
        const ImGuiWindow *strip = bar_window();
        const editor::theme &active = editor.context().themes().active();
        REQUIRE(active.chrome.status.kind == editor::theme_fill_kind::FLAT);
        CHECK(editor_test::count_vertices(strip, active.chrome.status.colour) >= 4);
        CHECK(editor_test::count_text_vertices(strip, active.chrome.statusText) > 0);
        // editor UX round 2, item 17: no statusDim check: only the removed scene segment drew in it.
        // The frame rate in the wide monospace test font, the words in the narrow UI test font.
        const std::vector<f32> widths = editor_test::glyph_widths(strip, active.chrome.statusText);
        const auto widest = std::max_element(widths.begin(), widths.end());
        const auto narrowest = std::min_element(widths.begin(), widths.end());
        REQUIRE(widest != widths.end());
        CHECK(*widest > 1.8f * *narrowest);

        // A gradient: Deep Ocean's runs left to right through its stops.
        editor.context().user_settings().activeTheme = "Deep Ocean";
        editor.context().sync_themes();
        draw_bar(editor, bar, scope);
        const editor::theme &ocean = editor.context().themes().active();
        REQUIRE(ocean.chrome.status.kind == editor::theme_fill_kind::LINEAR);
        CHECK(editor_test::count_vertices(strip, ocean.chrome.status.stops.front().colour) >= 2);
        CHECK(editor_test::count_vertices(strip, ocean.chrome.status.stops.back().colour) >= 2);
        CHECK(editor_test::count_text_vertices(strip, ocean.chrome.statusText) > 0);
        // editor UX round 2, item 17: no ocean statusDim check: only the removed scene segment drew in it.
    }

    TEST_CASE("status_bar - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        // The AI port off (no AI segment at all, no dot) and an agent connected (the dot and the count; a stdio agent,
        // so no socket is needed), each in every play state.
        event_broadcaster events = {};
        protocol_server server(events);
        editor_test::headless_editor editor = {};
        std::istringstream input = {};
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        REQUIRE(server.agent_count() == 1);
        status_bar bar = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
        editor_test::ui_kit uiKit;
        // An entity to pin: editor UX round 2, item 17, no pins segment is drawn in play even so.
        const std::string guid = editor.create_entity("Pinned");
        draw_bar(editor, bar, scope);
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            for (const f32 scale : {1.0f, 1.5f}) {
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                for (const bool connected : {false, true}) {
                    editor.context().set_server(connected ? &server : nullptr);
                    // Every play state in turn: editing, playing, then paused (with a session's pins).
                    for (const std::string_view command : {"", "play.start", "play.pause"}) {
                        CAPTURE(name);
                        CAPTURE(scale);
                        CAPTURE(connected);
                        CAPTURE(command);
                        if (!command.empty()) {
                            (void) editor.ok(command);
                        }
                        if (command == "play.start") {
                            (void) editor.ok("play.persist", core::json::object({{"entity", guid}}));
                        }
                        draw_bar(editor, bar, scope);
                        probe.reset();
                        draw_bar(editor, bar, scope);
                        // editor UX round 2, item 17: no "Connected", one AI label, no pins segment.
                        CHECK(label_of("Connected") == nullptr);
                        CHECK((label_of("AI stdio, 1 client") != nullptr) == connected);
                        CHECK(ai_labels() == (connected ? 1u : 0u));
                        CHECK(label_of("1 change persists on Stop") == nullptr);
                        CHECK((editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) > 0) == connected);
                        CHECK(kit_test::canary_vertices() == 0);
                        CHECK(probe.stock_items() == 0);
                        CHECK(probe.kit_items() > 0);
                        CHECK(uiKit.kit().canary_warnings() == 0);
                        CHECK(bar_window()->Size.y == doctest::Approx(scale == 1.0f ? 24.0f : 36.0f));
                    }
                    (void) editor.ok("play.stop");
                }
            }
        }
        editor.context().set_server(nullptr);
    }
}

TEST_SUITE("editor/ui/status_bar") {
    TEST_CASE("regression - phase5 real window no pins segment ever") {
        // editor UX round 2, item 17: renamed from "... the pins segment shows only while something is pinned".
        // The real-window run: while playing with nothing pinned the bar said "0 changes persist on Stop" beside the
        // toolbar's lit "Persist 0", text that repeats a lit control (the owner's minimal-chrome rule, 3.16.12). The
        // fix showed the segment only while a play session had pins; editor UX round 2, item 17 removed it: no pins
        // text in any state, pins or not (the Persist panel lists them).
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Pinned");
        status_bar bar = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        const auto pins_drawn = [&] {
            draw_bar(editor, bar, scope);
            for (const kit::record_item &item : record().items()) {
                if (item.kind == kit::widget_kind::LABEL && record().text_of(item).ends_with("on Stop")) {
                    return true;
                }
            }
            return false;
        };
        CHECK_FALSE(pins_drawn());
        (void) editor.ok("play.start");
        CHECK_FALSE(pins_drawn());
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}}));
        CHECK_FALSE(pins_drawn());
        (void) editor.ok("play.pause");
        CHECK_FALSE(pins_drawn());
        (void) editor.ok("play.unpersist", core::json::object({{"entity", guid}}));
        CHECK_FALSE(pins_drawn());
        (void) editor.ok("play.stop");
        CHECK_FALSE(pins_drawn());
    }
}
