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
// state (the mockup's "Ready", "Connected" with an agent), the scene and its unsaved changes, the pins, then from the
// right the AI port with its dot and its clients, the build with the backend and GPU, and the frame rate; no AI segment
// at all while the AI port is off and no agent is connected (3.16.12); its texts in every AI state, its look and the
// enforcement sweep.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    constexpr std::array<std::string_view, 6> THEMES = {
        "Midnight", "Autumn", "Deep Ocean", "Aurora", "Synthwave", "High contrast",
    };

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
    /// The last frame's labels that speak of the AI protocol: the AI state ("Ready", "Connected") and the AI port
    /// segment (any text starting "AI", "AI off" included).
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

    TEST_CASE("status_bar - reports the scene and its unsaved changes and the pins while playing, not the play state") {
        // The toolbar's lit play controls show the play state; the leading segment is the AI port's (nothing here:
        // the test editor runs no protocol server) whatever the play state.
        editor_test::headless_editor editor = {};
        status_bar bar = {};
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::AI_STATE).empty());
        CHECK(bar.segment(status_segment::SCENE) == "scenes/test.scene.json");
        // Pins belong to a play session: no segment while editing.
        CHECK(bar.segment(status_segment::PERSIST).empty());
        const std::string guid = editor.create_entity("Pinned");
        const std::string other = editor.create_entity("Other");
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::SCENE) == "scenes/test.scene.json, unsaved changes");
        (void) editor.ok("play.start");
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::AI_STATE).empty());
        // Nothing pinned yet: no segment, which would only repeat the toolbar's lit "Persist 0".
        CHECK(bar.segment(status_segment::PERSIST).empty());
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}}));
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::PERSIST) == "1 change persists on Stop");
        (void) editor.ok("play.persist", core::json::object({{"entity", other}}));
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::PERSIST) == "2 changes persist on Stop");
        (void) editor.ok("play.pause");
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::AI_STATE).empty());
        (void) editor.ok("play.stop");
        (void) editor.ok("scene.save");
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::AI_STATE).empty());
        CHECK(bar.segment(status_segment::PERSIST).empty());
        CHECK(bar.segment(status_segment::SCENE) == "scenes/test.scene.json");
        // No segment of any play state carries its name.
        for (usize index = 0; index < static_cast<usize>(status_segment::COUNT); ++index) {
            const std::string_view text = bar.segment(static_cast<status_segment>(index));
            CAPTURE(text);
            CHECK(text != "Editing");
            CHECK(text != "Playing");
            CHECK(text != "Paused");
        }
    }

    TEST_CASE("status_bar - names a scene without a file and says when there is none") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        status_bar bar = {};
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::SCENE) == "No scene");
        (void) editor.ok("scene.new", core::json::object({{"name", "level_one"}}));
        bar.refresh(editor.context());
        CHECK(core::str::starts_with(bar.segment(status_segment::SCENE), "level_one"));
        (void) editor.ok("scene.new", core::json::object({{"name", ""}}));
        bar.refresh(editor.context());
        CHECK(core::str::starts_with(bar.segment(status_segment::SCENE), "Untitled"));
    }

    TEST_CASE("status_bar - reports the AI port, the build configuration with the GPU, and the frame rate and time") {
        editor_test::headless_editor editor = {};
        status_bar bar = {};
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::FPS) == "-- fps");
        editor.pump(3);
        bar.refresh(editor.context());
        // The test editor runs no protocol server: neither AI segment exists.
        CHECK(bar.segment(status_segment::AI_STATE).empty());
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
            CHECK(bar.segment(status_segment::AI_STATE).empty());
            CHECK(bar.segment(status_segment::AI_PORT).empty());
            CHECK_FALSE(bar.listening());
            CHECK(bar.agents() == 0);
            CHECK_FALSE(bar.online());
            // Drawn: the scene, the build and the frame rate, and nothing of the AI protocol, its dot included.
            CHECK(ai_labels() == 0);
            CHECK(label_of("AI off") == nullptr);
            CHECK(record().count(kit::widget_kind::LABEL) == 3);
            CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) == 0);
        }
        editor.context().set_server(nullptr);
    }

    TEST_CASE("status_bar - reports the port the AI protocol server listens on, Ready before an agent connects") {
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
        CHECK(bar.segment(status_segment::AI_STATE) == "Ready");
        CHECK(bar.segment(status_segment::AI_PORT) == std::format("AI port {}", server.bound_port()));
        CHECK(bar.listening());
        CHECK(bar.agents() == 0);
        CHECK(bar.online());
        // Listening, "Ready" leads the bar and the port segment leads with the online dot.
        imgui_frame_scope scope(math::vec2(1024.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_bar(editor, bar, scope);
        const kit::record_item *ready = label_of("Ready");
        const kit::record_item *scene = label_of("scenes/test.scene.json");
        REQUIRE(ready != nullptr);
        REQUIRE(scene != nullptr);
        CHECK(ready->bounds.min.x == doctest::Approx(10.0f));
        CHECK(ready->text == kit::colour_token::STATUS_TEXT);
        CHECK(ready->role == kit::type_role::CAPTION);
        CHECK(scene->bounds.min.x == doctest::Approx(ready->bounds.max.x + 16.0f));
        CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) > 0);
        // A server whose transports are gone listens on nothing: no AI segment at all, the scene leads.
        server.stop();
        draw_bar(editor, bar, scope);
        CHECK(bar.segment(status_segment::AI_STATE).empty());
        CHECK(bar.segment(status_segment::AI_PORT).empty());
        CHECK_FALSE(bar.listening());
        CHECK_FALSE(bar.online());
        CHECK(ai_labels() == 0);
        const kit::record_item *leading = nth_label(0);
        REQUIRE(leading != nullptr);
        CHECK(record().text_of(*leading) == "scenes/test.scene.json");
        CHECK(leading->bounds.min.x == doctest::Approx(10.0f));
        CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) == 0);
        editor.context().set_server(nullptr);
    }

    TEST_CASE("status_bar - Connected while TCP agents are connected, the port counting them as they come and go") {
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
            CHECK(bar.segment(status_segment::AI_STATE) == "Connected");
            CHECK(bar.segment(status_segment::AI_PORT) == ai + ", 1 client");
            CHECK(bar.agents() == 1);
            CHECK(bar.online());

            std::optional<net::socket_handle> second = connect_agent(server);
            std::optional<net::socket_handle> third = connect_agent(server);
            REQUIRE(poll_until_agents(server, 3));
            bar.refresh(editor.context());
            CHECK(bar.segment(status_segment::AI_STATE) == "Connected");
            CHECK(bar.segment(status_segment::AI_PORT) == ai + ", 3 clients");

            // Drawn: "Connected" leads, the port segment carries the count after its online dot.
            imgui_frame_scope scope(math::vec2(1024.0f, 600.0f));
            editor_test::ui_kit uiKit;
            draw_bar(editor, bar, scope);
            const kit::record_item *connected = label_of("Connected");
            REQUIRE(connected != nullptr);
            CHECK(connected->bounds.min.x == doctest::Approx(10.0f));
            CHECK(label_of(ai + ", 3 clients") != nullptr);
            CHECK(label_of("Ready") == nullptr);
            CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) > 0);

            // One leaves: still connected, one fewer counted.
            first.reset();
            REQUIRE(poll_until_agents(server, 2));
            draw_bar(editor, bar, scope);
            CHECK(bar.segment(status_segment::AI_STATE) == "Connected");
            CHECK(bar.segment(status_segment::AI_PORT) == ai + ", 2 clients");
            second.reset();
            REQUIRE(poll_until_agents(server, 1));
            draw_bar(editor, bar, scope);
            CHECK(bar.segment(status_segment::AI_PORT) == ai + ", 1 client");
            // The last one leaves: back to Ready, the bare port.
            third.reset();
            REQUIRE(poll_until_agents(server, 0));
            draw_bar(editor, bar, scope);
            CHECK(bar.segment(status_segment::AI_STATE) == "Ready");
            CHECK(bar.segment(status_segment::AI_PORT) == ai);
            CHECK(label_of("Ready") != nullptr);
            CHECK(label_of("Connected") == nullptr);
            CHECK(label_of(ai) != nullptr);
            editor.context().set_server(nullptr);
        }
        net::shutdown_sockets();
    }

    TEST_CASE("status_bar - a dropped agent connection leaves the count, and the bar returns to Ready") {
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
            REQUIRE(bar.segment(status_segment::AI_STATE) == "Connected");
            // The agent goes away halfway through a request, without a word: a crashed or killed agent process.
            send_text(*agent, R"({"id":2,"cmd":"edit)");
            agent.reset();
            REQUIRE(poll_until_agents(server, 0));
            bar.refresh(editor.context());
            CHECK(bar.segment(status_segment::AI_STATE) == "Ready");
            CHECK(bar.segment(status_segment::AI_PORT) == std::format("AI port {}", server.bound_port()));
            CHECK(bar.agents() == 0);
            editor.context().set_server(nullptr);
        }
        net::shutdown_sockets();
    }

    TEST_CASE("status_bar - with --ai-token a silent connection stays Ready until its session.hello succeeds") {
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
            CHECK(bar.segment(status_segment::AI_STATE) == "Ready");
            CHECK(bar.segment(status_segment::AI_PORT) == ai);

            // Its hello carries the token: now it is an agent.
            send_text(silent, hello_line("secret"));
            REQUIRE(poll_until_agents(server, 1));
            bar.refresh(editor.context());
            CHECK(bar.segment(status_segment::AI_STATE) == "Connected");
            CHECK(bar.segment(status_segment::AI_PORT) == ai + ", 1 client");
            silent.close();
            REQUIRE(poll_until_agents(server, 0));
            editor.context().set_server(nullptr);
        }
        net::shutdown_sockets();
    }

    TEST_CASE("status_bar - a stdio agent without the TCP server is Connected through AI stdio, 1 client") {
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
        CHECK(bar.segment(status_segment::AI_STATE).empty());
        CHECK(bar.segment(status_segment::AI_PORT).empty());
        CHECK_FALSE(bar.online());
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        REQUIRE(server.agent_count() == 1);
        bar.refresh(editor.context());
        CHECK(bar.segment(status_segment::AI_STATE) == "Connected");
        CHECK(bar.segment(status_segment::AI_PORT) == "AI stdio, 1 client");
        CHECK_FALSE(bar.listening());
        CHECK(bar.online());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_bar(editor, bar, scope);
        CHECK(label_of("Connected") != nullptr);
        CHECK(label_of("AI stdio, 1 client") != nullptr);
        CHECK(ai_labels() == 2);
        CHECK(editor_test::count_vertices(bar_window(), kit::ONLINE_COLOUR) > 0);
        // Standard input ended (the agent quit): the next poll closes the client and both AI segments go.
        server.poll(requests);
        REQUIRE(server.agent_count() == 0);
        draw_bar(editor, bar, scope);
        CHECK(bar.segment(status_segment::AI_STATE).empty());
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
        CHECK(bar.segment(status_segment::AI_STATE).empty());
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
        CHECK(bar.segment(status_segment::SCENE) == "scenes/test.scene.json");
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

        // Leading segments from the left, 16 apart after the padding; trailing ones end at the right padding. Without
        // a protocol server there is no AI segment: the scene leads and the build is the first trailing segment.
        const kit::record_item *scene = label_of("scenes/test.scene.json");
        const kit::record_item *build = label_of(bar.segment(status_segment::BUILD));
        const kit::record_item *fps = label_of(bar.segment(status_segment::FPS));
        REQUIRE(scene != nullptr);
        REQUIRE(build != nullptr);
        REQUIRE(fps != nullptr);
        CHECK(record().count(kit::widget_kind::LABEL) == 3);
        CHECK(ai_labels() == 0);
        CHECK(scene->bounds.min.x == doctest::Approx(10.0f));
        CHECK(fps->bounds.max.x == doctest::Approx(1024.0f - 10.0f));
        CHECK(build->bounds.min.x > scene->bounds.max.x);
        CHECK(fps->bounds.min.x == doctest::Approx(build->bounds.max.x + 16.0f));
        // The colours: the scene in statusDim, the others in the status text; the numbers in the monospace role.
        CHECK(build->text == kit::colour_token::STATUS_TEXT);
        CHECK(scene->text == kit::colour_token::STATUS_DIM);
        CHECK(fps->role == kit::type_role::MONO_SMALL);
        CHECK(build->role == kit::type_role::CAPTION);
        // No pins segment while editing, nor while playing with nothing pinned; its pin icon leads it once a value
        // is pinned.
        const std::string guid = editor.create_entity("Pinned");
        draw_bar(editor, bar, scope);
        const usize labels = record().count(kit::widget_kind::LABEL);
        (void) editor.ok("play.start");
        draw_bar(editor, bar, scope);
        CHECK(record().count(kit::widget_kind::LABEL) == labels);
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}}));
        draw_bar(editor, bar, scope);
        CHECK(record().count(kit::widget_kind::LABEL) == labels + 1);
        const kit::record_item *pins = label_of("1 change persists on Stop");
        const kit::record_item *playingScene = label_of(bar.segment(status_segment::SCENE));
        REQUIRE(pins != nullptr);
        REQUIRE(playingScene != nullptr);
        // After the scene, a gap, then the 11 px pin and its 4 px gap before the text.
        CHECK(pins->bounds.min.x == doctest::Approx(playingScene->bounds.max.x + 16.0f + 11.0f + 4.0f));
        (void) editor.ok("play.stop");
        // Without an ImGui frame nothing is drawn, and nothing breaks.
        bar.draw(editor.context());
    }

    TEST_CASE("status_bar - refreshing and drawing again allocate nothing once the texts have their capacity") {
        // Without a protocol server, then with an agent connected (the AI state and the client count in the texts).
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
            CHECK(bar.segment(status_segment::AI_STATE) == (withServer ? "Connected" : ""));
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
        CHECK(editor_test::count_text_vertices(strip, active.colours.statusDim) > 0);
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
        CHECK(editor_test::count_text_vertices(strip, ocean.colours.statusDim) > 0);
    }

    TEST_CASE("status_bar - zero canary vertices and zero stock items in all six themes at 100 and 150 % "
      "[kit_conformance]") {
        // The AI port off (no AI segment at all, no dot) and an agent connected (Connected, the dot and the count; a
        // stdio agent, so no socket is needed), each in every play state.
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
        // An entity to pin, so the pins segment is drawn in play.
        const std::string guid = editor.create_entity("Pinned");
        draw_bar(editor, bar, scope);
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : THEMES) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            for (const f32 scale : {1.0f, 1.5f}) {
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                for (const bool connected : {false, true}) {
                    editor.context().set_server(connected ? &server : nullptr);
                    // Every play state in turn: editing, playing, then paused (with the pins segment of a session).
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
                        CHECK((label_of("Connected") != nullptr) == connected);
                        CHECK((label_of("AI stdio, 1 client") != nullptr) == connected);
                        CHECK(ai_labels() == (connected ? 2u : 0u));
                        CHECK((label_of("1 change persists on Stop") != nullptr) == !command.empty());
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
    TEST_CASE("regression - phase5 real window the pins segment shows only while something is pinned") {
        // The real-window run: while playing with nothing pinned the bar said "0 changes persist on Stop" beside the
        // toolbar's lit "Persist 0", text that repeats a lit control (the owner's minimal-chrome rule, 3.16.12). The
        // segment shows while a play session has pins, and goes when the last one is taken off.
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
        CHECK(bar.segment(status_segment::PERSIST).empty());
        CHECK_FALSE(pins_drawn());
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}}));
        CHECK(pins_drawn());
        CHECK(bar.segment(status_segment::PERSIST) == "1 change persists on Stop");
        (void) editor.ok("play.pause");
        CHECK(pins_drawn());
        (void) editor.ok("play.unpersist", core::json::object({{"entity", guid}}));
        CHECK_FALSE(pins_drawn());
        CHECK(bar.segment(status_segment::PERSIST).empty());
        (void) editor.ok("play.stop");
        CHECK_FALSE(pins_drawn());
    }
}
