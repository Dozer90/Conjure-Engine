#include "binding_compiler.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <optional>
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
        constexpr std::array<std::string_view, 6> BINDING_TARGETS_LATER = {
          "font", "layout.x.anchor", "layout.x.anchor.start", "layout.y.anchor", "layout.y.anchor.start", "opacity"
        };

        struct binding_target {
            node_property property = node_property::VISIBLE;
            bool valid = false;
        };

        // Whether a node of that type and placement has the property.
        [[nodiscard]] bool binding_property_suits(const program_node &node, node_property property) noexcept {
            switch (property) {
                case node_property::VISIBLE:
                case node_property::COLOUR:
                    return true;
                case node_property::ENABLED:
                    return node.type == node_type::BUTTON;
                case node_property::LABEL_TEXT:
                    return node.type == node_type::LABEL;
                case node_property::IMAGE:
                    return node.type == node_type::IMAGE;
                case node_property::ANCHOR_END_X:
                    return node.x.placement == axis_placement::mode::STRETCH;
                case node_property::ANCHOR_END_Y:
                    return node.y.placement == axis_placement::mode::STRETCH;
            }
            return false;
        }

        [[nodiscard]] binding_target binding_target_of(const program_node &node, std::string_view name) noexcept {
            constexpr std::array<std::pair<std::string_view, node_property>, 7> names = {{
              {"visible", node_property::VISIBLE},
              {"colour", node_property::COLOUR},
              {"enabled", node_property::ENABLED},
              {"text", node_property::LABEL_TEXT},
              {"image", node_property::IMAGE},
              {"layout.x.anchor.end", node_property::ANCHOR_END_X},
              {"layout.y.anchor.end", node_property::ANCHOR_END_Y},
            }};
            for (const auto &[entryName, property] : names) {
                if (entryName == name) {
                    return binding_target{property, binding_property_suits(node, property)};
                }
            }
            return {};
        }

        [[nodiscard]] bool binding_is_number(program_kind kind) noexcept {
            return kind == program_kind::INT || kind == program_kind::FLOAT;
        }

        // A compiled `fmt` pattern: literal text with "{{" and "}}" for braces, and "{0}" or "{0, number}".
        [[nodiscard]] std::optional<std::vector<format_segment>> binding_parse_format(std::string_view pattern) {
            std::vector<format_segment> segments = {};
            std::string literal = {};
            const auto flush = [&] {
                if (!literal.empty()) {
                    segments.push_back(format_segment{.literal = std::move(literal)});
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
                const usize close = pattern.find('}', index);
                if (close == std::string_view::npos) {
                    return std::nullopt;
                }
                std::string inner = {};
                for (const char innerCharacter : pattern.substr(index + 1, close - index - 1)) {
                    if (innerCharacter != ' ') {
                        inner += innerCharacter;
                    }
                }
                if (inner != "0" && inner != "0,number") {
                    return std::nullopt;
                }
                flush();
                segments.push_back(format_segment{.placeholder = true, .number = inner != "0"});
                index = close;
            }
            flush();
            return segments;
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
                return program_kind::ASSET;
            case node_property::ANCHOR_END_X:
            case node_property::ANCHOR_END_Y:
                return program_kind::FLOAT;
        }
        return program_kind::BOOL;
    }

    void compile_bindings(
      json_reader &reader,
      const json_member &bindings,
      ui_program &program,
      std::vector<asset_site> &assets
    ) {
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
            if (!yyjson_is_uint(node->value)) {
                reader.fail("UI_SCHEMA", pointer + "/node", nodeLine, "\"node\" must be a node id");
                continue;
            }
            const auto names_node = [node](const program_node &entry) {
                return yyjson_is_uint(node->value) && entry.id == yyjson_get_uint(node->value);
            };
            const auto nodeEntry = std::find_if(program.nodes.begin(), program.nodes.end(), names_node);
            if (nodeEntry == program.nodes.end()) {
                reader.fail("UI_UNKNOWN_NODE", pointer + "/node", nodeLine, "\"node\" names no node of the document");
                continue;
            }
            binding.node = static_cast<u16>(nodeEntry - program.nodes.begin());
            const std::optional<std::string_view> propName = reader.read_string(*prop, pointer + "/prop");
            if (!propName) {
                continue;
            }
            const u32 propLine = reader.line_of(prop->key, line);
            const binding_target target = binding_target_of(*nodeEntry, *propName);
            if (!target.valid) {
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
            const auto same = [&binding](const program_binding &other) {
                return other.node == binding.node && other.property == binding.property;
            };
            if (std::find_if(program.bindings.begin(), program.bindings.end(), same) != program.bindings.end()) {
                reader.fail("UI_DUPLICATE_BINDING", pointer + "/prop", propLine, "the property is already bound");
                valid = false;
            }

            if (const json_member *mode = find_member(members, "mode")) {
                if (const std::optional<std::string_view> text = reader.read_string(*mode, pointer + "/mode")) {
                    const u32 modeLine = reader.line_of(mode->key, line);
                    if (*text == "TWO_WAY" || *text == "REPORT") {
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
            const u16 member = contract.find(*sourceName);
            if (member == PROGRAM_NONE || member >= contract.properties.size()) {
                reader.fail(
                  "UI_UNKNOWN_MEMBER",
                  pointer + "/source",
                  sourceLine,
                  std::format("'{}' is not a property of the contract", *sourceName)
                );
                continue;
            }
            binding.source = member;

            // The converters, kind by kind.
            const program_kind targetKind = node_property_kind(binding.property);
            program_kind current = contract.properties[member].kind;
            if (const json_member *convert = find_member(members, "convert")) {
                const u32 convertLine = reader.line_of(convert->key, line);
                if (!yyjson_is_arr(convert->value) || yyjson_arr_size(convert->value) > BINDING_MAX_CONVERTERS) {
                    reader.fail(
                      "UI_SCHEMA",
                      pointer + "/convert",
                      convertLine,
                      std::format("\"convert\" must be an array of at most {} converters", BINDING_MAX_CONVERTERS)
                    );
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
                        if (current == program_kind::COLOUR || current == program_kind::ASSET) {
                            mismatch("BOOL, INT, FLOAT or STRING");
                            break;
                        }
                        const std::optional<std::string_view> pattern = reader.read_string(entry, entryPointer);
                        std::optional<std::vector<format_segment>> segments = pattern
                          ? binding_parse_format(*pattern)
                          : std::nullopt;
                        const bool numeric = current == program_kind::INT || current == program_kind::FLOAT;
                        const auto is_number = [](const format_segment &segment) { return segment.number; };
                        const bool numberUsed = segments && std::any_of(segments->begin(), segments->end(), is_number);
                        if (pattern && (!segments || (numberUsed && !numeric))) {
                            reader.fail(
                              "UI_FORMAT_INVALID",
                              entryPointer,
                              entryLine,
                              "a pattern holds text, {{ and }} for braces, {0} and, for a number, {0, number}"
                            );
                        }
                        if (!segments || (numberUsed && !numeric)) {
                            valid = false;
                            break;
                        }
                        converter.format = std::move(*segments);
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
                            const u16 maximum = contract.find(maximumName);
                            const bool numberProperty = maximum < contract.properties.size() &&
                              (contract.properties[maximum].kind == program_kind::INT ||
                               contract.properties[maximum].kind == program_kind::FLOAT);
                            if (!numberProperty) {
                                reader.fail(
                                  maximum < contract.properties.size() ? "UI_KIND_MISMATCH" : "UI_UNKNOWN_MEMBER",
                                  entryPointer,
                                  entryLine,
                                  std::format("'{}' is not an INT or FLOAT property of the contract", maximumName)
                                );
                                valid = false;
                                break;
                            }
                            converter.ratioMember = maximum;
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
                        if (current != program_kind::BOOL) {
                            mismatch("BOOL");
                            break;
                        }
                        if (position + 1 != count) {
                            reader.fail("UI_SCHEMA", entryPointer, entryLine, "\"select\" is the last converter");
                            valid = false;
                            break;
                        }
                        if (!yyjson_is_obj(entry.value)) {
                            reader.fail("UI_SCHEMA", entryPointer, entryLine, "\"select\" maps \"true\" and \"false\"");
                            valid = false;
                            break;
                        }
                        const std::vector<json_member> cases = reader.members(
                          entry.value,
                          entryPointer,
                          BINDING_SELECT_MEMBERS,
                          {},
                          "a BOOL select"
                        );
                        for (const std::string_view caseName : BINDING_SELECT_MEMBERS) {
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
                              selected->value,
                              targetKind,
                              PROGRAM_STRING_MAX_BYTES,
                              std::format("{}/{}", entryPointer, caseName),
                              reader.line_of(selected->key, entryLine),
                              assets
                            );
                            if (!value) {
                                valid = false;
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
            if (valid && current != targetKind) {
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
            !binding_property_suits(program.nodes[binding.node], binding.property)) {
            return false;
        }
        const program_kind targetKind = node_property_kind(binding.property);
        program_kind current = properties[binding.source].kind;
        for (usize position = 0; position < binding.converters.size(); ++position) {
            const program_converter &converter = binding.converters[position];
            switch (converter.operation) {
                case program_converter::op::FMT: {
                    const auto is_number = [](const format_segment &segment) { return segment.number; };
                    const bool numberUsed = std::any_of(converter.format.begin(), converter.format.end(), is_number);
                    if (current == program_kind::COLOUR || current == program_kind::ASSET ||
                        (numberUsed && !binding_is_number(current))) {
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
                case program_converter::op::SELECT:
                    if (current != program_kind::BOOL || position + 1 != binding.converters.size() ||
                        converter.whenTrue.kind != targetKind || converter.whenFalse.kind != targetKind) {
                        return false;
                    }
                    current = targetKind;
                    break;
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
