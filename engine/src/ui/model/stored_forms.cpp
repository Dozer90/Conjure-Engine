#include "stored_forms.h"

#include "literal.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <initializer_list>
#include <limits>
#include <utility>

namespace conjure::ui::detail {

    namespace {

        using form_names = std::initializer_list<std::string_view>;

        constexpr std::array<std::string_view, 11> POPUP_MEMBERS = {
          "anchor", "side", "align", "flip", "offset", "matchWidth", "openOn", "delay", "focus", "dismiss",
          "defaultFocus"
        };
        constexpr std::array<std::string_view, 2> POPUP_ROW_MEMBERS = {"node", "row"};
        constexpr std::array<std::string_view, 2> POPUP_DISMISS_MEMBERS = {"outside", "passInside"};
        constexpr std::array<std::string_view, 4> POPUP_SIDES = {"BELOW", "ABOVE", "RIGHT", "LEFT"};
        constexpr std::array<std::string_view, 3> FORM_ALIGNMENTS = {"START", "CENTRE", "END"};
        constexpr std::array<std::string_view, 4> POPUP_OPENERS = {"MANUAL", "PRESS", "HOVER", "CONTEXT"};
        constexpr std::array<std::string_view, 2> POPUP_FOCUS = {"TRAP", "NONE"};
        constexpr std::array<std::string_view, 3> POPUP_OUTSIDE = {"CONSUME", "PASS", "NONE"};
        constexpr u8 POPUP_OPEN_ON_HOVER = 2;               // in POPUP_OPENERS

        constexpr std::array<std::string_view, 1> HOVER_MEMBERS = {"delay"};

        constexpr std::array<std::string_view, 6> TEXT_FILTERS = {
          "ANY", "PRINTABLE", "DIGITS", "INTEGER", "DECIMAL", "ALPHANUMERIC"
        };
        constexpr std::array<std::string_view, 2> TEXT_BEGIN_EDIT = {"PRESS", "RELEASE"};
        constexpr std::array<std::string_view, 2> TEXT_COMMIT = {"EACH_EDIT", "ON_END"};
        constexpr std::array<std::string_view, 4> NUMERIC_MEMBERS = {"min", "max", "decimals", "step"};
        constexpr f64 TEXT_INPUT_MAX_LENGTH = 16384.0;      // code points
        constexpr f64 TEXT_INPUT_MAX_DECIMALS = 6.0;

        constexpr std::array<std::string_view, 12> VALUE_DRAG_MEMBERS = {
          "mode", "axis", "track", "travel", "target", "range", "clamp", "step", "keyStep", "trackPress", "pageStep",
          "wheelStep"
        };
        constexpr std::array<std::string_view, 4> MOVE_DRAG_MEMBERS = {"mode", "target", "axis", "bounds"};
        constexpr std::array<std::string_view, 3> DRAG_AXES = {"X", "Y", "BOTH"};
        constexpr std::array<std::string_view, 2> DRAG_TRACK_PRESS = {"NONE", "PAGE"};
        constexpr std::array<std::string_view, 2> DRAG_BOUNDS = {"PARENT", "NONE"};
        constexpr std::array<std::string_view, 1> RAISE_MODES = {"ON_PRESS"};
        constexpr std::array<std::string_view, 6> DRAG_SOURCE_MEMBERS = {
          "type", "payload", "preview", "previewOpacity", "keyAction", "enabled"
        };
        constexpr std::array<std::string_view, 2> DRAG_PREVIEWS = {"SOURCE", "NONE"};
        constexpr std::array<std::string_view, 2> DRAG_PREVIEW_MEMBERS = {"use", "set"};
        constexpr std::array<std::string_view, 2> DROP_TARGET_MEMBERS = {"accepts", "when"};

        constexpr std::array<std::string_view, 6> REPEAT_MEMBERS = {
          "source", "key", "template", "bind", "virtual", "tree"
        };
        constexpr std::array<std::string_view, 3> VIRTUAL_MEMBERS = {"extent", "overscan", "scaleWithText"};
        constexpr std::array<std::string_view, 3> TREE_MEMBERS = {"parent", "indent", "expanded"};
        constexpr std::string_view PROMPT_SOURCE = "input.prompts";     // the live prompt list, keyed by "Action"
        constexpr f64 VIRTUAL_MAX_EXTENT = 4096.0;
        constexpr f64 VIRTUAL_MAX_OVERSCAN = 8.0;
        constexpr f32 TREE_MAX_INDENT = 256.0f;

        constexpr std::array<std::string_view, 6> COLUMN_SET_MEMBERS = {
          "gap", "list", "source", "width", "weight", "align"
        };
        constexpr usize COLUMN_SET_MAX = 1024;
        constexpr std::array<std::string_view, 2> COLUMN_MEMBERS = {"size", "align"};
        constexpr std::array<std::string_view, 5> COLUMN_SIZE_MEMBERS = {"mode", "value", "weight", "min", "max"};
        constexpr std::array<std::string_view, 3> COLUMN_SIZE_MODES = {"FIT", "FIXED", "FILL"};

        constexpr std::array<std::string_view, 2> WORLD_MEMBERS = {"route", "engage"};
        constexpr std::array<std::string_view, 2> WORLD_ROUTES = {"TEXTURE", "DIRECT"};
        constexpr std::array<std::string_view, 2> WORLD_ENGAGE = {"NEVER", "ON_INTERACT"};
        constexpr std::array<std::string_view, 7> WORLD_ANCHOR_MEMBERS = {
          "source", "offsetM", "offsetPx", "edgeClamp", "distanceScale", "hideBehindCamera", "occlusion"
        };
        constexpr std::array<std::string_view, 3> DISTANCE_SCALE_MEMBERS = {"near", "far", "min"};
        constexpr std::array<std::string_view, 3> OCCLUSION_MEMBERS = {"mode", "occludedOpacity", "radius"};
        constexpr std::array<std::string_view, 1> OCCLUSION_MODES = {"HIDE"};

        constexpr std::array<std::string_view, 6> SCROLL_TO_MEMBERS = {"do", "node", "index", "key", "align", "focus"};
        constexpr std::array<std::string_view, 4> SCROLL_TO_ALIGNMENTS = {"NEAREST", "START", "CENTRE", "END"};
        constexpr std::array<std::string_view, 5> EXPAND_MEMBERS = {"do", "node", "key", "state", "descendants"};

        [[nodiscard]] std::string_view form_text(yyjson_val *value) noexcept {
            return {yyjson_get_str(value), yyjson_get_len(value)};
        }

        [[nodiscard]] bool within_f32(f64 number) noexcept {
            return std::fabs(number) <= static_cast<f64>(std::numeric_limits<f32>::max());
        }

        [[nodiscard]] const program_field *field_of(const program_record &record, std::string_view name) noexcept {
            for (const program_field &field : record.fields) {
                if (field.name == name) {
                    return &field;
                }
            }
            return nullptr;
        }
    }

    stored_form_reader::stored_form_reader(json_reader &reader, parsed_document &out) :
        mReader(reader),
        mOut(out),
        mFacts(out.facts) {}

    /*---------------------------------------------------------------------------*/
    // The document's part

    void stored_form_reader::begin(yyjson_val *root, std::string_view kind) {
        mKind = std::string(kind);
        yyjson_arr_iter iterator = yyjson_arr_iter_with(yyjson_obj_get(root, "spawns"));
        while (yyjson_val *spawn = yyjson_arr_iter_next(&iterator)) {
            if (yyjson_is_str(spawn)) {
                mSpawns.insert(form_text(spawn));
            }
        }
        mScripted = yyjson_obj_get(root, "script") != nullptr;
    }

    void stored_form_reader::refuse(std::string pointer, u32 line, std::string_view what) {
        mOut.later.push_back(ui_diagnostic{
          .code = "UI_NOT_YET_SUPPORTED",
          .file = {},
          .pointer = std::move(pointer),
          .line = line,
          .message = std::format("{} is not supported in this version of the engine", what),
        });
    }

    void stored_form_reader::read_world(const json_member &member) {
        const u32 line = mReader.line_of(member.key, 1);
        if (mKind != "SCREEN") {
            mReader.fail("UI_WORLD_NOT_SCREEN", "/world", line, "only a SCREEN can be an in-world panel");
            return;
        }
        bool valid = true;
        const std::vector<json_member> members = object_members(member, "/world", WORLD_MEMBERS, "a \"world\"", valid);
        if (!valid) {
            return;
        }
        (void) read_name_of(members, "engage", "/world", WORLD_ENGAGE);
        if (read_name_of(members, "route", "/world", WORLD_ROUTES).value_or(0) == 1) {
            mReader.fail(
              "UI_ROUTE_NOT_SUPPORTED",
              "/world/route",
              mReader.line_of(find_member(members, "route")->key, line),
              "route DIRECT is not built in this version; use TEXTURE"
            );
            return;
        }
        refuse("/world", line, "an in-world panel (\"world\")");
    }

    void stored_form_reader::read_node(
      std::span<const json_member> members,
      const std::string &pointer,
      u32 line,
      u16 index,
      u16 templateOf,
      bool textInput
    ) {
        if (mFacts.size() <= index) {
            mFacts.resize(static_cast<usize>(index) + 1);
        }
        mFacts[index].templateOf = templateOf;
        mFacts[index].textInput = textInput;
        mFacts[index].focusable = textInput || mOut.program.nodes[index].type == node_type::BUTTON;
        const auto at = [&pointer](std::string_view name) { return std::format("{}/{}", pointer, name); };

        const json_member *popup = find_member(members, "popup");
        if (popup != nullptr) {
            read_popup(*popup, at("popup"), index);
        }
        if (const json_member *open = find_member(members, "open")) {
            (void) mReader.read_bool(*open, at("open"));
            if (popup == nullptr) {
                const u32 openLine = mReader.line_of(open->key, line);
                mReader.fail("UI_SCHEMA", at("open"), openLine, "only a popup is open or closed");
            }
        }
        if (const json_member *hover = find_member(members, "hover")) {
            mFacts[index].hover = true;
            read_hover(*hover, at("hover"));
        }
        if (textInput) {
            read_text_input(members, pointer, line);
        }
        if (const json_member *drag = find_member(members, "drag")) {
            read_drag(*drag, at("drag"), index);
        }
        if (const json_member *raise = find_member(members, "raise")) {
            if (mReader.read_choice(*raise, at("raise"), RAISE_MODES)) {
                refuse(at("raise"), mReader.line_of(raise->key, line), "\"raise\"");
            }
        }
        if (const json_member *source = find_member(members, "dragSource")) {
            mFacts[index].dragSource = true;
            mFacts[index].focusable = true;
            read_drag_source(*source, at("dragSource"));
        }
        if (const json_member *target = find_member(members, "dropTarget")) {
            mFacts[index].dropTarget = true;
            read_drop_target(*target, at("dropTarget"));
        }
        if (const json_member *paging = find_member(members, "paging")) {
            mFacts[index].paged = mReader.read_bool(*paging, at("paging")).value_or(false);
            if (mFacts[index].paged) {
                refuse(at("paging"), mReader.line_of(paging->key, line), "a paged scroll view");
            }
        }
        if (const json_member *repeat = find_member(members, "repeat")) {
            const json_member *children = find_member(members, "children");
            read_repeat(*repeat, at("repeat"), index, children != nullptr && yyjson_arr_size(children->value) > 0);
        }
        const container_layout &container = mOut.program.nodes[index].container;
        if (const json_member *columns = find_member(members, "columns")) {
            // A grid's own "columns" is a number; a set is for the rows inside.
            if (container.kind != container_kind::GRID || yyjson_is_obj(columns->value)) {
                read_columns(*columns, at("columns"));
            }
        }
        if (const json_member *cells = find_member(members, "cells")) {
            const u32 cellsLine = mReader.line_of(cells->key, line);
            const bool row = container.kind == container_kind::STACK && container.axis == container_axis::ROW;
            const std::optional<bool> on = mReader.read_bool(*cells, at("cells"));
            if (on && !row) {
                mReader.fail("UI_CELLS_NOT_ROW", at("cells"), cellsLine, "only a ROW stack holds the cells of a row");
            } else if (on.value_or(false)) {
                refuse(at("cells"), cellsLine, "a cells stack");
            }
        }
        if (const json_member *anchor = find_member(members, "worldAnchor")) {
            read_world_anchor(*anchor, at("worldAnchor"));
        }
        if (const json_member *occlusion = find_member(members, "occlusion")) {
            mReader.fail(
              "UI_OCCLUSION_NOT_ANCHORED",
              at("occlusion"),
              mReader.line_of(occlusion->key, line),
              "\"occlusion\" is a member of a node's \"worldAnchor\""
            );
        }
        read_node_behaviour(members, pointer, line, index);
    }

    void stored_form_reader::resolve() {
        for (const std::function<void()> &check : mReferences) {
            check();
        }
        mReferences.clear();
    }

    /*---------------------------------------------------------------------------*/
    // Reading values

    std::vector<json_member> stored_form_reader::object_members(
      const json_member &member,
      const std::string &pointer,
      std::span<const std::string_view> known,
      std::string_view where,
      bool &valid
    ) {
        valid = yyjson_is_obj(member.value);
        if (!valid) {
            const u32 line = mReader.line_of(member.key, 1);
            mReader.fail("UI_SCHEMA", pointer, line, std::format("{} must be a JSON object", where));
            return {};
        }
        return mReader.members(member.value, pointer, known, {}, where);
    }

    // A value form (10.2): a literal of 'kind', or a text, which is a path or an expression that is looked at when the
    // form runs. Returns a number's literal.
    std::optional<f64> stored_form_reader::read_form(
      yyjson_val *value,
      const std::string &pointer,
      u32 line,
      program_kind kind
    ) {
        if (yyjson_is_str(value) && yyjson_get_len(value) > 0) {
            return std::nullopt;
        }
        const f64 number = yyjson_get_num(value);
        bool valid = false;
        if (kind == program_kind::BOOL) {
            valid = yyjson_is_bool(value);
        } else if (kind == program_kind::INT) {
            valid = yyjson_is_int(value) && number >= static_cast<f64>(std::numeric_limits<i32>::min()) &&
              number <= static_cast<f64>(std::numeric_limits<i32>::max());
        } else {
            valid = yyjson_is_num(value) && within_f32(number);
        }
        if (!valid) {
            const std::string_view name = program_kind_name(kind);
            mReader.fail("UI_SCHEMA", pointer, line, std::format("the value must be {} or the name of one", name));
            return std::nullopt;
        }
        return kind == program_kind::BOOL ? std::nullopt : std::optional<f64>(number);
    }

    std::optional<f64> stored_form_reader::read_form(
      std::span<const json_member> members,
      std::string_view name,
      const std::string &pointer,
      program_kind kind
    ) {
        const json_member *member = find_member(members, name);
        if (member == nullptr) {
            return std::nullopt;
        }
        return read_form(member->value, std::format("{}/{}", pointer, name), mReader.line_of(member->key, 1), kind);
    }

    void stored_form_reader::check_keys(yyjson_val *object, const std::string &pointer, u32 line) {
        using entry = std::pair<std::string_view, yyjson_val *>;
        std::vector<entry> keys = {};
        yyjson_obj_iter iterator = yyjson_obj_iter_with(object);
        while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
            keys.emplace_back(form_text(key), key);
        }
        std::ranges::stable_sort(keys, {}, &entry::first);
        for (usize index = 1; index < keys.size(); ++index) {
            const auto &[name, key] = keys[index];
            if (name == keys[index - 1].first) {
                mReader.fail(
                  "UI_SCHEMA",
                  std::format("{}/{}", pointer, pointer_token(name)),
                  mReader.line_of(key, line),
                  std::format("'{}' appears twice", name)
                );
            }
        }
    }

    // An object whose values are of kinds that another document or the registry declares: value forms, and with
    // 'literals' the literals of every kind, a text by its key, a colour, a record and a list among them.
    void stored_form_reader::read_values(const json_member &member, const std::string &pointer, bool literals) {
        const u32 line = mReader.line_of(member.key, 1);
        if (!yyjson_is_obj(member.value)) {
            mReader.fail("UI_SCHEMA", pointer, line, std::format("\"{}\" must be a JSON object", member.name));
            return;
        }
        check_keys(member.value, pointer, line);
        // A colour is four numbers, and a list's rows are objects.
        const auto is_array = [](yyjson_val *value) {
            usize numbers = 0;
            usize rows = 0;
            yyjson_arr_iter items = yyjson_arr_iter_with(value);
            while (yyjson_val *item = yyjson_arr_iter_next(&items)) {
                numbers += yyjson_is_num(item) ? 1u : 0u;
                rows += yyjson_is_obj(item) ? 1u : 0u;
            }
            const usize count = yyjson_arr_size(value);
            return yyjson_is_arr(value) && (rows == count || (numbers == count && count == 4));
        };
        yyjson_obj_iter iterator = yyjson_obj_iter_with(member.value);
        while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
            yyjson_val *value = yyjson_obj_iter_get_val(key);
            const bool scalar = yyjson_is_bool(value) || yyjson_is_num(value) || yyjson_is_str(value);
            if (!scalar && !(literals && (yyjson_is_obj(value) || is_array(value)))) {
                mReader.fail(
                  "UI_SCHEMA",
                  std::format("{}/{}", pointer, pointer_token(form_text(key))),
                  mReader.line_of(key, line),
                  literals ? "a value here is a number, a text, true, false, a colour, a record or a list of rows"
                           : "a value here is a number, a text, true or false"
                );
            }
        }
    }

    void stored_form_reader::read_flag(
      std::span<const json_member> members,
      std::string_view name,
      const std::string &pointer
    ) {
        if (const json_member *member = find_member(members, name)) {
            (void) mReader.read_bool(*member, std::format("{}/{}", pointer, name));
        }
    }

    std::optional<u8> stored_form_reader::read_name_of(
      std::span<const json_member> members,
      std::string_view name,
      const std::string &pointer,
      std::span<const std::string_view> names
    ) {
        const json_member *member = find_member(members, name);
        if (member == nullptr) {
            return std::nullopt;
        }
        return mReader.read_choice(*member, std::format("{}/{}", pointer, name), names);
    }

    void stored_form_reader::read_numbers(const json_member &member, const std::string &pointer, usize count) {
        bool valid = yyjson_is_arr(member.value) && yyjson_arr_size(member.value) == count;
        for (usize index = 0; index < count && valid; ++index) {
            yyjson_val *item = yyjson_arr_get(member.value, index);
            valid = yyjson_is_num(item) && within_f32(yyjson_get_num(item));
        }
        if (!valid) {
            mReader.fail(
              "UI_SCHEMA",
              pointer,
              mReader.line_of(member.key, 1),
              std::format("\"{}\" must be an array of {} numbers", member.name, count)
            );
        }
    }

    std::optional<u32> stored_form_reader::read_node_id(yyjson_val *value, const std::string &pointer, u32 line) {
        const std::optional<u32> id = mReader.read_id_value(value);
        if (!id) {
            mReader.fail("UI_SCHEMA", pointer, line, "a node is named by its id");
        }
        return id;
    }

    bool stored_form_reader::is_inside(u16 node, u16 ancestor) const noexcept {
        for (u16 current = node; current != PROGRAM_NONE; current = mOut.program.nodes[current].parent) {
            if (current == ancestor) {
                return true;
            }
        }
        return false;
    }

    const program_record *stored_form_reader::find_record(u16 index) const noexcept {
        const std::vector<program_record> &records = mOut.program.contract.records;
        return index < records.size() ? &records[index] : nullptr;
    }

    bool stored_form_reader::read_action_name(const json_member &member, const std::string &pointer) {
        const std::optional<std::string_view> name = mReader.read_string(member, pointer);
        if (!name) {
            return false;
        }
        const auto is_digit = [](char character) { return character >= '0' && character <= '9'; };
        const auto allowed = [&is_digit](char character) {
            return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
              is_digit(character) || character == '_';
        };
        if (name->empty() || is_digit(name->front()) || !std::all_of(name->begin(), name->end(), allowed)) {
            mReader.fail(
              "UI_NAME_INVALID",
              pointer,
              mReader.line_of(member.key, 1),
              std::format("'{}' is not the name of an input action, such as CONTEXT", *name)
            );
            return false;
        }
        return true;
    }

    /*---------------------------------------------------------------------------*/
    // Popups and hover (11.8, 14.11)

    void stored_form_reader::read_popup(const json_member &member, const std::string &pointer, u16 index) {
        const u32 line = mReader.line_of(member.key, 1);
        const u16 parent = mOut.program.nodes[index].parent;
        mFacts[index].popup = true;
        if (parent == PROGRAM_NONE && mKind != "WIDGET") {
            mReader.fail("UI_POPUP_ON_ROOT", pointer, line, "the root of a screen, modal or overlay is no popup");
        }
        bool valid = true;
        const std::vector<json_member> members = object_members(member, pointer, POPUP_MEMBERS, "a \"popup\"", valid);
        if (!valid) {
            return;
        }
        const std::optional<u8> side = read_name_of(members, "side", pointer, POPUP_SIDES);
        (void) read_name_of(members, "align", pointer, FORM_ALIGNMENTS);
        read_flag(members, "flip", pointer);
        if (const json_member *offset = find_member(members, "offset")) {
            (void) mReader.read_number(*offset, pointer + "/offset");
        }
        if (const json_member *match = find_member(members, "matchWidth")) {
            const bool on = mReader.read_bool(*match, pointer + "/matchWidth").value_or(false);
            if (on && side.value_or(0) > 1) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer + "/matchWidth",
                  mReader.line_of(match->key, line),
                  "\"matchWidth\" is for a popup BELOW or ABOVE its anchor"
                );
            }
        }
        const u8 opener = read_name_of(members, "openOn", pointer, POPUP_OPENERS).value_or(0);
        const bool hoverOpens = opener == POPUP_OPEN_ON_HOVER;
        if (const json_member *delay = find_member(members, "delay")) {
            const u32 delayLine = mReader.line_of(delay->key, line);
            if (read_form(delay->value, pointer + "/delay", delayLine, program_kind::FLOAT).value_or(0.0) < 0.0) {
                mReader.fail("UI_SCHEMA", pointer + "/delay", delayLine, "\"delay\" is 0 or more seconds");
            } else if (!hoverOpens) {
                warn(
                  "UI_POPUP_DELAY_UNUSED",
                  pointer + "/delay",
                  delayLine,
                  "\"delay\" counts only with \"openOn\": \"HOVER\""
                );
            }
        }
        const bool traps = read_name_of(members, "focus", pointer, POPUP_FOCUS).value_or(0) == 0;
        if (const json_member *dismiss = find_member(members, "dismiss")) {
            const std::string dismissPointer = pointer + "/dismiss";
            bool parted = true;
            const std::vector<json_member> parts =
              object_members(*dismiss, dismissPointer, POPUP_DISMISS_MEMBERS, "a popup's \"dismiss\"", parted);
            (void) read_name_of(parts, "outside", dismissPointer, POPUP_OUTSIDE);
            if (const json_member *inside = find_member(parts, "passInside")) {
                read_popup_anchor(*inside, dismissPointer + "/passInside", index, false);
            }
        }
        if (const json_member *anchor = find_member(members, "anchor")) {
            const std::string anchorPointer = pointer + "/anchor";
            if (yyjson_is_obj(anchor->value)) {
                const u32 anchorLine = mReader.line_of(anchor->key, line);
                read_popup_row(anchor->value, anchorPointer, anchorLine, index, true, hoverOpens);
            } else if (!yyjson_is_str(anchor->value) || form_text(anchor->value) != "POINTER") {
                read_popup_anchor(*anchor, anchorPointer, index, hoverOpens);
            } else if (hoverOpens && parent != PROGRAM_NONE) {
                mFacts[parent].hover = true;    // at the pointer, over the node that holds the popup
            }
        } else if (hoverOpens && parent != PROGRAM_NONE) {
            mFacts[parent].hover = true;
        }
        if (const json_member *focus = find_member(members, "defaultFocus")) {
            const std::string focusPointer = pointer + "/defaultFocus";
            if (yyjson_is_obj(focus->value)) {
                read_popup_row(focus->value, focusPointer, mReader.line_of(focus->key, line), index, false, false);
            } else {
                read_node_reference(*focus, focusPointer, "UI_UNKNOWN_NODE", true);
            }
        }
        if (traps) {
            mReferences.emplace_back([this, pointer, line, index] {
                // Nodes stand in pre-order: those inside follow the popup, each under it or under another of them.
                const std::vector<program_node> &nodes = mOut.program.nodes;
                for (usize node = index; node < mFacts.size(); ++node) {
                    if (node > index && (nodes[node].parent < index || nodes[node].parent == PROGRAM_NONE)) {
                        break;
                    }
                    if (mFacts[node].focusable || mFacts[node].opaque) {
                        return;
                    }
                }
                warn(
                  "UI_POPUP_NO_FOCUS",
                  pointer,
                  line,
                  "the popup traps the focus and holds nothing that takes it; \"focus\": \"NONE\" leaves it where it is"
                );
            });
        }
        refuse(pointer, line, "a popup");
    }

    void stored_form_reader::warn(std::string_view code, std::string pointer, u32 line, std::string message) {
        mOut.warnings.push_back(ui_diagnostic{
          .code = std::string(code),
          .file = {},
          .pointer = std::move(pointer),
          .line = line,
          .message = std::move(message),
        });
    }

    void stored_form_reader::read_popup_anchor(
      const json_member &member,
      const std::string &pointer,
      u16 popup,
      bool hoverOpens
    ) {
        const u32 line = mReader.line_of(member.key, 1);
        const std::optional<u32> id = read_node_id(member.value, pointer, line);
        if (!id) {
            return;
        }
        mReferences.emplace_back([this, pointer, line, popup, hoverOpens, wanted = *id] {
            const std::optional<u16> node = mOut.find_node(wanted);
            if (!node || is_inside(*node, popup)) {
                mReader.fail(
                  "UI_POPUP_ANCHOR_INVALID",
                  pointer,
                  line,
                  node ? "the node here is one outside the popup" : "it names no node of the document"
                );
            } else if (hoverOpens) {
                mFacts[*node].hover = true;
            }
        });
    }

    // {"node": <a node of a repeat's row template>, "row": <which row>}: where a popup is anchored, or what it focuses.
    void stored_form_reader::read_popup_row(
      yyjson_val *value,
      const std::string &pointer,
      u32 line,
      u16 popup,
      bool anchor,
      bool hoverOpens
    ) {
        const std::vector<json_member> members =
          mReader.members(value, pointer, POPUP_ROW_MEMBERS, {}, "a node of a repeat's row");
        const json_member *node = find_member(members, "node");
        if (node == nullptr || find_member(members, "row") == nullptr) {
            mReader.fail("UI_SCHEMA", pointer, line, "a node of a repeat's row is a \"node\" and a \"row\"");
            return;
        }
        (void) read_form(members, "row", pointer, program_kind::INT);
        const std::string nodePointer = pointer + "/node";
        const u32 nodeLine = mReader.line_of(node->key, line);
        const std::optional<u32> id = read_node_id(node->value, nodePointer, nodeLine);
        if (!id) {
            return;
        }
        mReferences.emplace_back([this, nodePointer, nodeLine, popup, anchor, hoverOpens, wanted = *id] {
            const std::optional<u16> found = mOut.find_node(wanted);
            if (!found || (anchor && is_inside(*found, popup))) {
                mReader.fail(
                  anchor ? "UI_POPUP_ANCHOR_INVALID" : "UI_UNKNOWN_NODE",
                  nodePointer,
                  nodeLine,
                  found ? "the node here is one outside the popup" : "it names no node of the document"
                );
            } else if (mFacts[*found].templateOf == PROGRAM_NONE) {
                mReader.fail(
                  "UI_POPUP_ROW_INVALID",
                  nodePointer,
                  nodeLine,
                  "the node is in no repeat's row template, so it has no rows"
                );
            } else if (!anchor && mFacts[*found].unfocusable) {
                mReader.fail(
                  "UI_FOCUS_TARGET_NOT_FOCUSABLE",
                  nodePointer,
                  nodeLine,
                  "the node says \"focusable\": false, so it never takes the focus"
                );
            } else if (hoverOpens) {
                mFacts[*found].hover = true;
            }
        });
    }

    void stored_form_reader::read_hover(const json_member &member, const std::string &pointer) {
        const u32 line = mReader.line_of(member.key, 1);
        bool valid = true;
        const std::vector<json_member> members = object_members(member, pointer, HOVER_MEMBERS, "a \"hover\"", valid);
        if (!valid) {
            return;
        }
        if (find_member(members, "delay") == nullptr) {
            mReader.fail("UI_SCHEMA", pointer + "/delay", line, "a \"hover\" needs a \"delay\" in seconds");
        } else if (read_form(members, "delay", pointer, program_kind::FLOAT).value_or(0.0) < 0.0) {
            mReader.fail("UI_SCHEMA", pointer + "/delay", line, "\"delay\" is 0 or more seconds");
        }
        refuse(pointer, line, "a node's \"hover\"");
    }

    /*---------------------------------------------------------------------------*/
    // Text fields (12.5)

    void stored_form_reader::read_text_input(
      std::span<const json_member> members,
      const std::string &pointer,
      u32 line
    ) {
        const auto invalid = [this, line, &pointer](const json_member &member, std::string message) {
            mReader.fail(
              "UI_TEXT_INPUT_INVALID",
              std::format("{}/{}", pointer, member.name),
              mReader.line_of(member.key, line),
              std::move(message)
            );
        };
        const auto read_value = [this, line, members, &pointer](std::string_view name, program_kind kind) {
            const json_member *member = find_member(members, name);
            if (member == nullptr) {
                return;
            }
            (void) read_literal(
              mReader,
              mOut.program.contract,
              member->value,
              literal_type{.kind = kind},
              std::format("{}/{}", pointer, name),
              mReader.line_of(member->key, line),
              mOut.assets
            );
        };
        read_value("text", program_kind::STRING);
        read_value("placeholder", program_kind::LOCALISED_TEXT);
        read_value("font", program_kind::ASSET);
        read_flag(members, "readOnly", pointer);
        read_flag(members, "selectOnFocus", pointer);
        (void) read_name_of(members, "beginEdit", pointer, TEXT_BEGIN_EDIT);
        (void) read_name_of(members, "commit", pointer, TEXT_COMMIT);
        const std::optional<u8> filter = read_name_of(members, "filter", pointer, TEXT_FILTERS);
        const json_member *mask = find_member(members, "mask");
        const json_member *multiline = find_member(members, "multiline");
        const bool masked = mask != nullptr && mReader.read_bool(*mask, pointer + "/mask").value_or(false);
        const bool lines =
          multiline != nullptr && mReader.read_bool(*multiline, pointer + "/multiline").value_or(false);
        if (masked && lines) {
            invalid(*mask, "a masked field has one line");
        }
        if (const json_member *size = find_member(members, "size")) {
            if (mReader.read_number(*size, pointer + "/size").value_or(1.0f) <= 0.0f) {
                const u32 sizeLine = mReader.line_of(size->key, line);
                mReader.fail("UI_SCHEMA", pointer + "/size", sizeLine, "\"size\" must be above 0");
            }
        }
        if (const json_member *length = find_member(members, "maxLength")) {
            const f64 count = yyjson_get_num(length->value);
            if (!yyjson_is_int(length->value) || count < 1.0 || count > TEXT_INPUT_MAX_LENGTH) {
                invalid(*length, "\"maxLength\" is a whole number from 1 to 16384");
            }
        }
        const json_member *numeric = find_member(members, "numeric");
        if (numeric != nullptr) {
            read_numeric(*numeric, pointer + "/numeric", filter);
        }
        if (const json_member *value = find_member(members, "value")) {
            (void) mReader.read_number(*value, pointer + "/value");
            if (numeric == nullptr) {
                invalid(*value, "only a field with \"numeric\" has a \"value\"");
            }
        }
        refuse(pointer + "/type", line, "the type 'text_input'");
    }

    void stored_form_reader::read_numeric(
      const json_member &member,
      const std::string &pointer,
      std::optional<u8> filter
    ) {
        const u32 line = mReader.line_of(member.key, 1);
        bool valid = true;
        const std::vector<json_member> members =
          object_members(member, pointer, NUMERIC_MEMBERS, "a text field's \"numeric\"", valid);
        const std::optional<f64> low = read_form(members, "min", pointer, program_kind::FLOAT);
        const std::optional<f64> high = read_form(members, "max", pointer, program_kind::FLOAT);
        const std::optional<f64> decimals = read_form(members, "decimals", pointer, program_kind::INT);
        (void) read_form(members, "step", pointer, program_kind::FLOAT);
        if (low && high && *low > *high) {
            mReader.fail("UI_TEXT_INPUT_INVALID", pointer + "/min", line, "\"min\" is above \"max\"");
        }
        if (decimals && (*decimals < 0.0 || *decimals > TEXT_INPUT_MAX_DECIMALS)) {
            mReader.fail("UI_TEXT_INPUT_INVALID", pointer + "/decimals", line, "\"decimals\" is from 0 to 6");
        }
        const std::string_view chosen = filter ? TEXT_FILTERS[*filter] : "DECIMAL";
        if (chosen != "DIGITS" && chosen != "INTEGER" && chosen != "DECIMAL") {
            mReader.fail(
              "UI_TEXT_INPUT_INVALID",
              pointer,
              line,
              std::format("a numeric field's \"filter\" is DIGITS, INTEGER or DECIMAL, not {}", chosen)
            );
        }
    }

    /*---------------------------------------------------------------------------*/
    // Drags, and drag and drop (14.13, 14.14)

    void stored_form_reader::read_drag(const json_member &member, const std::string &pointer, u16 index) {
        const u32 line = mReader.line_of(member.key, 1);
        mFacts[index].drag = true;
        // The mode first: it decides which members are known.
        yyjson_val *mode = yyjson_is_obj(member.value) ? yyjson_obj_get(member.value, "mode") : nullptr;
        const std::string_view name = yyjson_is_str(mode) ? form_text(mode) : std::string_view();
        const bool value = name == "VALUE";
        if (!value && name != "MOVE") {
            mReader.fail("UI_SCHEMA", pointer + "/mode", line, "a \"drag\" needs a \"mode\": VALUE or MOVE");
            return;
        }
        if (value) {
            const std::vector<json_member> members =
              mReader.members(member.value, pointer, VALUE_DRAG_MEMBERS, {}, "a VALUE drag");
            read_value_drag(members, pointer, line, index);
        } else {
            const std::vector<json_member> members =
              mReader.members(member.value, pointer, MOVE_DRAG_MEMBERS, {}, "a MOVE drag");
            read_move_drag(members, pointer, line, index);
        }
        refuse(pointer, line, "a node's \"drag\"");
    }

    void stored_form_reader::read_value_drag(
      std::span<const json_member> members,
      const std::string &pointer,
      u32 line,
      u16 index
    ) {
        mFacts[index].valueDrag = true;
        mFacts[index].focusable = mFacts[index].focusable || find_member(members, "keyStep") != nullptr;
        need(members, form_names{"axis", "target", "range"}, pointer, line, "a VALUE drag");
        (void) read_name_of(members, "axis", pointer, std::span<const std::string_view>(DRAG_AXES).first(2));
        (void) read_name_of(members, "trackPress", pointer, DRAG_TRACK_PRESS);
        for (const std::string_view length : form_names{"travel", "step", "keyStep", "pageStep", "wheelStep"}) {
            (void) read_form(members, length, pointer, program_kind::FLOAT);    // travel's two words are texts too
        }
        for (const std::string_view pair : form_names{"range", "clamp"}) {
            const json_member *ends = find_member(members, pair);
            if (ends == nullptr) {
                continue;
            }
            const std::string endsPointer = std::format("{}/{}", pointer, pair);
            const u32 endsLine = mReader.line_of(ends->key, line);
            if (!yyjson_is_arr(ends->value) || yyjson_arr_size(ends->value) != 2) {
                mReader.fail("UI_SCHEMA", endsPointer, endsLine, std::format("\"{}\" is a pair of values", pair));
                continue;
            }
            for (usize end = 0; end < 2; ++end) {
                const std::string endPointer = std::format("{}/{}", endsPointer, end);
                (void) read_form(yyjson_arr_get(ends->value, end), endPointer, endsLine, program_kind::FLOAT);
            }
        }
        if (const json_member *target = find_member(members, "target")) {
            const std::optional<std::string_view> name = mReader.read_string(*target, pointer + "/target");
            const std::optional<member_facts> facts = name ? mOut.find_property(*name) : std::nullopt;
            const bool written =
              facts && facts->kind.value_or(program_kind::FLOAT) == program_kind::FLOAT && !facts->input;
            const bool hidden = name && denied(*name, pointer + "/target", mReader.line_of(target->key, line));
            if (name && !written && !hidden) {
                mReader.fail(
                  "UI_DRAG_TARGET_KIND",
                  pointer + "/target",
                  mReader.line_of(target->key, line),
                  std::format("'{}' is not a FLOAT member that the document writes", *name)
                );
            }
        }
        const json_member *track = find_member(members, "track");
        if (track == nullptr) {
            return;
        }
        const std::string trackPointer = pointer + "/track";
        const u32 trackLine = mReader.line_of(track->key, line);
        if (const std::optional<u32> id = read_node_id(track->value, trackPointer, trackLine)) {
            mReferences.emplace_back([this, trackPointer, trackLine, index, wanted = *id] {
                const std::optional<u16> node = mOut.find_node(wanted);
                if (!node) {
                    mReader.fail("UI_UNKNOWN_NODE", trackPointer, trackLine, "\"track\" names no node of the document");
                } else if (!is_inside(index, *node)) {
                    mReader.fail(
                      "UI_DRAG_TRACK_NOT_ANCESTOR",
                      trackPointer,
                      trackLine,
                      "\"track\" is the node itself or one that holds it"
                    );
                }
            });
        }
    }

    void stored_form_reader::read_move_drag(
      std::span<const json_member> members,
      const std::string &pointer,
      u32 line,
      u16 index
    ) {
        (void) read_name_of(members, "axis", pointer, DRAG_AXES);
        (void) read_name_of(members, "bounds", pointer, DRAG_BOUNDS);
        const json_member *target = find_member(members, "target");
        const std::string targetPointer = target != nullptr ? pointer + "/target" : pointer;
        const u32 targetLine = target != nullptr ? mReader.line_of(target->key, line) : line;
        const std::optional<u32> id = target != nullptr
          ? read_node_id(target->value, targetPointer, targetLine)
          : std::optional<u32>(mOut.program.nodes[index].id);
        if (!id) {
            return;
        }
        mReferences.emplace_back([this, targetPointer, targetLine, wanted = *id] {
            const std::optional<u16> node = mOut.find_node(wanted);
            if (!node) {
                mReader.fail("UI_UNKNOWN_NODE", targetPointer, targetLine, "\"target\" names no node of the document");
                return;
            }
            const u16 parent = mOut.program.nodes[*node].parent;
            if (parent == PROGRAM_NONE) {
                mReader.fail("UI_DRAG_TARGET_KIND", targetPointer, targetLine, "the root fills its frame and stays");
            } else if (arranges_children(mOut.program.nodes[parent].container.kind)) {
                mReader.fail(
                  "UI_DRAG_MOVE_IN_CONTAINER",
                  targetPointer,
                  targetLine,
                  "a container places its children, so none of them can be moved"
                );
            }
        });
    }

    void stored_form_reader::read_drag_source(const json_member &member, const std::string &pointer) {
        const u32 line = mReader.line_of(member.key, 1);
        bool valid = true;
        const std::vector<json_member> members =
          object_members(member, pointer, DRAG_SOURCE_MEMBERS, "a \"dragSource\"", valid);
        if (!valid) {
            return;
        }
        need(members, form_names{"type"}, pointer, line, "a \"dragSource\"");
        if (const json_member *type = find_member(members, "type")) {
            (void) mReader.read_string(*type, pointer + "/type");
        }
        if (const json_member *payload = find_member(members, "payload")) {
            read_values(*payload, pointer + "/payload", false);
        }
        if (const json_member *preview = find_member(members, "preview")) {
            read_drag_preview(*preview, pointer + "/preview");
        }
        if (const json_member *opacity = find_member(members, "previewOpacity")) {
            const f32 value = mReader.read_number(*opacity, pointer + "/previewOpacity").value_or(1.0f);
            if (value < 0.0f || value > 1.0f) {
                const u32 opacityLine = mReader.line_of(opacity->key, line);
                mReader.fail("UI_SCHEMA", pointer + "/previewOpacity", opacityLine, "an opacity is from 0 to 1");
            }
        }
        if (const json_member *action = find_member(members, "keyAction")) {
            (void) read_action_name(*action, pointer + "/keyAction");
        }
        (void) read_form(members, "enabled", pointer, program_kind::BOOL);
        refuse(pointer, line, "a \"dragSource\"");
    }

    void stored_form_reader::read_drag_preview(const json_member &member, const std::string &pointer) {
        if (!yyjson_is_obj(member.value)) {
            (void) mReader.read_choice(member, pointer, DRAG_PREVIEWS);
            return;
        }
        const u32 line = mReader.line_of(member.key, 1);
        const std::vector<json_member> members =
          mReader.members(member.value, pointer, DRAG_PREVIEW_MEMBERS, {}, "a drag's preview");
        need(members, form_names{"use"}, pointer, line, "a drag's preview");
        if (const json_member *set = find_member(members, "set")) {
            read_values(*set, pointer + "/set", true);
        }
        const json_member *use = find_member(members, "use");
        if (use != nullptr && mReader.read_string(*use, pointer + "/use")) {
            check_spawned(*use, pointer + "/use");
            mOut.assets.push_back(asset_site{
              .path = std::string(form_text(use->value)), .pointer = pointer + "/use",
              .line = mReader.line_of(use->key, line), .required = true
            });
        }
    }

    void stored_form_reader::read_drop_target(const json_member &member, const std::string &pointer) {
        const u32 line = mReader.line_of(member.key, 1);
        bool valid = true;
        const std::vector<json_member> members =
          object_members(member, pointer, DROP_TARGET_MEMBERS, "a \"dropTarget\"", valid);
        if (!valid) {
            return;
        }
        const json_member *accepts = find_member(members, "accepts");
        bool named = accepts != nullptr && yyjson_arr_size(accepts->value) > 0;
        yyjson_arr_iter iterator = yyjson_arr_iter_with(accepts != nullptr ? accepts->value : nullptr);
        while (yyjson_val *type = yyjson_arr_iter_next(&iterator)) {
            named = named && yyjson_is_str(type) && yyjson_get_len(type) > 0;
        }
        if (!named) {
            mReader.fail("UI_SCHEMA", pointer + "/accepts", line, "\"accepts\" is a list of drag types, one at least");
        }
        if (const json_member *when = find_member(members, "when")) {
            (void) mReader.read_string(*when, pointer + "/when");
        }
        refuse(pointer, line, "a \"dropTarget\"");
    }

    /*---------------------------------------------------------------------------*/
    // Repeats (10.8, 10.11, 10.12)

    void stored_form_reader::read_repeat(
      const json_member &member,
      const std::string &pointer,
      u16 index,
      bool children
    ) {
        const u32 line = mReader.line_of(member.key, 1);
        mFacts[index].repeat = true;
        bool valid = true;
        const std::vector<json_member> members = object_members(member, pointer, REPEAT_MEMBERS, "a \"repeat\"", valid);
        if (!valid) {
            return;
        }
        need(members, form_names{"source", "key", "template"}, pointer, line, "a \"repeat\"");

        // The rows: a LIST property's, or the live prompts, whose record is the engine's.
        const program_record *record = nullptr;
        if (const json_member *source = find_member(members, "source")) {
            const std::optional<std::string_view> name = mReader.read_string(*source, pointer + "/source");
            const bool prompts = name && *name == PROMPT_SOURCE;
            const std::optional<member_facts> facts = name && !prompts ? mOut.find_property(*name) : std::nullopt;
            mFacts[index].prompts = prompts;
            mFacts[index].record = facts ? facts->record : PROGRAM_NONE;
            record = find_record(mFacts[index].record);
            const bool rows = facts && facts->kind.value_or(program_kind::LIST) == program_kind::LIST;
            const bool hidden = name && denied(*name, pointer + "/source", mReader.line_of(source->key, line));
            if (name && !prompts && !rows && !hidden) {
                mReader.fail(
                  facts ? "UI_KIND_MISMATCH" : "UI_UNKNOWN_MEMBER",
                  pointer + "/source",
                  mReader.line_of(source->key, line),
                  std::format("'{}' is not a LIST property", *name)
                );
            }
        }
        std::string_view keyName = {};
        if (const json_member *key = find_member(members, "key")) {
            const std::optional<std::string_view> name = mReader.read_string(*key, pointer + "/key");
            keyName = name.value_or(std::string_view());
            // The record says which of its fields tells its rows apart (10.8).
            const bool prompts = mFacts[index].prompts;
            const bool declared = record != nullptr && record->key < record->fields.size();
            const std::string_view wanted = prompts ? std::string_view("Action")
              : declared ? std::string_view(record->fields[record->key].name) : std::string_view();
            if (name && !wanted.empty() && keyName != wanted) {
                const bool field = !prompts && field_of(*record, keyName) != nullptr;
                mReader.fail(
                  field ? "UI_SCHEMA" : "UI_UNKNOWN_MEMBER",
                  pointer + "/key",
                  mReader.line_of(key->key, line),
                  std::format("a repeat's \"key\" is its rows' record's own, '{}', not '{}'", wanted, keyName)
                );
            }
        }

        const json_member *form = find_member(members, "template");
        const bool widget = form != nullptr && yyjson_is_str(form->value);
        const u32 formLine = form != nullptr ? mReader.line_of(form->key, line) : line;
        mFacts[index].opaque = widget;
        if (widget && !is_asset_path(form_text(form->value))) {
            mReader.fail(
              "UI_ASSET_PATH_INVALID",
              pointer + "/template",
              formLine,
              "a row template is a node, or the path of a WIDGET document"
            );
        } else if (widget) {
            mOut.assets.push_back(asset_site{
              .path = std::string(form_text(form->value)), .pointer = pointer + "/template", .line = formLine,
              .required = true
            });
        } else if (form != nullptr && !yyjson_is_obj(form->value)) {
            mReader.fail("UI_SCHEMA", pointer + "/template", formLine, "a row template is a node or a path");
        }
        if (const json_member *bind = find_member(members, "bind")) {
            read_values(*bind, pointer + "/bind", false);
            if (form != nullptr && !widget) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer + "/bind",
                  mReader.line_of(bind->key, line),
                  "\"bind\" sets the members of a WIDGET template; an inline node reads the row itself"
                );
            }
        }
        if (const json_member *window = find_member(members, "virtual")) {
            read_virtual(*window, pointer + "/virtual", index, children);
        }
        if (const json_member *tree = find_member(members, "tree")) {
            mFacts[index].tree = true;
            read_tree(*tree, pointer + "/tree", index, record, keyName);
        }
        refuse(pointer, line, "a \"repeat\"");
    }

    void stored_form_reader::read_virtual(
      const json_member &member,
      const std::string &pointer,
      u16 index,
      bool children
    ) {
        const u32 line = mReader.line_of(member.key, 1);
        bool valid = true;
        const std::vector<json_member> members =
          object_members(member, pointer, VIRTUAL_MEMBERS, "a repeat's \"virtual\"", valid);
        if (!valid) {
            return;
        }
        const bool grid = mOut.program.nodes[index].container.kind == container_kind::GRID;
        const json_member *extent = find_member(members, "extent");
        const u32 extentLine = extent != nullptr ? mReader.line_of(extent->key, line) : line;
        const f64 size = extent != nullptr ? yyjson_get_num(extent->value) : 0.0;
        if (extent != nullptr && yyjson_is_obj(extent->value) && yyjson_obj_get(extent->value, "estimate") != nullptr) {
            mReader.fail(
              "UI_NOT_YET_SUPPORTED",
              pointer + "/extent",
              extentLine,
              "rows of different sizes are not supported in this version of the engine"
            );
        } else if (grid && extent != nullptr) {
            mReader.fail(
              "UI_VIRTUAL_EXTENT",
              pointer + "/extent",
              extentLine,
              "a grid's rows take their extent from \"cellSize\""
            );
        } else if (!grid && (extent == nullptr || size < 1.0 || size > VIRTUAL_MAX_EXTENT)) {
            const std::string_view message = "\"extent\" is each row's size, from 1 to 4096";
            mReader.fail("UI_VIRTUAL_EXTENT", pointer + "/extent", extentLine, std::string(message));
        }
        if (const json_member *overscan = find_member(members, "overscan")) {
            const f64 rows = yyjson_get_num(overscan->value);
            if (!yyjson_is_int(overscan->value) || rows < 1.0 || rows > VIRTUAL_MAX_OVERSCAN) {
                mReader.fail(
                  "UI_VIRTUAL_EXTENT",
                  pointer + "/overscan",
                  mReader.line_of(overscan->key, line),
                  "\"overscan\" is a whole number of rows from 1 to 8"
                );
            }
        }
        read_flag(members, "scaleWithText", pointer);

        // Where it stands. An inline template's node is the container's child in the program, so the authored children
        // are counted in the text.
        mReferences.emplace_back([this, pointer, line, index, children] {
            const std::vector<program_node> &nodes = mOut.program.nodes;
            const program_node &node = nodes[index];
            const program_node *view = node.parent != PROGRAM_NONE ? &nodes[node.parent] : nullptr;
            const bool stack = node.container.kind == container_kind::STACK;
            const bool sized = node.container.kind == container_kind::GRID && node.container.cellSize[0] > 0.0f;
            std::string_view problem = {};
            if (!sized && !stack) {
                problem = "a virtual repeat stands on a stack, or on a grid with \"cellSize\"";
            } else if (view == nullptr || view->container.kind != container_kind::SCROLL_VIEW) {
                problem = "a virtual repeat's container is the child of a scroll_view";
            } else if (stack && node.container.axis != view->container.axis) {
                problem = "a virtual repeat's stack runs along its scroll_view's axis";
            } else if (view->firstChild != index || node.nextSibling != PROGRAM_NONE) {
                problem = "a virtual repeat's container is the only child of its scroll_view";
            } else if (children) {
                problem = "a virtual repeat's container has no other children";
            }
            if (!problem.empty()) {
                mReader.fail("UI_VIRTUAL_PLACEMENT", pointer, line, std::string(problem));
            }
        });
    }

    void stored_form_reader::read_tree(
      const json_member &member,
      const std::string &pointer,
      u16 index,
      const program_record *record,
      std::string_view key
    ) {
        const u32 line = mReader.line_of(member.key, 1);
        const container_layout &container = mOut.program.nodes[index].container;
        if (container.kind != container_kind::STACK || container.axis != container_axis::COLUMN) {
            mReader.fail("UI_TREE_PLACEMENT", pointer, line, "a tree repeat stands on a COLUMN stack");
        }
        bool valid = true;
        const std::vector<json_member> members =
          object_members(member, pointer, TREE_MEMBERS, "a repeat's \"tree\"", valid);
        if (!valid) {
            return;
        }
        need(members, form_names{"parent"}, pointer, line, "a \"tree\"");
        if (const json_member *parent = find_member(members, "parent")) {
            const std::optional<std::string_view> name = mReader.read_string(*parent, pointer + "/parent");
            const program_field *field = name && record != nullptr ? field_of(*record, *name) : nullptr;
            const program_field *keyField = record != nullptr ? field_of(*record, key) : nullptr;
            const bool wrong = field == nullptr || (keyField != nullptr && field->kind != keyField->kind);
            if (name && record != nullptr && wrong) {
                mReader.fail(
                  "UI_TREE_PARENT_FIELD",
                  pointer + "/parent",
                  mReader.line_of(parent->key, line),
                  std::format("'{}' is not a field of the row's record with the key's kind", *name)
                );
            }
        }
        if (const json_member *indent = find_member(members, "indent")) {
            const f32 value = mReader.read_number(*indent, pointer + "/indent").value_or(0.0f);
            if (value < 0.0f || value > TREE_MAX_INDENT) {
                const u32 indentLine = mReader.line_of(indent->key, line);
                mReader.fail("UI_SCHEMA", pointer + "/indent", indentLine, "\"indent\" is from 0 to 256");
            }
        }
        read_flag(members, "expanded", pointer);
    }

    /*---------------------------------------------------------------------------*/
    // Column sets (11.9)

    void stored_form_reader::read_columns(const json_member &member, const std::string &pointer) {
        const u32 line = mReader.line_of(member.key, 1);
        bool valid = true;
        const std::vector<json_member> members =
          object_members(member, pointer, COLUMN_SET_MEMBERS, "a column set", valid);
        if (!valid) {
            return;
        }
        if (const json_member *gap = find_member(members, "gap")) {
            const u32 gapLine = mReader.line_of(gap->key, line);
            if (yyjson_is_str(gap->value)) {
                mReader.fail(
                  "UI_NOT_YET_SUPPORTED",
                  pointer + "/gap",
                  gapLine,
                  "a spacing token is not supported in this version of the engine"
                );
            } else if (mReader.read_number(*gap, pointer + "/gap").value_or(0.0f) < 0.0f) {
                mReader.fail("UI_LAYOUT_INVALID", pointer + "/gap", gapLine, "\"gap\" is 0 or more");
            }
        }
        const json_member *list = find_member(members, "list");
        const bool fromData = std::any_of(members.begin(), members.end(), [](const json_member &entry) {
            return entry.name != "gap" && entry.name != "list";
        });
        if ((list != nullptr) == fromData) {
            mReader.fail("UI_SCHEMA", pointer, line, "a column set has a \"list\" of columns, or a \"source\" of them");
            return;
        }
        if (fromData) {
            read_columns_source(members, pointer, line);
        } else if (yyjson_arr_size(list->value) == 0) {
            const u32 listLine = mReader.line_of(list->key, line);
            mReader.fail("UI_SCHEMA", pointer + "/list", listLine, "\"list\" is an array of columns, one at least");
        } else {
            const auto read = [this](yyjson_val *column, const std::string &at, u32 listLine) {
                read_column(column, at, listLine);
            };
            read_items(*list, pointer + "/list", read, COLUMN_SET_MAX);
        }
        refuse(pointer, line, "a column set");
    }

    void stored_form_reader::read_column(yyjson_val *value, const std::string &pointer, u32 line) {
        if (!yyjson_is_obj(value)) {
            mReader.fail("UI_SCHEMA", pointer, line, "a column must be a JSON object");
            return;
        }
        const std::vector<json_member> members = mReader.members(value, pointer, COLUMN_MEMBERS, {}, "a column");
        (void) read_name_of(members, "align", pointer, FORM_ALIGNMENTS);
        need(members, form_names{"size"}, pointer, line, "a column");
        const json_member *size = find_member(members, "size");
        if (size == nullptr) {
            return;
        }
        const std::string sizePointer = pointer + "/size";
        const u32 sizeLine = mReader.line_of(size->key, line);
        bool valid = true;
        const std::vector<json_member> parts =
          object_members(*size, sizePointer, COLUMN_SIZE_MEMBERS, "a column's \"size\"", valid);
        if (!valid) {
            return;
        }
        need(parts, form_names{"mode"}, sizePointer, sizeLine, "a column's \"size\"");
        const std::optional<u8> mode = read_name_of(parts, "mode", sizePointer, COLUMN_SIZE_MODES);
        if (!mode) {
            return;
        }
        const std::string_view modeName = COLUMN_SIZE_MODES[*mode];
        if (modeName == "FIT") {
            mReader.fail(
              "UI_COLUMN_FIT",
              sizePointer + "/mode",
              sizeLine,
              "a column's size is FIXED or FILL: a FIT one would have to measure every row"
            );
            return;
        }
        const bool fixed = modeName == "FIXED";
        if (find_member(parts, fixed ? "weight" : "value") != nullptr ||
            (fixed && find_member(parts, "value") == nullptr)) {
            mReader.fail(
              "UI_SCHEMA",
              sizePointer,
              sizeLine,
              fixed ? "a FIXED column has a \"value\"" : "a FILL column has a \"weight\", not a \"value\""
            );
        }
        for (const json_member &part : parts) {
            if (part.name == "mode") {
                continue;
            }
            const std::string partPointer = std::format("{}/{}", sizePointer, part.name);
            const f32 number = mReader.read_number(part, partPointer).value_or(1.0f);
            const bool weight = part.name == "weight";
            if (number < 0.0f || (weight && number == 0.0f)) {
                mReader.fail(
                  "UI_LAYOUT_INVALID",
                  partPointer,
                  mReader.line_of(part.key, sizeLine),
                  std::format("\"{}\" is {}", part.name, weight ? "above 0" : "0 or more")
                );
            }
        }
    }

    void stored_form_reader::read_columns_source(
      std::span<const json_member> members,
      const std::string &pointer,
      u32 line
    ) {
        const auto read_name = [this, members, &pointer](std::string_view name) {
            const json_member *member = find_member(members, name);
            return member != nullptr ? mReader.read_string(*member, std::format("{}/{}", pointer, name)) : std::nullopt;
        };
        const std::optional<std::string_view> source = read_name("source");
        const std::optional<member_facts> facts = source ? mOut.find_property(*source) : std::nullopt;
        if (source && denied(*source, pointer + "/source", line)) {
            return;
        }
        const program_record *record = facts ? find_record(facts->record) : nullptr;
        if (facts && facts->property == PROGRAM_NONE && record == nullptr &&
            facts->kind.value_or(program_kind::LIST) == program_kind::LIST) {
            return;     // a member below EXPOSED whose rows are not known yet
        }
        const auto field = [&read_name, record](std::string_view name) {
            const std::optional<std::string_view> wanted = read_name(name);
            return wanted && record != nullptr ? field_of(*record, *wanted) : nullptr;
        };
        const program_field *width = field("width");
        const program_field *weight = field("weight");
        const program_field *align = field("align");
        const std::vector<program_enum> &enums = mOut.program.contract.enums;
        const bool sized = width != nullptr && width->kind == program_kind::FLOAT && weight != nullptr &&
          weight->kind == program_kind::FLOAT;
        const bool aligned = align != nullptr && align->kind == program_kind::ENUM && align->type < enums.size() &&
          std::ranges::equal(enums[align->type].values, FORM_ALIGNMENTS);
        if (!sized || !aligned) {
            mReader.fail(
              "UI_COLUMNS_SOURCE",
              pointer,
              line,
              "\"source\" is a LIST whose record has the \"width\" and \"weight\" fields, FLOATs, and the \"align\" "
              "field, an ENUM of START, CENTRE and END"
            );
        }
    }

    /*---------------------------------------------------------------------------*/
    // World anchors (13.6.1, 13.6.9)

    std::optional<f32> stored_form_reader::read_length(
      std::span<const json_member> members,
      std::string_view name,
      const std::string &pointer
    ) {
        const json_member *member = find_member(members, name);
        if (member == nullptr) {
            return std::nullopt;
        }
        const std::string lengthPointer = std::format("{}/{}", pointer, name);
        const std::optional<f32> length = mReader.read_number(*member, lengthPointer);
        if (length && *length < 0.0f) {
            const u32 line = mReader.line_of(member->key, 1);
            mReader.fail("UI_SCHEMA", lengthPointer, line, std::format("\"{}\" is 0 or more", name));
            return std::nullopt;
        }
        return length;
    }

    void stored_form_reader::read_world_anchor(const json_member &member, const std::string &pointer) {
        const u32 line = mReader.line_of(member.key, 1);
        bool valid = true;
        const std::vector<json_member> members =
          object_members(member, pointer, WORLD_ANCHOR_MEMBERS, "a \"worldAnchor\"", valid);
        if (!valid) {
            return;
        }
        need(members, form_names{"source"}, pointer, line, "a \"worldAnchor\"");
        if (const json_member *source = find_member(members, "source")) {
            const std::optional<std::string_view> name = mReader.read_string(*source, pointer + "/source");
            const std::optional<member_facts> facts = name ? mOut.find_property(*name) : std::nullopt;
            const bool anchors = facts && facts->kind.value_or(program_kind::ANCHOR) == program_kind::ANCHOR;
            const bool hidden = name && denied(*name, pointer + "/source", mReader.line_of(source->key, line));
            if (name && *name != "OWNER" && !anchors && !hidden) {
                mReader.fail(
                  facts ? "UI_KIND_MISMATCH" : "UI_UNKNOWN_MEMBER",
                  pointer + "/source",
                  mReader.line_of(source->key, line),
                  std::format("'{}' is not an ANCHOR property, nor OWNER", *name)
                );
            }
        }
        if (const json_member *offset = find_member(members, "offsetM")) {
            read_numbers(*offset, pointer + "/offsetM", 3);
        }
        if (const json_member *offset = find_member(members, "offsetPx")) {
            read_numbers(*offset, pointer + "/offsetPx", 2);
        }
        read_flag(members, "edgeClamp", pointer);
        read_flag(members, "hideBehindCamera", pointer);

        const json_member *scale = find_member(members, "distanceScale");
        if (scale != nullptr && !yyjson_is_null(scale->value)) {
            const std::string at = pointer + "/distanceScale";
            const u32 scaleLine = mReader.line_of(scale->key, line);
            const std::vector<json_member> parts =
              object_members(*scale, at, DISTANCE_SCALE_MEMBERS, "a \"distanceScale\"", valid);
            if (valid) {
                need(parts, form_names{"near", "far", "min"}, at, scaleLine, "a \"distanceScale\"");
            }
            const std::optional<f32> nearest = read_length(parts, "near", at);
            const std::optional<f32> farthest = read_length(parts, "far", at);
            (void) read_length(parts, "min", at);
            if (nearest && farthest && *nearest >= *farthest) {
                mReader.fail("UI_SCHEMA", at, scaleLine, "\"near\" is below \"far\"");
            }
        }
        if (const json_member *occlusion = find_member(members, "occlusion")) {
            const std::string at = pointer + "/occlusion";
            const std::vector<json_member> parts =
              object_members(*occlusion, at, OCCLUSION_MEMBERS, "an \"occlusion\"", valid);
            (void) read_name_of(parts, "mode", at, OCCLUSION_MODES);
            (void) read_length(parts, "radius", at);
            if (read_length(parts, "occludedOpacity", at).value_or(0.0f) > 1.0f) {
                mReader.fail("UI_SCHEMA", at + "/occludedOpacity", line, "\"occludedOpacity\" is from 0 to 1");
            }
        }
        refuse(pointer, line, "a \"worldAnchor\"");
    }

    void stored_form_reader::need(
      std::span<const json_member> members,
      std::initializer_list<std::string_view> names,
      const std::string &pointer,
      u32 line,
      std::string_view where
    ) {
        for (const std::string_view name : names) {
            if (find_member(members, name) == nullptr) {
                mReader.fail(
                  "UI_SCHEMA",
                  std::format("{}/{}", pointer, name),
                  line,
                  std::format("{} needs a \"{}\"", where, name)
                );
            }
        }
    }

    /*---------------------------------------------------------------------------*/
    // Events and actions (7.3, 9.2)

    std::optional<bool> stored_form_reader::raises(u16 node, std::string_view event) const noexcept {
        struct stored_event {
            std::string_view name = {};
            bool raised = false;
        };
        const node_facts &facts = mFacts[node];
        const bool split = mOut.program.nodes[node].container.kind == container_kind::SPLIT;
        const bool edited = facts.textInput || facts.valueDrag || split || facts.paged ||
          mOut.program.nodes[node].slider.has_value();
        const bool dragged = facts.drag || facts.dragSource;
        const std::array<stored_event, 17> events = {{
          {"row_focused", facts.repeat},
          {"row_expanded", facts.tree},
          {"opened", facts.popup},
          {"closed", facts.popup},
          {"hover_started", facts.hover},
          {"hover_ended", facts.hover},
          {"context_requested", true},
          {"submitted", facts.textInput},
          {"edit_started", facts.textInput},
          {"edit_ended", facts.textInput},
          {"value_changed", edited},
          {"user_value_edited", edited},
          {"drag_started", dragged},
          {"drag_ended", dragged},
          {"dropped", facts.dropTarget},
          {"group_changed", facts.group},
          {"group_limit_reached", facts.group},
        }};
        const auto known = std::find_if(events.begin(), events.end(), [event](const stored_event &entry) {
            return entry.name == event;
        });
        return known != events.end() ? std::optional(known->raised) : std::nullopt;
    }

    bool stored_form_reader::read_event(std::string_view event, u16 node, const std::string &pointer, u32 line) {
        const std::optional<bool> raised = raises(node, event);
        if (!raised) {
            return false;
        }
        if (*raised) {
            refuse(pointer, line, std::format("the event '{}'", event));
        } else {
            mReader.fail("UI_ROUTE_INVALID", pointer, line, std::format("this node does not raise \"{}\"", event));
        }
        return true;
    }

    bool stored_form_reader::read_action(
      std::string_view name,
      yyjson_val *action,
      const std::string &pointer,
      u32 line,
      program_route &route
    ) {
        if (!check_action(name, action, pointer, line)) {
            return false;
        }
        using op = program_action::op;
        if (name == "show" || name == "push" || name == "hide") {
            yyjson_val *target = yyjson_obj_get(action, "instance");
            if (yyjson_is_str(target)) {
                const auto kind = name == "show" ? op::SHOW : name == "push" ? op::PUSH : op::HIDE;
                route.actions.push_back({.operation = kind, .target = std::string(form_text(target))});
            }
        } else if (name == "set_state") {
            const auto id = mReader.read_id_value(yyjson_obj_get(action, "node"));
            const auto node = id ? mOut.find_node(*id) : std::nullopt;
            auto *state = yyjson_obj_get(action, "state");
            if (node && yyjson_is_str(state)) {
                const auto which = form_text(state);
                if (which == "selected" || which == "normal") {
                    route.actions.push_back({
                      .operation = which == "selected" ? op::SELECT : op::CLEAR_SELECTION, .node = *node
                    });
                } else {
                    refuse(pointer + "/state", line, "an authored visual state");
                }
            }
        } else if (name == "pop" || name == "back") {
            route.actions.push_back({.operation = name == "pop" ? op::POP : op::BACK});
        } else {
            refuse(pointer, line, std::format("the action '{}'", name));
        }
        return true;
    }

    bool stored_form_reader::check_action(
      std::string_view name,
      yyjson_val *action,
      const std::string &pointer,
      u32 line
    ) {
        const bool scroll = name == "scroll_to";
        if (!scroll && name != "expand") {
            return read_behaviour_action(name, action, pointer, line);
        }
        const std::span<const std::string_view> known = scroll ? std::span<const std::string_view>(SCROLL_TO_MEMBERS)
                                                               : std::span<const std::string_view>(EXPAND_MEMBERS);
        const std::string where = std::format("a \"{}\" action", name);
        const std::vector<json_member> members = mReader.members(action, pointer, known, {}, where);
        need(members, form_names{"node"}, pointer, line, where);
        const json_member *target = find_member(members, "node");
        const std::string nodePointer = pointer + "/node";
        const u32 nodeLine = target != nullptr ? mReader.line_of(target->key, line) : line;
        const std::optional<u32> id =
          target != nullptr ? read_node_id(target->value, nodePointer, nodeLine) : std::nullopt;
        const std::optional<u16> node = id ? mOut.find_node(*id) : std::nullopt;
        if (id && !node) {
            mReader.fail("UI_UNKNOWN_NODE", nodePointer, nodeLine, "\"node\" names no node of the document");
        } else if (node && !(scroll ? mFacts[*node].repeat : mFacts[*node].tree)) {
            mReader.fail(
              "UI_ROUTE_INVALID",
              nodePointer,
              nodeLine,
              scroll ? "\"scroll_to\" names a container with a \"repeat\""
                     : "\"expand\" names a container whose \"repeat\" is a tree"
            );
        }
        const json_member *key = find_member(members, "key");
        if (key != nullptr && !yyjson_is_str(key->value) && !yyjson_is_int(key->value)) {
            mReader.fail("UI_SCHEMA", pointer + "/key", mReader.line_of(key->key, line), "\"key\" is a row's key");
        }
        if (scroll) {
            if ((key != nullptr) == (find_member(members, "index") != nullptr)) {
                mReader.fail("UI_SCHEMA", pointer, line, "\"scroll_to\" needs an \"index\" or a \"key\", one of them");
            }
            (void) read_form(members, "index", pointer, program_kind::INT);
            (void) read_name_of(members, "align", pointer, SCROLL_TO_ALIGNMENTS);
            (void) read_form(members, "focus", pointer, program_kind::BOOL);
        } else {
            const json_member *state = find_member(members, "state");
            const bool toggles = state != nullptr && yyjson_is_str(state->value) && form_text(state->value) == "TOGGLE";
            if (state == nullptr || (!toggles && !yyjson_is_bool(state->value))) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer + "/state",
                  state != nullptr ? mReader.line_of(state->key, line) : line,
                  "\"expand\" needs a \"state\": true, false or \"TOGGLE\""
                );
            }
            read_flag(members, "descendants", pointer);
        }
        return true;
    }
}
