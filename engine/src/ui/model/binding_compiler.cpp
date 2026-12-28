#include "binding_compiler.h"

#include "date_pattern.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <optional>
#include <unordered_set>
#include <utility>

namespace conjure::ui::detail {

    namespace {

        constexpr usize BINDING_MAX_CONVERTERS = 8;

        constexpr std::array<std::string_view, 6> BINDING_MEMBERS = {
          "node", "prop", "source", "convert", "mode", "notes"
        };
        constexpr std::array<std::string_view, 1> BINDING_LATER = {"counter"};
        constexpr std::array<std::string_view, 3> BINDING_CONVERTERS = {"fmt", "ratio", "select"};
        constexpr std::array<std::string_view, 2> BINDING_SELECT_MEMBERS = {"true", "false"};

        // The bindable properties of 18.8 a later wave runs.
        constexpr std::array<std::string_view, 4> BINDING_TARGETS_LATER = {
          "scroll.x.position", "scroll.y.position", "scroll.x.page", "scroll.y.page"
        };

        struct binding_target {
            node_property property = node_property::VISIBLE;
            bool valid = false;
        };

        // A bindable property of a form the program does not hold yet, and its kind where a literal has one.
        struct binding_stored_target {
            std::string_view name = {};
            std::optional<program_kind> kind = {};
        };
        constexpr binding_stored_target BINDING_POPUP_TARGET = {"open", program_kind::BOOL};
        constexpr std::array<binding_stored_target, 7> BINDING_TEXT_INPUT_TARGETS = {{
          {"text", program_kind::STRING}, {"value", program_kind::FLOAT}, {"maxLength", program_kind::INT},
          {"filter", std::nullopt}, {"mask", program_kind::BOOL}, {"readOnly", program_kind::BOOL},
          {"enabled", program_kind::BOOL},
        }};

        // What a binding or the maximum of a `ratio` names. 'aside' says what it is where no store holds it yet; its
        // kind may be unknown then.
        struct binding_source {
            std::optional<program_kind> kind = {};
            program_asset_type assetType = program_asset_type::ANY;
            u16 member = PROGRAM_NONE;
            std::string_view aside = {};
        };
        constexpr std::string_view BINDING_ROW_FIELD = "a binding to a row's field";
        constexpr std::string_view BINDING_OWN_MEMBER = "a binding to a member below EXPOSED";

        [[nodiscard]] const binding_stored_target *binding_find_stored(
          const node_facts &facts,
          std::string_view name
        ) noexcept {
            if (facts.popup && name == BINDING_POPUP_TARGET.name) {
                return &BINDING_POPUP_TARGET;
            }
            const auto named = [name](const binding_stored_target &entry) { return entry.name == name; };
            const auto found =
              std::find_if(BINDING_TEXT_INPUT_TARGETS.begin(), BINDING_TEXT_INPUT_TARGETS.end(), named);
            return facts.textInput && found != BINDING_TEXT_INPUT_TARGETS.end() ? &*found : nullptr;
        }

        // What a node of a repeat's inline template reads of its row (10.2): a field, or the row's place.
        [[nodiscard]] std::optional<program_kind> binding_row_field(
          const parsed_document &document,
          const node_facts &repeat,
          std::string_view name
        ) noexcept {
            if (name == "index" || (repeat.tree && name == "depth")) {
                return program_kind::INT;
            }
            if (repeat.tree && (name == "expanded" || name == "hasChildren")) {
                return program_kind::BOOL;
            }
            if (repeat.prompts) {       // UiPrompt (10.8)
                return name == "Action" ? std::optional(program_kind::STRING)
                  : name == "Label"     ? std::optional(program_kind::LOCALISED_TEXT)
                  : name == "Order"     ? std::optional(program_kind::INT)
                                        : std::nullopt;
            }
            const std::vector<program_record> &records = document.program.contract.records;
            if (repeat.record < records.size()) {
                for (const program_field &field : records[repeat.record].fields) {
                    if (field.name == name) {
                        return field.kind;
                    }
                }
            }
            return std::nullopt;
        }

        // The row first, whose fields hide the document's members from its nodes, then the document.
        [[nodiscard]] std::optional<binding_source> binding_find_source(
          const parsed_document &document,
          u16 node,
          std::string_view name
        ) {
            bool unknownRows = false;       // the repeat was reported, or its rows are of a member that was
            for (u16 repeat = document.facts[node].templateOf; repeat != PROGRAM_NONE;
                 repeat = document.facts[repeat].templateOf) {
                const node_facts &facts = document.facts[repeat];
                if (const std::optional<program_kind> kind = binding_row_field(document, facts, name)) {
                    return binding_source{.kind = kind, .aside = BINDING_ROW_FIELD};
                }
                unknownRows = unknownRows || (!facts.prompts && facts.record == PROGRAM_NONE);
            }
            if (const std::optional<member_facts> member = document.find_property(name)) {
                return binding_source{
                  .kind = member->kind,
                  .assetType = member->assetType,
                  .member = member->property,
                  .aside = member->property == PROGRAM_NONE ? BINDING_OWN_MEMBER : std::string_view()
                };
            }
            return unknownRows ? std::optional(binding_source{.aside = BINDING_ROW_FIELD}) : std::nullopt;
        }

        void binding_set_aside(
          std::vector<ui_diagnostic> &later,
          const std::string &pointer,
          u32 line,
          std::string_view what
        ) {
            later.push_back(ui_diagnostic{
              .code = "UI_NOT_YET_SUPPORTED",
              .file = {},
              .pointer = pointer,
              .line = line,
              .message = std::format("{} is not supported in this version of the engine", what),
            });
        }

        // Whether a node has the property: by its type, and for an anchor by its placement, which counts only where no
        // container arranges the node.
        [[nodiscard]] bool binding_property_suits(
          const ui_program &program,
          const program_node &node,
          node_property property
        ) noexcept {
            const bool anchored = node.parent >= program.nodes.size() ||
              !arranges_children(program.nodes[node.parent].container.kind);
            const auto placed = [anchored](const axis_placement &axis, axis_placement::mode mode) {
                return anchored && axis.placement == mode;
            };
            switch (property) {
                case node_property::VISIBLE:
                case node_property::OPACITY:
                    return true;
                case node_property::COLOUR:
                    return node.container.kind == container_kind::NONE;
                case node_property::ENABLED:
                    return node.type == node_type::BUTTON;
                case node_property::LABEL_TEXT:
                case node_property::FONT:
                    return node.type == node_type::LABEL;
                case node_property::IMAGE:
                    return node.type == node_type::IMAGE;
                case node_property::ANCHOR_X:
                    return placed(node.x, axis_placement::mode::POINT);
                case node_property::ANCHOR_Y:
                    return placed(node.y, axis_placement::mode::POINT);
                case node_property::ANCHOR_START_X:
                case node_property::ANCHOR_END_X:
                    return placed(node.x, axis_placement::mode::STRETCH);
                case node_property::ANCHOR_START_Y:
                case node_property::ANCHOR_END_Y:
                    return placed(node.y, axis_placement::mode::STRETCH);
                case node_property::VALUE:
                    return node.slider.has_value();
                case node_property::SPLIT_RATIO:
                    return node.container.kind == container_kind::SPLIT;
            }
            return false;
        }

        [[nodiscard]] binding_target binding_target_of(
          const ui_program &program,
          const program_node &node,
          std::string_view name
        ) noexcept {
            constexpr std::array<std::pair<std::string_view, node_property>, NODE_PROPERTY_COUNT> names = {{
              {"visible", node_property::VISIBLE},
              {"colour", node_property::COLOUR},
              {"enabled", node_property::ENABLED},
              {"text", node_property::LABEL_TEXT},
              {"image", node_property::IMAGE},
              {"layout.x.anchor.end", node_property::ANCHOR_END_X},
              {"layout.y.anchor.end", node_property::ANCHOR_END_Y},
              {"layout.x.anchor", node_property::ANCHOR_X},
              {"layout.y.anchor", node_property::ANCHOR_Y},
              {"layout.x.anchor.start", node_property::ANCHOR_START_X},
              {"layout.y.anchor.start", node_property::ANCHOR_START_Y},
              {"opacity", node_property::OPACITY},
              {"font", node_property::FONT},
              {"ratio", node_property::SPLIT_RATIO},
              {"value", node_property::VALUE},
            }};
            for (const auto &[entryName, property] : names) {
                if (entryName == name) {
                    return binding_target{property, binding_property_suits(program, node, property)};
                }
            }
            return {};
        }

        // Whether an ASSET property may be bound to a node's: a font to a font, a picture to a picture. One that names
        // no type may hold either.
        [[nodiscard]] bool binding_asset_suits(node_property property, program_asset_type type) noexcept {
            const program_asset_type wanted = property == node_property::FONT ? program_asset_type::FONT
                                                                              : program_asset_type::IMAGE;
            return type == program_asset_type::ANY || type == wanted;
        }

        [[nodiscard]] bool binding_is_number(program_kind kind) noexcept {
            return kind == program_kind::INT || kind == program_kind::FLOAT;
        }

        // The kinds `fmt` writes.
        [[nodiscard]] bool binding_is_formatted(program_kind kind) noexcept {
            return binding_is_number(kind) || kind == program_kind::BOOL || kind == program_kind::STRING;
        }

        [[nodiscard]] std::string_view binding_trimmed(std::string_view text) noexcept {
            const usize first = text.find_first_not_of(' ');
            if (first == std::string_view::npos) {
                return {};
            }
            return text.substr(first, text.find_last_not_of(' ') - first + 1);
        }

        // A `{0, date, form}`, `{0, time, form}` or `{0, timespan, form}` of a pattern (12.9).
        struct binding_date {
            std::string_view type = {};
            std::string_view form = {};
        };

        // A `fmt` pattern: literal text with "{{" and "}}" for braces, "{0}" or "{0, number}", and dates, which the
        // runtime does not write yet.
        struct binding_pattern {
            std::vector<format_segment> segments = {};
            std::vector<binding_date> dates = {};
        };

        // Where a placeholder that opens at 'open' ends: a brace in apostrophes is a date form's text. An apostrophe
        // with no other takes nothing with it, so that the form's own check names it.
        [[nodiscard]] usize binding_close_of(std::string_view pattern, usize open) noexcept {
            const usize first = pattern.find('}', open);
            bool quoted = false;
            for (usize index = open; index < pattern.size(); ++index) {
                if (pattern[index] == '\'') {
                    quoted = !quoted;
                } else if (pattern[index] == '}' && !quoted) {
                    return index;
                }
            }
            return first;
        }

        // Nothing for a brace that stands alone and for a placeholder of any other form.
        [[nodiscard]] std::optional<binding_pattern> binding_parse_format(std::string_view pattern) {
            binding_pattern parsed = {};
            std::string literal = {};
            const auto flush = [&] {
                if (!literal.empty()) {
                    parsed.segments.push_back(format_segment{.literal = std::move(literal)});
                    literal.clear();
                }
            };
            for (usize index = 0; index < pattern.size(); ++index) {
                const char character = pattern[index];
                if (character == '}') {
                    if (index + 1 >= pattern.size() || pattern[index + 1] != '}') {
                        return std::nullopt;
                    }
                    literal += '}';
                    ++index;
                    continue;
                }
                if (character != '{') {
                    literal += character;
                    continue;
                }
                if (index + 1 < pattern.size() && pattern[index + 1] == '{') {
                    literal += '{';
                    ++index;
                    continue;
                }
                const usize close = binding_close_of(pattern, index);
                if (close == std::string_view::npos) {
                    return std::nullopt;
                }
                const std::string_view inner = pattern.substr(index + 1, close - index - 1);
                std::string packed(inner);
                std::erase(packed, ' ');
                const bool number = packed == "0,number";
                index = close;
                if (packed == "0" || number) {
                    flush();
                    parsed.segments.push_back(format_segment{.placeholder = true, .number = number});
                    continue;
                }
                const usize first = inner.find(',');
                const usize second = first != std::string_view::npos ? inner.find(',', first + 1) : first;
                const std::string_view type =
                  first != std::string_view::npos ? binding_trimmed(inner.substr(first + 1, second - first - 1)) : "";
                if (binding_trimmed(inner.substr(0, first)) != "0" ||
                    (type != "date" && type != "time" && type != "timespan")) {
                    return std::nullopt;
                }
                const std::string_view form =
                  second != std::string_view::npos ? binding_trimmed(inner.substr(second + 1)) : std::string_view();
                parsed.dates.push_back(binding_date{.type = type, .form = form});
            }
            flush();
            return parsed;
        }

        // Reads the pattern of a `fmt` on a value of 'kind'; nothing after reporting what is wrong with it. One with a
        // date is right too, and the caller sets it aside.
        [[nodiscard]] std::optional<binding_pattern> binding_read_pattern(
          json_reader &reader,
          const json_member &member,
          program_kind kind,
          const std::string &pointer,
          u32 line
        ) {
            const std::optional<std::string_view> text = reader.read_string(member, pointer);
            if (!text) {
                return std::nullopt;
            }
            std::optional<binding_pattern> pattern = binding_parse_format(*text);
            bool plain = false;
            bool numbers = false;
            if (pattern) {
                for (const format_segment &segment : pattern->segments) {
                    plain = plain || (segment.placeholder && !segment.number);
                    numbers = numbers || segment.number;
                }
            }
            if (pattern && pattern->dates.empty() && !binding_is_formatted(kind)) {
                const std::string_view name = program_kind_name(kind);
                reader.fail(
                  "UI_KIND_MISMATCH",
                  pointer,
                  line,
                  std::format("'fmt' takes BOOL, INT, FLOAT or STRING, not {}", name)
                );
                return std::nullopt;
            }
            if (!pattern || (numbers && !binding_is_number(kind)) || (plain && !binding_is_formatted(kind))) {
                reader.fail(
                  "UI_FORMAT_INVALID",
                  pointer,
                  line,
                  "a pattern holds text, {{ and }} for braces, {0}, for a number {0, number}, and {0, date, ...}, "
                  "{0, time, ...} or {0, timespan, ...}"
                );
                return std::nullopt;
            }
            bool right = true;
            for (const binding_date &date : pattern->dates) {
                const bool span = date.type == "timespan";
                const bool suits = span ? binding_is_number(kind) || kind == program_kind::DURATION
                                        : kind == program_kind::DATETIME;
                const std::string_view accepted = span ? "an INT, a FLOAT or a DURATION" : "a DATETIME";
                std::optional<date_pattern_problem> problem = std::nullopt;
                if (date.form.empty()) {
                    const std::string message = std::format("'{}' needs a pattern of its own", date.type);
                    reader.fail("UI_FORMAT_INVALID", pointer, line, message);
                    right = false;
                } else if (!suits) {
                    reader.fail(
                      "UI_DATE_ARG_KIND",
                      pointer,
                      line,
                      std::format("'{}' writes {}, not {}", date.type, accepted, program_kind_name(kind))
                    );
                    right = false;
                } else {
                    problem = span ? check_timespan_pattern(date.form) : check_date_pattern(date.form);
                }
                if (problem) {
                    reader.fail(
                      problem->code,
                      pointer,
                      line,
                      std::format("'{}' at byte {}: {}", date.form, problem->offset, problem->message)
                    );
                    right = false;
                }
            }
            return right ? std::move(pattern) : std::nullopt;
        }

        constexpr std::string_view BINDING_DATED = "a date, a time or a timespan in a pattern";

        // "convert", an array of at most eight.
        [[nodiscard]] bool binding_check_converters(
          json_reader &reader,
          const json_member &convert,
          const std::string &pointer,
          u32 line
        ) {
            if (yyjson_is_arr(convert.value) && yyjson_arr_size(convert.value) <= BINDING_MAX_CONVERTERS) {
                return true;
            }
            reader.fail(
              "UI_SCHEMA",
              pointer + "/convert",
              line,
              std::format("\"convert\" must be an array of at most {} converters", BINDING_MAX_CONVERTERS)
            );
            return false;
        }

        // The names a `select` maps: true and false, or an enum's values. A source that no store holds yet does not say
        // its enum, so the names are the ones written.
        [[nodiscard]] std::vector<std::string_view> binding_select_names(
          const program_contract &contract,
          const binding_source &source,
          program_kind kind,
          yyjson_val *cases
        ) {
            if (kind == program_kind::BOOL) {
                return {BINDING_SELECT_MEMBERS.begin(), BINDING_SELECT_MEMBERS.end()};
            }
            if (source.member != PROGRAM_NONE) {
                const std::vector<std::string> &values = contract.enums[contract.properties[source.member].type].values;
                return {values.begin(), values.end()};
            }
            std::vector<std::string_view> names = {};
            yyjson_obj_iter iterator = yyjson_obj_iter_with(cases);
            while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
                names.emplace_back(yyjson_get_str(key), yyjson_get_len(key));
            }
            return names;
        }

        // Appends 'digits' (an optional '-', integer digits, an optional fraction) with the integer digits grouped.
        void binding_append_grouped(std::string &out, std::string_view digits) {
            if (!digits.empty() && digits.front() == '-') {
                out += '-';
                digits.remove_prefix(1);
            }
            const usize point = std::min(digits.find('.'), digits.size());
            for (usize index = 0; index < point; ++index) {
                if (index != 0 && (point - index) % 3 == 0) {
                    out += ',';
                }
                out += digits[index];
            }
            out += digits.substr(point);
        }

        void binding_append_float(std::string &out, f32 value, bool number) {
            if (std::isnan(value)) {
                out += "NaN";
                return;
            }
            if (std::isinf(value)) {
                out += value < 0.0f ? "-Infinity" : "Infinity";
                return;
            }
            if (value == 0.0f) {
                out += '0';
                return;
            }
            std::array<char, 64> buffer = {};
            if (!number) {
                const std::to_chars_result written = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
                out.append(buffer.data(), written.ptr);
                return;
            }
            const std::to_chars_result written =
              std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::fixed, 3);
            std::string_view digits(buffer.data(), static_cast<usize>(written.ptr - buffer.data()));
            while (digits.back() == '0') {
                digits.remove_suffix(1);
            }
            if (digits.back() == '.') {
                digits.remove_suffix(1);
            }
            binding_append_grouped(out, digits == "-0" ? std::string_view("0") : digits);
        }

        template <typename Append>
        void binding_format(std::span<const format_segment> format, std::string &out, Append append) {
            out.clear();
            for (const format_segment &segment : format) {
                if (segment.placeholder) {
                    append(out, segment.number);
                } else {
                    out += segment.literal;
                }
            }
        }
    }

    /*---------------------------------------------------------------------------*/
    // The compiler

    program_kind node_property_kind(node_property property) noexcept {
        switch (property) {
            case node_property::VISIBLE:
            case node_property::ENABLED:
                return program_kind::BOOL;
            case node_property::COLOUR:
                return program_kind::COLOUR;
            case node_property::LABEL_TEXT:
                return program_kind::STRING;
            case node_property::IMAGE:
            case node_property::FONT:
                return program_kind::ASSET;
            case node_property::ANCHOR_END_X:
            case node_property::ANCHOR_END_Y:
            case node_property::ANCHOR_X:
            case node_property::ANCHOR_Y:
            case node_property::ANCHOR_START_X:
            case node_property::ANCHOR_START_Y:
            case node_property::OPACITY:
            case node_property::VALUE:
            case node_property::SPLIT_RATIO:
                return program_kind::FLOAT;
        }
        return program_kind::BOOL;
    }

    void compile_bindings(
      json_reader &reader,
      const json_member &bindings,
      parsed_document &document
    ) {
        ui_program &program = document.program;
        std::vector<asset_site> &assets = document.assets;
        const u32 arrayLine = reader.line_of(bindings.key, 1);
        if (!yyjson_is_arr(bindings.value)) {
            reader.fail("UI_SCHEMA", "/bindings", arrayLine, "\"bindings\" must be an array");
            build_reverse_index(program);
            return;
        }
        if (yyjson_arr_size(bindings.value) >= static_cast<usize>(PROGRAM_NONE)) {
            // Binding indices stay below PROGRAM_NONE, as node and member indices do.
            reader.fail(
              "UI_SCHEMA",
              "/bindings",
              arrayLine,
              std::format("a document holds at most {} bindings", PROGRAM_NONE - 1)
            );
            build_reverse_index(program);
            return;
        }
        const program_contract &contract = program.contract;
        std::unordered_set<std::string> bound = {};         // "<node index>/<property>" of each binding that is right
        usize index = 0;
        yyjson_arr_iter iterator = yyjson_arr_iter_with(bindings.value);
        yyjson_val *item = nullptr;
        while ((item = yyjson_arr_iter_next(&iterator)) != nullptr) {
            const std::string pointer = std::format("/bindings/{}", index++);
            if (!yyjson_is_obj(item)) {
                reader.fail("UI_SCHEMA", pointer, arrayLine, "a binding must be a JSON object");
                continue;
            }
            const std::vector<json_member> members = reader.members(
              item,
              pointer,
              BINDING_MEMBERS,
              BINDING_LATER,
              "a binding"
            );
            const u32 line = members.empty() ? arrayLine : reader.line_of(members.front().key, arrayLine);
            program_binding binding = {};
            bool valid = true;
            bool aside = false;         // right, but of something no store holds yet

            // The target: a node and one of its bindable properties.
            const json_member *node = find_member(members, "node");
            const json_member *prop = find_member(members, "prop");
            if (node == nullptr || prop == nullptr) {
                reader.fail(
                  "UI_SCHEMA",
                  pointer + (node == nullptr ? "/node" : "/prop"),
                  line,
                  "a binding needs a \"node\" and a \"prop\""
                );
                continue;
            }
            const u32 nodeLine = reader.line_of(node->key, line);
            const std::optional<u32> nodeId = reader.read_id_value(node->value);
            if (!nodeId && !yyjson_is_uint(node->value)) {
                reader.fail("UI_SCHEMA", pointer + "/node", nodeLine, "\"node\" must be a node id");
                continue;
            }
            const std::optional<u16> nodeIndex = nodeId ? document.find_node(*nodeId) : std::nullopt;
            if (!nodeIndex) {
                reader.fail("UI_UNKNOWN_NODE", pointer + "/node", nodeLine, "\"node\" names no node of the document");
                continue;
            }
            const program_node &nodeEntry = program.nodes[*nodeIndex];
            binding.node = *nodeIndex;
            const std::optional<std::string_view> propName = reader.read_string(*prop, pointer + "/prop");
            if (!propName) {
                continue;
            }
            const u32 propLine = reader.line_of(prop->key, line);
            const binding_target target = binding_target_of(program, nodeEntry, *propName);
            const binding_stored_target *stored = binding_find_stored(document.facts[*nodeIndex], *propName);
            if (stored != nullptr) {
                binding_set_aside(document.later, pointer + "/prop", propLine, std::format("binding '{}'", *propName));
                aside = true;
            } else if (!target.valid) {
                const bool later = std::find(BINDING_TARGETS_LATER.begin(), BINDING_TARGETS_LATER.end(), *propName) !=
                  BINDING_TARGETS_LATER.end();
                reader.fail(
                  later ? "UI_NOT_YET_SUPPORTED" : "UI_BIND_TARGET_INVALID",
                  pointer + "/prop",
                  propLine,
                  later ? std::format("binding '{}' is not supported in this version of the engine", *propName)
                        : std::format("'{}' is not a bindable property of this node", *propName)
                );
                continue;
            }
            binding.property = target.property;
            const std::string boundName = std::format("{}/{}", *nodeIndex, *propName);
            if (bound.contains(boundName)) {
                reader.fail("UI_DUPLICATE_BINDING", pointer + "/prop", propLine, "the property is already bound");
                valid = false;
            }

            if (const json_member *mode = find_member(members, "mode")) {
                if (const std::optional<std::string_view> text = reader.read_string(*mode, pointer + "/mode")) {
                    const u32 modeLine = reader.line_of(mode->key, line);
                    if (*text == "TWO_WAY" && binding.property == node_property::VALUE) {
                        binding.twoWay = true;
                    } else if (*text == "TWO_WAY" || *text == "REPORT") {
                        reader.fail(
                          "UI_NOT_YET_SUPPORTED",
                          pointer + "/mode",
                          modeLine,
                          std::format("\"mode\": \"{}\" is not supported in this version of the engine", *text)
                        );
                        valid = false;
                    } else if (*text != "ONE_WAY") {
                        reader.fail(
                          "UI_SCHEMA",
                          pointer + "/mode",
                          modeLine,
                          "\"mode\" must be ONE_WAY, TWO_WAY or REPORT"
                        );
                        valid = false;
                    }
                } else {
                    valid = false;
                }
            }

            // The source: an exposed property of this document.
            const json_member *source = find_member(members, "source");
            if (source == nullptr) {
                reader.fail("UI_SCHEMA", pointer + "/source", line, "a binding needs a \"source\"");
                continue;
            }
            const std::optional<std::string_view> sourceName = reader.read_string(*source, pointer + "/source");
            if (!sourceName) {
                continue;
            }
            const u32 sourceLine = reader.line_of(source->key, line);
            if (sourceName->find('.') != std::string_view::npos) {
                reader.fail(
                  "UI_NOT_YET_SUPPORTED",
                  pointer + "/source",
                  sourceLine,
                  "a path into a nested widget or an event is not supported in this version of the engine"
                );
                continue;
            }
            const std::optional<binding_source> from = binding_find_source(document, *nodeIndex, *sourceName);
            if (!from) {
                reader.fail(
                  "UI_UNKNOWN_MEMBER",
                  pointer + "/source",
                  sourceLine,
                  std::format("'{}' is not a property of the contract", *sourceName)
                );
                continue;
            }
            if (from->aside == BINDING_OWN_MEMBER &&
                deny_access(reader, document.find_own(*sourceName), *sourceName, pointer + "/source", sourceLine)) {
                continue;
            }
            if (!from->aside.empty()) {
                binding_set_aside(document.later, pointer + "/source", sourceLine, from->aside);
                aside = true;
            }
            binding.source = from->member;
            if (!from->kind) {
                continue;
            }
            const program_kind sourceKind = *from->kind;
            const std::optional<program_kind> wanted =
              stored != nullptr ? stored->kind : std::optional(node_property_kind(binding.property));
            if (!wanted) {
                continue;
            }

            // The converters, kind by kind.
            const program_kind targetKind = *wanted;
            program_kind current = sourceKind;
            if (const json_member *convert = find_member(members, "convert")) {
                const u32 convertLine = reader.line_of(convert->key, line);
                if (!binding_check_converters(reader, *convert, pointer, convertLine)) {
                    continue;
                }
                const usize count = yyjson_arr_size(convert->value);
                for (usize position = 0; position < count && valid; ++position) {
                    const std::string converterPointer = std::format("{}/convert/{}", pointer, position);
                    yyjson_val *converterValue = yyjson_arr_get(convert->value, position);
                    if (!yyjson_is_obj(converterValue) || yyjson_obj_size(converterValue) != 1) {
                        reader.fail(
                          "UI_SCHEMA",
                          converterPointer,
                          convertLine,
                          "a converter is an object with one of fmt, ratio or select"
                        );
                        valid = false;
                        break;
                    }
                    const std::vector<json_member> converterMembers = reader.members(
                      converterValue,
                      converterPointer,
                      BINDING_CONVERTERS,
                      {},
                      "a converter"
                    );
                    if (converterMembers.empty()) {
                        valid = false;
                        break;
                    }
                    const json_member &entry = converterMembers.front();
                    const std::string entryPointer = std::format("{}/{}", converterPointer, entry.name);
                    const u32 entryLine = reader.line_of(entry.key, convertLine);
                    const auto mismatch = [&](std::string_view accepted) {
                        reader.fail(
                          "UI_KIND_MISMATCH",
                          entryPointer,
                          entryLine,
                          std::format("'{}' takes {}, not {}", entry.name, accepted, program_kind_name(current))
                        );
                        valid = false;
                    };
                    program_converter converter = {};
                    if (entry.name == "fmt") {
                        converter.operation = program_converter::op::FMT;
                        std::optional<binding_pattern> pattern =
                          binding_read_pattern(reader, entry, current, entryPointer, entryLine);
                        if (!pattern) {
                            valid = false;
                            break;
                        }
                        if (!pattern->dates.empty()) {
                            binding_set_aside(document.later, entryPointer, entryLine, BINDING_DATED);
                            aside = true;
                        }
                        converter.format = std::move(pattern->segments);
                        current = program_kind::STRING;
                    } else if (entry.name == "ratio") {
                        converter.operation = program_converter::op::RATIO;
                        if (current != program_kind::INT && current != program_kind::FLOAT) {
                            mismatch("INT or FLOAT");
                            break;
                        }
                        if (yyjson_is_str(entry.value)) {
                            const std::string_view maximumName(
                              yyjson_get_str(entry.value),
                              yyjson_get_len(entry.value)
                            );
                            const std::optional<binding_source> maximum =
                              binding_find_source(document, *nodeIndex, maximumName);
                            if (!maximum || (maximum->kind && !binding_is_number(*maximum->kind))) {
                                reader.fail(
                                  maximum ? "UI_KIND_MISMATCH" : "UI_UNKNOWN_MEMBER",
                                  entryPointer,
                                  entryLine,
                                  std::format("'{}' is not an INT or FLOAT property of the contract", maximumName)
                                );
                                valid = false;
                                break;
                            }
                            const own_member *own =
                              maximum->aside == BINDING_OWN_MEMBER ? document.find_own(maximumName) : nullptr;
                            if (deny_access(reader, own, maximumName, entryPointer, entryLine)) {
                                valid = false;
                                break;
                            }
                            if (!maximum->aside.empty()) {
                                binding_set_aside(document.later, entryPointer, entryLine, maximum->aside);
                                aside = true;
                            }
                            converter.ratioMember = maximum->member;
                        } else if (yyjson_is_num(entry.value) && yyjson_get_num(entry.value) > 0.0 &&
                                   yyjson_get_num(entry.value) <= static_cast<f64>(std::numeric_limits<f32>::max())) {
                            converter.ratioValue = static_cast<f32>(yyjson_get_num(entry.value));
                        } else {
                            reader.fail(
                              "UI_SCHEMA",
                              entryPointer,
                              entryLine,
                              "\"ratio\" is a property's name or a number above 0"
                            );
                            valid = false;
                            break;
                        }
                        current = program_kind::FLOAT;
                    } else {
                        converter.operation = program_converter::op::SELECT;
                        if (current != program_kind::BOOL && current != program_kind::ENUM) {
                            mismatch("BOOL or ENUM");
                            break;
                        }
                        if (position + 1 != count) {
                            reader.fail("UI_SCHEMA", entryPointer, entryLine, "\"select\" is the last converter");
                            valid = false;
                            break;
                        }
                        if (!yyjson_is_obj(entry.value)) {
                            reader.fail(
                              "UI_SCHEMA",
                              entryPointer,
                              entryLine,
                              "\"select\" maps \"true\" and \"false\", or each value of an enum"
                            );
                            valid = false;
                            break;
                        }
                        const bool named = current == program_kind::ENUM;
                        const std::vector<std::string_view> names =
                          binding_select_names(contract, *from, current, entry.value);
                        const std::vector<json_member> cases = reader.members(
                          entry.value,
                          entryPointer,
                          names,
                          {},
                          named ? "a select of this enum" : "a BOOL select",
                          named
                        );
                        for (const std::string_view caseName : names) {
                            const json_member *selected = find_member(cases, caseName);
                            if (selected == nullptr) {
                                reader.fail(
                                  "UI_SCHEMA",
                                  std::format("{}/{}", entryPointer, caseName),
                                  entryLine,
                                  std::format("\"select\" needs \"{}\"", caseName)
                                );
                                valid = false;
                                continue;
                            }
                            std::optional<program_value> value = read_literal(
                              reader,
                              contract,
                              selected->value,
                              literal_type{.kind = targetKind},
                              std::format("{}/{}", entryPointer, caseName),
                              reader.line_of(selected->key, entryLine),
                              assets
                            );
                            if (!value) {
                                valid = false;
                            } else if (named) {
                                converter.cases.push_back(std::move(*value));
                            } else if (caseName == "true") {
                                converter.whenTrue = std::move(*value);
                            } else {
                                converter.whenFalse = std::move(*value);
                            }
                        }
                        current = targetKind;
                    }
                    binding.converters.push_back(std::move(converter));
                }
            }
            if (valid && binding.twoWay && !aside) {
                const auto &sourceProperty = program.contract.properties[binding.source];
                if (sourceProperty.direction == program_direction::INPUT) {
                    reader.fail("UI_WRITE_TO_INPUT", pointer + "/source", sourceLine,
                      "A slider can write to a shared or out property. Use ONE_WAY for an input.");
                    valid = false;
                } else if (sourceKind != program_kind::FLOAT || !binding.converters.empty()) {
                    reader.fail("UI_KIND_MISMATCH", pointer, line, "A two-way slider needs an unconverted FLOAT");
                    valid = false;
                }
            }
            if (valid && binding.converters.empty() && sourceKind == program_kind::ASSET &&
                targetKind == program_kind::ASSET && !binding_asset_suits(binding.property, from->assetType)) {
                reader.fail(
                  "UI_KIND_MISMATCH",
                  pointer,
                  line,
                  std::format("'{}' holds another type of asset than \"{}\" takes", *sourceName, *propName)
                );
                valid = false;
            }
            if (valid && current == program_kind::LOCALISED_TEXT && targetKind == program_kind::STRING) {
                // The string tables that hold its words come with a later version.
                if (!aside) {
                    binding_set_aside(document.later, pointer + "/source", sourceLine, "showing a LOCALISED_TEXT");
                    aside = true;
                }
            } else if (valid && current != targetKind) {
                reader.fail(
                  "UI_KIND_MISMATCH",
                  pointer,
                  line,
                  std::format(
                    "the binding gives {} where the property takes {}",
                    program_kind_name(current),
                    program_kind_name(targetKind)
                  )
                );
                valid = false;
            }
            if (valid) {
                bound.insert(boundName);
            }
            if (valid && !aside) {
                if (binding.property == node_property::FONT) {
                    // The bound family may be none, which draws in the default one (12.8).
                    for (program_text_node &textNode : program.textNodes) {
                        if (textNode.nodeId == nodeEntry.id) {
                            textNode.source = program_family_source::BOUND;
                        }
                    }
                }
                program.bindings.push_back(std::move(binding));
            }
        }
        build_reverse_index(program);
    }

    /*---------------------------------------------------------------------------*/
    // The decoder's check

    bool binding_valid(const ui_program &program, const program_binding &binding) noexcept {
        const std::vector<program_property> &properties = program.contract.properties;
        if (binding.node >= program.nodes.size() || binding.source >= properties.size() ||
            binding.converters.size() > BINDING_MAX_CONVERTERS ||
            !binding_property_suits(program, program.nodes[binding.node], binding.property)) {
            return false;
        }
        const program_kind targetKind = node_property_kind(binding.property);
        program_kind current = properties[binding.source].kind;
        if (binding.twoWay && (binding.property != node_property::VALUE || current != program_kind::FLOAT ||
            !binding.converters.empty() || properties[binding.source].direction == program_direction::INPUT)) {
            return false;
        }
        if (binding.converters.empty() && current == program_kind::ASSET && targetKind == program_kind::ASSET &&
            !binding_asset_suits(binding.property, properties[binding.source].assetType)) {
            return false;
        }
        for (usize position = 0; position < binding.converters.size(); ++position) {
            const program_converter &converter = binding.converters[position];
            switch (converter.operation) {
                case program_converter::op::FMT: {
                    const auto is_number = [](const format_segment &segment) { return segment.number; };
                    const bool numberUsed = std::any_of(converter.format.begin(), converter.format.end(), is_number);
                    if (!binding_is_formatted(current) || (numberUsed && !binding_is_number(current))) {
                        return false;
                    }
                    current = program_kind::STRING;
                    break;
                }
                case program_converter::op::RATIO: {
                    const bool maximumValid = converter.ratioMember == PROGRAM_NONE
                      ? std::isfinite(converter.ratioValue) && converter.ratioValue > 0.0f
                      : converter.ratioMember < properties.size() &&
                        binding_is_number(properties[converter.ratioMember].kind);
                    if (!binding_is_number(current) || !maximumValid) {
                        return false;
                    }
                    current = program_kind::FLOAT;
                    break;
                }
                case program_converter::op::SELECT: {
                    if (position + 1 != binding.converters.size()) {
                        return false;
                    }
                    if (current == program_kind::ENUM) {
                        const u16 type = properties[binding.source].type;       // no converter gives an ENUM
                        const std::vector<program_enum> &enums = program.contract.enums;
                        const auto suits = [targetKind](const program_value &each) { return each.kind == targetKind; };
                        if (type >= enums.size() || converter.cases.size() != enums[type].values.size() ||
                            !std::all_of(converter.cases.begin(), converter.cases.end(), suits)) {
                            return false;
                        }
                    } else if (current != program_kind::BOOL || converter.whenTrue.kind != targetKind ||
                               converter.whenFalse.kind != targetKind) {
                        return false;
                    }
                    current = targetKind;
                    break;
                }
            }
        }
        return current == targetKind;
    }

    /*---------------------------------------------------------------------------*/
    // The reverse index

    std::vector<u16> binding_dependencies(const program_binding &binding) {
        std::vector<u16> members = {binding.source};
        for (const program_converter &converter : binding.converters) {
            if (converter.operation == program_converter::op::RATIO && converter.ratioMember != PROGRAM_NONE) {
                members.push_back(converter.ratioMember);
            }
        }
        std::sort(members.begin(), members.end());
        members.erase(std::unique(members.begin(), members.end()), members.end());
        return members;
    }

    void build_reverse_index(ui_program &program) {
        const usize properties = program.contract.properties.size();
        std::vector<std::vector<u16>> dependencies = {};
        dependencies.reserve(program.bindings.size());
        program.bindingStart.assign(properties + 1, 0);
        usize entries = 0;
        for (const program_binding &binding : program.bindings) {
            dependencies.push_back(binding_dependencies(binding));
            for (const u16 member : dependencies.back()) {
                ++program.bindingStart[member + 1u];
                ++entries;
            }
        }
        for (usize member = 0; member < properties; ++member) {
            program.bindingStart[member + 1] += program.bindingStart[member];
        }
        program.bindingsBySource.assign(entries, PROGRAM_NONE);
        std::vector<u32> next(program.bindingStart.begin(), program.bindingStart.end() - 1);
        for (usize index = 0; index < dependencies.size(); ++index) {
            for (const u16 member : dependencies[index]) {
                program.bindingsBySource[next[member]++] = static_cast<u16>(index);
            }
        }
    }

    std::span<const u16> ui_program::bindings_of(u16 member) const noexcept {
        if (static_cast<usize>(member) + 1 >= bindingStart.size()) {
            return {};
        }
        const u32 first = bindingStart[member];
        const u32 last = bindingStart[member + 1u];
        return std::span<const u16>(bindingsBySource).subspan(first, last - first);
    }

    /*---------------------------------------------------------------------------*/
    // The converters

    void format_bool(std::span<const format_segment> format, bool value, std::string &out) {
        binding_format(format, out, [value](std::string &text, bool) { text += value ? "true" : "false"; });
    }

    void format_int(std::span<const format_segment> format, i32 value, std::string &out) {
        binding_format(format, out, [value](std::string &text, bool number) {
            std::array<char, 16> buffer = {};
            const std::to_chars_result written = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
            const std::string_view digits(buffer.data(), static_cast<usize>(written.ptr - buffer.data()));
            if (number) {
                binding_append_grouped(text, digits);
            } else {
                text += digits;
            }
        });
    }

    void format_float(std::span<const format_segment> format, f32 value, std::string &out) {
        binding_format(format, out, [value](std::string &text, bool number) {
            binding_append_float(text, value, number);
        });
    }

    void format_text(std::span<const format_segment> format, std::string_view value, std::string &out) {
        binding_format(format, out, [value](std::string &text, bool) { text += value; });
    }

    f32 apply_ratio(f32 value, f32 maximum) noexcept {
        if (!std::isfinite(value) || !std::isfinite(maximum) || maximum <= 0.0f) {
            return 0.0f;
        }
        return std::clamp(value / maximum, 0.0f, 1.0f);
    }
}
