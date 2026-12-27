#include "conjure/editor/ui/panels/ai_session_panel.h"

#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/protocol/protocol_server.h"

#include "conjure/core/json/document.h"
#include "conjure/core/result.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <iterator>
#include <optional>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view AI_SESSION_PANEL_STRIP_KEY = "tools";
        constexpr std::string_view REQUEST_PLACEHOLDER = "{\"id\":1,\"cmd\":\"editor.state\"} or cmd args-json";

        // The wire names of the two events whose level the transcript reads (event_broadcaster.h).
        constexpr std::string_view WARNING_EVENT = "warning";
        constexpr std::string_view LOG_EVENT = "log";

        // Only command-file summaries and batches have command counts. Cache the display line once on
        // receipt. The LOG list shows the first line and puts the full multi-line message in its tooltip.
        std::string reply_summary_row(const core::json::value &result, std::string_view text) {
            u64 succeeded = 0;
            u64 failed = 0;
            if (result["executed"].is_integer() && result["succeeded"].is_integer() && result["failed"].is_integer()) {
                succeeded = result["succeeded"].as_u64();
                failed = result["failed"].as_u64();
            } else if (result["results"].is_array() && result["count"].is_integer()) {
                for (const auto child : result["results"]) {
                    const auto ok = child["ok"];
                    if (!ok.is_bool()) {
                        return {};
                    }
                    if (ok.as_bool()) {
                        ++succeeded;
                    } else {
                        ++failed;
                    }
                }
            } else {
                return {};
            }
            return std::format("{} failed, {} succeeded, {} total\n{}", failed, succeeded, failed + succeeded, text);
        }

        /// <summary>
        /// A field of 'height' across 'area', centred in it.
        /// </summary>
        [[nodiscard]] kit::rect ai_session_panel_centred_field(const kit::rect &area, f32 height) noexcept {
            return kit::rect::at(
              math::vec2(area.min.x, kit::centre_in(area.min.y, area.height(), height)),
              math::vec2(std::max(0.0f, area.width()), height)
            );
        }
    }

    ai_session_panel::ai_session_panel() :
        editor_panel("AI session", false) {}

    ai_session_panel::~ai_session_panel() {
        if (mConnected) {
            mClient.disconnect();
        }
    }

    transcript_line ai_session_panel::classify_received(std::string text) {
        transcript_line line = {};
        line.kind = RESPONSE_KIND;
        line.level = core::log_level::INFO;
        const core::result<core::json::document> parsed = core::json::document::parse(text);
        line.text = std::move(text);
        if (!parsed.has_value() || !parsed.value().root().is_object()) {
            return line;
        }
        const core::json::value root = parsed.value().root();
        const core::json::value event = root["event"];
        if (event.is_string()) {
            line.kind = EVENT_KIND;
            if (event.as_string() == WARNING_EVENT) {
                line.level = core::log_level::WARN;
            } else if (event.as_string() == LOG_EVENT) {
                // A log event carries its record's level; OFF names no record's.
                const core::json::value level = root["data"]["level"];
                const std::optional<core::log_level> parsedLevel =
                  level.is_string() ? core::parse_log_level(level.as_string()) : std::nullopt;
                if (parsedLevel.has_value() && *parsedLevel != core::log_level::OFF) {
                    line.level = *parsedLevel;
                }
            }
            return line;
        }
        const core::json::value ok = root["ok"];
        if (ok.is_bool() && !ok.as_bool()) {
            line.level = core::log_level::ERR;
        } else if (ok.as_bool()) {
            line.summaryRow = reply_summary_row(root["result"], line.text);
        }
        return line;
    }

    void ai_session_panel::update(editor_context &context) {
        (void) context;
        if (!mConnected) {
            return;
        }
        for (std::string &received : mClient.receive_all()) {
            append(classify_received(std::move(received)));
        }
        if (!mClient.is_connected()) {
            mConnected = false;
            note("The loopback client was disconnected.", core::log_level::WARN);
        }
    }

    void ai_session_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        const protocol_server *server = context.server();
        shell.set_status_dot(server != nullptr && server->agent_count() > 0);
        shell.set_flush(true);
    }

    void ai_session_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        // A stock ImGui widget here would show the canary (04b 3.16.7): the panel draws with the kit alone.
        const kit::stock_canary_scope canary;
        protocol_server *server = context.server();
        {
            const kit::token_set &tokens = kit::require_kit().tokens();
            kit::toolbar_strip strip(AI_SESSION_PANEL_STRIP_KEY, kit::strip_size::TOOL);
            const kit::disabled_scope noServer(server == nullptr);
            // The request takes the room Send leaves; Enter sends it, as Send does, and keeps the keyboard in the
            // field for the next one (takeFocus in the frame after). A request of any length is typed or pasted whole,
            // as the stock field took it (an entity.create with several components runs past 1 KiB).
            const kit::rect room = strip.spacer();
            const kit::text_field_props field = {
              .placeholder = REQUEST_PLACEHOLDER,
              .role = kit::type_role::MONO,
              .takeFocus = mRefocus,
              .unbounded = true,
            };
            mRefocus = false;
            const kit::edit_result edit = kit::text_field(
              REQUEST_KEY,
              mInput,
              field,
              ai_session_panel_centred_field(room, tokens.px(kit::metric::ROW))
            );
            const bool clicked = kit::button(SEND_KEY, {.label = "Send", .height = kit::control_height::TINY});
            (void) kit::tooltip("Sends the request through the panel's own in-process connection");
            if ((edit.submitted || clicked) && !mInput.empty() && server != nullptr) {
                send(context, mInput);
                mInput.clear();
                mRefocus = edit.submitted;
            }
        }
        update_footer(context);
        shell.footer(mFooterStart, mFooterEnd);
        if (!shell.begin_content()) {
            return;
        }
        if (server == nullptr) {
            (void) kit::empty_state(NO_SERVER_KEY, {.text = "No protocol server in this session"});
            return;
        }
        // The console's look: the level, the kind in the category's column and the line; no time column (the lines
        // carry none), the level and kind columns resizable as the console's. The transcript follows its newest line
        // while it is at the bottom.
        const kit::list_view_props props = {
          .rows = mTranscript.size(),
          .look = kit::list_look::LOG,
          .follow = true,
          .showTime = false,
          .resizable = true,
          .persistScope = "log:ai_session",
        };
        kit::list_view lines(TRANSCRIPT_KEY, props);
        while (lines.step()) {
            for (usize index = lines.first(); index < lines.last(); ++index) {
                const transcript_line &line = mTranscript[index];
                const auto &message = line.summaryRow.empty() ? line.text : line.summaryRow;
                lines.line(index, {.category = line.kind, .message = message, .level = line.level});
                // A response longer than its row, or taller than a tooltip shows, is read whole where it is pasted:
                // the line's context menu (the line is the item submitted last) copies it.
                const kit::id_scope lineScope(static_cast<u64>(index));
                const kit::context_menu menu(LINE_MENU_KEY);
                if (menu.open() && kit::menu_item(COPY_LINE_ITEM, {.label = "Copy line"})) {
                    kit::set_clipboard_text(line.text);
                }
            }
        }
    }

    void ai_session_panel::send(editor_context &context, std::string_view line) {
        ensure_connected(context);
        if (!mConnected) {
            note("Cannot send: there is no loopback connection.", core::log_level::WARN);
            return;
        }
        std::string text = std::string(line);
        // Shorthand: "cmd {args}" becomes a request with the next id.
        if (!text.empty() && text.front() != '{') {
            const usize space = text.find(' ');
            const std::string command = text.substr(0, space);
            const std::string args = space == std::string::npos ? std::string("{}") : text.substr(space + 1);
            text = std::format(
              "{{\"id\":{},\"cmd\":\"{}\",\"args\":{}}}",
              mSent + 1,
              command,
              args.empty() ? "{}" : args
            );
        }
        mClient.send(text);
        ++mSent;
        append({.text = std::move(text), .kind = SENT_KIND, .level = core::log_level::INFO});
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void ai_session_panel::ensure_connected(editor_context &context) {
        if (mConnected) {
            return;
        }
        protocol_server *server = context.server();
        if (server == nullptr) {
            return;
        }
        // The server owns one loopback transport for every in-process client; reconnecting reuses it.
        mClient = server->local_loopback().connect();
        mConnected = true;
        note("Connected through the in-process loopback transport.", core::log_level::INFO);
        // Where the tokens are, for whoever sets up a client (a token itself is never shown), and the audit log,
        // named whether or not it exists yet: the first recorded command creates it.
        if (!server->token_file().empty()) {
            note(std::format("Token file: {}", support::utf8_from_path(server->token_file())), core::log_level::INFO);
        }
        if (!server->inspect_token_file().empty()) {
            const std::string inspectFile = support::utf8_from_path(server->inspect_token_file());
            note(std::format("Inspect-only token file: {}", inspectFile), core::log_level::INFO);
        }
        if (const std::filesystem::path auditFile = server->audit().file(); !auditFile.empty()) {
            note(std::format("Audit log: {}", support::utf8_from_path(auditFile)), core::log_level::INFO);
        }
        // The panel opens with session.hello, as every client should: the server disconnects a client whose
        // first line is not a request, and what is typed into the panel next may be anything. With --ai-token
        // or --ai-inspect-token the hello carries the full-control token (the panel runs in the editor's
        // process, so it presents the token itself: the user at the editor is not an inspect-only client);
        // the tokens the editor generates for its TCP port do not gate the in-process loopback. The token is
        // never echoed to the transcript.
        const bool presentToken = server->requires_token(transport_kind::LOOPBACK);
        core::json::document args = core::json::object({{"clientName", "AI session panel"}});
        if (presentToken) {
            args.set("token", std::string_view(server->token()));
        }
        const core::json::document hello = core::json::object({
          {"id", "ai_session_panel.hello"},
          {"cmd", "session.hello"},
          {"args", args},
        });
        mClient.send(hello.to_string());
        const std::string_view sent = presentToken ? "session.hello (token hidden)" : "session.hello";
        append({.text = std::string(sent), .kind = SENT_KIND, .level = core::log_level::INFO});
    }

    void ai_session_panel::append(transcript_line line) {
        mTranscript.push_back(std::move(line));
        while (mTranscript.size() > MAX_TRANSCRIPT_LINES) {
            mTranscript.pop_front();
        }
    }

    void ai_session_panel::note(std::string text, core::log_level level) {
        append({.text = std::move(text), .kind = PANEL_KIND, .level = level});
    }

    void ai_session_panel::update_footer(editor_context &context) {
        const protocol_server *server = context.server();
        if (server == nullptr) {
            mFooterStart.assign("No protocol server");
            mFooterEnd.clear();
            return;
        }
        // The agents are the status bar's clients; the connections add the in-process ones, this panel's included
        // ("1 agent, 2 connections"). The texts change with the counts alone, so a steady frame writes the same text
        // into the same memory.
        mFooterStart.clear();
        std::format_to(
          std::back_inserter(mFooterStart),
          "{}, port {}, ",
          server->is_running() ? "Running" : "Stopped",
          server->bound_port()
        );
        display::append_count(mFooterStart, server->agent_count(), "agent", "agents");
        mFooterStart += ", ";
        display::append_count(mFooterStart, server->client_count(), "connection", "connections");
        mFooterStart += server->token().empty() ? ", no token" : ", token set";
        mFooterEnd.clear();
        if (!server->port_file().empty()) {
            mFooterEnd.assign(support::utf8_from_path(server->port_file()));
        }
    }
}
