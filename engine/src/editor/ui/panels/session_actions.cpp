#include "editor/ui/panels/session_actions.h"

#include "editor/core/commands/command_support.h"
#include "editor/ui/display_text.h"

#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/ui/panels/ai_session_panel.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/json/document.h"
#include "conjure/core/uuid.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        using core::json::document;
        using core::json::value;

        // Long replies can be megabytes. Bound the display work even for a deeply nested document.
        [[nodiscard]] std::string preview_of(std::string_view wire) {
            constexpr usize LIMIT = 4096;
            std::string out = {};
            usize depth = 0;
            bool quoted = false;
            bool escaped = false;
            const auto newline = [&]() {
                out.push_back('\n');
                out.append(std::min<usize>(depth, 16) * 2, ' ');
            };
            char previous = 0;
            for (const char ch : wire) {
                if (out.size() >= LIMIT && (static_cast<u8>(ch) & 0xC0u) != 0x80u) {
                    out += "...";
                    break;
                }
                if (quoted) {
                    out.push_back(ch);
                    quoted = escaped || ch != '"';
                    escaped = !escaped && ch == '\\';
                    continue;
                }
                if (ch == ' ' || ch == '\r' || ch == '\t' || ch == '\n') {
                    continue;
                }
                if (ch == '}' || ch == ']') {
                    if (depth > 0) {
                        --depth;
                    }
                    if (previous != '{' && previous != '[') {
                        newline();
                    }
                } else if (previous == '{' || previous == '[' || previous == ',') {
                    newline();
                }
                out.push_back(ch);
                if (ch == '{' || ch == '[') {
                    ++depth;
                } else if (ch == ':') {
                    out.push_back(' ');
                } else if (ch == '"') {
                    quoted = true;
                }
                previous = ch;
            }
            return out;
        }

        [[nodiscard]] session_payload payload(std::string_view text) {
            return {std::string(text), preview_of(text)};
        }

        [[nodiscard]] std::string file_title(std::string_view path) {
            const usize slash = path.find_last_of("/\\");
            const auto name = slash == path.npos ? path : path.substr(slash + 1);
            for (const std::string_view suffix : {".scene.json", ".prefab.json"}) {
                if (name.ends_with(suffix)) {
                    return std::string(name.substr(0, name.size() - suffix.size()));
                }
            }
            return std::string(name);
        }

        [[nodiscard]] std::string subject_name(editor_context &context, std::string_view text, bool asset) {
            const auto id = core::uuid::parse(text);
            if (!id.has_value()) {
                return asset ? file_title(text) : std::string(text);
            }
            if (asset) {
                if (auto *database = context.asset_database(); database != nullptr) {
                    const auto record = database->find(*id);
                    if (record.has_value()) {
                        return record->displayName.empty() ? file_title(record->relativePath) : record->displayName;
                    }
                }
                return "Unknown Asset";
            }
            if (context.has_scene()) {
                const auto entity = context.scene().find_guid(*id);
                if (!entity.is_null()) {
                    const auto name = context.scene().name_of(entity).view();
                    return name.empty() ? "Unnamed Entity" : std::string(name);
                }
            }
            return "Unknown Entity";
        }

        void append_part(std::string &subject, std::string_view part) {
            if (!part.empty()) {
                if (!subject.empty()) {
                    subject += " > ";
                }
                subject += part;
            }
        }

        [[nodiscard]] std::string command_subject(editor_context &context, std::string_view cmd, const value &args) {
            std::string subject = {};
            if (const auto entity = args["entity"].as_string(); !entity.empty()) {
                subject = subject_name(context, entity, false);
            } else if (const auto name = args["name"].as_string(); !name.empty()) {
                subject = subject_name(context, name, false);
            }
            const auto path = args["path"].as_string();
            const auto type = args["type"].as_string(args["component"].as_string());
            const auto asset = args["asset"].as_string(args["prefab"].as_string());
            if (cmd.starts_with("component.") && !path.empty()) {
                const auto resolved = editor::support::resolve_path(context, path);
                const auto component = resolved.has_value() ? resolved.value().path.component() :
                  path.substr(0, path.find('.'));
                append_part(subject, display::component_title(component));
                if (component.size() < path.size()) {
                    append_part(subject, display::path_title(path.substr(component.size() + 1)));
                }
            } else if (!asset.empty()) {
                append_part(subject, subject_name(context, asset, true));
                append_part(subject, display::path_title(path));
            } else if (!path.empty()) {
                append_part(subject, subject_name(context, path, true));
            } else if (!type.empty()) {
                append_part(subject, display::component_title(type));
            } else if (cmd == "asset.import") {
                append_part(subject, subject_name(context, args["source"].as_string(), true));
            }
            return subject;
        }

        [[nodiscard]] std::string request_key(const value &id) {
            return id.is_string() || id.is_integer() ? document::from_value(id).to_string() : "null";
        }

        // Compose the hover text once when an action arrives or settles, including its batch children.
        void update_details(session_action &row) {
            row.details = row.title;
            const auto append = [&](std::string_view text) {
                if (!text.empty()) {
                    row.details += ' ';
                    row.details += text;
                }
            };
            append(row.subject);
            append(row.outcome());
            append(row.failure);
            for (auto &child : row.children) {
                update_details(child);
            }
        }

        void finish_action(session_action &row, const value &reply, std::string_view text) {
            row.pending = false;
            row.received = payload(text);
            if (reply["ok"].is_bool() && !reply["ok"].as_bool()) {
                row.failure = reply["error"]["message"].as_string("Command failed");
                row.level = core::log_level::ERR;
            }
        }

        void finish_batch(session_action &row, const value &reply) {
            const auto results = reply["result"]["results"];
            const auto details = reply["error"]["details"];
            const auto failedIndex = details["failedIndex"].as_u64(row.children.size());
            const auto restored = details["batchUnchanged"];
            usize succeeded = 0;
            usize failed = 0;
            for (usize index = 0; index < row.children.size(); ++index) {
                session_action &child = row.children[index];
                child.pending = false;
                if (const auto answer = results[index]; answer.is_object()) {
                    finish_action(child, answer, document::from_value(answer).to_string());
                    if (answer["ok"].as_bool()) {
                        ++succeeded;
                    } else {
                        ++failed;
                    }
                } else if (index == failedIndex) {
                    child.failure = row.failure;
                    child.level = core::log_level::ERR;
                } else if (index < failedIndex && restored.is_bool()) {
                    if (child.mutates && !restored.as_bool()) {
                        child.failure = "Rollback unconfirmed";
                    } else {
                        child.status = child.mutates ? "Rolled back" : "Succeeded";
                    }
                } else {
                    child.status = "Not run";
                }
            }
            if (results.is_array()) {
                row.status = std::format("{} succeeded", succeeded);
                if (failed > 0) {
                    row.status += ",";
                    row.failure = std::format("{} failed", failed);
                    row.level = core::log_level::ERR;
                }
            }
        }
    }

    session_action &session_actions::append_row() {
        if (rows.size() == ai_session_panel::MAX_TRANSCRIPT_LINES) {
            rows.pop_front();
        }
        session_action &row = rows.emplace_back();
        std::array<char, core::LOG_TIME_LENGTH> stamp = {};
        (void) core::format_log_time(std::chrono::system_clock::now(), stamp);
        row.time.assign(stamp.data(), 8);
        ++revision;
        return row;
    }

    void session_actions::describe(editor_context &context, session_action &row, const value &request) {
        row.key = mNextKey++;
        row.pending = true;
        const auto cmd = request["cmd"].as_string();
        const command_descriptor *descriptor = context.registry().find(cmd);
        row.title = cmd.empty() ? "Invalid Request" : std::string(cmd);
        if (descriptor != nullptr) {
            if (!descriptor->title.empty()) {
                row.title = descriptor->title;
            }
            row.mutates = has_command_flag(*descriptor, command_flags::MUTATES);
            row.subject = command_subject(context, cmd, request["args"]);
        }
    }

    void session_actions::send(editor_context &context, std::string_view text) {
        session_action &row = append_row();
        row.sent = payload(text);
        const auto parsed = document::parse(text);
        const auto root = parsed.has_value() ? parsed.value().root() : value{};
        describe(context, row, root);
        // A rejected request (even with an otherwise valid id) gets a null id on the wire.
        const auto request = parse_request(text);
        row.requestId = request.has_value() ? request_key(request.value().id.root()) : "null";
        const auto commands = root["args"]["commands"];
        if (root["cmd"].as_string() == "editor.batch" && commands.is_array()) {
            row.children.reserve(commands.size());
            for (const auto command : commands) {
                session_action &child = row.children.emplace_back();
                describe(context, child, command);
                child.sent = payload(document::from_value(command).to_string());
            }
            const auto label = root["args"]["label"].as_string();
            row.title = label.empty() ? std::format("{} Command{} in One Step", commands.size(),
              commands.size() == 1 ? "" : "s") : std::string(label);
        }
        update_details(row);
    }

    void session_actions::receive(std::string_view text, core::log_level level) {
        const auto parsed = document::parse(text);
        const auto root = parsed.has_value() ? parsed.value().root() : value{};
        const auto event = root["event"];
        if (!event.is_string() && root["ok"].is_bool()) {
            const std::string id = request_key(root["id"]);
            for (auto &row : rows) {
                if (row.pending && row.requestId == id) {
                    finish_action(row, root, text);
                    if (!row.children.empty()) {
                        finish_batch(row, root);
                    }
                    const auto result = root["result"];
                    if (result["executed"].is_integer() && result["succeeded"].is_integer() &&
                      result["failed"].is_integer()) {
                        row.status = std::format("{} succeeded, {} run", result["succeeded"].as_u64(),
                          result["executed"].as_u64());
                        if (result["failed"].as_u64() > 0) {
                            row.failure = std::format("{} failed", result["failed"].as_u64());
                        }
                    }
                    update_details(row);
                    ++revision;
                    return;
                }
            }
        }
        session_action &row = append_row();
        row.key = mNextKey++;
        row.title = event.is_string() ? "Event" : "Unmatched Reply";
        row.level = level;
        row.subject = event.as_string();
        append_part(row.subject, root["data"]["message"].as_string());
        finish_action(row, root, text);
        update_details(row);
    }

    void session_actions::warn(std::string_view message) {
        session_action &row = append_row();
        row.key = mNextKey++;
        row.title = "Connection";
        row.failure = message;
        row.level = core::log_level::WARN;
        update_details(row);
    }

    void session_actions::disconnect() {
        for (auto &row : rows) {
            if (row.pending) {
                row.pending = false;
                row.failure = "Disconnected before reply";
                for (auto &child : row.children) {
                    child.pending = false;
                    child.status = "No reply";
                }
                update_details(row);
            }
        }
        ++revision;
    }
}
