#include "document.h"

#include "binding_compiler.h"

#include "conjure/ui/handles.h"

#include "conjure/core/error.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <utility>

// The document reader (document.h). The rule for every form of schema 1 this build does not run yet (18.8): it is
// refused with UI_NOT_YET_SUPPORTED naming its member, never ignored; a name no schema-1 form uses is UI_SCHEMA.

namespace conjure::ui::detail {

    namespace {

        constexpr u32 DOCUMENT_MAX_DEPTH = 64;
        constexpr usize DOCUMENT_MAX_ENTRIES = PROGRAM_NONE;      // nodes, and members: indices stay below PROGRAM_NONE
        constexpr f32 DOCUMENT_LABEL_SIZE = 16.0f;

        constexpr std::array<std::string_view, 9> DOCUMENT_ROOT_MEMBERS = {
          "format", "version", "kind", "nextNodeId", "nextMemberId", "contract", "root", "bindings", "routes"
        };
        constexpr std::array<std::string_view, 26> DOCUMENT_ROOT_LATER = {
          "style", "members", "transitions", "extends", "overrides", "add", "memberOverrides", "spawns",
          "libraryPath", "navigation", "overlayLayer", "back", "closeOnBack", "exit", "defaultFocus", "aspect",
          "maxAspect", "blocksInput", "reactions", "visualStates", "timers", "profiles", "profileTransition", "script",
          "world", "prompts"
        };
        constexpr std::array<std::string_view, 3> DOCUMENT_CONTRACT_MEMBERS = {"name", "properties", "events"};
        constexpr std::array<std::string_view, 4> DOCUMENT_CONTRACT_LATER = {
          "elements", "functions", "records", "enums"
        };
        constexpr std::array<std::string_view, 7> DOCUMENT_PROPERTY_MEMBERS = {
          "id", "name", "kind", "direction", "default", "maxBytes", "notes"
        };
        constexpr std::array<std::string_view, 3> DOCUMENT_PROPERTY_LATER = {"access", "maxRows", "row"};
        constexpr std::array<std::string_view, 4> DOCUMENT_EVENT_MEMBERS = {"id", "name", "payload", "notes"};
        constexpr std::array<std::string_view, 1> DOCUMENT_EVENT_LATER = {"access"};
        constexpr std::array<std::string_view, 50> DOCUMENT_NODE_LATER = {
          "renderTransform", "clip", "opacity", "transitions", "style", "styleOverrides", "states", "nav", "a11y",
          "slice", "worldAnchor", "popup", "open", "hover", "drag", "raise", "dragSource", "dropTarget", "richText",
          "testValues", "holdRepeat", "showForInput", "focusable", "hitTest", "overflow", "marquee", "focusScope",
          "repeat", "columns", "cells", "toggleGroup", "prompts", "use", "set", "bind", "reveal", "mask", "shadow",
          "outline", "hold", "arc", "select", "primitives", "frames", "emitter", "retain", "backdrop", "parts",
          "camera", "lighting"
        };
        constexpr std::array<std::string_view, 17> DOCUMENT_TYPES_LATER = {
          "stack", "grid", "wrap", "overlay", "scroll_view", "safe_area", "split", "ring", "switcher", "scale_box",
          "text_input", "shape", "toggle", "slider", "particles", "skeleton", "model"
        };
        constexpr std::array<std::string_view, 3> DOCUMENT_LAYOUT_MEMBERS = {"x", "y", "pivot"};
        constexpr std::array<std::string_view, 3> DOCUMENT_LAYOUT_LATER = {"padding", "margin", "aspect"};
        constexpr std::array<std::string_view, 4> DOCUMENT_AXIS_MEMBERS = {"anchor", "position", "size", "insets"};
        constexpr std::array<std::string_view, 2> DOCUMENT_AXIS_LATER = {"align", "weight"};
        constexpr std::array<std::string_view, 4> DOCUMENT_SIZE_MEMBERS = {"mode", "value", "min", "max"};
        constexpr std::array<std::string_view, 4> DOCUMENT_ROUTE_MEMBERS = {"node", "on", "do", "notes"};
        constexpr std::array<std::string_view, 4> DOCUMENT_ROUTE_LATER = {"action", "phase", "prompt", "focused"};
        constexpr std::array<std::string_view, 2> DOCUMENT_EMIT_MEMBERS = {"do", "event"};
        constexpr std::array<std::string_view, 1> DOCUMENT_EMIT_LATER = {"args"};
        constexpr std::array<std::string_view, 23> DOCUMENT_ACTIONS_LATER = {
          "set", "animate", "play_transition", "call", "call_base", "focus", "play_sound", "spawn", "remove", "show",
          "push", "pop", "overlay", "hide", "back", "set_state", "override", "restore", "unbind", "script", "edit",
          "scroll_to", "expand"
        };
        constexpr std::array<std::string_view, 7> DOCUMENT_KINDS_LATER = {
          "ENUM", "LOCALISED_TEXT", "ID", "DATETIME", "ANCHOR", "RECORD", "LIST"
        };

        // The members each node type adds to the common ones.
        constexpr std::array<std::string_view, 7> DOCUMENT_PANEL_MEMBERS = {
          "id", "type", "name", "notes", "layout", "visible", "colour"
        };

        [[nodiscard]] std::string_view document_string(yyjson_val *value) noexcept {
            return {yyjson_get_str(value), yyjson_get_len(value)};
        }

        template <typename Range>
        [[nodiscard]] bool document_contains(const Range &range, std::string_view name) noexcept {
            return std::find(std::begin(range), std::end(range), name) != std::end(range);
        }

        // What a node type may hold.
        struct document_type_shape {
            node_type type = node_type::PANEL;
            bool children = false;
            bool text = false;
            bool image = false;
            bool enabled = false;
            std::array<f32, 4> colour = {};
        };

        [[nodiscard]] std::optional<document_type_shape> document_shape_of(std::string_view name) noexcept {
            if (name == "panel") {
                return document_type_shape{.type = node_type::PANEL, .children = true};
            }
            if (name == "image") {
                return document_type_shape{.type = node_type::IMAGE, .image = true, .colour = {1.0f, 1.0f, 1.0f, 1.0f}};
            }
            if (name == "label") {
                return document_type_shape{.type = node_type::LABEL, .text = true, .colour = {1.0f, 1.0f, 1.0f, 1.0f}};
            }
            if (name == "button") {
                return document_type_shape{.type = node_type::BUTTON, .children = true, .enabled = true};
            }
            return std::nullopt;
        }

        /// <summary>
        /// Reads one document into a parsed_document; every problem goes to the json_reader.
        /// </summary>
        class document_reader {
            private:
                json_reader &mReader;
                parsed_document &mOut;
                u32 mNextNodeId = DOCUMENT_ID_LIMIT;
                u32 mNextMemberId = DOCUMENT_ID_LIMIT;
                std::vector<u32> mMemberIds = {};
                std::vector<u32> mNodeIds = {};
                std::vector<std::string> mNames = {};

            public:
                document_reader(json_reader &reader, parsed_document &out) :
                    mReader(reader),
                    mOut(out) {}

            public:
                void read(yyjson_val *root);

            private:
                [[nodiscard]] bool read_header(std::span<const json_member> members);
                void read_next_ids(std::span<const json_member> members);
                void read_contract(const json_member &member);
                void read_property(yyjson_val *item, const std::string &pointer, u32 line);
                void read_event(yyjson_val *item, const std::string &pointer, u32 line);
                void read_node(yyjson_val *item, const std::string &pointer, u32 line, u16 parent, u32 depth);
                void read_layout(const json_member &member, const std::string &pointer, program_node &node);
                void read_axis(const json_member &member, const std::string &pointer, axis_placement &axis);
                void read_routes(const json_member &member);

                [[nodiscard]] std::optional<u32> read_id(
                  std::span<const json_member> members,
                  const std::string &pointer,
                  u32 line,
                  u32 limit,
                  std::vector<u32> &seen
                );
                [[nodiscard]] std::optional<std::string> read_name(
                  const json_member &member,
                  const std::string &pointer,
                  bool contractMember
                );
                [[nodiscard]] std::optional<f32> read_number(const json_member &member, const std::string &pointer);
                [[nodiscard]] std::optional<bool> read_bool(const json_member &member, const std::string &pointer);
                [[nodiscard]] std::optional<u16> find_node(u32 id) const noexcept;
        };

        /*---------------------------------------------------------------------------*/
        // The root and the header

        void document_reader::read(yyjson_val *root) {
            if (!yyjson_is_obj(root)) {
                mReader.fail("UI_SCHEMA", "", 1, "a UI document must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              root,
              "",
              DOCUMENT_ROOT_MEMBERS,
              DOCUMENT_ROOT_LATER,
              "a UI document"
            );
            if (!read_header(members)) {
                return;
            }
            if (const json_member *kind = find_member(members, "kind")) {
                if (const std::optional<std::string_view> text = mReader.read_string(*kind, "/kind")) {
                    const u32 line = mReader.line_of(kind->key, 1);
                    if (*text == "WIDGET" || *text == "MODAL" || *text == "OVERLAY") {
                        mReader.fail(
                          "UI_NOT_YET_SUPPORTED",
                          "/kind",
                          line,
                          std::format("\"kind\": \"{}\" is not supported in this version of the engine", *text)
                        );
                    } else if (*text != "SCREEN") {
                        mReader.fail(
                          "UI_SCHEMA",
                          "/kind",
                          line,
                          std::format("\"kind\" must be SCREEN, MODAL, OVERLAY or WIDGET, not '{}'", *text)
                        );
                    }
                }
            } else {
                mReader.fail("UI_SCHEMA", "/kind", 1, "a UI document needs a \"kind\"");
            }
            read_next_ids(members);
            if (const json_member *contract = find_member(members, "contract")) {
                read_contract(*contract);
            } else {
                mReader.fail("UI_SCHEMA", "/contract", 1, "a UI document needs a \"contract\"");
            }
            if (const json_member *nodes = find_member(members, "root")) {
                read_node(nodes->value, "/root", mReader.line_of(nodes->key, 1), PROGRAM_NONE, 0);
            } else {
                mReader.fail("UI_SCHEMA", "/root", 1, "a UI document needs a \"root\" node");
            }
            if (const json_member *bindings = find_member(members, "bindings")) {
                compile_bindings(mReader, *bindings, mOut.program, mOut.assets);
            } else {
                build_reverse_index(mOut.program);
            }
            if (const json_member *routes = find_member(members, "routes")) {
                read_routes(*routes);
            }
            mOut.program.contract.hash = compute_contract_hash(mOut.program.contract);
        }

        bool document_reader::read_header(std::span<const json_member> members) {
            const json_member *format = find_member(members, "format");
            const bool formatValid =
              format != nullptr && yyjson_is_str(format->value) && document_string(format->value) == DOCUMENT_FORMAT;
            if (!formatValid) {
                mReader.fail(
                  "UI_SCHEMA",
                  "/format",
                  format != nullptr ? mReader.line_of(format->key, 1) : 1,
                  std::format("a UI document's \"format\" must be \"{}\"", DOCUMENT_FORMAT)
                );
                return false;
            }
            const json_member *version = find_member(members, "version");
            if (version == nullptr || !yyjson_is_uint(version->value) || yyjson_get_uint(version->value) == 0) {
                mReader.fail(
                  "UI_SCHEMA",
                  "/version",
                  version != nullptr ? mReader.line_of(version->key, 1) : 1,
                  "a UI document needs a \"version\", a whole number from 1"
                );
                return false;
            }
            if (yyjson_get_uint(version->value) != DOCUMENT_VERSION) {
                mReader.fail(
                  "UI_UNSUPPORTED_VERSION",
                  "/version",
                  mReader.line_of(version->key, 1),
                  std::format(
                    "version {} is newer than this engine reads ({})",
                    yyjson_get_uint(version->value),
                    DOCUMENT_VERSION
                  )
                );
                return false;
            }
            return true;
        }

        void document_reader::read_next_ids(std::span<const json_member> members) {
            const auto read_next = [this, members](std::string_view name, u32 &out) {
                const std::string pointer = std::format("/{}", name);
                const json_member *member = find_member(members, name);
                if (member == nullptr) {
                    mReader.fail("UI_SCHEMA", pointer, 1, std::format("a UI document needs \"{}\"", name));
                    return;
                }
                if (!yyjson_is_uint(member->value) || yyjson_get_uint(member->value) == 0 ||
                    yyjson_get_uint(member->value) > DOCUMENT_ID_LIMIT) {
                    mReader.fail(
                      "UI_SCHEMA",
                      pointer,
                      mReader.line_of(member->key, 1),
                      std::format("\"{}\" must be a whole number from 1 to {}", name, DOCUMENT_ID_LIMIT)
                    );
                    return;
                }
                out = static_cast<u32>(yyjson_get_uint(member->value));
            };
            read_next("nextNodeId", mNextNodeId);
            read_next("nextMemberId", mNextMemberId);
        }

        std::optional<u32> document_reader::read_id(
          std::span<const json_member> members,
          const std::string &pointer,
          u32 line,
          u32 limit,
          std::vector<u32> &seen
        ) {
            const json_member *id = find_member(members, "id");
            if (id == nullptr) {
                mReader.fail("UI_SCHEMA", pointer + "/id", line, "an \"id\" is required");
                return std::nullopt;
            }
            const u32 idLine = mReader.line_of(id->key, line);
            if (!yyjson_is_uint(id->value) || yyjson_get_uint(id->value) == 0 || yyjson_get_uint(id->value) >= limit) {
                mReader.fail(
                  "UI_ID_INVALID",
                  pointer + "/id",
                  idLine,
                  limit > 1 ? std::format("an id must be a whole number from 1 to {} (below its next id)", limit - 1)
                            : std::string("no id is free: the next id is 1")
                );
                return std::nullopt;
            }
            const u32 value = static_cast<u32>(yyjson_get_uint(id->value));
            if (std::find(seen.begin(), seen.end(), value) != seen.end()) {
                mReader.fail("UI_DUPLICATE_ID", pointer + "/id", idLine, std::format("id {} is used twice", value));
                return std::nullopt;
            }
            seen.push_back(value);
            return value;
        }

        std::optional<std::string> document_reader::read_name(
          const json_member &member,
          const std::string &pointer,
          bool contractMember
        ) {
            const std::optional<std::string_view> text = mReader.read_string(member, pointer);
            if (!text) {
                return std::nullopt;
            }
            const u32 line = mReader.line_of(member.key, 1);
            if (!is_registration_name(*text)) {
                mReader.fail(
                  "UI_NAME_INVALID",
                  pointer,
                  line,
                  std::format(
                    "'{}' is not a name Game code can use: start with a letter or '_', then use letters, digits and "
                    "'_', at most 64 characters, and not a C# keyword",
                    *text
                  )
                );
                return std::nullopt;
            }
            if (contractMember && *text == mOut.program.contract.name) {
                mReader.fail(
                  "UI_MEMBER_RESERVED_NAME",
                  pointer,
                  line,
                  std::format("a member cannot take its contract's name '{}'", *text)
                );
                return std::nullopt;
            }
            if (document_contains(mNames, *text)) {
                mReader.fail("UI_DUPLICATE_NAME", pointer, line, std::format("'{}' names two things", *text));
                return std::nullopt;
            }
            mNames.emplace_back(*text);
            return std::string(*text);
        }

        std::optional<f32> document_reader::read_number(const json_member &member, const std::string &pointer) {
            const f64 value = yyjson_get_num(member.value);
            if (!yyjson_is_num(member.value) || !std::isfinite(value) ||
                std::fabs(value) > static_cast<f64>(std::numeric_limits<f32>::max())) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer,
                  mReader.line_of(member.key, 1),
                  std::format("'{}' must be a number", member.name)
                );
                return std::nullopt;
            }
            return static_cast<f32>(value);
        }

        std::optional<bool> document_reader::read_bool(const json_member &member, const std::string &pointer) {
            if (!yyjson_is_bool(member.value)) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer,
                  mReader.line_of(member.key, 1),
                  std::format("'{}' must be true or false", member.name)
                );
                return std::nullopt;
            }
            return yyjson_get_bool(member.value);
        }

        /*---------------------------------------------------------------------------*/
        // The contract

        void document_reader::read_contract(const json_member &member) {
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_obj(member.value)) {
                mReader.fail("UI_SCHEMA", "/contract", line, "\"contract\" must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              member.value,
              "/contract",
              DOCUMENT_CONTRACT_MEMBERS,
              DOCUMENT_CONTRACT_LATER,
              "a contract"
            );
            program_contract &contract = mOut.program.contract;
            if (const json_member *name = find_member(members, "name")) {
                if (const std::optional<std::string> text = read_name(*name, "/contract/name", false)) {
                    contract.name = *text;
                }
            } else {
                mReader.fail("UI_SCHEMA", "/contract/name", line, "a contract needs a \"name\"");
            }
            const auto read_list = [this, &members, line](std::string_view listName, auto readItem) {
                const json_member *list = find_member(members, listName);
                if (list == nullptr) {
                    return;
                }
                const std::string pointer = std::format("/contract/{}", listName);
                const u32 listLine = mReader.line_of(list->key, line);
                if (!yyjson_is_arr(list->value)) {
                    mReader.fail("UI_SCHEMA", pointer, listLine, std::format("\"{}\" must be an array", listName));
                    return;
                }
                usize index = 0;
                yyjson_arr_iter iterator = yyjson_arr_iter_with(list->value);
                yyjson_val *item = nullptr;
                while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                    readItem(item, std::format("{}/{}", pointer, index), listLine);
                    ++index;
                }
            };
            read_list("properties", [this](yyjson_val *item, const std::string &pointer, u32 itemLine) {
                read_property(item, pointer, itemLine);
            });
            read_list("events", [this](yyjson_val *item, const std::string &pointer, u32 itemLine) {
                read_event(item, pointer, itemLine);
            });
            if (contract.properties.size() + contract.events.size() > DOCUMENT_MAX_ENTRIES - 1) {
                mReader.fail(
                  "UI_SCHEMA",
                  "/contract",
                  line,
                  std::format("a contract holds at most {} members", DOCUMENT_MAX_ENTRIES - 1)
                );
            }
            const auto by_id = [](const auto &left, const auto &right) { return left.id < right.id; };
            std::stable_sort(contract.properties.begin(), contract.properties.end(), by_id);
            std::stable_sort(contract.events.begin(), contract.events.end(), by_id);
        }

        void document_reader::read_property(yyjson_val *item, const std::string &pointer, u32 line) {
            if (!yyjson_is_obj(item)) {
                mReader.fail("UI_SCHEMA", pointer, line, "a property must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              item,
              pointer,
              DOCUMENT_PROPERTY_MEMBERS,
              DOCUMENT_PROPERTY_LATER,
              "a property"
            );
            if (!members.empty()) {
                line = mReader.line_of(members.front().key, line);
            }
            program_property property = {};
            bool valid = true;
            if (const std::optional<u32> id = read_id(members, pointer, line, mNextMemberId, mMemberIds)) {
                property.id = *id;
            } else {
                valid = false;
            }
            if (const json_member *name = find_member(members, "name")) {
                if (std::optional<std::string> text = read_name(*name, pointer + "/name", true)) {
                    property.name = std::move(*text);
                } else {
                    valid = false;
                }
            } else {
                mReader.fail("UI_SCHEMA", pointer + "/name", line, "a property needs a \"name\"");
                valid = false;
            }

            const json_member *kind = find_member(members, "kind");
            std::optional<program_kind> parsedKind = std::nullopt;
            if (kind == nullptr) {
                mReader.fail("UI_SCHEMA", pointer + "/kind", line, "a property needs a \"kind\"");
            } else if (const std::optional<std::string_view> text = mReader.read_string(*kind, pointer + "/kind")) {
                for (const program_kind candidate : {program_kind::BOOL, program_kind::INT, program_kind::FLOAT,
                                                     program_kind::COLOUR, program_kind::STRING, program_kind::ASSET}) {
                    if (program_kind_name(candidate) == *text) {
                        parsedKind = candidate;
                    }
                }
                if (!parsedKind) {
                    const bool later = document_contains(DOCUMENT_KINDS_LATER, *text);
                    mReader.fail(
                      later ? "UI_NOT_YET_SUPPORTED" : "UI_SCHEMA",
                      pointer + "/kind",
                      mReader.line_of(kind->key, line),
                      later ? std::format("the kind {} is not supported in this version of the engine", *text)
                            : std::format("'{}' is not a value kind", *text)
                    );
                }
            }
            if (!parsedKind) {
                return;
            }
            property.kind = *parsedKind;

            if (const json_member *direction = find_member(members, "direction")) {
                const std::optional<std::string_view> text = mReader.read_string(*direction, pointer + "/direction");
                if (text) {
                    if (*text == "in") {
                        property.direction = program_direction::INPUT;
                    } else if (*text == "out") {
                        property.direction = program_direction::OUTPUT;
                    } else if (*text != "shared") {
                        mReader.fail(
                          "UI_SCHEMA",
                          pointer + "/direction",
                          mReader.line_of(direction->key, line),
                          std::format("\"direction\" must be \"in\", \"out\" or \"shared\", not '{}'", *text)
                        );
                        valid = false;
                    }
                } else {
                    valid = false;
                }
            }

            if (property.kind == program_kind::STRING) {
                property.maxBytes = PROGRAM_STRING_CAPACITY;
            }
            if (const json_member *maxBytes = find_member(members, "maxBytes")) {
                const u32 maxLine = mReader.line_of(maxBytes->key, line);
                if (property.kind != program_kind::STRING) {
                    mReader.fail("UI_SCHEMA", pointer + "/maxBytes", maxLine, "\"maxBytes\" belongs to a STRING");
                    valid = false;
                } else if (!yyjson_is_uint(maxBytes->value) || yyjson_get_uint(maxBytes->value) == 0 ||
                           yyjson_get_uint(maxBytes->value) > PROGRAM_STRING_MAX_BYTES) {
                    mReader.fail(
                      "UI_SCHEMA",
                      pointer + "/maxBytes",
                      maxLine,
                      std::format("\"maxBytes\" must be a whole number from 1 to {}", PROGRAM_STRING_MAX_BYTES)
                    );
                    valid = false;
                } else {
                    property.maxBytes = static_cast<u32>(yyjson_get_uint(maxBytes->value));
                }
            }

            if (const json_member *defaultValue = find_member(members, "default")) {
                std::optional<program_value> value = read_literal(
                  mReader,
                  defaultValue->value,
                  property.kind,
                  property.maxBytes,
                  pointer + "/default",
                  mReader.line_of(defaultValue->key, line),
                  mOut.assets
                );
                if (value) {
                    property.defaultValue = std::move(*value);
                } else {
                    valid = false;
                }
            } else {
                mReader.fail("UI_SCHEMA", pointer + "/default", line, "every property needs a \"default\"");
                valid = false;
            }
            if (valid) {
                mOut.program.contract.properties.push_back(std::move(property));
            }
        }

        void document_reader::read_event(yyjson_val *item, const std::string &pointer, u32 line) {
            if (!yyjson_is_obj(item)) {
                mReader.fail("UI_SCHEMA", pointer, line, "an event must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              item,
              pointer,
              DOCUMENT_EVENT_MEMBERS,
              DOCUMENT_EVENT_LATER,
              "an event"
            );
            if (!members.empty()) {
                line = mReader.line_of(members.front().key, line);
            }
            program_event event = {};
            bool valid = true;
            if (const std::optional<u32> id = read_id(members, pointer, line, mNextMemberId, mMemberIds)) {
                event.id = *id;
            } else {
                valid = false;
            }
            if (const json_member *name = find_member(members, "name")) {
                if (std::optional<std::string> text = read_name(*name, pointer + "/name", true)) {
                    event.name = std::move(*text);
                } else {
                    valid = false;
                }
            } else {
                mReader.fail("UI_SCHEMA", pointer + "/name", line, "an event needs a \"name\"");
                valid = false;
            }
            if (const json_member *payload = find_member(members, "payload")) {
                const u32 payloadLine = mReader.line_of(payload->key, line);
                if (!yyjson_is_arr(payload->value)) {
                    mReader.fail("UI_SCHEMA", pointer + "/payload", payloadLine, "\"payload\" must be an array");
                    valid = false;
                } else if (yyjson_arr_size(payload->value) != 0) {
                    mReader.fail(
                      "UI_NOT_YET_SUPPORTED",
                      pointer + "/payload",
                      payloadLine,
                      "event payload fields are not supported in this version of the engine"
                    );
                    valid = false;
                }
            }
            if (valid) {
                mOut.program.contract.events.push_back(std::move(event));
            }
        }

        /*---------------------------------------------------------------------------*/
        // Nodes and their layout

        void document_reader::read_node(yyjson_val *item, const std::string &pointer, u32 line, u16 parent, u32 depth) {
            if (!yyjson_is_obj(item)) {
                mReader.fail("UI_SCHEMA", pointer, line, "a node must be a JSON object");
                return;
            }
            if (depth >= DOCUMENT_MAX_DEPTH || mOut.program.nodes.size() >= DOCUMENT_MAX_ENTRIES - 1) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer,
                  line,
                  std::format(
                    "a document holds at most {} nodes, nested at most {} deep",
                    DOCUMENT_MAX_ENTRIES - 1,
                    DOCUMENT_MAX_DEPTH
                  )
                );
                return;
            }

            // The type first: it decides which members are known.
            std::optional<document_type_shape> shape = std::nullopt;
            yyjson_val *typeValue = yyjson_obj_get(item, "type");
            if (typeValue == nullptr) {
                const bool use = yyjson_obj_get(item, "use") != nullptr;
                mReader.fail(
                  use ? "UI_NOT_YET_SUPPORTED" : "UI_SCHEMA",
                  pointer + (use ? "/use" : "/type"),
                  line,
                  use ? "nested widgets are not supported in this version of the engine" : "a node needs a \"type\""
                );
                return;
            }
            const u32 typeLine = mReader.line_of(typeValue, line);
            if (!yyjson_is_str(typeValue)) {
                mReader.fail("UI_SCHEMA", pointer + "/type", typeLine, "\"type\" must be a string");
                return;
            }
            const std::string_view typeName = document_string(typeValue);
            shape = document_shape_of(typeName);
            if (!shape) {
                const bool later = document_contains(DOCUMENT_TYPES_LATER, typeName);
                mReader.fail(
                  later ? "UI_NOT_YET_SUPPORTED" : "UI_SCHEMA",
                  pointer + "/type",
                  typeLine,
                  later ? std::format("the type '{}' is not supported in this version of the engine", typeName)
                        : std::format("'{}' is not an element type", typeName)
                );
                return;
            }

            std::vector<std::string_view> known(DOCUMENT_PANEL_MEMBERS.begin(), DOCUMENT_PANEL_MEMBERS.end());
            if (shape->children) {
                known.emplace_back("children");
            }
            if (shape->text) {
                known.insert(known.end(), {"text", "font", "size"});
            }
            if (shape->image) {
                known.emplace_back("image");
            }
            if (shape->enabled) {
                known.emplace_back("enabled");
            }
            const std::string where = std::format("a node of type '{}'", typeName);
            const std::vector<json_member> members = mReader.members(item, pointer, known, DOCUMENT_NODE_LATER, where);

            program_node node = {};
            node.type = shape->type;
            node.parent = parent;
            node.colour = shape->colour;
            node.size = shape->text ? DOCUMENT_LABEL_SIZE : 0.0f;
            node.image.kind = program_kind::ASSET;
            node.font.kind = program_kind::ASSET;
            if (const std::optional<u32> id = read_id(members, pointer, line, mNextNodeId, mNodeIds)) {
                node.id = *id;
            }
            if (const json_member *name = find_member(members, "name")) {
                if (std::optional<std::string> text = read_name(*name, pointer + "/name", false)) {
                    node.name = std::move(*text);
                }
            }
            if (const json_member *layout = find_member(members, "layout")) {
                read_layout(*layout, pointer + "/layout", node);
            }
            if (const json_member *visible = find_member(members, "visible")) {
                node.visible = read_bool(*visible, pointer + "/visible").value_or(true);
            }
            if (const json_member *enabled = find_member(members, "enabled")) {
                node.enabled = read_bool(*enabled, pointer + "/enabled").value_or(true);
            }
            if (const json_member *colour = find_member(members, "colour")) {
                const std::optional<program_value> value = read_literal(
                  mReader,
                  colour->value,
                  program_kind::COLOUR,
                  0,
                  pointer + "/colour",
                  mReader.line_of(colour->key, line),
                  mOut.assets
                );
                if (value) {
                    node.colour = value->numbers;
                }
            }
            if (const json_member *text = find_member(members, "text")) {
                const std::optional<program_value> value = read_literal(
                  mReader,
                  text->value,
                  program_kind::STRING,
                  PROGRAM_STRING_MAX_BYTES,
                  pointer + "/text",
                  mReader.line_of(text->key, line),
                  mOut.assets
                );
                if (value) {
                    node.text = value->text;
                }
            }
            if (const json_member *size = find_member(members, "size")) {
                const std::optional<f32> value = read_number(*size, pointer + "/size");
                if (value && *value > 0.0f) {
                    node.size = *value;
                } else if (value) {
                    mReader.fail(
                      "UI_SCHEMA",
                      pointer + "/size",
                      mReader.line_of(size->key, line),
                      "\"size\" must be above 0"
                    );
                }
            }
            using asset_member = std::pair<std::string_view, program_value *>;
            const std::array<asset_member, 2> assetMembers = {
              asset_member{"image", &node.image}, asset_member{"font", &node.font}
            };
            for (const auto &[memberName, target] : assetMembers) {
                const json_member *member = find_member(members, memberName);
                if (member == nullptr) {
                    continue;
                }
                std::optional<program_value> value = read_literal(
                  mReader,
                  member->value,
                  program_kind::ASSET,
                  0,
                  pointer + "/" + std::string(memberName),
                  mReader.line_of(member->key, line),
                  mOut.assets
                );
                if (value) {
                    *target = std::move(*value);
                }
            }

            const u16 index = static_cast<u16>(mOut.program.nodes.size());
            if (node.type == node_type::LABEL) {
                mOut.program.textNodes.push_back(program_text_node{
                  .nodeId = node.id,
                  .source = node.font.text.empty() ? program_family_source::NONE : program_family_source::LITERAL,
                });
            }
            if (parent != PROGRAM_NONE) {
                // Link as the parent's last child.
                u16 *link = &mOut.program.nodes[parent].firstChild;
                while (*link != PROGRAM_NONE) {
                    link = &mOut.program.nodes[*link].nextSibling;
                }
                *link = index;
            }
            mOut.program.nodes.push_back(std::move(node));

            if (const json_member *children = find_member(members, "children")) {
                const u32 childrenLine = mReader.line_of(children->key, line);
                if (!yyjson_is_arr(children->value)) {
                    mReader.fail("UI_SCHEMA", pointer + "/children", childrenLine, "\"children\" must be an array");
                    return;
                }
                usize childIndex = 0;
                yyjson_arr_iter iterator = yyjson_arr_iter_with(children->value);
                yyjson_val *child = nullptr;
                while ((child = yyjson_arr_iter_next(&iterator)) != nullptr) {
                    const std::string childPointer = std::format("{}/children/{}", pointer, childIndex);
                    read_node(child, childPointer, childrenLine, index, depth + 1);
                    ++childIndex;
                }
            }
        }

        void document_reader::read_layout(const json_member &member, const std::string &pointer, program_node &node) {
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_obj(member.value)) {
                mReader.fail("UI_SCHEMA", pointer, line, "\"layout\" must be a JSON object");
                return;
            }
            const std::vector<json_member> members = mReader.members(
              member.value,
              pointer,
              DOCUMENT_LAYOUT_MEMBERS,
              DOCUMENT_LAYOUT_LATER,
              "a layout"
            );
            if (const json_member *x = find_member(members, "x")) {
                read_axis(*x, pointer + "/x", node.x);
            }
            if (const json_member *y = find_member(members, "y")) {
                read_axis(*y, pointer + "/y", node.y);
            }
            if (const json_member *pivot = find_member(members, "pivot")) {
                const u32 pivotLine = mReader.line_of(pivot->key, line);
                const bool pair = yyjson_is_arr(pivot->value) && yyjson_arr_size(pivot->value) == 2 &&
                  yyjson_is_num(yyjson_arr_get(pivot->value, 0)) && yyjson_is_num(yyjson_arr_get(pivot->value, 1));
                if (!pair) {
                    mReader.fail("UI_SCHEMA", pointer + "/pivot", pivotLine, "\"pivot\" must be [x, y]");
                    return;
                }
                for (usize axis = 0; axis < 2; ++axis) {
                    const f64 value = yyjson_get_num(yyjson_arr_get(pivot->value, axis));
                    if (!(value >= 0.0 && value <= 1.0)) {
                        mReader.fail("UI_LAYOUT_INVALID", pointer + "/pivot", pivotLine, "a pivot is from 0 to 1");
                        return;
                    }
                    node.pivot[axis] = static_cast<f32>(value);
                }
            }
        }

        void document_reader::read_axis(const json_member &member, const std::string &pointer, axis_placement &axis) {
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_obj(member.value)) {
                mReader.fail("UI_SCHEMA", pointer, line, std::format("\"{}\" must be a JSON object", member.name));
                return;
            }
            const std::vector<json_member> members = mReader.members(
              member.value,
              pointer,
              DOCUMENT_AXIS_MEMBERS,
              DOCUMENT_AXIS_LATER,
              "a layout axis"
            );
            const json_member *anchor = find_member(members, "anchor");
            if (anchor == nullptr) {
                mReader.fail("UI_SCHEMA", pointer + "/anchor", line, "a layout axis needs an \"anchor\"");
                return;
            }
            const u32 anchorLine = mReader.line_of(anchor->key, line);
            const auto in_unit = [](yyjson_val *value) {
                return yyjson_is_num(value) && yyjson_get_num(value) >= 0.0 && yyjson_get_num(value) <= 1.0;
            };
            if (yyjson_is_num(anchor->value)) {
                if (!in_unit(anchor->value)) {
                    mReader.fail("UI_LAYOUT_INVALID", pointer + "/anchor", anchorLine, "an anchor is from 0 to 1");
                    return;
                }
                axis.placement = axis_placement::mode::POINT;
                axis.anchor = static_cast<f32>(yyjson_get_num(anchor->value));
            } else if (yyjson_is_arr(anchor->value) && yyjson_arr_size(anchor->value) == 2) {
                yyjson_val *start = yyjson_arr_get(anchor->value, 0);
                yyjson_val *end = yyjson_arr_get(anchor->value, 1);
                if (!in_unit(start) || !in_unit(end) || !(yyjson_get_num(start) < yyjson_get_num(end))) {
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      pointer + "/anchor",
                      anchorLine,
                      "a stretch anchor is [start, end] with 0 <= start < end <= 1"
                    );
                    return;
                }
                axis.placement = axis_placement::mode::STRETCH;
                axis.anchor = static_cast<f32>(yyjson_get_num(start));
                axis.anchorEnd = static_cast<f32>(yyjson_get_num(end));
            } else {
                mReader.fail("UI_SCHEMA", pointer + "/anchor", anchorLine, "an anchor is a number or [start, end]");
                return;
            }
            const bool point = axis.placement == axis_placement::mode::POINT;

            if (const json_member *position = find_member(members, "position")) {
                if (!point) {
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      pointer + "/position",
                      mReader.line_of(position->key, line),
                      "a stretch axis is placed by \"insets\", not \"position\""
                    );
                } else if (const std::optional<f32> value = read_number(*position, pointer + "/position")) {
                    axis.position = *value;
                }
            }
            if (const json_member *insets = find_member(members, "insets")) {
                const u32 insetsLine = mReader.line_of(insets->key, line);
                const bool pair = yyjson_is_arr(insets->value) && yyjson_arr_size(insets->value) == 2 &&
                  yyjson_is_num(yyjson_arr_get(insets->value, 0)) && yyjson_is_num(yyjson_arr_get(insets->value, 1));
                if (point) {
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      pointer + "/insets",
                      insetsLine,
                      "a point axis is placed by \"position\", not \"insets\""
                    );
                } else if (!pair) {
                    mReader.fail("UI_SCHEMA", pointer + "/insets", insetsLine, "\"insets\" must be [start, end]");
                } else {
                    axis.insetStart = static_cast<f32>(yyjson_get_num(yyjson_arr_get(insets->value, 0)));
                    axis.insetEnd = static_cast<f32>(yyjson_get_num(yyjson_arr_get(insets->value, 1)));
                }
            }
            const json_member *size = find_member(members, "size");
            if (size == nullptr) {
                return;
            }
            const u32 sizeLine = mReader.line_of(size->key, line);
            if (!yyjson_is_obj(size->value)) {
                mReader.fail("UI_SCHEMA", pointer + "/size", sizeLine, "\"size\" must be a JSON object");
                return;
            }
            const std::string sizePointer = pointer + "/size";
            const std::vector<json_member> sizeMembers = mReader.members(
              size->value,
              sizePointer,
              DOCUMENT_SIZE_MEMBERS,
              {},
              "a size"
            );
            if (const json_member *mode = find_member(sizeMembers, "mode")) {
                const u32 modeLine = mReader.line_of(mode->key, sizeLine);
                if (const std::optional<std::string_view> text = mReader.read_string(*mode, sizePointer + "/mode")) {
                    if (!point) {
                        mReader.fail(
                          "UI_LAYOUT_INVALID",
                          sizePointer + "/mode",
                          modeLine,
                          "a stretch axis takes its size from its parent: only \"min\" and \"max\" apply"
                        );
                    } else if (*text == "FIXED") {
                        axis.size = axis_placement::size_mode::FIXED;
                    } else if (*text == "FILL") {
                        mReader.fail(
                          "UI_LAYOUT_INVALID",
                          sizePointer + "/mode",
                          modeLine,
                          "FILL shares a container's space; an anchored axis is FIXED or FIT"
                        );
                    } else if (*text != "FIT") {
                        mReader.fail(
                          "UI_SCHEMA",
                          sizePointer + "/mode",
                          modeLine,
                          std::format("\"mode\" must be FIXED or FIT, not '{}'", *text)
                        );
                    }
                }
            }
            constexpr std::array<std::string_view, 3> sizeFields = {"value", "min", "max"};
            for (const std::string_view field : sizeFields) {
                const json_member *entry = find_member(sizeMembers, field);
                if (entry == nullptr) {
                    continue;
                }
                const std::string fieldPointer = std::format("{}/{}", sizePointer, field);
                const std::optional<f32> value = read_number(*entry, fieldPointer);
                if (!value) {
                    continue;
                }
                if (*value < 0.0f) {
                    mReader.fail(
                      "UI_LAYOUT_INVALID",
                      fieldPointer,
                      mReader.line_of(entry->key, sizeLine),
                      "a size is 0 or more"
                    );
                } else if (field == "value") {
                    axis.sizeValue = *value;
                } else if (field == "min") {
                    axis.sizeMin = *value;
                } else {
                    axis.sizeMax = *value;
                }
            }
            if (axis.size == axis_placement::size_mode::FIXED && find_member(sizeMembers, "value") == nullptr) {
                mReader.fail("UI_SCHEMA", sizePointer + "/value", sizeLine, "a FIXED size needs a \"value\"");
            }
            if (axis.size != axis_placement::size_mode::FIXED && find_member(sizeMembers, "value") != nullptr) {
                mReader.fail(
                  "UI_LAYOUT_INVALID",
                  sizePointer + "/value",
                  sizeLine,
                  "only a FIXED size has a \"value\""
                );
            }
            if (axis.sizeMin > axis.sizeMax) {
                mReader.fail("UI_LAYOUT_INVALID", sizePointer, sizeLine, "\"min\" is above \"max\"");
            }
        }

        std::optional<u16> document_reader::find_node(u32 id) const noexcept {
            const std::vector<program_node> &nodes = mOut.program.nodes;
            for (usize index = 0; index < nodes.size(); ++index) {
                if (nodes[index].id == id) {
                    return static_cast<u16>(index);
                }
            }
            return std::nullopt;
        }

        /*---------------------------------------------------------------------------*/
        // Routes

        void document_reader::read_routes(const json_member &member) {
            const u32 line = mReader.line_of(member.key, 1);
            if (!yyjson_is_arr(member.value)) {
                mReader.fail("UI_SCHEMA", "/routes", line, "\"routes\" must be an array");
                return;
            }
            usize index = 0;
            yyjson_arr_iter iterator = yyjson_arr_iter_with(member.value);
            yyjson_val *item = nullptr;
            while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
                const std::string pointer = std::format("/routes/{}", index++);
                if (!yyjson_is_obj(item)) {
                    mReader.fail("UI_SCHEMA", pointer, line, "a route must be a JSON object");
                    continue;
                }
                const std::vector<json_member> members = mReader.members(
                  item,
                  pointer,
                  DOCUMENT_ROUTE_MEMBERS,
                  DOCUMENT_ROUTE_LATER,
                  "a route"
                );
                const u32 routeLine = members.empty() ? line : mReader.line_of(members.front().key, line);
                program_route route = {};
                bool valid = true;

                const json_member *node = find_member(members, "node");
                if (node == nullptr) {
                    // A route on a UI action ("action") is reported as not supported by members().
                    if (yyjson_obj_get(item, "action") == nullptr) {
                        mReader.fail("UI_SCHEMA", pointer + "/node", routeLine, "a route needs a \"node\"");
                    }
                    continue;
                }
                const u32 nodeLine = mReader.line_of(node->key, routeLine);
                const bool nodeIdValid =
                  yyjson_is_uint(node->value) && yyjson_get_uint(node->value) < DOCUMENT_ID_LIMIT;
                const std::optional<u16> nodeIndex = nodeIdValid
                  ? find_node(static_cast<u32>(yyjson_get_uint(node->value)))
                  : std::nullopt;
                if (!yyjson_is_uint(node->value)) {
                    mReader.fail("UI_SCHEMA", pointer + "/node", nodeLine, "\"node\" must be a node id");
                    valid = false;
                } else if (!nodeIndex) {
                    mReader.fail(
                      "UI_UNKNOWN_NODE",
                      pointer + "/node",
                      nodeLine,
                      "\"node\" names no node of the document"
                    );
                    valid = false;
                } else if (mOut.program.nodes[*nodeIndex].type != node_type::BUTTON) {
                    mReader.fail("UI_ROUTE_INVALID", pointer + "/node", nodeLine, "only a button raises \"clicked\"");
                    valid = false;
                } else {
                    route.node = *nodeIndex;
                }

                const json_member *on = find_member(members, "on");
                if (on == nullptr) {
                    mReader.fail("UI_SCHEMA", pointer + "/on", routeLine, "a route needs \"on\"");
                    valid = false;
                } else if (const std::optional<std::string_view> text = mReader.read_string(*on, pointer + "/on")) {
                    if (*text != "clicked") {
                        mReader.fail(
                          "UI_NOT_YET_SUPPORTED",
                          pointer + "/on",
                          mReader.line_of(on->key, routeLine),
                          std::format("the event '{}' is not supported in this version of the engine", *text)
                        );
                        valid = false;
                    }
                } else {
                    valid = false;
                }

                const json_member *actions = find_member(members, "do");
                if (actions == nullptr || !yyjson_is_arr(actions->value)) {
                    mReader.fail(
                      "UI_SCHEMA",
                      pointer + "/do",
                      actions != nullptr ? mReader.line_of(actions->key, routeLine) : routeLine,
                      "a route needs \"do\", an array of actions"
                    );
                    continue;
                }
                const u32 actionsLine = mReader.line_of(actions->key, routeLine);
                usize actionIndex = 0;
                yyjson_arr_iter actionIterator = yyjson_arr_iter_with(actions->value);
                yyjson_val *action = nullptr;
                while ((action = yyjson_arr_iter_next(&actionIterator)) != nullptr) {
                    const std::string actionPointer = std::format("{}/do/{}", pointer, actionIndex++);
                    yyjson_val *op = yyjson_is_obj(action) ? yyjson_obj_get(action, "do") : nullptr;
                    if (op == nullptr || !yyjson_is_str(op)) {
                        mReader.fail("UI_SCHEMA", actionPointer, actionsLine, "an action is an object with \"do\"");
                        valid = false;
                        continue;
                    }
                    const std::string_view opName = document_string(op);
                    const u32 opLine = mReader.line_of(op, actionsLine);
                    if (opName != "emit") {
                        const bool later = document_contains(DOCUMENT_ACTIONS_LATER, opName);
                        mReader.fail(
                          later ? "UI_NOT_YET_SUPPORTED" : "UI_SCHEMA",
                          actionPointer + "/do",
                          opLine,
                          later ? std::format("the action '{}' is not supported in this version of the engine", opName)
                                : std::format("'{}' is not an action", opName)
                        );
                        valid = false;
                        continue;
                    }
                    const std::vector<json_member> actionMembers = mReader.members(
                      action,
                      actionPointer,
                      DOCUMENT_EMIT_MEMBERS,
                      DOCUMENT_EMIT_LATER,
                      "an emit action"
                    );
                    const json_member *event = find_member(actionMembers, "event");
                    if (event == nullptr) {
                        mReader.fail("UI_SCHEMA", actionPointer + "/event", opLine, "\"emit\" needs an \"event\"");
                        valid = false;
                        continue;
                    }
                    const std::optional<std::string_view> eventName =
                      mReader.read_string(*event, actionPointer + "/event");
                    if (!eventName) {
                        valid = false;
                        continue;
                    }
                    const program_contract &contract = mOut.program.contract;
                    const u16 eventIndex = contract.find(*eventName);
                    if (eventIndex == PROGRAM_NONE || eventIndex < contract.properties.size()) {
                        mReader.fail(
                          "UI_UNKNOWN_EVENT",
                          actionPointer + "/event",
                          mReader.line_of(event->key, opLine),
                          std::format("'{}' is not an event of the contract", *eventName)
                        );
                        valid = false;
                        continue;
                    }
                    route.actions.push_back(program_action{.operation = program_action::op::EMIT, .event = eventIndex});
                }
                if (valid) {
                    mOut.program.routes.push_back(std::move(route));
                }
            }
        }
    }

    /*---------------------------------------------------------------------------*/
    // Literals

    std::string_view program_kind_name(program_kind kind) noexcept {
        switch (kind) {
            case program_kind::BOOL:
                return "BOOL";
            case program_kind::INT:
                return "INT";
            case program_kind::FLOAT:
                return "FLOAT";
            case program_kind::COLOUR:
                return "COLOUR";
            case program_kind::STRING:
                return "STRING";
            case program_kind::ASSET:
                return "ASSET";
        }
        return "";
    }

    std::optional<program_value> read_literal(
      json_reader &reader,
      yyjson_val *value,
      program_kind kind,
      u32 maxBytes,
      const std::string &pointer,
      u32 line,
      std::vector<asset_site> &assets
    ) {
        program_value literal = {};
        literal.kind = kind;
        const auto wrong = [&](std::string_view form) {
            reader.fail("UI_SCHEMA", pointer, line, std::format("a {} value is {}", program_kind_name(kind), form));
            return std::nullopt;
        };
        switch (kind) {
            case program_kind::BOOL:
                if (!yyjson_is_bool(value)) {
                    return wrong("true or false");
                }
                literal.integer = yyjson_get_bool(value) ? 1 : 0;
                return literal;
            case program_kind::INT:
                if (!yyjson_is_int(value) || yyjson_get_sint(value) < std::numeric_limits<i32>::min() ||
                    (yyjson_is_uint(value) ? yyjson_get_uint(value) > static_cast<u64>(std::numeric_limits<i32>::max())
                                           : yyjson_get_sint(value) > std::numeric_limits<i32>::max())) {
                    return wrong("a whole number of 32 bits");
                }
                literal.integer = static_cast<i32>(yyjson_get_sint(value));
                return literal;
            case program_kind::FLOAT: {
                const f64 number = yyjson_get_num(value);
                if (!yyjson_is_num(value) || std::fabs(number) > static_cast<f64>(std::numeric_limits<f32>::max())) {
                    return wrong("a number");
                }
                literal.numbers[0] = static_cast<f32>(number);
                return literal;
            }
            case program_kind::COLOUR: {
                if (!yyjson_is_arr(value) || yyjson_arr_size(value) != 4) {
                    return wrong("[r, g, b, a], linear");
                }
                for (usize channel = 0; channel < 4; ++channel) {
                    yyjson_val *item = yyjson_arr_get(value, channel);
                    const f64 number = yyjson_get_num(item);
                    if (!yyjson_is_num(item) || std::fabs(number) > static_cast<f64>(std::numeric_limits<f32>::max())) {
                        return wrong("[r, g, b, a], linear");
                    }
                    literal.numbers[channel] = static_cast<f32>(number);
                }
                return literal;
            }
            case program_kind::STRING:
                if (!yyjson_is_str(value)) {
                    return wrong("a string");
                }
                if (yyjson_get_len(value) > maxBytes) {
                    reader.fail(
                      "UI_SCHEMA",
                      pointer,
                      line,
                      std::format("the text is {} bytes, above its {} bytes", yyjson_get_len(value), maxBytes)
                    );
                    return std::nullopt;
                }
                literal.text = std::string(yyjson_get_str(value), yyjson_get_len(value));
                return literal;
            case program_kind::ASSET:
                if (!yyjson_is_str(value)) {
                    return wrong("an asset path or \"\" for none");
                }
                literal.text = std::string(yyjson_get_str(value), yyjson_get_len(value));
                if (literal.text.empty()) {
                    return literal;
                }
                if (!is_asset_path(literal.text)) {
                    reader.fail(
                      "UI_ASSET_PATH_INVALID",
                      pointer,
                      line,
                      std::format("'{}' is not an asset path such as \"assets://ui/icon.png\"", literal.text)
                    );
                    return std::nullopt;
                }
                assets.push_back(asset_site{.path = literal.text, .pointer = pointer, .line = line});
                return literal;
        }
        return std::nullopt;
    }

    /*---------------------------------------------------------------------------*/
    // Reading and resolving a document

    core::result<parsed_document> parse_document(
      std::string_view text,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics
    ) {
        diagnostics.clear();
        json_reader reader(text, file, diagnostics);
        parsed_document document = {};
        if (yyjson_val *root = reader.root(); root != nullptr) {
            document_reader(reader, document).read(root);
        }
        if (!diagnostics.empty()) {
            return document_error(diagnostics);
        }
        return document;
    }

    core::result<ui_program> resolve_document(
      parsed_document document,
      const asset_resolver &resolver,
      std::string_view file,
      std::vector<ui_diagnostic> &diagnostics
    ) {
        diagnostics.clear();
        std::vector<std::pair<std::string, core::uuid>> resolved = {};
        for (const asset_site &site : document.assets) {
            const auto known = std::find_if(resolved.begin(), resolved.end(), [&site](const auto &entry) {
                return entry.first == site.path;
            });
            if (known != resolved.end()) {
                continue;
            }
            const std::optional<core::uuid> id = resolver ? resolver(site.path) : std::nullopt;
            if (!id || id->is_null()) {
                diagnostics.push_back(ui_diagnostic{
                  .code = "UI_ASSET_NOT_FOUND",
                  .file = std::string(file),
                  .pointer = site.pointer,
                  .line = site.line,
                  .message = std::format("no asset has the path '{}'", site.path),
                });
                continue;
            }
            resolved.emplace_back(site.path, *id);
        }
        if (!diagnostics.empty()) {
            return document_error(diagnostics);
        }

        ui_program &program = document.program;
        const auto resolve = [&resolved, &program](program_value &value) {
            if (value.kind != program_kind::ASSET || value.text.empty()) {
                return;
            }
            for (const auto &[path, id] : resolved) {
                if (path == value.text) {
                    value.asset = id;
                    program.dependencies.push_back(id);
                }
            }
        };
        for (program_property &property : program.contract.properties) {
            resolve(property.defaultValue);
        }
        for (program_node &node : program.nodes) {
            resolve(node.image);
            resolve(node.font);
        }
        for (program_binding &binding : program.bindings) {
            for (program_converter &converter : binding.converters) {
                resolve(converter.whenTrue);
                resolve(converter.whenFalse);
            }
        }
        for (program_text_node &textNode : program.textNodes) {
            for (const program_node &node : program.nodes) {
                if (node.id == textNode.nodeId) {
                    textNode.family = node.font.asset;
                }
            }
        }
        std::sort(program.dependencies.begin(), program.dependencies.end());
        program.dependencies.erase(
          std::unique(program.dependencies.begin(), program.dependencies.end()),
          program.dependencies.end()
        );
        return std::move(document.program);
    }
}
