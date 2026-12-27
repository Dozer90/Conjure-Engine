#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/protocol/loopback_transport.h"
#include "conjure/editor/ui/editor_panel.h"

#include "conjure/core/api.h"
#include "conjure/core/log.h"
#include "conjure/core/types.h"

#include <deque>
#include <string>
#include <string_view>

// The AI session panel (docs/design/04_editor.md 3.12; docs/design/04b_editor_widget_kit.md 3.16.11), drawn with the
// widget kit alone: an in-process agent session through the protocol server's loopback transport, for trying the
// protocol from inside the editor.
//
// - The tool strip holds the request field (a request line, or the shorthand "cmd {args}": "editor.state",
//   "entity.get {\"entity\":\"Camera\"}"; of any length, typed or pasted) and Send. Enter in the field sends too and
//   keeps the keyboard in it, so the next request can be typed at once. The first request connects the panel's
//   loopback client: the panel notes the token files and the audit log, then always says session.hello first, and
//   the hello carries the full-control token only when the loopback requires one (--ai-token or --ai-inspect-token
//   set one; the tokens the editor generates for its TCP port do not gate the loopback); a token never shows in the
//   transcript.
// - The transcript lists what was sent and what came back in the console's LOG look, oldest first, following its
//   newest line while it is at the bottom: each line's level (INFO; ERROR for a failed response; WARN for a warning
//   event, a log event at its own level, and the panel's own notes of a failed send or a lost connection), its kind
//   (sent, response, event, panel) and the line itself, cut with an ellipsis and whole in a tooltip; a line's context
//   menu copies it whole (Copy line), for a response too long for its row or taller than a tooltip shows. It keeps the
//   newest MAX_TRANSCRIPT_LINES.
// - The footer says whether the server runs, its port, the agents it serves (the status bar's count) and every
//   connection (this panel's and other in-process ones included), whether a token is set, and the port file agents
//   read the port from.
// - The tab shows the connected dot while an agent is connected.
// - Without a protocol server the panel says so, and the strip is disabled.

namespace conjure::editor::ui {

    /// <summary>
    /// One line of the AI session's transcript: the line itself, what it is ("sent", "response", "event", "panel":
    /// the panel's own notes) and how serious it is (log_level: ERR for a failed response, WARN for a warning event or
    /// a note of a failure, a log event's own level, INFO otherwise).
    /// </summary>
    struct transcript_line {
        std::string text = "";
        std::string_view kind = {};
        core::log_level level = core::log_level::INFO;
        std::string summaryRow = "";    // optional display only, text stays the exact line for Copy Line
    };

    class CONJURE_API ai_session_panel final : public editor_panel {
        public:
            static constexpr usize MAX_TRANSCRIPT_LINES = 500;

            /// <summary>
            /// The keys of the panel's kit widgets (tests and automation find them in the frame record): the request
            /// field (its edit's id is kit::field_id(REQUEST_KEY)), Send, the transcript and the empty state shown
            /// without a protocol server.
            /// </summary>
            static constexpr std::string_view REQUEST_KEY = "request";
            static constexpr std::string_view SEND_KEY = "send";
            static constexpr std::string_view TRANSCRIPT_KEY = "transcript";
            static constexpr std::string_view NO_SERVER_KEY = "no_server";
            static constexpr std::string_view LINE_MENU_KEY = "line_menu";      // a line's menu, under its index
            static constexpr std::string_view COPY_LINE_ITEM = "copy_line";     // its item: the line copied whole

            /// <summary>
            /// The kinds of transcript lines.
            /// </summary>
            static constexpr std::string_view SENT_KIND = "sent";
            static constexpr std::string_view RESPONSE_KIND = "response";
            static constexpr std::string_view EVENT_KIND = "event";
            static constexpr std::string_view PANEL_KIND = "panel";

        private:
            loopback_client mClient = {};
            std::deque<transcript_line> mTranscript = {};
            std::string mInput = "";
            std::string mFooterStart = "";              // the server's state, kept so steady frames reuse its memory
            std::string mFooterEnd = "";                // the port file
            u32 mSent = 0;
            bool mConnected = false;
            bool mRefocus = false;                      // Enter sent a request: the field takes the keyboard again

        public:
            ai_session_panel();
            ~ai_session_panel() override;

        public:
            void update(editor_context &context) override;

            /// <summary>
            /// The tab's connected dot while an agent is connected to the editor (the status bar's agents). The body
            /// begins at the window's edges (kit::panel_shell::set_flush): the strip and the transcript run across the
            /// panel.
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Sends one request line through the loopback client (connecting on first use).
            /// </summary>
            void send(editor_context &context, std::string_view line);

            [[nodiscard]] const std::deque<transcript_line> &transcript() const noexcept {
                return mTranscript;
            }

            [[nodiscard]] u32 sent_count() const noexcept {
                return mSent;
            }

            [[nodiscard]] bool is_connected() const noexcept {
                return mConnected;
            }

            /// <summary>
            /// A line the server sent, as the transcript shows it: a response (ERR when it failed, "ok": false), an
            /// event (WARN for a warning event, a log event at its data's level, INFO otherwise), or, for a line that
            /// is neither, a response at INFO. Pure.
            /// </summary>
            [[nodiscard]] static transcript_line classify_received(std::string text);

        private:
            void ensure_connected(editor_context &context);
            void append(transcript_line line);
            void note(std::string text, core::log_level level);
            void update_footer(editor_context &context);
    };
}
