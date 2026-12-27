#pragma once

#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/types.h"

#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    // The wire text stays intact for Copy. Only the bounded, indented preview is wrapped for the available space.
    struct session_payload {
        std::string text = {};
        std::string preview = {};
    };

    struct session_action {
        u64 key = 0;                            // unique even for repeated request ids and identical batch children
        std::string requestId = {};
        std::string time = {};
        std::string title = {};
        std::string subject = {};
        std::string status = {};
        std::string failure = {};
        std::string details = {};
        session_payload sent = {};
        session_payload received = {};
        std::vector<session_action> children = {};
        core::log_level level = core::log_level::INFO;
        bool pending = false;
        bool mutates = false;
        bool open = false;

        [[nodiscard]] std::string_view outcome() const noexcept {
            return pending ? std::string_view("Running") : std::string_view(status);
        }
    };

    // Keep completed actions with their original names. Replies settle pending rows in place, in send order for
    // repeated ids. No view into the live scene, a command descriptor or the current wire buffer survives arrival.
    class session_actions {
        public:
            std::deque<session_action> rows = {};
            u64 revision = 0;

        private:
            u64 mNextKey = 1;

        public:
            void send(editor_context &context, std::string_view text);
            void receive(std::string_view text, core::log_level level);
            void warn(std::string_view message);
            void disconnect();

        private:
            session_action &append_row();
            void describe(editor_context &context, session_action &row, const core::json::value &request);
    };
}
