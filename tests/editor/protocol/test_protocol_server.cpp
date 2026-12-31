#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"

#include "editor_test_support.h"

#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/protocol/access_token.h"
#include "conjure/editor/protocol/loopback_transport.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "editor/core/net/socket.h"
#include "editor/core/protocol/stdio_transport.h"
#include "editor/core/protocol/tcp_transport.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// protocol_server.h: client bookkeeping over transports, the token handshake and the two levels of access, the
// first-line rule, request caps, event delivery, the backlog policy, what reaches the audit log and the agent count.
// The loopback transport stands in for TCP where the transport does not matter; the token, session-file, port and
// agent cases use a real socket.

using namespace conjure;
using namespace conjure::editor;

namespace {
    /// <summary>
    /// The response lines of a client's output (events such as client.connected are dropped).
    /// </summary>
    std::vector<std::string> responses_of(std::vector<std::string> lines) {
        std::vector<std::string> responses = {};
        for (std::string &line : lines) {
            if (!parse_event(line).has_value()) {
                responses.push_back(std::move(line));
            }
        }
        return responses;
    }

    std::vector<std::string> events_of(std::vector<std::string> lines, std::string_view name) {
        std::vector<std::string> events = {};
        for (std::string &line : lines) {
            const core::result<protocol_event> event = parse_event(line);
            if (event.has_value() && event.value().name == name) {
                events.push_back(std::move(line));
            }
        }
        return events;
    }

    /// <summary>
    /// What a web page's fetch() puts on the wire when it posts a request to the port: the HTTP request line and
    /// headers first, the JSON it wants executed as the body.
    /// </summary>
    constexpr std::string_view HTTP_SMUGGLED_REQUEST =
      "POST / HTTP/1.1\r\nHost: 127.0.0.1:47820\r\nContent-Type: text/plain\r\nContent-Length: 29\r\n\r\n"
      "{\"id\":1,\"cmd\":\"editor.quit\"}\n";

    /// <summary>
    /// A server with one real TCP transport on an ephemeral port and a scratch project folder for its session
    /// files. The token is the one the server generated.
    /// </summary>
    struct tcp_server_fixture {
        testing::log_capture logs = {};
        testing::temp_directory project = {};
        event_broadcaster events = {};
        protocol_server server;
        std::vector<protocol_request> requests = {};    // every request the server accepted, in order

        tcp_server_fixture() :
            server(events) {
            const core::result<void> added = server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0}));
            REQUIRE_MESSAGE(added.has_value(), testing::describe_error(added));
            REQUIRE(server.bound_port() != 0);
            server.set_project_root(project.path());
        }

        [[nodiscard]] std::filesystem::path session_file(std::string_view name) const {
            return project.path() / ".conjure" / std::filesystem::path(name);
        }

        /// <summary>
        /// The token as a client finds it: the content of ai_token without its line end.
        /// </summary>
        [[nodiscard]] std::string token_from_file() const {
            std::string text = editor_test::read_text_file(session_file("ai_token"));
            REQUIRE_FALSE(text.empty());
            REQUIRE(text.back() == '\n');
            text.pop_back();
            return text;
        }

        [[nodiscard]] net::socket_handle connect() {
            const usize before = server.client_count();
            core::result<net::socket_handle> socket = net::connect_loopback(server.bound_port());
            REQUIRE_MESSAGE(socket.has_value(), testing::describe_error(socket));
            // The operating system completes the loopback handshake on its own time: polled until the server
            // accepted the client, bounded by time (code sweep FT2).
            const bool accepted = editor_test::step_until(
              [this]() { server.poll(requests); },
              [this, before]() { return server.client_count() != before; }
            );
            REQUIRE(accepted);
            REQUIRE(server.client_count() == before + 1);
            return std::move(socket).value();
        }

        /// <summary>
        /// True when the token file exists. On a volume that keeps no owner-only files (FAT, exFAT) the server
        /// must have said so in a WARN; a MESSAGE then records that the calling case did not run its file half.
        /// </summary>
        [[nodiscard]] bool token_file_written() {
            if (!server.token_file().empty()) {
                return true;
            }
            REQUIRE(logs.contains(core::log_level::WARN, "the token file was not written"));
            REQUIRE(logs.contains(core::log_level::WARN, "cannot be restricted to its owner"));
            MESSAGE("this volume keeps no owner-only files: the token file half of the case did not run");
            return false;
        }

        /// <summary>
        /// Sends 'text' and runs the server until it closed the connection, which it must. Returns what the
        /// client received before that.
        /// </summary>
        [[nodiscard]] std::string send_until_closed(const net::socket_handle &socket, std::string_view text) {
            editor_test::send_all(socket, text);
            std::string received = {};
            bool closed = false;
            const bool ended = editor_test::step_until(
              [this, &socket, &received, &closed]() {
                  server.poll(requests);
                  server.flush();
                  const editor_test::received_bytes taken = editor_test::receive_available(socket);
                  received += taken.text;
                  closed = taken.closed;
              },
              [&closed]() { return closed; }
            );
            REQUIRE(ended);
            return received;
        }

        /// <summary>
        /// Sends 'text' and runs the server until it accepted 'total' requests since the fixture started.
        /// </summary>
        void send_until_accepted(const net::socket_handle &socket, std::string_view text, usize total) {
            editor_test::send_all(socket, text);
            const bool accepted = editor_test::step_until(
              [this]() { server.poll(requests); },
              [this, total]() { return requests.size() >= total; }
            );
            REQUIRE(accepted);
            REQUIRE(requests.size() == total);
        }

        /// <summary>
        /// Flushes the server and reads the socket until 'count' complete lines arrived, the connection closed or
        /// editor_test::PACED_WAIT_TIMEOUT_SECONDS passed; returns the lines without their line ends (the caller
        /// checks how many).
        /// </summary>
        [[nodiscard]] std::vector<std::string> read_lines(const net::socket_handle &socket, usize count) {
            std::string received = {};
            bool closed = false;
            (void) editor_test::step_until(
              [this, &socket, &received, &closed]() {
                  server.flush();
                  const editor_test::received_bytes taken = editor_test::receive_available(socket);
                  received += taken.text;
                  closed = taken.closed;
              },
              [&received, &closed, count]() {
                  return closed || static_cast<usize>(std::ranges::count(received, '\n')) >= count;
              }
            );
            return editor_test::non_empty_lines(received);
        }
    };

    struct server_fixture {
        testing::log_capture logs = {};
        event_broadcaster events = {};
        protocol_server server;
        loopback_transport *transport = nullptr;

        server_fixture() :
            server(events) {
            std::unique_ptr<loopback_transport> loopback = std::make_unique<loopback_transport>();
            transport = loopback.get();
            const core::result<void> added = server.add_transport(std::move(loopback));
            REQUIRE_MESSAGE(added.has_value(), testing::describe_error(added));
        }

        loopback_client connect() {
            loopback_client client = transport->connect();
            std::vector<protocol_request> requests = {};
            server.poll(requests);
            return client;
        }

        std::vector<protocol_request> poll(usize maxRequests = protocol_server::DEFAULT_REQUESTS_PER_FRAME) {
            std::vector<protocol_request> requests = {};
            server.poll(requests, maxRequests);
            return requests;
        }
    };

    /// <summary>
    /// Polls the server with editor_test::step_until until the predicate holds, keeping every request it parsed; false
    /// when it did not hold within editor_test::PACED_WAIT_TIMEOUT_SECONDS. A connect, a line or a close crosses the
    /// operating system's socket layer and reaches the server on the system's own time, so the wait is bounded by
    /// time, not by attempts (code sweep FT2).
    /// </summary>
    template <typename PredicateType>
    [[nodiscard]] bool poll_until(
      protocol_server &server,
      std::vector<protocol_request> &outRequests,
      PredicateType &&predicate
    ) {
        return editor_test::step_until(
          [&server, &outRequests]() { server.poll(outRequests); },
          [&predicate]() { return predicate(); }
        );
    }

    /// <summary>
    /// Polls until the server counts 'agents' agents.
    /// </summary>
    [[nodiscard]] bool poll_until_agents(protocol_server &server, usize agents) {
        std::vector<protocol_request> requests = {};
        return poll_until(server, requests, [&server, agents]() {
            return server.agent_count() == agents;
        });
    }

    /// <summary>
    /// A TCP connection to the server's port that has said nothing yet, as a separate process opens it.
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
    /// An agent connected over TCP to the server's port, as a separate process would be, that opened its session
    /// with the server's full-control token: a TCP client is an agent only from its valid session.hello.
    /// </summary>
    [[nodiscard]] net::socket_handle connect_agent(const protocol_server &server) {
        REQUIRE_FALSE(server.token().empty());
        net::socket_handle socket = connect_socket(server.bound_port());
        send_text(socket, hello_line(server.token()));
        return socket;
    }

    /// <summary>
    /// A command and its arguments, one request of a pipelined packet.
    /// </summary>
    using pipelined_command = std::pair<std::string_view, core::json::document>;

    /// <summary>
    /// The commands as request lines numbered from 1, back to back, as a client that pipelines them writes them at
    /// once (code sweep F091).
    /// </summary>
    [[nodiscard]] std::string pipelined_packet(std::span<const pipelined_command> commands) {
        std::string packet = {};
        for (usize index = 0; index < commands.size(); ++index) {
            protocol_request request = {};
            request.id = make_id(static_cast<i64>(index) + 1);
            request.command = std::string(commands[index].first);
            request.args = commands[index].second;
            packet += serialise(request);
            packet += '\n';
        }
        return packet;
    }

    /// <summary>
    /// Pumps frames until the client received 'count' responses (events are skipped) and returns them in the order
    /// they arrived; fails the case when they do not all arrive.
    /// </summary>
    [[nodiscard]] std::vector<protocol_response> pump_responses(
      editor_test::headless_editor &editor,
      loopback_client &client,
      usize count
    ) {
        std::vector<protocol_response> responses = {};
        const bool answered = editor_test::pump_until(editor, [&client, &responses, count]() {
            for (const std::string &line : client.receive_all()) {
                if (parse_event(line).has_value()) {
                    continue;
                }
                core::result<protocol_response> response = parse_response(line);
                REQUIRE_MESSAGE(response.has_value(), line);
                responses.push_back(std::move(response).value());
            }
            return responses.size() >= count;
        });
        REQUIRE(answered);
        return responses;
    }

    /// <summary>
    /// CHECKs that every response is ok and that they answer the requests 1, 2, ... in that order.
    /// </summary>
    void check_answered_in_order(
      const std::vector<protocol_response> &responses,
      std::span<const pipelined_command> commands
    ) {
        REQUIRE(responses.size() == commands.size());
        for (usize index = 0; index < responses.size(); ++index) {
            INFO(commands[index].first);
            CHECK(responses[index].id.root().as_i64(-1) == static_cast<i64>(index) + 1);
            CHECK_MESSAGE(responses[index].ok, responses[index].errorMessage);
        }
    }
}

TEST_SUITE("editor/protocol/protocol_server") {

    TEST_CASE("protocol_server - a connecting client is registered as an event client and announced") {
        server_fixture fixture = {};
        std::vector<std::string> seen = {};
        (void) fixture.events.register_client([&seen](const protocol_event &event) {
            seen.push_back(event.name);
        });
        loopback_client client = fixture.connect();
        CHECK(fixture.server.client_count() == 1);
        CHECK(fixture.server.is_running());
        const client_state *state = fixture.server.client(client.client_id());
        REQUIRE(state != nullptr);
        CHECK(state->kind == transport_kind::LOOPBACK);
        CHECK(state->authenticated());
        CHECK(state->access == access_level::FULL_CONTROL);
        CHECK_FALSE(state->spoke);
        CHECK(fixture.events.has_client(client.client_id()));
        REQUIRE_FALSE(seen.empty());
        CHECK(seen.back() == "client.connected");
    }

    TEST_CASE("protocol_server - parses requests, answers malformed lines and routes responses") {
        server_fixture fixture = {};
        loopback_client client = fixture.connect();
        client.send(R"({"id":1,"cmd":"editor.state"})");
        client.send("not json");
        client.send(R"({"id":2})");
        const std::vector<protocol_request> requests = fixture.poll();
        REQUIRE(requests.size() == 1);
        CHECK(requests[0].command == "editor.state");
        CHECK(requests[0].clientId == client.client_id());
        std::vector<std::string> replies = responses_of(client.receive_all());
        REQUIRE(replies.size() == 2);
        CHECK(replies[0].find("PARSE_ERROR") != std::string::npos);
        CHECK(replies[1].find("INVALID_REQUEST") != std::string::npos);
        protocol_response response = make_ok_response(requests[0].id.root(), core::json::object({{"ok", 1}}));
        response.clientId = client.client_id();
        fixture.server.send(response);
        replies = responses_of(client.receive_all());
        REQUIRE(replies.size() == 1);
        CHECK(replies[0] == R"({"id":1,"ok":true,"result":{"ok":1}})");
        // A response to client 0 (the UI) goes nowhere.
        response.clientId = 0;
        fixture.server.send(response);
        CHECK(client.receive_all().empty());
    }

    TEST_CASE("protocol_server - an INVALID_REQUEST answer echoes an integer or string id") {
        server_fixture fixture = {};
        loopback_client client = fixture.connect();
        // A client opens with a request (the first-line rule); the malformed ones follow it.
        client.send(R"({"id":0,"cmd":"session.hello"})");
        client.send(R"({"id":7,"cmd":5})");
        client.send(R"({"id":"a","cmd":"x","args":3})");
        client.send(R"({"id":[1],"cmd":"x"})");
        client.send("[1, 2]");
        client.send("not json");
        CHECK(fixture.poll().size() == 1);
        const std::vector<std::string> replies = responses_of(client.receive_all());
        REQUIRE(replies.size() == 5);
        CHECK(replies[0].find(R"("id":7,"ok":false)") != std::string::npos);
        CHECK(replies[0].find("INVALID_REQUEST") != std::string::npos);
        CHECK(replies[1].find(R"("id":"a","ok":false)") != std::string::npos);
        CHECK(replies[1].find("INVALID_REQUEST") != std::string::npos);
        // An id that is neither an integer nor a string, a message that is not an object and a line that is not
        // JSON have nothing to echo.
        CHECK(replies[2].find(R"("id":null)") != std::string::npos);
        CHECK(replies[2].find("INVALID_REQUEST") != std::string::npos);
        CHECK(replies[3].find(R"("id":null)") != std::string::npos);
        CHECK(replies[3].find("INVALID_REQUEST") != std::string::npos);
        CHECK(replies[4].find(R"("id":null)") != std::string::npos);
        CHECK(replies[4].find("PARSE_ERROR") != std::string::npos);
        CHECK(client.is_connected());
    }

    TEST_CASE("protocol_server - with a token no event reaches a client before its session.hello") {
        server_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.server.set_token("secret"));
        loopback_client client = fixture.connect();
        (void) fixture.events.emit(editor_event::SCENE_CHANGED, core::json::object({{"revision", 1}}));
        (void) fixture.events.emit(editor_event::SELECTION_CHANGED, core::json::object({{"guids", "none"}}));
        CHECK(client.receive_all().empty());

        client.send(R"({"id":1,"cmd":"session.hello","args":{"token":"secret"}})");
        const std::vector<protocol_request> requests = fixture.poll();
        REQUIRE(requests.size() == 1);
        CHECK(requests[0].command == "session.hello");
        (void) fixture.events.emit(editor_event::SCENE_CHANGED, core::json::object({{"revision", 2}}));
        const std::vector<std::string> lines = events_of(client.receive_all(), "scene.changed");
        REQUIRE(lines.size() == 1);
        const core::result<protocol_event> event = parse_event(lines[0]);
        CONJURE_REQUIRE_OK(event);
        CHECK(event.value().data.root()["revision"].as_i64() == 2);
    }

    TEST_CASE("protocol_server - an oversized line answers MESSAGE_TOO_LARGE and disconnects") {
        event_broadcaster events = {};
        protocol_server server(events);
        std::unique_ptr<loopback_transport> loopback = std::make_unique<loopback_transport>(32);
        loopback_transport *transport = loopback.get();
        CONJURE_REQUIRE_OK(server.add_transport(std::move(loopback)));
        loopback_client client = transport->connect();
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        client.send(std::string(100, 'x'));
        server.poll(requests);
        const std::vector<std::string> replies = responses_of(client.receive_all());
        REQUIRE(replies.size() == 1);
        CHECK(replies[0].find("MESSAGE_TOO_LARGE") != std::string::npos);
        server.poll(requests);
        CHECK_FALSE(client.is_connected());
        CHECK(server.client_count() == 0);
        std::vector<u32> closed = {};
        server.take_closed(closed);
        REQUIRE(closed.size() == 1);
        CHECK(closed[0] == client.client_id());
        server.take_closed(closed);
        CHECK(closed.size() == 1);
    }

    TEST_CASE("regression - requests queued behind an oversized line in the same packet are not executed") {
        event_broadcaster events = {};
        protocol_server server(events);
        std::unique_ptr<loopback_transport> loopback = std::make_unique<loopback_transport>(32);
        loopback_transport *transport = loopback.get();
        CONJURE_REQUIRE_OK(server.add_transport(std::move(loopback)));
        loopback_client client = transport->connect();
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        // One packet: a valid request, an oversized line, then another valid request.
        client.send_raw(
          std::string(R"({"id":1,"cmd":"a"})") + "\n" + std::string(100, 'x') + "\n" + R"({"id":2,"cmd":"b"})" + "\n"
        );
        server.poll(requests);
        REQUIRE(requests.size() == 1);
        CHECK(requests[0].id.root().as_i64() == 1);
        // The answer to the oversized line is the client's last line (#356): it is not there while the request
        // ahead of it was only just handed out, and it comes with the poll that finds nothing of the client waiting.
        CHECK(responses_of(client.receive_all()).empty());
        server.poll(requests);
        const std::vector<std::string> replies = responses_of(client.receive_all());
        REQUIRE(replies.size() == 1);
        CHECK(replies[0].find("MESSAGE_TOO_LARGE") != std::string::npos);
        CHECK_FALSE(client.is_connected());
        CHECK(server.client_count() == 0);
    }

    TEST_CASE("regression - #356 the requests ahead of an oversized line are handed out and answered before the "
      "client is disconnected") {
        // Before the fix the oversized line disconnected the client at once: what it had sent before, in good
        // order, was dropped with it, and an answer on its way could no longer be sent.
        event_broadcaster events = {};
        protocol_server server(events);
        std::unique_ptr<loopback_transport> loopback = std::make_unique<loopback_transport>(32);
        loopback_transport *transport = loopback.get();
        CONJURE_REQUIRE_OK(server.add_transport(std::move(loopback)));
        loopback_client client = transport->connect();
        std::vector<protocol_request> requests = {};
        bool busy = true;
        const auto hostBusy = [&busy](u32) {
            return busy;
        };
        server.poll(requests, 2, hostBusy);
        // One packet: three requests, an oversized line, then a request that is never read.
        client.send_raw(
          std::string(R"({"id":1,"cmd":"a"})") + "\n" + R"({"id":2,"cmd":"a"})" + "\n" + R"({"id":3,"cmd":"a"})" +
          "\n" + std::string(100, 'x') + "\n" + R"({"id":4,"cmd":"b"})" + "\n"
        );
        server.poll(requests, 2, hostBusy);
        REQUIRE(requests.size() == 2);
        // The bad line is not answered yet: its answer follows the answers to what came before it. The client
        // counts as on its way out, but it stays.
        std::vector<std::string> replies = responses_of(client.receive_all());
        CHECK(replies.empty());
        CHECK(client.is_connected());
        CHECK(server.client_count() == 1);
        const client_state *state = server.client(client.client_id());
        REQUIRE(state != nullptr);
        CHECK(state->closing);

        // The third request waited behind the cap of two a poll.
        server.poll(requests, 2, hostBusy);
        REQUIRE(requests.size() == 3);
        CHECK(requests[2].id.root().as_i64() == 3);
        CHECK(client.is_connected());
        // Its answer still reaches the client.
        protocol_response response = make_ok_response(requests[2].id.root(), core::json::document::object());
        response.clientId = client.client_id();
        server.send(response);
        replies = responses_of(client.receive_all());
        REQUIRE(replies.size() == 1);
        CHECK(replies[0].find(R"("id":3,"ok":true)") != std::string::npos);
        // The host still runs one of them: the client stays, and the bad line is still unanswered.
        server.poll(requests, 2, hostBusy);
        CHECK(client.is_connected());
        CHECK(server.client_count() == 1);
        CHECK(responses_of(client.receive_all()).empty());

        // What the client still gets, in this order, before it is gone.
        std::vector<std::string> lastLines = {};
        SUBCASE("until the host has answered them: that answer comes first, the answer to the bad line last") {
            protocol_response late = make_ok_response(requests[0].id.root(), core::json::document::object());
            late.clientId = client.client_id();
            server.send(late);
            busy = false;
            lastLines = {R"("id":1,"ok":true)", "MESSAGE_TOO_LARGE"};
        }
        SUBCASE("or until the client leaves by itself, which waits for nothing") {
            client.disconnect();
        }
        SUBCASE("or until the server disconnects it for another reason, which waits for nothing either") {
            server.disconnect(client.client_id());
            lastLines = {"MESSAGE_TOO_LARGE"};
        }
        server.poll(requests, 2, hostBusy);
        // A transport that reports the close a poll later finds no client: the close is told once.
        server.poll(requests, 2, hostBusy);
        CHECK_FALSE(client.is_connected());
        CHECK(server.client_count() == 0);
        // Whenever the server ends the connection, the answer to the bad line is the last line the client gets.
        replies = responses_of(client.receive_all());
        REQUIRE(replies.size() == lastLines.size());
        for (usize index = 0; index < lastLines.size(); ++index) {
            CAPTURE(index);
            CHECK(replies[index].find(lastLines[index]) != std::string::npos);
        }
        // The request behind the oversized line was never read.
        CHECK(requests.size() == 3);
        std::vector<u32> closed = {};
        server.take_closed(closed);
        REQUIRE(closed.size() == 1);
        CHECK(closed[0] == client.client_id());
    }

    TEST_CASE("regression - a failed handshake answers UNAUTHORISED once however many lines were queued") {
        server_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.server.set_token("secret"));
        loopback_client client = fixture.connect();
        client.send(R"({"id":1,"cmd":"editor.state"})");
        client.send(R"({"id":2,"cmd":"editor.state"})");
        client.send(R"({"id":3,"cmd":"session.hello","args":{"token":"secret"}})");
        const std::vector<protocol_request> requests = fixture.poll();
        CHECK(requests.empty());
        const std::vector<std::string> replies = responses_of(client.receive_all());
        REQUIRE(replies.size() == 1);
        CHECK(replies[0].find("UNAUTHORISED") != std::string::npos);
        CHECK(replies[0].find("\"id\":1") != std::string::npos);
        (void) fixture.poll();
        CHECK_FALSE(client.is_connected());
    }

    TEST_CASE("protocol_server - local_loopback hands out one shared transport for in-process clients") {
        server_fixture fixture = {};
        const usize before = fixture.server.transport_count();
        loopback_transport &first = fixture.server.local_loopback();
        loopback_transport &second = fixture.server.local_loopback();
        CHECK(&first == &second);
        CHECK(fixture.server.transport_count() == before + 1);
        loopback_client clientA = first.connect();
        (void) fixture.poll();
        clientA.disconnect();
        (void) fixture.poll();
        loopback_client clientB = fixture.server.local_loopback().connect();
        (void) fixture.poll();
        CHECK(clientB.is_connected());
        CHECK(fixture.server.transport_count() == before + 1);
        fixture.server.stop();
        CHECK(fixture.server.transport_count() == 0);
        loopback_transport &fresh = fixture.server.local_loopback();
        CHECK(fixture.server.transport_count() == 1);
        CHECK(fixture.server.is_running());
        (void) fresh;
    }

    TEST_CASE("protocol_server - with a token the first request must be a matching session.hello") {
        server_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.server.set_token("secret"));
        CHECK(fixture.server.token() == "secret");
        loopback_client wrong = fixture.connect();
        CHECK_FALSE(fixture.server.client(wrong.client_id())->authenticated());
        CHECK(fixture.server.client(wrong.client_id())->access == access_level::NONE);
        wrong.send(R"({"id":1,"cmd":"editor.state"})");
        std::vector<protocol_request> requests = fixture.poll();
        CHECK(requests.empty());
        std::vector<std::string> replies = responses_of(wrong.receive_all());
        REQUIRE(replies.size() == 1);
        CHECK(replies[0].find("UNAUTHORISED") != std::string::npos);
        (void) fixture.poll();
        CHECK_FALSE(wrong.is_connected());
        CHECK(fixture.logs.contains(core::log_level::INFO, "did not open with session.hello and a valid token"));
        CHECK_FALSE(fixture.logs.contains("secret"));

        loopback_client right = fixture.connect();
        right.send(R"({"id":1,"cmd":"session.hello","args":{"token":"secret"}})");
        requests = fixture.poll();
        REQUIRE(requests.size() == 1);
        CHECK(requests[0].command == "session.hello");
        CHECK(fixture.server.client(right.client_id())->authenticated());
        CHECK(fixture.server.client(right.client_id())->access == access_level::FULL_CONTROL);
        right.send(R"({"id":2,"cmd":"editor.state"})");
        requests = fixture.poll();
        REQUIRE(requests.size() == 1);
    }

    TEST_CASE("protocol_server - the per-frame cap leaves a backlog that drains in order") {
        server_fixture fixture = {};
        loopback_client client = fixture.connect();
        for (int index = 0; index < 5; ++index) {
            client.send(std::format(R"({{"id":{},"cmd":"editor.state"}})", index));
        }
        std::vector<protocol_request> first = fixture.poll(2);
        REQUIRE(first.size() == 2);
        CHECK(first[0].id.root().as_i64() == 0);
        CHECK(fixture.server.backlog_count() == 3);
        std::vector<protocol_request> second = fixture.poll(2);
        REQUIRE(second.size() == 2);
        CHECK(second[0].id.root().as_i64() == 2);
        std::vector<protocol_request> third = fixture.poll(2);
        REQUIRE(third.size() == 1);
        CHECK(third[0].id.root().as_i64() == 4);
        CHECK(fixture.server.backlog_count() == 0);
    }

    TEST_CASE("protocol_server - a disconnecting client drops its backlog and is removed") {
        server_fixture fixture = {};
        loopback_client client = fixture.connect();
        client.send(R"({"id":1,"cmd":"a"})");
        client.send(R"({"id":2,"cmd":"b"})");
        (void) fixture.poll(1);
        CHECK(fixture.server.backlog_count() == 1);
        client.disconnect();
        (void) fixture.poll();
        CHECK(fixture.server.backlog_count() == 0);
        CHECK(fixture.server.client_count() == 0);
        CHECK_FALSE(fixture.events.has_client(client.client_id()));
    }

    TEST_CASE("regression - #356 protocol_server keeps the standard-input client until its backlog is handed out") {
        // Before the fix the client was closed one poll after the end of its input, and its backlog went with it.
        server_fixture fixture = {};
        std::string piped = {};
        for (int id = 1; id <= 5; ++id) {
            piped += std::format("{{\"id\":{},\"cmd\":\"editor.state\"}}\n", id);
        }
        std::istringstream input(piped);
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(fixture.server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        const std::vector<protocol_request> first = fixture.poll(2);
        REQUIRE(first.size() == 2);
        CHECK(first[0].id.root().as_i64() == 1);
        CHECK(fixture.server.backlog_count() == 3);
        // The transport reports the end of the input here; three requests still wait.
        const std::vector<protocol_request> second = fixture.poll(2);
        REQUIRE(second.size() == 2);
        CHECK(second[0].id.root().as_i64() == 3);
        CHECK_FALSE(fixture.server.stdio_closed());
        CHECK(fixture.server.client_count() == 1);
        const std::vector<protocol_request> third = fixture.poll(2);
        REQUIRE(third.size() == 1);
        CHECK(third[0].id.root().as_i64() == 5);
        // A response to a request handed out after the end of the input still reaches the output.
        protocol_response response = make_ok_response(third[0].id.root(), core::json::document::object());
        response.clientId = third[0].clientId;
        fixture.server.send(response);
        CHECK(output.str().find("\"id\":5") != std::string::npos);
        // Nothing of the client waits any more: the next poll closes it.
        CHECK(fixture.poll(2).empty());
        CHECK(fixture.server.stdio_closed());
        CHECK(fixture.server.client_count() == 0);
    }

    TEST_CASE("regression - #356 protocol_server keeps the standard-input client while the host still runs its "
      "requests") {
        server_fixture fixture = {};
        std::istringstream input("{\"id\":1,\"cmd\":\"editor.wait_frames\"}\n");
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(fixture.server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        std::vector<protocol_request> requests = {};
        u32 asked = 0;
        bool busy = true;
        const auto hostBusy = [&asked, &busy](u32 clientId) {
            asked = clientId;
            return busy;
        };
        fixture.server.poll(requests, protocol_server::DEFAULT_REQUESTS_PER_FRAME, hostBusy);
        REQUIRE(requests.size() == 1);
        // The end of the input is reported in the second poll. The host says it still runs a request of that
        // client, so the client stays, for as long as the host says so.
        for (int poll = 0; poll < 3; ++poll) {
            CAPTURE(poll);
            fixture.server.poll(requests, protocol_server::DEFAULT_REQUESTS_PER_FRAME, hostBusy);
            CHECK_FALSE(fixture.server.stdio_closed());
            CHECK(fixture.server.client_count() == 1);
        }
        CHECK(asked == requests[0].clientId);
        CHECK(requests.size() == 1);
        SUBCASE("until the host is done with them") {
            busy = false;
        }
        SUBCASE("or until the server disconnects the client, which does not wait for the host") {
            // The transport has reported this client's end already and reports nothing more of it: the server's
            // own pass over the clients whose input ended is what closes it.
            fixture.server.disconnect(asked);
        }
        fixture.server.poll(requests, protocol_server::DEFAULT_REQUESTS_PER_FRAME, hostBusy);
        CHECK(fixture.server.stdio_closed());
        CHECK(fixture.server.client_count() == 0);
    }

    TEST_CASE("protocol_server - events are serialised to subscribed clients") {
        server_fixture fixture = {};
        loopback_client client = fixture.connect();
        (void) fixture.events.emit(editor_event::SCENE_CHANGED, core::json::object({{"revision", 3}}));
        (void) fixture.events.emit_log(core::log_level::INFO, core::json::object({{"text", "not subscribed"}}));
        const std::vector<std::string> lines = events_of(client.receive_all(), "scene.changed");
        REQUIRE(lines.size() == 1);
        const core::result<protocol_event> event = parse_event(lines[0]);
        CONJURE_REQUIRE_OK(event);
        CHECK(event.value().name == "scene.changed");
        CHECK(event.value().data.root()["revision"].as_i64() == 3);
    }

    TEST_CASE("protocol_server - log events beyond the backlog are counted and reported as events.dropped") {
        server_fixture fixture = {};
        loopback_client client = fixture.connect();
        fixture.events.set_subscriptions(client.client_id(), default_subscriptions() | event_bit(editor_event::LOG));
        // Fill the outbound queue past the log-drop threshold without the client reading.
        const std::string payload(1024 * 1024, 'p');
        for (int index = 0; index < 9; ++index) {
            (void) fixture.events.emit(editor_event::PROGRESS, core::json::object({{"blob", payload}}));
        }
        (void) fixture.events.emit_log(core::log_level::INFO, core::json::object({{"text", "dropped"}}));
        (void) fixture.events.emit_log(core::log_level::INFO, core::json::object({{"text", "dropped too"}}));
        CHECK(fixture.server.client(client.client_id())->droppedLogEvents == 2);
        fixture.server.flush();
        // Still above the threshold: nothing reported yet.
        CHECK(fixture.server.client(client.client_id())->droppedLogEvents == 2);
        (void) client.receive_all();
        fixture.server.flush();
        CHECK(fixture.server.client(client.client_id())->droppedLogEvents == 0);
        const std::vector<std::string> lines = events_of(client.receive_all(), "events.dropped");
        REQUIRE(lines.size() == 1);
        const core::result<protocol_event> event = parse_event(lines[0]);
        CONJURE_REQUIRE_OK(event);
        CHECK(event.value().name == "events.dropped");
        CHECK(event.value().data.root()["count"].as_i64() == 2);
    }

    TEST_CASE("protocol_server - a client with too much queued output is disconnected on flush") {
        server_fixture fixture = {};
        fixture.logs.allow_errors();
        loopback_client client = fixture.connect();
        const std::string payload(8 * 1024 * 1024, 'q');
        for (int index = 0; index < 9; ++index) {
            (void) fixture.events.emit(editor_event::PROGRESS, core::json::object({{"blob", payload}}));
        }
        fixture.server.flush();
        (void) fixture.poll();
        CHECK(fixture.server.client_count() == 0);
        CHECK_FALSE(client.is_connected());
    }

    TEST_CASE("protocol_server - start with an explicit port 0 runs no TCP transport") {
        event_broadcaster events = {};
        protocol_server server(events);
        editor_options options = {};
        options.aiPort = u16{0};
        CONJURE_REQUIRE_OK(server.start(options, {}));
        CHECK(server.bound_port() == 0);
        CHECK(server.is_running());
        CHECK(server.port_file().empty());
        server.stop();
        CHECK_FALSE(server.is_running());
    }

    TEST_CASE("protocol_server - start binds a port, falls back when busy and writes the port file") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        testing::log_capture logs = {};
        testing::temp_directory project = {};
        event_broadcaster firstEvents = {};
        protocol_server first(firstEvents);
        editor_options options = {};
        options.headless = true;
        options.aiPort = u16{0};
        // An ephemeral explicit port through the transport, then a second server on the same port with
        // fallbacks enabled (no explicit port means DEFAULT_AI_PORT, so drive it through options twice).
        editor_options explicitPort = options;
        explicitPort.aiPort = DEFAULT_AI_PORT;
        const core::result<void> started = first.start(explicitPort, project.path());
        if (!started.has_value()) {
            // The default port is taken by something else on this machine: the fallback path is still testable.
            explicitPort.aiPort.reset();
            CONJURE_REQUIRE_OK(first.start(explicitPort, project.path()));
        }
        CHECK(first.bound_port() != 0);
        CHECK(std::filesystem::is_regular_file(first.port_file()));
        CHECK(editor_test::read_text_file(first.port_file()) == std::format("{}\n", first.bound_port()));
        // No --ai-token: start() generated one for the TCP transport and wrote it beside the port (F740).
        CHECK(first.token().size() == ACCESS_TOKEN_LENGTH);
        CHECK(first.requires_token(transport_kind::TCP));
        CHECK_FALSE(first.requires_token(transport_kind::STDIO));
        CHECK_FALSE(logs.contains(first.token()));
        if (!first.token_file().empty()) {
            CHECK(first.token_file() == project.path() / ".conjure" / "ai_token");
            CHECK(editor_test::read_text_file(first.token_file()) == first.token() + "\n");
            CHECK(core::vfs::is_private_file(first.token_file()).value_or(false));
        }

        // A second server without a project, headless and with a generated token: nobody can learn the token,
        // and the log says what to do about it without naming it.
        event_broadcaster secondEvents = {};
        protocol_server second(secondEvents);
        editor_options fallback = options;
        fallback.aiPort.reset();
        CONJURE_REQUIRE_OK(second.start(fallback, {}));
        CHECK(second.bound_port() != 0);
        CHECK(second.bound_port() != first.bound_port());
        CHECK(second.token().size() == ACCESS_TOKEN_LENGTH);
        CHECK(second.token() != first.token());
        CHECK(second.token_file().empty());
        CHECK(second.port_file().empty());
        CHECK(logs.contains(core::log_level::WARN, "no project is open"));
        CHECK_FALSE(logs.contains(second.token()));

        event_broadcaster thirdEvents = {};
        protocol_server third(thirdEvents);
        editor_options busy = options;
        busy.aiPort = first.bound_port();
        CHECK_FALSE(third.start(busy, {}).has_value());
        second.stop();

        // --ai-token: the given token is the one in force, on every transport, and it is the one in the file.
        testing::temp_directory otherProject = {};
        editor_options chosen = options;
        chosen.aiPort.reset();
        chosen.aiToken = "tok-7f3a9c";
        CONJURE_REQUIRE_OK(second.start(chosen, otherProject.path()));
        CHECK(second.token() == "tok-7f3a9c");
        CHECK(second.requires_token(transport_kind::TCP));
        CHECK(second.requires_token(transport_kind::STDIO));
        CHECK(second.requires_token(transport_kind::LOOPBACK));
        if (!second.token_file().empty()) {
            CHECK(editor_test::read_text_file(second.token_file()) == "tok-7f3a9c\n");
        }
        CHECK_FALSE(logs.contains("tok-7f3a9c"));
        second.stop();
        CHECK_FALSE(std::filesystem::exists(otherProject.path() / ".conjure" / "ai_token"));
        first.stop();
        CHECK_FALSE(std::filesystem::exists(project.path() / ".conjure" / "ai_token"));
    }

    TEST_CASE("regression - F092 protocol_server set_project_root moves the port file to the new project") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        const std::filesystem::path projectA = directory.path() / "a";
        const std::filesystem::path projectB = directory.path() / "b";
        event_broadcaster events = {};
        protocol_server server(events);
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0})));
        REQUIRE(server.bound_port() != 0);
        const std::string expected = std::format("{}\n", server.bound_port());

        server.set_project_root(projectA);
        const std::filesystem::path portFileA = projectA / ".conjure" / "ai_port";
        CHECK(server.port_file() == portFileA);
        REQUIRE(std::filesystem::is_regular_file(portFileA));
        CHECK(editor_test::read_text_file(portFileA) == expected);
        // The token file travels with the port file (F740), unless the volume keeps no owner-only files.
        const std::filesystem::path tokenFileA = projectA / ".conjure" / "ai_token";
        const bool tokenFiles = !server.token_file().empty();
        const std::string expectedToken = server.token() + "\n";
        if (tokenFiles) {
            CHECK(server.token_file() == tokenFileA);
            CHECK(editor_test::read_text_file(tokenFileA) == expectedToken);
        }

        server.set_project_root(projectB);
        const std::filesystem::path portFileB = projectB / ".conjure" / "ai_port";
        const std::filesystem::path tokenFileB = projectB / ".conjure" / "ai_token";
        CHECK_FALSE(std::filesystem::exists(portFileA));
        CHECK_FALSE(std::filesystem::exists(tokenFileA));
        CHECK(server.port_file() == portFileB);
        REQUIRE(std::filesystem::is_regular_file(portFileB));
        CHECK(editor_test::read_text_file(portFileB) == expected);
        if (tokenFiles) {
            CHECK(server.token_file() == tokenFileB);
            CHECK(editor_test::read_text_file(tokenFileB) == expectedToken);
            CHECK(core::vfs::is_private_file(tokenFileB).value_or(false));
        }

        server.set_project_root({});
        CHECK_FALSE(std::filesystem::exists(portFileB));
        CHECK_FALSE(std::filesystem::exists(tokenFileB));
        CHECK(server.port_file().empty());
        CHECK(server.token_file().empty());
        server.stop();
    }

    TEST_CASE("protocol_server - a link where the port file belongs is replaced, never written through") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        const testing::temp_directory project = {};
        CONJURE_REQUIRE_OK(project.write_text("victim.txt", "untouched"));
        const std::filesystem::path victim = project.file("victim.txt");
        const std::filesystem::path portFile = project.path() / ".conjure" / "ai_port";
        std::filesystem::create_directories(portFile.parent_path());
        std::error_code linkError = {};
        SUBCASE("a hard link") {
            std::filesystem::create_hard_link(victim, portFile, linkError);
            REQUIRE_MESSAGE(!linkError, linkError.message());
        }
        SUBCASE("a symbolic link") {
            std::filesystem::create_symlink(victim, portFile, linkError);
            if (linkError) {
                // Windows creates symbolic links only for administrators or in developer mode.
                MESSAGE("this account cannot create a symbolic link (" << linkError.message() << "): not checked");
                return;
            }
        }
        event_broadcaster events = {};
        protocol_server server(events);
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0})));
        server.set_project_root(project.path());
        CHECK(server.port_file() == portFile);
        CHECK(editor_test::read_text_file(portFile) == std::format("{}\n", server.bound_port()));
        CHECK(editor_test::read_text_file(victim) == "untouched");
        server.stop();
        CHECK(editor_test::read_text_file(victim) == "untouched");
    }

    TEST_CASE("protocol_server - set_project_root writes no port file without a TCP transport") {
        server_fixture fixture = {};
        testing::temp_directory project = {};
        fixture.server.set_project_root(project.path());
        CHECK(fixture.server.port_file().empty());
        CHECK(fixture.server.token_file().empty());
        CHECK_FALSE(std::filesystem::exists(project.path() / ".conjure" / "ai_port"));
        CHECK_FALSE(std::filesystem::exists(project.path() / ".conjure" / "ai_token"));
    }

    TEST_CASE("regression - F158 protocol_server stdio_closed turns true once the stdio client's input ended") {
        server_fixture fixture = {};
        // A loopback client leaving is not the stdio client leaving.
        loopback_client client = fixture.connect();
        client.disconnect();
        std::istringstream input(R"({"id":1,"cmd":"session.hello"})" "\n");
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(fixture.server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        const std::vector<protocol_request> first = fixture.poll();
        REQUIRE(first.size() == 1);
        CHECK(first[0].command == "session.hello");
        CHECK_FALSE(fixture.server.stdio_closed());
        // The end of input is reported one poll later, after the last line's response could still go out.
        (void) fixture.poll();
        CHECK(fixture.server.stdio_closed());
        fixture.server.stop();
        CHECK_FALSE(fixture.server.stdio_closed());
    }

    TEST_CASE("protocol_server - without a TCP transport there is no token and nothing is gated") {
        server_fixture fixture = {};
        CHECK(fixture.server.token().empty());
        CHECK(fixture.server.inspect_token().empty());
        CHECK(fixture.server.token_file().empty());
        CHECK(fixture.server.inspect_token_file().empty());
        CHECK_FALSE(fixture.server.contains_token(""));
        CHECK_FALSE(fixture.server.contains_token("anything"));
        CHECK_FALSE(fixture.server.requires_token(transport_kind::TCP));
        CHECK_FALSE(fixture.server.requires_token(transport_kind::STDIO));
        CHECK_FALSE(fixture.server.requires_token(transport_kind::LOOPBACK));
        // No token means nothing can be presented that grants anything: "" does not match "".
        CHECK(fixture.server.access_of("") == access_level::NONE);
        CHECK(fixture.server.access_of("anything") == access_level::NONE);
    }

    TEST_CASE("protocol_server - access_of grants full control for the exact token only") {
        server_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.server.set_token("tok-7f3a9c"));
        CHECK(fixture.server.access_of("tok-7f3a9c") == access_level::FULL_CONTROL);
        CHECK(fixture.server.access_of("") == access_level::NONE);
        CHECK(fixture.server.access_of("tok-7f3a9") == access_level::NONE);
        CHECK(fixture.server.access_of("tok-7f3a9c ") == access_level::NONE);
        CHECK(fixture.server.access_of("TOK-7F3A9C") == access_level::NONE);
        CHECK(fixture.server.access_of("tok-7f3a9ctok-7f3a9c") == access_level::NONE);
    }

    TEST_CASE("protocol_server - accept_hello trusts in-process clients and checks the token of gated ones") {
        server_fixture fixture = {};
        // Connected before any token existed: the client is in, and stays in whatever happens next.
        loopback_client early = fixture.connect();
        const u32 unknownClient = 9999;
        CHECK(fixture.server.accept_hello(early.client_id(), ""));
        CHECK(fixture.server.accept_hello(unknownClient, "whatever"));

        CONJURE_REQUIRE_OK(fixture.server.set_token("tok-7f3a9c"));
        CHECK_FALSE(fixture.server.accept_hello(early.client_id(), "wrong"));
        CHECK_FALSE(fixture.server.accept_hello(early.client_id(), ""));
        CHECK(fixture.server.client(early.client_id())->authenticated());
        CHECK(fixture.server.accept_hello(early.client_id(), "tok-7f3a9c"));
        CHECK(fixture.server.client(early.client_id())->access == access_level::FULL_CONTROL);
        // No transport knows the id: an --exec file or the UI, trusted with any token or none.
        CHECK(fixture.server.accept_hello(unknownClient, "wrong"));
        CHECK(fixture.server.accept_hello(unknownClient, ""));
    }

    TEST_CASE("regression - code sweep F740 a TCP transport gets a generated token, written beside the port for its "
      "owner only") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        tcp_server_fixture fixture = {};
        const std::string token = fixture.server.token();
        CHECK(token.size() == ACCESS_TOKEN_LENGTH);
        CHECK(fixture.server.requires_token(transport_kind::TCP));
        CHECK(fixture.server.port_file() == fixture.session_file("ai_port"));
        CHECK(std::filesystem::is_regular_file(fixture.session_file("ai_port")));
        // The token never reaches the log, whatever else happened to the file.
        CHECK_FALSE(fixture.logs.contains(token));
        if (!fixture.token_file_written()) {
            return;
        }

        CHECK(fixture.server.token_file() == fixture.session_file("ai_token"));
        CHECK(fixture.token_from_file() == token);
        const core::result<bool> isPrivate = core::vfs::is_private_file(fixture.server.token_file());
        CONJURE_REQUIRE_OK(isPrivate);
        CHECK(*isPrivate);
        // Nothing but the three session files (the port and the two tokens): the temporaries the tokens were
        // written through are gone, and no audit log exists before a command was recorded.
        std::vector<std::string> entries = {};
        for (const std::filesystem::directory_entry &entry :
          std::filesystem::directory_iterator(fixture.project.path() / ".conjure")) {
            entries.push_back(entry.path().filename().generic_string());
        }
        std::sort(entries.begin(), entries.end());
        CHECK(entries == std::vector<std::string>{"ai_port", "ai_token", "ai_token_inspect"});

        fixture.server.stop();
        CHECK_FALSE(std::filesystem::exists(fixture.session_file("ai_token")));
        CHECK_FALSE(std::filesystem::exists(fixture.session_file("ai_port")));
        CHECK(fixture.server.token_file().empty());
        CHECK(fixture.server.port_file().empty());
    }

    TEST_CASE("regression - code sweep F740 a TCP client is refused and disconnected unless it presents the token") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        tcp_server_fixture fixture = {};
        const std::string token = fixture.server.token();
        REQUIRE(token.size() == ACCESS_TOKEN_LENGTH);
        std::string firstLine = "";
        // The report names the subcase, never the line: two of them carry the token, and no test prints one.
        std::string_view label = "";
        SUBCASE("a first request that is not session.hello") {
            label = "another command first";
            firstLine = R"({"id":1,"cmd":"editor.state"})";
        }
        SUBCASE("session.hello without a token") {
            label = "no token";
            firstLine = R"({"id":1,"cmd":"session.hello","args":{"clientName":"intruder"}})";
        }
        SUBCASE("session.hello with an empty token") {
            label = "empty token";
            firstLine = R"({"id":1,"cmd":"session.hello","args":{"token":""}})";
        }
        SUBCASE("session.hello with a token of the right length that is wrong in its last digit") {
            label = "wrong last digit";
            std::string wrong = token;
            wrong.back() = wrong.back() == '0' ? '1' : '0';
            firstLine = std::format(R"({{"id":1,"cmd":"session.hello","args":{{"token":"{}"}}}})", wrong);
        }
        SUBCASE("session.hello with the token followed by more text") {
            label = "token followed by more text";
            firstLine = std::format(R"({{"id":1,"cmd":"session.hello","args":{{"token":"{}0"}}}})", token);
        }
        SUBCASE("session.hello whose token is not a string") {
            label = "token not a string";
            firstLine = R"({"id":1,"cmd":"session.hello","args":{"token":12345}})";
        }
        CAPTURE(label);
        const net::socket_handle socket = fixture.connect();
        // An event emitted while the client is unknown must not reach it either.
        (void) fixture.events.emit(editor_event::SCENE_CHANGED, core::json::object({{"revision", 1}}));
        const std::string reply = fixture.send_until_closed(
          socket,
          firstLine + "\n" + R"({"id":2,"cmd":"editor.quit"})" + "\n"
        );
        const std::vector<std::string> lines = responses_of(editor_test::non_empty_lines(reply));
        REQUIRE(lines.size() == 1);
        CHECK(lines[0].find("UNAUTHORISED") != std::string::npos);
        CHECK(lines[0].find(R"("id":1)") != std::string::npos);
        // The refusal says where the token is, never what it is.
        CHECK(lines[0].find("ai_token") != std::string::npos);
        CHECK(reply.find(token) == std::string::npos);
        CHECK(fixture.requests.empty());
        CHECK(fixture.server.client_count() == 0);
        // The refusal is logged, without the presented text or the command name: either could hold a token.
        CHECK(fixture.logs.contains(core::log_level::INFO, "did not open with session.hello and a valid token"));
        CHECK_FALSE(fixture.logs.contains(token));
        CHECK_FALSE(fixture.logs.contains("editor.state"));
        CHECK_FALSE(fixture.logs.contains("intruder"));
    }

    TEST_CASE("regression - code sweep F740 a TCP client that presents the token from the file is let in") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        tcp_server_fixture fixture = {};
        if (!fixture.token_file_written()) {
            return;
        }
        const std::string token = fixture.token_from_file();
        const net::socket_handle socket = fixture.connect();
        (void) fixture.events.emit(editor_event::SCENE_CHANGED, core::json::object({{"revision", 1}}));
        fixture.server.flush();
        CHECK(editor_test::receive_available(socket).text.empty());

        fixture.send_until_accepted(
          socket,
          std::format(R"({{"id":1,"cmd":"session.hello","args":{{"token":"{}"}}}})", token) + "\n",
          1
        );
        CHECK(fixture.requests[0].command == "session.hello");
        CHECK(fixture.server.client(fixture.requests[0].clientId)->access == access_level::FULL_CONTROL);
        fixture.send_until_accepted(socket, std::string(R"({"id":2,"cmd":"editor.state"})") + "\n", 2);
        CHECK(fixture.requests[1].command == "editor.state");

        // Events flow from the hello on, and none of them carries the token.
        (void) fixture.events.emit(editor_event::SCENE_CHANGED, core::json::object({{"revision", 2}}));
        const std::vector<std::string> events = fixture.read_lines(socket, 1);
        REQUIRE(events.size() == 1);
        CHECK(events[0].find("scene.changed") != std::string::npos);
        CHECK(events[0].find(R"("revision":2)") != std::string::npos);
        CHECK(events[0].find(token) == std::string::npos);
        CHECK_FALSE(fixture.logs.contains(token));
    }

    TEST_CASE("protocol_server - the generated token gates TCP alone, a token set explicitly gates every transport") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        tcp_server_fixture fixture = {};
        const std::string generated = fixture.server.token();
        CHECK(fixture.server.requires_token(transport_kind::TCP));
        CHECK_FALSE(fixture.server.requires_token(transport_kind::STDIO));
        CHECK_FALSE(fixture.server.requires_token(transport_kind::LOOPBACK));

        // A stdio client (the process that started the editor) and a loopback client (code inside it) are in
        // at once.
        std::istringstream input(R"({"id":1,"cmd":"editor.state"})" "\n");
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(fixture.server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        std::unique_ptr<loopback_transport> loopback = std::make_unique<loopback_transport>();
        loopback_transport *transport = loopback.get();
        CONJURE_REQUIRE_OK(fixture.server.add_transport(std::move(loopback)));
        loopback_client early = transport->connect();
        fixture.server.poll(fixture.requests);
        REQUIRE(fixture.requests.size() == 1);
        CHECK(fixture.requests[0].command == "editor.state");
        CHECK(output.str().find("UNAUTHORISED") == std::string::npos);
        CHECK(fixture.server.client(early.client_id())->authenticated());
        CHECK(fixture.server.accept_hello(early.client_id(), "any text, the transport is not gated"));

        CONJURE_REQUIRE_OK(fixture.server.set_token("tok-7f3a9c"));
        CHECK(fixture.server.token() == "tok-7f3a9c");
        CHECK(fixture.server.requires_token(transport_kind::TCP));
        CHECK(fixture.server.requires_token(transport_kind::STDIO));
        CHECK(fixture.server.requires_token(transport_kind::LOOPBACK));
        // Connected clients keep their access; a new one starts without any.
        CHECK(fixture.server.client(early.client_id())->authenticated());
        loopback_client late = transport->connect();
        fixture.server.poll(fixture.requests);
        CHECK_FALSE(fixture.server.client(late.client_id())->authenticated());

        // An empty token returns to the default: a fresh generated token for the TCP transport alone.
        CONJURE_REQUIRE_OK(fixture.server.set_token(""));
        const std::string regenerated = fixture.server.token();
        CHECK(regenerated.size() == ACCESS_TOKEN_LENGTH);
        CHECK(regenerated != generated);
        CHECK(fixture.server.requires_token(transport_kind::TCP));
        CHECK_FALSE(fixture.server.requires_token(transport_kind::LOOPBACK));
        CHECK(fixture.server.access_of(generated) == access_level::NONE);
        CHECK(fixture.server.access_of("tok-7f3a9c") == access_level::NONE);
        CHECK(fixture.server.access_of(regenerated) == access_level::FULL_CONTROL);
        CHECK_FALSE(fixture.logs.contains(generated));
        CHECK_FALSE(fixture.logs.contains(regenerated));
        CHECK_FALSE(fixture.logs.contains("tok-7f3a9c"));
        // The streams of the stdio transport end with this scope: the server lets go of them first.
        fixture.server.stop();
    }

    TEST_CASE("protocol_server - start with no token in the options keeps an earlier TCP transport gated") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        tcp_server_fixture fixture = {};
        REQUIRE(fixture.server.token().size() == ACCESS_TOKEN_LENGTH);
        editor_options options = {};
        options.headless = true;
        options.aiPort = u16{0};
        CONJURE_REQUIRE_OK(fixture.server.start(options, {}));
        // The options named no token and asked for no TCP server of their own; the transport that is there
        // still has one, and still asks for it.
        CHECK(fixture.server.token().size() == ACCESS_TOKEN_LENGTH);
        CHECK(fixture.server.requires_token(transport_kind::TCP));
        CHECK_FALSE(fixture.server.requires_token(transport_kind::LOOPBACK));
        const net::socket_handle socket = fixture.connect();
        const std::string reply = fixture.send_until_closed(
          socket,
          std::string(R"({"id":1,"cmd":"editor.state"})") + "\n"
        );
        CHECK(reply.find("UNAUTHORISED") != std::string::npos);
        CHECK(fixture.requests.empty());
    }

    TEST_CASE("protocol_server - set_token rewrites the token file, and the file stays private") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        tcp_server_fixture fixture = {};
        if (!fixture.token_file_written()) {
            return;
        }
        SUBCASE("in a session that has all its files") {
            CHECK_FALSE(fixture.server.port_file().empty());
        }
        SUBCASE("in a session whose port file could not be written") {
            // The token files are written before the port file and stay when it fails, so they must follow a
            // new token as well: a file left naming the old one would name a token that no longer works.
            fixture.server.set_project_root({});
            const std::filesystem::path blocked = fixture.session_file("ai_port");
            std::filesystem::create_directories(blocked);
            {
                std::ofstream keep(blocked / "keep.txt", std::ios::binary);
                keep << "in the way";
            }
            fixture.server.set_project_root(fixture.project.path());
            CHECK(fixture.server.port_file().empty());
            REQUIRE(fixture.server.token_file() == fixture.session_file("ai_token"));
            CHECK(fixture.token_from_file() == fixture.server.token());
        }
        CONJURE_REQUIRE_OK(fixture.server.set_inspect_token("look-0b6e55"));
        CHECK(editor_test::read_text_file(fixture.session_file("ai_token_inspect")) == "look-0b6e55\n");
        CONJURE_REQUIRE_OK(fixture.server.set_token("tok-7f3a9c"));
        CHECK(fixture.token_from_file() == "tok-7f3a9c");
        CHECK(core::vfs::is_private_file(fixture.server.token_file()).value_or(false));
        CONJURE_REQUIRE_OK(fixture.server.set_token(""));
        CHECK(fixture.token_from_file() == fixture.server.token());
        CHECK(fixture.token_from_file().size() == ACCESS_TOKEN_LENGTH);
        CHECK(core::vfs::is_private_file(fixture.server.token_file()).value_or(false));
    }

    TEST_CASE("protocol_server - a token file that cannot be written is reported and the other session files are "
              "still there") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        access_level blockedLevel = access_level::NONE;
        std::string_view warning = "";
        std::string_view option = "";
        SUBCASE("the full-control token") {
            blockedLevel = access_level::FULL_CONTROL;
            warning = "the token file was not written";
            option = "--ai-token";
        }
        SUBCASE("the inspect-only token") {
            blockedLevel = access_level::INSPECT;
            warning = "the inspect token file was not written";
            option = "--ai-inspect-token";
        }
        const access_level otherLevel =
          blockedLevel == access_level::INSPECT ? access_level::FULL_CONTROL : access_level::INSPECT;
        CAPTURE(to_string(blockedLevel));
        testing::log_capture logs = {};
        testing::temp_directory project = {};
        // A folder where the token file belongs, with something in it so that nothing can clear it away.
        const std::filesystem::path blocked =
          project.path() / ".conjure" / std::filesystem::path(token_file_name(blockedLevel));
        std::filesystem::create_directories(blocked);
        {
            std::ofstream keep(blocked / "keep.txt", std::ios::binary);
            keep << "in the way";
        }
        event_broadcaster events = {};
        protocol_server server(events);
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0})));
        server.set_project_root(project.path());

        const bool fullBlocked = blockedLevel == access_level::FULL_CONTROL;
        const std::filesystem::path &blockedFile = fullBlocked ? server.token_file() : server.inspect_token_file();
        const std::filesystem::path &otherFile = fullBlocked ? server.inspect_token_file() : server.token_file();
        CHECK(blockedFile.empty());
        CHECK(logs.contains(core::log_level::WARN, warning));
        CHECK(logs.contains(core::log_level::WARN, option));
        CHECK_FALSE(logs.contains(server.token()));
        CHECK_FALSE(logs.contains(server.inspect_token()));
        CHECK(std::filesystem::is_regular_file(project.path() / ".conjure" / "ai_port"));
        CHECK(std::filesystem::is_regular_file(blocked / "keep.txt"));
        if (otherFile.empty()) {
            MESSAGE("this volume keeps no owner-only files: the other token's file could not be looked at");
        } else {
            // The other token's file was written as always, and only its own WARN was logged.
            CHECK(otherFile == project.path() / ".conjure" / std::filesystem::path(token_file_name(otherLevel)));
            CHECK(std::filesystem::is_regular_file(otherFile));
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
        // The server still asks for its tokens: a client that was given one out of band gets in.
        CHECK(server.requires_token(transport_kind::TCP));
        CHECK(server.access_of(server.token()) == access_level::FULL_CONTROL);
        CHECK(server.access_of(server.inspect_token()) == access_level::INSPECT);
        server.stop();
        CHECK(std::filesystem::is_regular_file(blocked / "keep.txt"));
    }

    TEST_CASE("regression - code sweep F187 a client whose first line is not a request is disconnected") {
        server_fixture fixture = {};
        std::string payload = "";
        std::string_view code = "PARSE_ERROR";
        SUBCASE("an HTTP request with the JSON in its body") {
            payload = std::string(HTTP_SMUGGLED_REQUEST);
        }
        SUBCASE("text that is not JSON") {
            payload = "hello\n{\"id\":1,\"cmd\":\"editor.quit\"}\n";
        }
        SUBCASE("an empty line") {
            payload = "\n{\"id\":1,\"cmd\":\"editor.quit\"}\n";
        }
        SUBCASE("JSON that is not a request") {
            payload = "{\"id\":1}\n{\"id\":1,\"cmd\":\"editor.quit\"}\n";
            code = "INVALID_REQUEST";
        }
        SUBCASE("a JSON array") {
            payload = "[1,2]\n{\"id\":1,\"cmd\":\"editor.quit\"}\n";
            code = "INVALID_REQUEST";
        }
        CAPTURE(payload);
        loopback_client client = fixture.connect();
        client.send_raw(payload);
        CHECK(fixture.poll().empty());
        const std::vector<std::string> replies = responses_of(client.receive_all());
        REQUIRE(replies.size() == 1);
        CHECK(replies[0].find(code) != std::string::npos);
        CHECK(fixture.poll().empty());
        CHECK_FALSE(client.is_connected());
        CHECK(fixture.server.client_count() == 0);
        CHECK(fixture.server.backlog_count() == 0);
        // The line itself is never logged: it may be a mistyped session.hello that carries the token.
        CHECK(fixture.logs.contains(core::log_level::INFO, "did not open with a request"));
        CHECK_FALSE(fixture.logs.contains("editor.quit"));
        CHECK_FALSE(fixture.logs.contains("HTTP"));
    }

    TEST_CASE("regression - code sweep F187 the first-line rule holds on TCP and on stdio as on the loopback") {
        SUBCASE("a real socket") {
            CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
            tcp_server_fixture fixture = {};
            const net::socket_handle socket = fixture.connect();
            const std::string reply = fixture.send_until_closed(socket, HTTP_SMUGGLED_REQUEST);
            const std::vector<std::string> lines = responses_of(editor_test::non_empty_lines(reply));
            REQUIRE(lines.size() == 1);
            CHECK(lines[0].find("PARSE_ERROR") != std::string::npos);
            CHECK(fixture.requests.empty());
            CHECK(fixture.server.client_count() == 0);
        }
        SUBCASE("standard input") {
            server_fixture fixture = {};
            std::istringstream input{std::string(HTTP_SMUGGLED_REQUEST)};
            std::ostringstream output = {};
            CONJURE_REQUIRE_OK(fixture.server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
            CHECK(fixture.poll().empty());
            CHECK(fixture.poll().empty());
            fixture.server.flush();
            const std::vector<std::string> lines = responses_of(editor_test::non_empty_lines(output.str()));
            REQUIRE(lines.size() == 1);
            CHECK(lines[0].find("PARSE_ERROR") != std::string::npos);
            CHECK(fixture.server.stdio_closed());
            CHECK(fixture.server.client_count() == 0);
            // The streams end with this scope: the server lets go of them first.
            fixture.server.stop();
        }
    }

    TEST_CASE("protocol_server - a malformed line after a first request is answered and the client stays") {
        server_fixture fixture = {};
        loopback_client client = fixture.connect();
        client.send(R"({"id":1,"cmd":"session.hello"})");
        client.send(std::string(HTTP_SMUGGLED_REQUEST.substr(0, HTTP_SMUGGLED_REQUEST.find('\r'))));
        client.send("");
        client.send(R"({"id":2,"cmd":"session.ping"})");
        const std::vector<protocol_request> requests = fixture.poll();
        REQUIRE(requests.size() == 2);
        CHECK(requests[1].command == "session.ping");
        CHECK(fixture.server.client(client.client_id())->spoke);
        const std::vector<std::string> replies = responses_of(client.receive_all());
        REQUIRE(replies.size() == 2);
        CHECK(replies[0].find("PARSE_ERROR") != std::string::npos);
        CHECK(replies[1].find("PARSE_ERROR") != std::string::npos);
        (void) fixture.poll();
        CHECK(client.is_connected());
    }

    TEST_CASE("protocol_server - access_of tells the two tokens apart and grants nothing for anything else") {
        server_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.server.set_token("tok-7f3a9c"));
        CONJURE_REQUIRE_OK(fixture.server.set_inspect_token("look-51d0e2"));
        CHECK(fixture.server.access_of("tok-7f3a9c") == access_level::FULL_CONTROL);
        CHECK(fixture.server.access_of("look-51d0e2") == access_level::INSPECT);
        for (const std::string_view presented :
          {"", "look-51d0e", "look-51d0e2 ", "LOOK-51D0E2", "look-51d0e2look-51d0e2", "tok-7f3a9clook-51d0e2"}) {
            CAPTURE(presented);
            CHECK(fixture.server.access_of(presented) == access_level::NONE);
        }
    }

    TEST_CASE("protocol_server - a token set for one level gets a generated one for the other, and gates every "
              "transport") {
        server_fixture fixture = {};
        SUBCASE("the inspect-only token alone") {
            CONJURE_REQUIRE_OK(fixture.server.set_inspect_token("look-51d0e2"));
            CHECK(fixture.server.inspect_token() == "look-51d0e2");
            // Nobody was told the full-control token: such a session can be looked at and nothing else.
            const std::string generated = fixture.server.token();
            CHECK(generated.size() == ACCESS_TOKEN_LENGTH);
            CHECK(fixture.server.access_of(generated) == access_level::FULL_CONTROL);
            CHECK(fixture.server.requires_token(transport_kind::TCP));
            CHECK(fixture.server.requires_token(transport_kind::STDIO));
            CHECK(fixture.server.requires_token(transport_kind::LOOPBACK));
            CHECK_FALSE(fixture.logs.contains(generated));
            CHECK_FALSE(fixture.logs.contains("look-51d0e2"));

            // Taking it back leaves nothing that needs a token: none lingers to be accepted.
            CONJURE_REQUIRE_OK(fixture.server.set_inspect_token(""));
            CHECK(fixture.server.token().empty());
            CHECK(fixture.server.inspect_token().empty());
            CHECK_FALSE(fixture.server.requires_token(transport_kind::LOOPBACK));
            CHECK(fixture.server.access_of("look-51d0e2") == access_level::NONE);
            CHECK(fixture.server.access_of(generated) == access_level::NONE);
        }
        SUBCASE("the full-control token alone") {
            CONJURE_REQUIRE_OK(fixture.server.set_token("tok-7f3a9c"));
            const std::string generated = fixture.server.inspect_token();
            CHECK(generated.size() == ACCESS_TOKEN_LENGTH);
            CHECK(generated != fixture.server.token());
            CHECK(fixture.server.access_of(generated) == access_level::INSPECT);
            CHECK(fixture.server.requires_token(transport_kind::LOOPBACK));
            CONJURE_REQUIRE_OK(fixture.server.set_token(""));
            CHECK(fixture.server.token().empty());
            CHECK(fixture.server.inspect_token().empty());
        }
        SUBCASE("both: taking one back keeps every transport gated by the other") {
            CONJURE_REQUIRE_OK(fixture.server.set_token("tok-7f3a9c"));
            CONJURE_REQUIRE_OK(fixture.server.set_inspect_token("look-51d0e2"));
            CONJURE_REQUIRE_OK(fixture.server.set_token(""));
            CHECK(fixture.server.requires_token(transport_kind::LOOPBACK));
            CHECK(fixture.server.token().size() == ACCESS_TOKEN_LENGTH);
            CHECK(fixture.server.access_of("tok-7f3a9c") == access_level::NONE);
            CHECK(fixture.server.access_of("look-51d0e2") == access_level::INSPECT);
        }
    }

    TEST_CASE("protocol_server - one text cannot be both tokens") {
        server_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.server.set_token("same-secret"));
        const std::string generatedInspect = fixture.server.inspect_token();

        const core::result<void> asInspect = fixture.server.set_inspect_token("same-secret");
        CONJURE_CHECK_ERROR(asInspect, protocol_error_code::INVALID_ARGS);
        CHECK(asInspect.get_error().message().find("same-secret") == std::string::npos);
        CHECK(fixture.server.inspect_token() == generatedInspect);
        CHECK(fixture.server.access_of("same-secret") == access_level::FULL_CONTROL);

        // The generated token of the other level is refused as well, not only one that was set.
        CONJURE_CHECK_ERROR(fixture.server.set_token(generatedInspect), protocol_error_code::INVALID_ARGS);
        CHECK(fixture.server.token() == "same-secret");

        CONJURE_REQUIRE_OK(fixture.server.set_inspect_token("look-51d0e2"));
        CONJURE_CHECK_ERROR(fixture.server.set_token("look-51d0e2"), protocol_error_code::INVALID_ARGS);
        CHECK(fixture.server.token() == "same-secret");
        CHECK(fixture.server.access_of("look-51d0e2") == access_level::INSPECT);
        CHECK_FALSE(fixture.logs.contains("same-secret"));
        CHECK_FALSE(fixture.logs.contains("look-51d0e2"));
    }

    TEST_CASE("protocol_server - start takes both tokens from the options and refuses two that are equal") {
        testing::log_capture logs = {};
        event_broadcaster events = {};
        protocol_server server(events);
        editor_options options = {};
        options.headless = true;
        options.aiPort = u16{0};

        SUBCASE("both given") {
            options.aiToken = "tok-7f3a9c";
            options.aiInspectToken = "look-51d0e2";
            CONJURE_REQUIRE_OK(server.start(options, {}));
            CHECK(server.token() == "tok-7f3a9c");
            CHECK(server.inspect_token() == "look-51d0e2");
            CHECK(server.requires_token(transport_kind::LOOPBACK));
        }
        SUBCASE("the inspect-only token alone gates every transport and generates the other") {
            options.aiInspectToken = "look-51d0e2";
            CONJURE_REQUIRE_OK(server.start(options, {}));
            CHECK(server.inspect_token() == "look-51d0e2");
            CHECK(server.token().size() == ACCESS_TOKEN_LENGTH);
            CHECK(server.requires_token(transport_kind::STDIO));
            CHECK(server.requires_token(transport_kind::LOOPBACK));
        }
        SUBCASE("neither given and no TCP transport: no tokens") {
            CONJURE_REQUIRE_OK(server.start(options, {}));
            CHECK(server.token().empty());
            CHECK(server.inspect_token().empty());
            CHECK_FALSE(server.requires_token(transport_kind::LOOPBACK));
        }
        SUBCASE("the same text for both is INVALID_ARGS and nothing starts") {
            options.aiToken = "same-secret";
            options.aiInspectToken = "same-secret";
            const core::result<void> started = server.start(options, {});
            CONJURE_CHECK_ERROR(started, protocol_error_code::INVALID_ARGS);
            CHECK(started.get_error().message().find("same-secret") == std::string::npos);
            CHECK_FALSE(server.is_running());
            CHECK(server.transport_count() == 0);
            CHECK(server.token().empty());
            CHECK(server.inspect_token().empty());
        }
        CHECK_FALSE(logs.contains("tok-7f3a9c"));
        CHECK_FALSE(logs.contains("look-51d0e2"));
        server.stop();
    }

    TEST_CASE("protocol_server - the last accepted session.hello decides a client's access") {
        server_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.server.set_token("tok-7f3a9c"));
        CONJURE_REQUIRE_OK(fixture.server.set_inspect_token("look-51d0e2"));
        loopback_client client = fixture.connect();
        const u32 id = client.client_id();
        CHECK(fixture.server.access_of_client(id) == access_level::NONE);

        CHECK(fixture.server.accept_hello(id, "look-51d0e2"));
        CHECK(fixture.server.access_of_client(id) == access_level::INSPECT);
        CHECK(fixture.server.client(id)->authenticated());
        // A hello that is refused changes nothing.
        CHECK_FALSE(fixture.server.accept_hello(id, "wrong"));
        CHECK_FALSE(fixture.server.accept_hello(id, ""));
        CHECK(fixture.server.access_of_client(id) == access_level::INSPECT);
        // The other token raises the client, and the inspect token lowers it again.
        CHECK(fixture.server.accept_hello(id, "tok-7f3a9c"));
        CHECK(fixture.server.access_of_client(id) == access_level::FULL_CONTROL);
        CHECK(fixture.server.accept_hello(id, "look-51d0e2"));
        CHECK(fixture.server.access_of_client(id) == access_level::INSPECT);

        // A client id no transport knows is the editor's own code: full control, whatever it presents.
        const u32 unknownClient = 9999;
        CHECK(fixture.server.access_of_client(unknownClient) == access_level::FULL_CONTROL);
        CHECK(fixture.server.accept_hello(unknownClient, "look-51d0e2"));
        CHECK(fixture.server.access_of_client(unknownClient) == access_level::FULL_CONTROL);
    }

    TEST_CASE("protocol_server - a client of a transport that asks for no token can restrict itself with the "
              "inspect token") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        // The TCP transport makes the tokens exist; the loopback beside it is not gated by generated ones.
        tcp_server_fixture fixture = {};
        std::unique_ptr<loopback_transport> loopback = std::make_unique<loopback_transport>();
        loopback_transport *transport = loopback.get();
        CONJURE_REQUIRE_OK(fixture.server.add_transport(std::move(loopback)));
        loopback_client client = transport->connect();
        fixture.server.poll(fixture.requests);
        const u32 id = client.client_id();
        REQUIRE_FALSE(fixture.server.requires_token(transport_kind::LOOPBACK));
        CHECK(fixture.server.access_of_client(id) == access_level::FULL_CONTROL);

        CHECK(fixture.server.accept_hello(id, fixture.server.inspect_token()));
        CHECK(fixture.server.access_of_client(id) == access_level::INSPECT);
        // Any other text is accepted, as before, and leaves the client as it is.
        CHECK(fixture.server.accept_hello(id, "not a token"));
        CHECK(fixture.server.accept_hello(id, ""));
        CHECK(fixture.server.access_of_client(id) == access_level::INSPECT);
        CHECK(fixture.server.accept_hello(id, fixture.server.token()));
        CHECK(fixture.server.access_of_client(id) == access_level::FULL_CONTROL);
    }

    TEST_CASE("regression - code sweep F187 a TCP transport gets an inspect-only token beside the full-control one, "
              "each in its own owner-only file") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        tcp_server_fixture fixture = {};
        const std::string token = fixture.server.token();
        const std::string inspect = fixture.server.inspect_token();
        CHECK(inspect.size() == ACCESS_TOKEN_LENGTH);
        CHECK(inspect != token);
        CHECK(fixture.server.access_of(inspect) == access_level::INSPECT);
        CHECK(fixture.server.access_of(token) == access_level::FULL_CONTROL);
        CHECK(fixture.server.contains_token("say " + inspect + " twice"));
        CHECK(fixture.server.contains_token(token));
        CHECK_FALSE(fixture.server.contains_token(inspect.substr(1)));
        // A text at the search limit is searched; a longer one is not, and counts as holding a token.
        const std::string longest(protocol_server::TOKEN_SEARCH_BYTES, 'x');
        CHECK_FALSE(fixture.server.contains_token(longest));
        CHECK(fixture.server.contains_token(longest.substr(token.size()) + token));
        CHECK(fixture.server.contains_token(longest + "x"));
        CHECK_FALSE(fixture.logs.contains(inspect));
        if (!fixture.token_file_written()) {
            return;
        }

        CHECK(fixture.server.inspect_token_file() == fixture.session_file("ai_token_inspect"));
        CHECK(editor_test::read_text_file(fixture.session_file("ai_token_inspect")) == inspect + "\n");
        CHECK(fixture.token_from_file() == token);
        const core::result<bool> isPrivate = core::vfs::is_private_file(fixture.server.inspect_token_file());
        CONJURE_REQUIRE_OK(isPrivate);
        CHECK(*isPrivate);

        SUBCASE("the files follow the project") {
            const testing::temp_directory other = {};
            fixture.server.set_project_root(other.path());
            CHECK_FALSE(std::filesystem::exists(fixture.session_file("ai_token_inspect")));
            CHECK_FALSE(std::filesystem::exists(fixture.session_file("ai_token")));
            const std::filesystem::path moved = other.path() / ".conjure" / "ai_token_inspect";
            CHECK(fixture.server.inspect_token_file() == moved);
            CHECK(editor_test::read_text_file(moved) == inspect + "\n");
            // The directory goes with this scope: the server lets go of its files first.
            fixture.server.stop();
            CHECK_FALSE(std::filesystem::exists(moved));
        }
        SUBCASE("stop removes both token files") {
            fixture.server.stop();
            CHECK_FALSE(std::filesystem::exists(fixture.session_file("ai_token_inspect")));
            CHECK_FALSE(std::filesystem::exists(fixture.session_file("ai_token")));
            CHECK(fixture.server.inspect_token_file().empty());
        }
        SUBCASE("set_inspect_token rewrites its file, which stays private, and leaves the other token alone") {
            CONJURE_REQUIRE_OK(fixture.server.set_inspect_token("look-51d0e2"));
            CHECK(editor_test::read_text_file(fixture.session_file("ai_token_inspect")) == "look-51d0e2\n");
            CHECK(core::vfs::is_private_file(fixture.server.inspect_token_file()).value_or(false));
            CHECK(fixture.token_from_file() == token);
            CHECK(fixture.server.access_of(inspect) == access_level::NONE);
            CONJURE_REQUIRE_OK(fixture.server.set_inspect_token(""));
            const std::string regenerated = fixture.server.inspect_token();
            CHECK(regenerated.size() == ACCESS_TOKEN_LENGTH);
            CHECK(regenerated != inspect);
            CHECK(editor_test::read_text_file(fixture.session_file("ai_token_inspect")) == regenerated + "\n");
            CHECK(fixture.server.access_of("look-51d0e2") == access_level::NONE);
        }
    }

    TEST_CASE("regression - code sweep F187 a TCP client that presents the inspect token is let in with inspect "
              "access") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        tcp_server_fixture fixture = {};
        const std::string token = fixture.server.token();
        const std::string inspect = fixture.server.inspect_token();
        const net::socket_handle socket = fixture.connect();
        fixture.send_until_accepted(
          socket,
          std::format(R"({{"id":1,"cmd":"session.hello","args":{{"token":"{}"}}}})", inspect) + "\n",
          1
        );
        const u32 id = fixture.requests[0].clientId;
        CHECK(fixture.server.client(id)->access == access_level::INSPECT);
        CHECK(fixture.server.access_of_client(id) == access_level::INSPECT);
        // The server lets every later request through: which of them an inspect-only client may run is the
        // dispatcher's decision, from the command's flags.
        fixture.send_until_accepted(socket, std::string(R"({"id":2,"cmd":"entity.create"})") + "\n", 2);
        CHECK(fixture.requests[1].command == "entity.create");

        // An inspect-only client hears events like any other, and neither token is in them.
        (void) fixture.events.emit(editor_event::SCENE_CHANGED, core::json::object({{"revision", 2}}));
        const std::vector<std::string> events = fixture.read_lines(socket, 1);
        REQUIRE(events.size() == 1);
        CHECK(events[0].find("scene.changed") != std::string::npos);
        CHECK(events[0].find(inspect) == std::string::npos);
        CHECK(events[0].find(token) == std::string::npos);
        CHECK_FALSE(fixture.logs.contains(inspect));
        CHECK_FALSE(fixture.logs.contains(token));
    }

    TEST_CASE("protocol_server - a linked audit outcome keeps the accepted redaction and line limit") {
        const testing::temp_directory project = {};
        server_fixture fixture = {};
        protocol_server &server = fixture.server;
        CONJURE_REQUIRE_OK(server.set_token("old-secret"));
        server.set_project_root(project.path());
        loopback_client client = fixture.connect();
        REQUIRE(server.accept_hello(client.client_id(), "old-secret"));
        const std::string name = "old-secret" + std::string(5000, 'x');
        const auto args = core::json::object({{"token", "old-secret"}, {"extra", name}});
        audit_entry request = {};
        request.clientId = client.client_id();
        request.command = name;
        request.args = args.root();
        request.async = true;
        const core::uuid link = server.record_command(request);
        REQUIRE_FALSE(link.is_null());
        CONJURE_REQUIRE_OK(server.set_token("replacement"));
        server.audit().finish(link, protocol_error_code::NONE);
        server.audit().finish(link, protocol_error_code::CANCELLED);
        server.flush();

        const auto records = editor_test::read_json_lines(server.audit().file());
        REQUIRE(records.size() == 2);
        for (const auto &record : records) {
            CHECK(record.root()["asyncId"].as_string() == link.to_string());
            CHECK(record.root()["cmd"].as_string().starts_with(audit_log::TOKEN_MARK));
            CHECK(record.to_string().size() <= audit_log::MAX_LINE_BYTES);
        }
        CHECK(records[1].root()["cmd"].as_string() == records[0].root()["cmd"].as_string());
        CHECK(records[1].root()["args"].size() == 0);
        CHECK(records[1].root()["ok"].as_bool(false));
        CHECK(editor_test::read_text_file(server.audit().file()).find("old-secret") == std::string::npos);
    }

    TEST_CASE("regression - code sweep F187 the commands of transport clients are recorded under the project, with "
              "transport and access and without a token") {
        // Declared before the server, which closes its log before the folder goes.
        const testing::temp_directory project = {};
        server_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.server.set_token("tok-7f3a9c"));
        CONJURE_REQUIRE_OK(fixture.server.set_inspect_token("look-51d0e2"));
        fixture.server.set_project_root(project.path());
        const std::filesystem::path log = project.path() / ".conjure" / "ai_audit.log";
        CHECK(fixture.server.audit().file() == log);
        // Nothing is created for a session in which no client did anything.
        CHECK_FALSE(std::filesystem::exists(project.path() / ".conjure"));

        loopback_client client = fixture.connect();
        const u32 id = client.client_id();
        REQUIRE(fixture.server.accept_hello(id, "look-51d0e2"));
        const core::json::document helloArgs = core::json::object({{"token", "look-51d0e2"}, {"clientName", "agent"}});
        audit_entry hello = {};
        hello.command = "session.hello";
        hello.args = helloArgs.root();
        hello.clientId = id;
        fixture.server.record_command(hello);

        const core::json::document createArgs = core::json::object({{"name", "my token is tok-7f3a9c"}});
        audit_entry refused = {};
        refused.command = "entity.create";
        refused.args = createArgs.root();
        refused.clientId = id;
        refused.ok = false;
        refused.error = protocol_error_code::UNAUTHORISED;
        fixture.server.record_command(refused);

        // The editor's own code (client 0, an --exec run, an editor.exec_file task) is not a protocol client.
        audit_entry inProcess = {};
        inProcess.command = "editor.quit";
        inProcess.clientId = 9999;
        fixture.server.record_command(inProcess);
        inProcess.clientId = 0;
        fixture.server.record_command(inProcess);

        REQUIRE(fixture.server.accept_hello(id, "tok-7f3a9c"));
        audit_entry raised = {};
        raised.command = "editor.quit";
        raised.clientId = id;
        fixture.server.record_command(raised);
        // flush() is what hands the records to the file, once per frame.
        fixture.server.flush();

        const std::string text = editor_test::read_text_file(log);
        CHECK(text.find("tok-7f3a9c") == std::string::npos);
        CHECK(text.find("look-51d0e2") == std::string::npos);
        const std::vector<core::json::document> records = editor_test::read_json_lines(log);
        REQUIRE(records.size() == 3);
        CHECK(records[0].root()["cmd"].as_string() == "session.hello");
        CHECK(records[0].root()["clientId"].as_u64() == id);
        CHECK(records[0].root()["transport"].as_string() == "loopback");
        CHECK(records[0].root()["access"].as_string() == "inspect");
        CHECK(records[0].root()["args"]["token"].as_string() == audit_log::WITHHELD);
        CHECK(records[0].root()["args"]["clientName"].as_string() == "agent");
        CHECK(records[1].root()["cmd"].as_string() == "entity.create");
        CHECK(records[1].root()["access"].as_string() == "inspect");
        CHECK(records[1].root()["error"].as_string() == "UNAUTHORISED");
        CHECK(records[1].root()["args"]["name"].as_string() == "my token is [token]");
        CHECK(records[2].root()["cmd"].as_string() == "editor.quit");
        CHECK(records[2].root()["access"].as_string() == "full_control");
        CHECK_FALSE(fixture.logs.contains("tok-7f3a9c"));
        CHECK_FALSE(fixture.logs.contains("look-51d0e2"));

        SUBCASE("the log follows the project, and without one nothing is recorded") {
            const testing::temp_directory other = {};
            fixture.server.set_project_root(other.path());
            fixture.server.record_command(raised);
            fixture.server.set_project_root({});
            fixture.server.record_command(raised);
            fixture.server.flush();
            CHECK(editor_test::read_json_lines(log).size() == 3);
            const std::filesystem::path moved = other.path() / ".conjure" / "ai_audit.log";
            CHECK(editor_test::read_json_lines(moved).size() == 1);
            CHECK(fixture.server.audit().file().empty());
        }
        SUBCASE("stop closes the log and leaves it on disk") {
            fixture.server.stop();
            CHECK_FALSE(fixture.server.audit().is_open());
            CHECK(editor_test::read_json_lines(log).size() == 3);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The agent count (the status bar's "Connected" and "AI port 47820, 1 client")

    TEST_CASE("protocol_server - agent_count counts TCP agents as they connect and disconnect") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(net::initialise());
        {
            event_broadcaster events = {};
            protocol_server server(events);
            CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0})));
            const u16 port = server.bound_port();
            REQUIRE(port != 0);
            CHECK(server.agent_count() == 0);
            std::optional<net::socket_handle> first = connect_agent(server);
            REQUIRE(poll_until_agents(server, 1));
            CHECK(server.client_count() == 1);
            std::optional<net::socket_handle> second = connect_agent(server);
            std::optional<net::socket_handle> third = connect_agent(server);
            REQUIRE(poll_until_agents(server, 3));
            // Every agent is a TCP client of its own.
            std::vector<u32> closed = {};
            server.take_closed(closed);
            CHECK(closed.empty());
            // They leave in any order, each one counted out as its close arrives.
            second.reset();
            REQUIRE(poll_until_agents(server, 2));
            first.reset();
            REQUIRE(poll_until_agents(server, 1));
            server.take_closed(closed);
            CHECK(closed.size() == 2);
            // The last one is still there however often the server polls.
            for (u32 poll = 0; poll < 50; ++poll) {
                std::vector<protocol_request> requests = {};
                server.poll(requests);
            }
            CHECK(server.agent_count() == 1);
            third.reset();
            REQUIRE(poll_until_agents(server, 0));
            CHECK(server.client_count() == 0);
            // Stopping the server ends every connection: it counts none.
            std::optional<net::socket_handle> late = connect_agent(server);
            REQUIRE(poll_until_agents(server, 1));
            server.stop();
            CHECK(server.agent_count() == 0);
            late.reset();
        }
        net::shutdown_sockets();
    }

    TEST_CASE("protocol_server - agent_count never counts a TCP agent refused beyond MAX_CLIENTS") {
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(net::initialise());
        {
            event_broadcaster events = {};
            protocol_server server(events);
            CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0})));
            std::vector<net::socket_handle> agents = {};
            for (usize index = 0; index < tcp_transport::MAX_CLIENTS; ++index) {
                agents.push_back(connect_agent(server));
            }
            REQUIRE(poll_until_agents(server, tcp_transport::MAX_CLIENTS));
            // One more: answered BUSY and closed by the transport, never accepted as a client.
            net::socket_handle refused = connect_socket(server.bound_port());
            std::vector<protocol_request> requests = {};
            REQUIRE(poll_until(server, requests, [&logs]() {
                return logs.contains(core::log_level::WARN, "refusing a client");
            }));
            CHECK(server.agent_count() == tcp_transport::MAX_CLIENTS);
            CHECK(server.client_count() == tcp_transport::MAX_CLIENTS);
            refused.close();
            agents.clear();
            REQUIRE(poll_until_agents(server, 0));
            server.stop();
        }
        net::shutdown_sockets();
    }

    TEST_CASE("protocol_server - a dropped TCP connection leaves the agent count") {
        // An agent that dies halfway through a request, with a reply it never read: a crashed or killed process.
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(net::initialise());
        {
            event_broadcaster events = {};
            protocol_server server(events);
            CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0})));
            std::optional<net::socket_handle> agent = connect_agent(server);
            net::socket_handle other = connect_agent(server);
            // Both session.hello requests are taken by the polls that make both clients agents.
            REQUIRE(poll_until_agents(server, 2));
            send_text(*agent, "{\"id\":1,\"cmd\":\"editor.state\"}\n");
            std::vector<protocol_request> requests = {};
            REQUIRE(poll_until(server, requests, [&requests]() {
                return !requests.empty();
            }));
            REQUIRE(requests.size() == 1);
            const u32 dropped = requests[0].clientId;
            protocol_response reply = make_ok_response(requests[0].id.root(), core::json::object({{"ok", 1}}));
            reply.clientId = dropped;
            server.send(reply);
            server.flush();
            send_text(*agent, "{\"id\":2,\"cmd\":");
            agent.reset();
            REQUIRE(poll_until_agents(server, 1));
            // The half line was never a request, and the dispatcher hears of the close.
            requests.clear();
            server.poll(requests);
            CHECK(requests.empty());
            std::vector<u32> closed = {};
            server.take_closed(closed);
            CHECK(std::find(closed.begin(), closed.end(), dropped) != closed.end());
            CHECK(server.client(dropped) == nullptr);
            server.stop();
            other.close();
        }
        net::shutdown_sockets();
    }

    TEST_CASE("protocol_server - agent_count counts the stdio agent from its first poll until its input ends") {
        event_broadcaster events = {};
        protocol_server server(events);
        std::istringstream input(R"({"id":1,"cmd":"editor.state"})" "\n");
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        // Started, the stdio client is accepted at the first poll.
        CHECK(server.agent_count() == 0);
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        CHECK(requests.size() == 1);
        CHECK(server.agent_count() == 1);
        // The end of input closes it one poll later (after the last line's reply could still go out).
        server.poll(requests);
        CHECK(server.agent_count() == 0);
        CHECK(server.client_count() == 0);
        CHECK(server.stdio_closed());
    }

    TEST_CASE("protocol_server - agent_count leaves out the in-process loopback clients") {
        server_fixture fixture = {};
        loopback_client test = fixture.connect();
        loopback_client panel = fixture.server.local_loopback().connect();
        (void) fixture.poll();
        CHECK(fixture.server.client_count() == 2);
        CHECK(fixture.server.agent_count() == 0);
        // With a stdio agent beside them, only that one counts.
        std::istringstream input = {};
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(fixture.server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        (void) fixture.poll();
        CHECK(fixture.server.client_count() == 3);
        CHECK(fixture.server.agent_count() == 1);
        test.disconnect();
        panel.disconnect();
    }

    TEST_CASE("protocol_server - a TCP client is an agent only from its valid session.hello") {
        // A connection that never says hello (a port scanner, a health probe, a stuck client) can issue no command,
        // and nothing times it out: it must not turn the status bar to "Connected". A TCP client always presents a
        // token (D23, F740), the explicit one here.
        CONJURE_TEST_REQUIRE(testing::precondition::LOOPBACK_TCP);
        testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(net::initialise());
        {
            event_broadcaster events = {};
            protocol_server server(events);
            CONJURE_REQUIRE_OK(server.set_token("secret"));
            CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<tcp_transport>(u16{0}, u16{0})));
            net::socket_handle silent = connect_socket(server.bound_port());
            std::vector<protocol_request> requests = {};
            REQUIRE(poll_until(server, requests, [&server]() {
                return server.client_count() == 1;
            }));
            for (u32 poll = 0; poll < 50; ++poll) {
                server.poll(requests);
            }
            CHECK(requests.empty());
            CHECK(server.client_count() == 1);
            CHECK(server.agent_count() == 0);

            // Its session.hello with the token makes it an agent, from the poll that accepts it.
            send_text(silent, hello_line("secret"));
            REQUIRE(poll_until(server, requests, [&requests]() {
                return !requests.empty();
            }));
            REQUIRE(requests.size() == 1);
            CHECK(requests[0].command == "session.hello");
            CHECK(server.agent_count() == 1);
            silent.close();
            REQUIRE(poll_until_agents(server, 0));
            server.stop();
        }
        net::shutdown_sockets();
    }

    TEST_CASE("protocol_server - with a token the stdio agent counts from its session.hello") {
        event_broadcaster events = {};
        protocol_server server(events);
        CONJURE_REQUIRE_OK(server.set_token("secret"));
        std::istringstream input(R"({"id":1,"cmd":"session.hello","args":{"token":"secret"}})" "\n");
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        REQUIRE(requests.size() == 1);
        CHECK(requests[0].command == "session.hello");
        CHECK(server.agent_count() == 1);
        server.poll(requests);
        CHECK(server.agent_count() == 0);
        CHECK(server.stdio_closed());
    }

    TEST_CASE("protocol_server - an agent the server disconnects stops counting at once") {
        // The server drops an agent itself after a line past the limit (or a backlog past DISCONNECT_BACKLOG_BYTES):
        // it is on its way out from that poll on, though it is closed only by a later one (here the next, which
        // finds its first request handed out), and the status bar must not show it as connected in between. Without
        // a token the agent is one from the start.
        constexpr usize LINE_LIMIT = 64;
        event_broadcaster events = {};
        protocol_server server(events);
        const std::string oversized(LINE_LIMIT * 2, 'x');
        std::istringstream input(std::string(R"({"id":1,"cmd":"editor.state"})") + "\n" + oversized + "\n");
        std::ostringstream output = {};
        std::unique_ptr<stdio_transport> stdio = std::make_unique<stdio_transport>(input, output, false, LINE_LIMIT);
        const stdio_transport *transport = stdio.get();
        CONJURE_REQUIRE_OK(server.add_transport(std::move(stdio)));
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        // Its first line was taken, its second ended the reading and the agent is on its way out. The second is not
        // answered yet: its answer is the agent's last line (#356).
        REQUIRE(requests.size() == 1);
        CHECK(requests[0].command == "editor.state");
        CHECK(output.str().find("MESSAGE_TOO_LARGE") == std::string::npos);
        const client_state *agent = server.client(transport->client_id());
        REQUIRE(agent != nullptr);
        CHECK(agent->authenticated());
        CHECK(agent->connected);
        CHECK(agent->closing);
        CHECK(server.client_count() == 1);
        CHECK(server.agent_count() == 0);
        server.poll(requests);
        // The answer to the bad line is the agent's last line, written by the poll that closes it (#356).
        CHECK(output.str().find("MESSAGE_TOO_LARGE") != std::string::npos);
        CHECK(server.client_count() == 0);
        CHECK(server.agent_count() == 0);
    }

    TEST_CASE("protocol_server - with a token a client refused at the handshake never counts") {
        // With --ai-token a first request other than session.hello is refused and the client disconnected; it never
        // said hello, so it was never an agent, before or after the transport reports it closed.
        event_broadcaster events = {};
        protocol_server server(events);
        CONJURE_REQUIRE_OK(server.set_token("secret"));
        std::istringstream input(R"({"id":1,"cmd":"editor.state"})" "\n");
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        CHECK(requests.empty());
        CHECK(output.str().find("UNAUTHORISED") != std::string::npos);
        CHECK(server.client_count() == 1);
        CHECK(server.agent_count() == 0);
        server.poll(requests);
        CHECK(server.client_count() == 0);
        CHECK(server.agent_count() == 0);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // project.open and the requests around it (code sweep F091)

    TEST_CASE("regression - requests pipelined behind project.open in one packet run on the new project") {
        // project.open is answered at once and restarts the engine after the frame. The requests the same poll read
        // after it ran on the project about to close: the scene was saved in the old project, then dropped.
        editor_test::headless_editor editor = {};
        const std::filesystem::path previous = editor.project_directory();
        const std::filesystem::path next = previous / "pipelined";
        editor_test::write_project(next, "Pipelined");
        editor.trust_project(next);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();

        const std::vector<pipelined_command> commands = {
          {"project.open", core::json::object({{"path", next.generic_string()}, {"discard", true}})},
          {"scene.new", core::json::object({{"name", "late"}, {"path", "scenes/late.scene.json"}})},
          {"entity.create", core::json::object({{"name", "made after the open"}})},
          {"scene.save", core::json::document::object()},
        };
        client.send_raw(pipelined_packet(commands));

        check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Pipelined");
        const std::filesystem::path saved = next / "assets" / "scenes" / "late.scene.json";
        REQUIRE(std::filesystem::is_regular_file(saved));
        CHECK(editor_test::read_text_file(saved).find("made after the open") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(previous / "assets" / "scenes" / "late.scene.json"));
        CHECK_FALSE(editor.ok("scene.info").root()["dirty"].as_bool(true));
    }

    TEST_CASE("regression - F091 requests held behind project.open keep their order under the per-frame cap") {
        // Two requests a frame: the open and the scene.new are polled in the first, the scene.new waits for the new
        // project, and then runs ahead of the requests polled after it, which only get the room the held ones leave.
        editor_test::headless_editor editor = {};
        const std::filesystem::path previous = editor.project_directory();
        const std::filesystem::path next = previous / "capped";
        editor_test::write_project(next, "Capped");
        editor.trust_project(next);
        editor.context().set_requests_per_frame(2);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();

        const std::vector<pipelined_command> commands = {
          {"project.open", core::json::object({{"path", next.generic_string()}, {"discard", true}})},
          {"scene.new", core::json::object({{"name", "capped"}, {"path", "scenes/capped.scene.json"}})},
          {"entity.create", core::json::object({{"name", "first after the open"}})},
          {"entity.create", core::json::object({{"name", "second after the open"}})},
          {"scene.save", core::json::document::object()},
        };
        client.send_raw(pipelined_packet(commands));

        check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Capped");
        const std::filesystem::path saved = next / "assets" / "scenes" / "capped.scene.json";
        REQUIRE(std::filesystem::is_regular_file(saved));
        const std::string text = editor_test::read_text_file(saved);
        CHECK(text.find("first after the open") != std::string::npos);
        CHECK(text.find("second after the open") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(previous / "assets" / "scenes" / "capped.scene.json"));
    }

    TEST_CASE("regression - F091 the requests held behind project.open of a client that left are dropped") {
        // The server drops the backlog of a closed client; the requests the editor holds for it go the same way, so
        // the new project never runs what nobody is left to hear the answer of.
        editor_test::headless_editor editor = {};
        const std::filesystem::path previous = editor.project_directory();
        const std::filesystem::path next = previous / "left";
        editor_test::write_project(next, "Left");
        editor.trust_project(next);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();

        const std::vector<pipelined_command> commands = {
          {"project.open", core::json::object({{"path", next.generic_string()}, {"discard", true}})},
          {"scene.new", core::json::object({{"name", "left"}, {"path", "scenes/left.scene.json"}})},
          {"scene.save", core::json::document::object()},
        };
        client.send_raw(pipelined_packet(commands));
        // One frame reads the packet and runs the open; the other two wait for the restart. The client leaves before
        // the next frame.
        editor.pump(1);
        client.disconnect();
        REQUIRE(editor_test::pump_until(editor, [&editor]() {
            return editor.context().project() != nullptr && editor.context().project()->description().name == "Left";
        }));
        editor.pump(3);

        // The new project has no startup scene, and the held scene.new never ran.
        CHECK(editor.send("scene.info").errorCode == protocol_error_code::SCENE_NOT_OPEN);
        CHECK_FALSE(std::filesystem::exists(next / "assets" / "scenes" / "left.scene.json"));
        CHECK_FALSE(std::filesystem::exists(previous / "assets" / "scenes" / "left.scene.json"));
    }

    TEST_CASE("regression - F091 editor.exec_file stops at a pending project.open, so the rest never runs on the old "
      "project") {
        // The file's project.open restarts the engine after the frame, which drops the task (CANCELLED). The task
        // used to go on in the same frame and save the file's scene in the project about to close.
        editor_test::headless_editor editor = {};
        const std::filesystem::path previous = editor.project_directory();
        const std::filesystem::path next = previous / "opened_by_file";
        editor_test::write_project(next, "Opened by file");
        editor.trust_project(next);
        const std::filesystem::path file = previous / "open_then_save.json";
        {
            std::ofstream output(file, std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << std::format(
              R"([{{"cmd":"project.open","args":{{"path":"{}","discard":true}}}},)"
              R"({{"cmd":"scene.new","args":{{"name":"filed","path":"scenes/filed.scene.json"}}}},)"
              R"({{"cmd":"scene.save","args":{{}}}}])",
              next.generic_string()
            );
        }

        const protocol_response response =
          editor.send("editor.exec_file", core::json::object({{"path", file.generic_string()}}));

        CHECK(response.errorCode == protocol_error_code::CANCELLED);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Opened by file");
        CHECK_FALSE(std::filesystem::exists(previous / "assets" / "scenes" / "filed.scene.json"));
        CHECK_FALSE(std::filesystem::exists(next / "assets" / "scenes" / "filed.scene.json"));
    }

    TEST_CASE("regression - F490 an editor.quit or project.open sent behind a project.export waits until it ended") {
        // The export ran inside its handler before it ran over frames, so what a script sent behind it never cut it
        // off.
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path output = editor.project_directory() / "exported";
        const std::filesystem::path next = editor.project_directory() / "next";
        editor_test::write_project(next, "Next");
        editor.trust_project(next);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();
        std::vector<pipelined_command> commands = {
          {"project.export", core::json::object({
            {"directory", output.generic_string()},
            {"copyRuntime", false},
            {"publishManaged", false},
          })},
        };
        const std::filesystem::path game = output / "project.json";

        SUBCASE("editor.quit") {
            commands.emplace_back("editor.quit", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            CHECK_FALSE(editor.application().is_quit_requested());
            check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
            CHECK(editor.application().is_quit_requested());
            CHECK(std::filesystem::is_regular_file(game));
        }
        SUBCASE("editor.quit, and the client leaves at once") {
            commands.emplace_back("editor.quit", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            client.disconnect();
            REQUIRE(editor_test::pump_until(editor, [&editor]() {
                return editor.application().is_quit_requested();
            }));
            CHECK(std::filesystem::is_regular_file(game));
        }
        SUBCASE("editor.quit, and the client leaves as the export ends") {
            commands.emplace_back("editor.quit", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            REQUIRE(editor_test::pump_until(editor, [&editor]() {
                return editor.context().export_cancel_flag() == nullptr;
            }));
            REQUIRE_FALSE(editor.application().is_quit_requested());
            client.disconnect();
            editor.pump(2);
            CHECK(editor.application().is_quit_requested());
            CHECK(std::filesystem::is_regular_file(game));
        }
        SUBCASE("project.open, with a request behind it that runs on the new project") {
            commands.emplace_back("project.open", core::json::object({{"path", next.generic_string()}}));
            commands.emplace_back("project.info", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            const std::vector<protocol_response> responses = pump_responses(editor, client, commands.size());
            check_answered_in_order(responses, commands);
            CHECK(responses.back().result.root()["name"].as_string() == "Next");
            CHECK(std::filesystem::is_regular_file(game));
        }
        SUBCASE("project.close, which leaves the finished export behind") {
            commands.emplace_back("project.close", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
            editor.pump(1);
            CHECK(editor.context().project() == nullptr);
            CHECK(std::filesystem::is_regular_file(game));
        }
        SUBCASE("project.cancel_export does not wait behind the quit") {
            commands.emplace_back("editor.quit", core::json::document::object());
            commands.emplace_back("project.cancel_export", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            const std::vector<protocol_response> responses = pump_responses(editor, client, commands.size());
            REQUIRE(responses.size() == 3);
            CHECK(responses[0].id.root().as_i64() == 3);
            CHECK(responses[1].id.root().as_i64() == 1);
            CHECK(responses[1].errorCode == protocol_error_code::CANCELLED);
            CHECK(responses[2].id.root().as_i64() == 2);
            CHECK(responses[2].ok);
            CHECK(editor.application().is_quit_requested());
            CHECK_FALSE(std::filesystem::exists(output));
        }
    }

    TEST_CASE("protocol_server - a client's requests wait for the imports the start put off, in their order") {
        // Before its import a source has no type, and what it uses is not known: an answer would leave it out.
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor.ok("scene.save");
        editor.context().imports().set_clock(&busy);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();
        editor_test::put_off_pictures(editor, 6);
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        std::vector<pipelined_command> commands = {};

        SUBCASE("they are answered once every asset has its type") {
            commands.emplace_back("asset.list", core::json::document::object());
            commands.emplace_back("session.ping", core::json::document::object());
            commands.emplace_back("editor.quit", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            editor.pump(2);
            CHECK(database.deferred_imports().remaining == 2);
            CHECK_FALSE(editor.application().is_quit_requested());
            const std::vector<protocol_response> responses = pump_responses(editor, client, commands.size());
            check_answered_in_order(responses, commands);
            CHECK(database.deferred_imports().remaining == 0);
            usize typed = 0;
            for (const core::json::value asset : responses.front().result.root()["assets"]) {
                const bool isPicture = asset["path"].as_string("").starts_with("assets://picture_");
                typed += static_cast<usize>(isPicture && !asset["type"].as_string("").empty());
            }
            CHECK(typed == 6);
        }
        SUBCASE("what says that the editor is there, or ends it, does not wait") {
            commands.emplace_back("session.ping", core::json::document::object());
            commands.emplace_back("editor.quit", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
            CHECK(editor.application().is_quit_requested());
            CHECK(database.deferred_imports().remaining > 0);
        }
        SUBCASE("nor does what a client needs before it can work") {
            commands.emplace_back("session.hello", core::json::document::object());
            core::json::document events = core::json::document::array();
            events.push_back("progress");
            commands.emplace_back("session.subscribe", core::json::object({{"events", events}}));
            commands.emplace_back("project.trust_state", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
            CHECK(database.deferred_imports().remaining > 0);
        }
        SUBCASE("those of a client that leaves are dropped") {
            commands.emplace_back("scene.new", core::json::object({{"name", "never"}, {"discard", true}}));
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            client.disconnect();
            editor.pump(4);
            CHECK(database.deferred_imports().remaining == 0);
            CHECK(editor.context().scene_path() == editor_test::TEST_SCENE);
        }
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("protocol_server - project.open runs while imports wait, and what its client sent behind it follows") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor.ok("scene.save");
        const std::filesystem::path next = editor.project_directory() / "next";
        editor_test::write_project(next, "Next");
        editor.context().imports().set_clock(&busy);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();
        editor_test::put_off_pictures(editor, 40);
        const std::vector<pipelined_command> commands = {
          {"project.trust", core::json::object({{"path", next.generic_string()}})},
          {"project.open", core::json::object({{"path", next.generic_string()}})},
          {"scene.new", core::json::object({{"name", "first"}, {"path", "scenes/first.scene.json"}})},
          {"entity.create", core::json::object({{"name", "of_the_client"}})},
          {"scene.save", core::json::document::object()},
        };
        client.send_raw(pipelined_packet(commands));
        editor.pump(1);
        CHECK(editor.context().project()->description().name == "Next");
        check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
        CHECK(std::filesystem::is_regular_file(next / "assets" / "scenes" / "first.scene.json"));
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("protocol_server - what a client sent while imports wait happens before an action of the person that "
      "waits too") {
        // Play and the opening of a scene used to come first: the edits then went into the running game, which Stop
        // throws away, or into the other scene.
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor.ok("scene.save");
        editor.context().imports().set_clock(&busy);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();
        editor_test::put_off_pictures(editor, 6);
        background_imports &imports = editor.context().imports();
        const auto entities = [&editor]() {
            return editor.ok("entity.find", core::json::object({{"name", "of_the_client"}})).root()["total"].as_u64();
        };
        const std::vector<pipelined_command> commands = {
          {"asset.list", core::json::document::object()},
          {"entity.create", core::json::object({{"name", "of_the_client"}})},
          {"scene.save", core::json::document::object()},
        };
        u64 found = 0;

        SUBCASE("Play") {
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            REQUIRE(imports.wait_for("Play", {}, [&]() {
                found = entities();
                (void) editor.ok("play.start");
            }));
        }
        SUBCASE("Play, asked for before the client sent them") {
            REQUIRE(imports.wait_for("Play", {}, [&]() {
                found = entities();
                (void) editor.ok("play.start");
            }));
            editor.pump(1);
            client.send_raw(pipelined_packet(commands));
        }
        SUBCASE("a scene that needs one small file") {
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            const std::optional<assets::asset_id> needed =
              editor.context().asset_database()->find_by_path("assets://picture_5.png");
            REQUIRE(needed.has_value());
            REQUIRE(imports.wait_for("Open", *needed, [&]() {
                found = entities();
                (void) editor.ok("play.start");
            }));
            // Its file would be there after the next frame, but the client's edits are not.
            editor.pump(1);
            CHECK(imports.has_waiting_action());
        }
        SUBCASE("more of them than a frame takes") {
            editor.context().set_requests_per_frame(1);
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            REQUIRE(imports.wait_for("Play", {}, [&]() {
                found = entities();
                (void) editor.ok("play.start");
            }));
        }
        check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
        REQUIRE(editor_test::pump_until(editor, [&imports]() {
            return !imports.has_waiting_action();
        }));
        CHECK(found == 1);
        CHECK_FALSE(editor.context().play().is_editing());
        (void) editor.ok("play.stop");
        CHECK(entities() == 1);
        imports.set_clock(nullptr);
    }

    TEST_CASE("protocol_server - a scene edit that waited is refused in another scene or another play session") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor.ok("scene.save");
        editor.context().imports().set_clock(&busy);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();
        editor_test::put_off_pictures(editor, 4);
        const core::json::document create = core::json::object({{"name", "of_the_client"}});
        core::json::document steps = core::json::document::array();
        steps.push_back(core::json::object({{"cmd", "entity.create"}, {"args", create}}));
        std::vector<pipelined_command> commands = {};
        const auto entities = [&editor]() {
            return editor.ok("entity.find", core::json::object({{"name", "of_the_client"}})).root()["total"].as_u64();
        };

        SUBCASE("the person opened another scene") {
            commands.emplace_back("entity.create", create);
            commands.emplace_back("editor.batch", core::json::object({{"commands", steps}}));
            commands.emplace_back("scene.save", core::json::document::object());
            commands.emplace_back("asset.list", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            const core::json::document other = core::json::object({{"name", "other"}, {"path", "scenes/o.scene.json"}});
            (void) editor.ok("scene.new", other);
            const std::vector<protocol_response> responses = pump_responses(editor, client, commands.size());
            for (usize index = 0; index < 3; ++index) {
                INFO(commands[index].first);
                CHECK(responses[index].errorCode == protocol_error_code::STALE_STATE);
                CHECK(responses[index].errorMessage.find("while the request waited") != std::string::npos);
            }
            CHECK(responses[3].ok);
            CHECK(entities() == 0);
            // Sent again, it is meant for the scene that is open now.
            CHECK(session.request("entity.create", create).ok);
        }
        SUBCASE("Play began") {
            commands.emplace_back("entity.create", create);
            client.send_raw(pipelined_packet(commands));
            editor.pump(2);
            REQUIRE_FALSE(editor.context().imports().running());
            (void) editor.ok("play.start");
            CHECK(pump_responses(editor, client, 1).front().errorCode == protocol_error_code::STALE_STATE);
            CHECK(entities() == 0);
        }
        SUBCASE("the client itself opened it: its edit is meant for that scene") {
            commands.emplace_back("asset.list", core::json::document::object());
            commands.emplace_back("scene.new", core::json::object({{"name", "own"}, {"path", "scenes/w.scene.json"}}));
            commands.emplace_back("entity.create", create);
            client.send_raw(pipelined_packet(commands));
            check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
            CHECK(entities() == 1);
        }
        SUBCASE("a play.stop that ended the person's game does not free those behind it") {
            commands.emplace_back("asset.list", core::json::document::object());
            commands.emplace_back("play.stop", core::json::document::object());
            commands.emplace_back("entity.create", create);
            client.send_raw(pipelined_packet(commands));
            editor.pump(2);
            REQUIRE_FALSE(editor.context().imports().running());
            (void) editor.ok("play.start");
            const std::vector<protocol_response> responses = pump_responses(editor, client, commands.size());
            CHECK(responses[1].ok);
            CHECK(editor.context().play().is_editing());
            CHECK(responses[2].errorCode == protocol_error_code::STALE_STATE);
            CHECK(entities() == 0);
        }
        SUBCASE("a request that is refused itself does not free those behind it") {
            // It started or closed the other scene, and the edit behind it was then taken for that scene's.
            commands.emplace_back("asset.list", core::json::document::object());
            SUBCASE("play.start") {
                commands.emplace_back("play.start", core::json::document::object());
            }
            SUBCASE("scene.close") {
                commands.emplace_back("scene.close", core::json::object({{"discard", true}}));
            }
            commands.emplace_back("entity.create", create);
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            const core::json::document other = core::json::object({{"name", "other"}, {"path", "scenes/o.scene.json"}});
            (void) editor.ok("scene.new", other);
            const std::vector<protocol_response> responses = pump_responses(editor, client, commands.size());
            CHECK(responses[1].errorCode == protocol_error_code::STALE_STATE);
            CHECK(responses[2].errorCode == protocol_error_code::STALE_STATE);
            CHECK(editor.context().play().is_editing());
            CHECK(editor.context().scene_path() == "assets://scenes/o.scene.json");
            CHECK(entities() == 0);
        }
        SUBCASE("the undo history is another scene's too") {
            core::json::document batched = core::json::document::array();
            batched.push_back(core::json::object({{"cmd", "session.ping"}, {"args", core::json::document::object()}}));
            batched.push_back(core::json::object({{"cmd", "history.clear"}, {"args", core::json::document::object()}}));
            commands.emplace_back("history.undo", core::json::document::object());
            commands.emplace_back("history.redo", core::json::document::object());
            commands.emplace_back("history.clear", core::json::document::object());
            commands.emplace_back("editor.batch", core::json::object({{"commands", batched}}));
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            const core::json::document other = core::json::object({{"name", "other"}, {"path", "scenes/o.scene.json"}});
            (void) editor.ok("scene.new", other);
            (void) editor.create_entity("of_the_person");
            const usize undoSteps = editor.context().undo().size();
            for (const protocol_response &response : pump_responses(editor, client, commands.size())) {
                INFO(commands[static_cast<usize>(response.id.root().as_i64(1)) - 1].first);
                CHECK(response.errorCode == protocol_error_code::STALE_STATE);
            }
            CHECK(editor.context().undo().size() == undoSteps);
            CHECK(
              editor.ok("entity.find", core::json::object({{"name", "of_the_person"}})).root()["total"].as_u64() == 1
            );
        }
        SUBCASE("a scene that it names is opened all the same, and its edit is meant for that one") {
            commands.emplace_back("asset.list", core::json::document::object());
            commands.emplace_back("scene.new", core::json::object({{"name", "own"}, {"path", "scenes/w.scene.json"}}));
            commands.emplace_back("entity.create", create);
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            const core::json::document other = core::json::object({{"name", "other"}, {"path", "scenes/o.scene.json"}});
            (void) editor.ok("scene.new", other);
            (void) editor.ok("scene.save");
            check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
            CHECK(editor.context().scene_path() == "assets://scenes/w.scene.json");
            CHECK(entities() == 1);
        }
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("editor.exec_file - the commands of a file that waited for the imports run in their scene and before "
      "Play") {
        // Only the file's own request counted as sent before: its commands then ran in the game, or in the scene the
        // person opened meanwhile.
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor.ok("scene.save");
        editor.context().imports().set_clock(&busy);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();
        editor_test::put_off_pictures(editor, 4);
        background_imports &imports = editor.context().imports();
        const auto entities = [&editor]() {
            return editor.ok("entity.find", core::json::object({{"name", "of_the_file"}})).root()["total"].as_u64();
        };
        const auto send_file = [&editor, &client](std::string_view text) {
            const std::filesystem::path file = editor.project_directory() / "commands.json";
            {
                std::ofstream output(file, std::ios::binary | std::ios::trunc);
                REQUIRE(output.is_open());
                output << text;
            }
            client.send_raw(pipelined_packet(std::vector<pipelined_command>{
              {"editor.exec_file", core::json::object({{"path", file.generic_string()}})},
            }));
            editor.pump(1);
            REQUIRE(editor.context().imports().running());
        };
        const core::json::document other = core::json::object({{"name", "other"}, {"path", "scenes/o.scene.json"}});
        u64 found = 0;
        const auto play = [&]() {
            found = entities();
            (void) editor.ok("play.start");
        };

        SUBCASE("Play comes after the last of them") {
            send_file(
              R"([{"cmd":"editor.wait_frames","args":{"frames":3}},)"
              R"({"cmd":"entity.create","args":{"name":"of_the_file"}}])"
            );
            REQUIRE(imports.wait_for("Play", {}, play));
            const protocol_response answer = pump_responses(editor, client, 1).front();
            CHECK(answer.result.root()["failed"].as_u64(9) == 0);
            REQUIRE(editor_test::pump_until(editor, [&imports]() {
                return !imports.has_waiting_action();
            }));
            CHECK(found == 1);
            CHECK_FALSE(editor.context().play().is_editing());
            (void) editor.ok("play.stop");
            CHECK(entities() == 1);
        }
        SUBCASE("while they take long the dialog says so, and Cancel drops Play") {
            send_file(std::format(
              R"([{{"cmd":"editor.wait_frames","args":{{"frames":{}}}}},)"
              R"({{"cmd":"entity.create","args":{{"name":"of_the_file"}}}}])",
              background_imports::QUIET_TICKS + 10
            ));
            REQUIRE(imports.wait_for("Play", {}, play));
            editor.pump(4);
            REQUIRE_FALSE(imports.running());
            CHECK(imports.has_waiting_action());
            CHECK_FALSE(imports.shown_wait().has_value());
            editor.pump(background_imports::QUIET_TICKS);
            const std::optional<import_wait_status> shown = imports.shown_wait();
            REQUIRE(shown.has_value());
            CHECK(shown->isForClients);
            imports.cancel_wait();
            CHECK(pump_responses(editor, client, 1).front().ok);
            CHECK(editor.context().play().is_editing());
            CHECK(entities() == 1);
        }
        SUBCASE("in another scene they are refused") {
            send_file(R"([{"cmd":"entity.create","args":{"name":"of_the_file"}}])");
            (void) editor.ok("scene.new", other);
            const protocol_response answer = pump_responses(editor, client, 1).front();
            CHECK(answer.result.root()["failed"].as_u64(9) == 1);
            CHECK(entities() == 0);
        }
        SUBCASE("a scene the file opens is its own") {
            send_file(
              R"([{"cmd":"scene.new","args":{"name":"own","path":"scenes/w.scene.json"}},)"
              R"({"cmd":"entity.create","args":{"name":"of_the_file"}}])"
            );
            (void) editor.ok("scene.new", other);
            (void) editor.ok("scene.save");
            const protocol_response answer = pump_responses(editor, client, 1).front();
            CHECK(answer.result.root()["failed"].as_u64(9) == 0);
            CHECK(editor.context().scene_path() == "assets://scenes/w.scene.json");
            CHECK(entities() == 1);
        }
        imports.set_clock(nullptr);
    }

    TEST_CASE("protocol_server - a scene the person opens does not wait for requests that change nothing in it") {
        // One held asset.list made it wait for the whole list.
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor.ok("scene.save");
        editor.context().imports().set_clock(&busy);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();
        editor_test::put_off_pictures(editor, 8);
        background_imports &imports = editor.context().imports();
        const std::vector<pipelined_command> commands = {{"asset.list", core::json::document::object()}};
        client.send_raw(pipelined_packet(commands));
        editor.pump(1);
        // The last of the list: pictures of one size have no order that a name could tell.
        const std::vector<assets::asset_id> listed = editor.context().asset_database()->next_deferred({.sources = 8});
        REQUIRE_FALSE(listed.empty());
        const assets::asset_id needed = listed.back();
        REQUIRE(imports.needs_imports(needed));
        bool isOpen = false;
        const auto open = [&isOpen]() {
            isOpen = true;
        };
        SUBCASE("a scene, which uses one file") {
            REQUIRE(imports.wait_for("Open", needed, open));
            editor.pump(1);
            CHECK(isOpen);
            CHECK(imports.running());
        }
        SUBCASE("Play needs the whole list either way") {
            REQUIRE(imports.wait_for("Play", {}, open));
            editor.pump(1);
            CHECK_FALSE(isOpen);
        }
        check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
        imports.set_clock(nullptr);
    }

    TEST_CASE("protocol_server - what waited for a project's imports is cancelled when another project opens") {
        // The requests ran on the new project, and answered ok.
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor.ok("scene.save");
        const std::filesystem::path previous = editor.project_directory();
        const std::filesystem::path next = previous / "next";
        editor_test::write_project(next, "Next");
        editor.trust_project(next);
        const std::string settings = editor_test::read_text_file(next / "project.cnjr");
        editor.context().imports().set_clock(&busy);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();
        editor_test::loopback_session other(editor);
        editor_test::put_off_pictures(editor, 4);
        const core::json::document open = core::json::object({{"path", next.generic_string()}});
        const std::vector<pipelined_command> commands = {
          {"scene.new", core::json::object({{"name", "left"}, {"path", "scenes/left.scene.json"}})},
          {"scene.save", core::json::document::object()},
          {"project.set_settings", core::json::object({{"settings", core::json::object({{"name", "Changed"}})}})},
        };
        const auto isNext = [&editor]() {
            return editor.context().project() != nullptr && editor.context().project()->description().name == "Next";
        };

        SUBCASE("by the person") {
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            (void) editor.ok("project.open", open);
        }
        SUBCASE("by another client") {
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            other.client().send_raw(pipelined_packet(std::vector<pipelined_command>{{"project.open", open}}));
        }
        SUBCASE("by another client, in the frame that would have run them") {
            other.client().send_raw(pipelined_packet(std::vector<pipelined_command>{
              {"asset.list", core::json::document::object()},
              {"project.open", open},
            }));
            editor.pump(1);
            client.send_raw(pipelined_packet(commands));
        }
        const std::vector<protocol_response> responses = pump_responses(editor, client, commands.size());
        for (const protocol_response &response : responses) {
            CHECK(response.errorCode == protocol_error_code::CANCELLED);
        }
        editor.pump(3);
        CHECK(isNext());
        CHECK(editor_test::read_text_file(next / "project.cnjr") == settings);
        CHECK_FALSE(std::filesystem::exists(next / "assets" / "scenes" / "left.scene.json"));
        CHECK_FALSE(std::filesystem::exists(previous / "assets" / "scenes" / "left.scene.json"));
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("protocol_server - a quit behind an export that another project cancels does not close that project") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor.ok("scene.save");
        const std::filesystem::path next = editor.project_directory() / "next";
        editor_test::write_project(next, "Next");
        editor.trust_project(next);
        const std::filesystem::path output = editor.project_directory() / "exported";
        editor.context().imports().set_clock(&busy);
        editor_test::loopback_session session(editor);
        editor_test::loopback_session other(editor);
        editor_test::put_off_pictures(editor, 4);
        // Held first, so that it runs first in the frame that releases both clients' requests.
        other.client().send_raw(pipelined_packet(std::vector<pipelined_command>{
          {"asset.list", core::json::document::object()},
          {"project.open", core::json::object({{"path", next.generic_string()}})},
        }));
        editor.pump(1);
        const std::vector<pipelined_command> commands = {
          {"project.export", core::json::object({
            {"directory", output.generic_string()},
            {"copyRuntime", false},
            {"publishManaged", false},
          })},
          {"editor.quit", core::json::document::object()},
        };
        session.client().send_raw(pipelined_packet(commands));
        for (const protocol_response &response : pump_responses(editor, session.client(), commands.size())) {
            CHECK(response.errorCode == protocol_error_code::CANCELLED);
        }
        editor.pump(3);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Next");
        CHECK_FALSE(editor.application().is_quit_requested());
        CHECK_FALSE(std::filesystem::exists(output));
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("project.export - sent while imports wait, it can be cancelled, and happens although its client leaves") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor.ok("scene.save");
        editor.context().imports().set_clock(&busy);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();
        editor_test::put_off_pictures(editor, 6);
        const std::filesystem::path output = editor.project_directory() / "exported";
        std::vector<pipelined_command> commands = {
          {"project.export", core::json::object({
            {"directory", output.generic_string()},
            {"copyRuntime", false},
            {"publishManaged", false},
          })},
        };
        const std::filesystem::path game = output / "project.json";

        SUBCASE("cancelled before it began") {
            // The cancel overtook the export, which then ran.
            commands.emplace_back("project.cancel_export", core::json::document::object());
            commands.emplace_back("asset.list", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            const std::vector<protocol_response> responses = pump_responses(editor, client, commands.size());
            CHECK(responses[0].id.root().as_i64() == 2);
            CHECK(responses[0].result.root()["cancelling"].as_bool());
            CHECK(responses[1].id.root().as_i64() == 1);
            CHECK(responses[1].errorCode == protocol_error_code::CANCELLED);
            CHECK(responses[2].ok);
            editor.pump(5);
            CHECK_FALSE(std::filesystem::exists(output));
        }
        SUBCASE("another client's cancel leaves it alone") {
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            editor_test::loopback_session other(editor);
            CHECK_FALSE(other.ok("project.cancel_export").root()["cancelling"].as_bool(true));
            check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
            CHECK(std::filesystem::is_regular_file(game));
        }
        SUBCASE("with an editor.quit behind it, and the client leaves at once") {
            commands.emplace_back("editor.quit", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            client.disconnect();
            editor.pump(1);
            CHECK_FALSE(editor.application().is_quit_requested());
            REQUIRE(editor_test::pump_until(editor, [&editor]() {
                return editor.application().is_quit_requested();
            }));
            CHECK(std::filesystem::is_regular_file(game));
        }
        SUBCASE("with edits in front of it, and the client leaves at once") {
            // The edits were dropped, and the game was exported without them.
            const core::json::document create = core::json::object({{"name", "of_the_client"}});
            commands.insert(commands.begin(), pipelined_command("scene.save", core::json::document::object()));
            commands.insert(commands.begin(), pipelined_command("entity.create", create));
            commands.emplace_back("editor.quit", core::json::document::object());
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            client.disconnect();
            REQUIRE(editor_test::pump_until(editor, [&editor]() {
                return editor.application().is_quit_requested();
            }));
            CHECK(std::filesystem::is_regular_file(game));
            const std::string saved = editor_test::read_text_file(editor_test::test_scene_file(editor));
            CHECK(saved.find("of_the_client") != std::string::npos);
        }
        SUBCASE("with a transaction in front of it that the client, which leaves, never ends") {
            // Begun after its client was gone, it stayed open for good: no undo and no other scene (F756).
            const core::json::document create = core::json::object({{"name", "of_the_client"}});
            const core::json::document group = core::json::object({{"label", "Of the client"}});
            commands.insert(commands.begin(), pipelined_command("entity.create", create));
            commands.insert(commands.begin(), pipelined_command("entity.create", create));
            commands.insert(commands.begin(), pipelined_command("editor.begin_transaction", group));
            const usize steps = editor.context().undo().size();
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            client.disconnect();
            REQUIRE(editor_test::pump_until(editor, [&game]() {
                std::error_code ignored = {};
                return std::filesystem::is_regular_file(game, ignored);
            }));
            editor.pump(5);
            CHECK_FALSE(editor.context().undo().has_open_transaction());
            REQUIRE(editor.context().undo().size() == steps + 1);
            CHECK(editor.context().undo().entries().back()->label == "Of the client");
            CHECK(editor.context().undo().entries().back()->undo.size() == 2);
            (void) editor.ok("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
        }
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("project.export - discard in a request that waited for the export drops only what its client knew of") {
        // An agent sent the export and editor.quit {discard: true} at once; what the person at the window did while
        // the export ran was dropped without a question.
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor.create_entity("known");
        const std::filesystem::path output = editor.project_directory() / "exported";
        const std::filesystem::path next = editor.project_directory() / "next";
        editor_test::write_project(next, "Next");
        editor.trust_project(next);
        editor_test::loopback_session session(editor);
        loopback_client &client = session.client();
        std::vector<pipelined_command> commands = {
          {"project.export", core::json::object({
            {"directory", output.generic_string()},
            {"copyRuntime", false},
            {"publishManaged", false},
          })},
        };
        const core::json::document discard = core::json::object({{"discard", true}});
        const core::json::document open = core::json::object({{"path", next.generic_string()}, {"discard", true}});
        const auto isKept = [&editor](std::string_view name) {
            return editor.ok("entity.find", core::json::object({{"name", name}})).root()["total"].as_u64() == 1;
        };
        const auto auditLines = [&editor](std::string_view command) {
            const std::string text =
              editor_test::read_text_file(editor.project_directory() / ".conjure" / "ai_audit.log");
            const std::string wanted = std::format(R"("cmd":"{}")", command);
            usize count = 0;
            for (usize at = text.find(wanted); at != std::string::npos; at = text.find(wanted, at + 1)) {
                ++count;
            }
            return count;
        };

        const auto checkQuitOutcome = [&editor](bool ok) {
            const auto records = editor_test::read_json_lines(editor.project_directory() / ".conjure" / "ai_audit.log");
            std::vector<core::json::value> quit = {};
            for (const auto &record : records) {
                if (record.root()["cmd"].as_string() == "editor.quit") {
                    quit.push_back(record.root());
                }
            }
            REQUIRE(quit.size() == 2);
            CHECK(quit[0]["async"].as_bool(false));
            CHECK(quit[0]["asyncId"].as_string().size() == 36);
            CHECK(quit[1]["asyncId"].as_string() == quit[0]["asyncId"].as_string());
            CHECK(quit[1]["outcome"].as_bool(false));
            CHECK(quit[1]["clientId"].as_u64() == quit[0]["clientId"].as_u64());
            CHECK(quit[1]["access"].as_string() == "full_control");
            CHECK(quit[1]["ok"].as_bool(!ok) == ok);
            CHECK(quit[1]["error"].as_string() == (ok ? "" : "INVALID_ARGS"));
        };

        SUBCASE("editor.quit is refused, and the log says why") {
            commands.emplace_back("editor.quit", discard);
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            (void) editor.create_entity("made_meanwhile");
            const std::vector<protocol_response> responses = pump_responses(editor, client, commands.size());
            CHECK(responses[0].ok);
            CHECK(responses[1].errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(responses[1].errorMessage.find("the scene was changed while the request waited") == 0);
            CHECK_FALSE(editor.application().is_quit_requested());
            CHECK(isKept("made_meanwhile"));
            CHECK(editor.log().contains(core::log_level::WARN, "waited for an export and was then refused: the scene"));
            CHECK(auditLines("editor.quit") == 2);
            checkQuitOutcome(false);
            // Sent again, it counts: whoever sends it now was told.
            CHECK(session.request("editor.quit", discard).ok);
            CHECK(editor.application().is_quit_requested());
        }
        SUBCASE("editor.quit is refused although its client has left") {
            commands.emplace_back("editor.quit", discard);
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            client.disconnect();
            (void) editor.create_entity("made_meanwhile");
            REQUIRE(editor_test::pump_until(editor, [&editor]() {
                return editor.context().export_cancel_flag() == nullptr;
            }));
            editor.pump(2);
            CHECK_FALSE(editor.application().is_quit_requested());
            CHECK(editor.log().contains(core::log_level::WARN, "waited for an export and was then refused: the scene"));
            CHECK(auditLines("editor.quit") == 2);
            checkQuitOutcome(false);
        }
        SUBCASE("project.open is refused, and a scene.new {discard} behind it as well") {
            commands.emplace_back("project.open", open);
            commands.emplace_back("scene.new", core::json::object({{"name", "other"}, {"discard", true}}));
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            (void) editor.create_entity("made_meanwhile");
            const std::vector<protocol_response> responses = pump_responses(editor, client, commands.size());
            CHECK(responses[1].errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(responses[2].errorCode == protocol_error_code::INVALID_ARGS);
            editor.pump(2);
            CHECK(editor.context().project()->description().name == "editor_test");
            CHECK(isKept("made_meanwhile"));
        }
        SUBCASE("without a change meanwhile it drops what the client knew of") {
            commands.emplace_back("project.open", open);
            client.send_raw(pipelined_packet(commands));
            check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
            editor.pump(2);
            CHECK(editor.context().project()->description().name == "Next");
        }
        SUBCASE("a change that was saved is none") {
            commands.emplace_back("editor.quit", discard);
            client.send_raw(pipelined_packet(commands));
            editor.pump(1);
            (void) editor.create_entity("made_meanwhile");
            (void) editor.ok("scene.save");
            check_answered_in_order(pump_responses(editor, client, commands.size()), commands);
            CHECK(editor.application().is_quit_requested());
            CHECK(auditLines("editor.quit") == 2);
            checkQuitOutcome(true);
        }
    }

    TEST_CASE("editor.exec_file - an editor.quit in a file that waited for an export drops no newer change") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path file = editor.project_directory() / "quit.json";
        std::string commands = R"([{"cmd":"editor.quit","args":{"discard":true}}])";
        std::shared_ptr<bool> running = nullptr;
        SUBCASE("another client's export") {
            // What a running export's task holds.
            running = std::make_shared<bool>(false);
            editor.context().set_export_cancel_flag(running);
        }
        SUBCASE("the file's own export") {
            commands = R"([{"cmd":"project.export","args":{"directory":"exported","copyRuntime":false,)"
                       R"("publishManaged":false}},{"cmd":"editor.quit","args":{"discard":true}}])";
        }
        {
            std::ofstream output(file, std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << commands;
        }
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(
          client.dispatch("editor.exec_file", core::json::object({{"path", file.generic_string()}})).has_value()
        );
        editor.pump(2);
        REQUIRE(editor.context().export_cancel_flag() != nullptr);
        (void) editor.create_entity("made_meanwhile");
        running.reset();
        const protocol_response summary = client.wait();
        CHECK(summary.result.root()["failed"].as_u64() == 1);
        CHECK_FALSE(editor.application().is_quit_requested());
        CHECK(editor.context().scene_dirty());
    }

    TEST_CASE("editor.exec_file - an editor.quit in a file waits for another client's export") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path file = editor.project_directory() / "quit.json";
        {
            std::ofstream output(file, std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << R"([{"cmd":"editor.quit"}])";
        }
        // What a running export's task holds.
        std::shared_ptr<bool> running = std::make_shared<bool>(false);
        editor.context().set_export_cancel_flag(running);
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(
          client.dispatch("editor.exec_file", core::json::object({{"path", file.generic_string()}})).has_value()
        );
        editor.pump(3);
        CHECK_FALSE(editor.application().is_quit_requested());
        CHECK_FALSE(client.reply().has_value());
        running.reset();
        editor.pump(2);
        CHECK(editor.application().is_quit_requested());
    }

    TEST_CASE("regression - F091 a project.open whose restart fails sends PROJECT_OPEN_FAILED to every client") {
        // project.open answered ok when it was accepted; the restart after the frame is what fails, and no answer is
        // left to say so. Every client hears it, the one that asked and the others.
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::filesystem::path previous = editor.project_directory();
        // project::load accepts it; the engine refuses to start over it (its cooked root does not exist).
        const std::filesystem::path broken = previous / "broken";
        editor_test::write_project(broken, "broken", R"("cooked": true, "cooked_root": "nowhere")");
        editor.trust_project(broken);
        editor_test::loopback_session asking(editor);
        editor_test::loopback_session watching(editor);
        editor.clear_events();

        std::string expected = {};
        bool asked = false;
        SUBCASE("the previous project starts again") {
            // Sent as a line rather than with loopback_session::ok, which stops reading at the response and would
            // drop a warning that arrived behind it in the same read.
            protocol_request openRequest = {};
            openRequest.id = make_id(1);
            openRequest.command = "project.open";
            openRequest.args = core::json::object({{"path", broken.generic_string()}, {"discard", true}});
            asking.client().send(serialise(openRequest));
            asked = true;
            expected = "is open again";
        }
        SUBCASE("the answer for the project was taken back before the restart") {
            CONJURE_REQUIRE_OK(editor.application().request_open_project(broken));
            const core::result<bool> revoked = editor.application().trust().revoke(broken);
            CONJURE_REQUIRE_OK(revoked);
            REQUIRE(revoked.value());
            expected = "project.open was dropped";
        }
        // Pumped until the warning reached the client that did not ask, which hears nothing else of the open.
        std::vector<std::string> watched = {};
        std::optional<protocol_response> opened = std::nullopt;
        const auto heard = [&watched, &opened](loopback_client &client) {
            for (const std::string &line : client.receive_all()) {
                const core::result<protocol_event> event = parse_event(line);
                if (!event.has_value()) {
                    core::result<protocol_response> response = parse_response(line);
                    REQUIRE_MESSAGE(response.has_value(), line);
                    opened = std::move(response).value();
                    continue;
                }
                if (event.value().name == "warning" &&
                    event.value().data.root()["code"].as_string("") == "PROJECT_OPEN_FAILED") {
                    watched.push_back(std::string(event.value().data.root()["message"].as_string("")));
                }
            }
        };
        REQUIRE(editor_test::pump_until(editor, [&]() {
            heard(asking.client());
            heard(watching.client());
            return watched.size() >= 2;
        }));
        CHECK(watched.size() == 2);
        if (asked) {
            REQUIRE(opened.has_value());
            CHECK(opened->ok);
            CHECK(opened->result.root()["pending"].as_bool());
        }
        for (const std::string &message : watched) {
            CHECK_MESSAGE(message.find(expected) != std::string::npos, message);
        }
        // The in-process client hears it too, with the project that did not open.
        const std::vector<protocol_event> local = editor.warnings("PROJECT_OPEN_FAILED");
        REQUIRE(local.size() == 1);
        CHECK(local[0].data.root()["project"].as_string() == broken.generic_string());
        CHECK_FALSE(editor.application().is_quit_requested());
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "editor_test");
    }
}
