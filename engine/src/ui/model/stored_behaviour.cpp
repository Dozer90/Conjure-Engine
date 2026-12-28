#include "stored_forms.h"

#include "literal.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <utility>

// The second half of stored_form_reader: what a document does rather than what it holds. Reactions, timers, states,
// actions, prompts, focus and navigation, profiles, nested widgets and the containers that choose among children.

namespace conjure::ui::detail {

    namespace {

        using enum form_type;

        constexpr usize BEHAVIOUR_MAX_ENTRIES = 1024;       // reactions, and timers
        constexpr usize BEHAVIOUR_MAX_ACTIONS = 4096;       // in all reactions, timers and functions of a document
        constexpr usize REACTION_MAX_MEMBERS = 256;         // in one "on"
        constexpr usize PROFILE_MAX_ENTRIES = 1024;
        constexpr usize PROFILE_MAX_SEGMENTS = 6;
        constexpr usize PROFILE_SEGMENT_MAX_BYTES = 32;

        constexpr std::array<std::string_view, 2> NAVIGATION_MODES = {"CAPTURE", "PASSIVE"};
        constexpr std::array<std::string_view, 2> OVERLAY_LAYERS = {"OVER_MODALS", "UNDER_MODALS"};
        constexpr std::array<std::string_view, 2> EXIT_RULES = {"FOCUSABLE", "BACKEND"};
        constexpr std::array<std::string_view, 2> TIMER_STARTS = {"PRESENTED", "VISIBLE"};
        constexpr std::array<std::string_view, 4> HIT_TESTS = {"NONE", "SELF", "CHILDREN", "BLOCK"};
        constexpr std::array<std::string_view, 3> INPUT_MODES = {"POINTER", "KEYBOARD", "GAMEPAD"};
        constexpr std::array<std::string_view, 2> SCOPE_ENTERS = {"LAST", "DEFAULT"};
        constexpr std::array<std::string_view, 2> SCALE_FITS = {"CONTAIN", "COVER"};
        constexpr std::array<std::string_view, 4> CURVES = {"LINEAR", "EASE_IN", "EASE_OUT", "EASE_IN_OUT"};
        constexpr std::array<std::string_view, 3> MEMBER_ACCESS = {"PRIVATE", "PROTECTED", "PUBLIC"};
        constexpr std::array<std::string_view, 1> EDIT_SELECT = {"ALL"};
        constexpr std::array<std::string_view, 1> REPLACED_RULES = {"DESTROY"};
        constexpr std::array<std::string_view, 1> CLOCKS = {"GAME"};
        constexpr std::array<std::string_view, 23> ROLES = {
          "button", "toggle", "slider", "label", "image", "list", "list_item", "tab", "dialog", "progress", "group",
          "scroll", "menu", "menu_item", "tooltip", "text_input", "switch", "radio_group", "tab_list", "tab_panel",
          "adjustable", "busy", "status"
        };

        // The element events of the forms no build reads yet (13.14-13.16, 14.15): the node's own form is refused.
        constexpr std::array<std::string_view, 9> ELEMENT_EVENTS_LATER = {
          "hold_started", "hold_cancelled", "held", "chosen", "cancelled", "frames_finished", "particles_finished",
          "animation_finished", "skeleton_event"
        };
        constexpr std::array<std::string_view, 1> REMOVE_WHICH = {"OLDEST"};
        constexpr std::array<std::string_view, 8> SPAWN_KINDS = {
          "panel", "label", "image", "button", "toggle", "slider", "text_input", "shape"
        };

        constexpr std::array<form_field, 1> BACK_FIELDS = {{{.name = "emit", .type = EVENT, .needed = true}}};
        constexpr std::array<form_field, 1> SCRIPT_FIELDS = {{{.name = "class", .type = NAME, .needed = true}}};
        constexpr std::array<form_field, 4> REACTION_FIELDS = {{
          {.name = "id", .type = ID, .needed = true}, {.name = "on", .needed = true}, {.name = "when", .type = STRING},
          {.name = "do", .type = ACTIONS, .needed = true},
        }};
        constexpr std::array<form_field, 2> REACTION_ELEMENT_FIELDS = {{
          {.name = "node", .type = NODE, .needed = true}, {.name = "event", .type = NAME, .needed = true},
        }};
        constexpr std::array<form_field, 3> REACTION_ACTION_FIELDS = {{
          {.name = "action", .type = ACTION_NAME, .needed = true}, {.name = "focused"}, {.name = "prompt"},
        }};
        constexpr std::array<form_field, 3> VISUAL_STATE_FIELDS = {{
          {.name = "node", .type = NODE, .needed = true}, {.name = "state", .type = IDENTIFIER, .needed = true},
          {.name = "when", .type = STRING, .needed = true},
        }};
        constexpr std::array<form_field, 5> TIMER_FIELDS = {{
          {.name = "id", .type = ID, .needed = true}, {.name = "node", .type = NODE},
          {.name = "delay", .type = FLOAT_VALUE, .needed = true, .low = 0.0},
          {.name = "start", .type = CHOICE, .choices = TIMER_STARTS}, {.name = "do", .type = ACTIONS, .needed = true},
        }};
        constexpr std::array<form_field, 5> PROFILE_FIELDS = {{
          {.name = "profile", .type = STRING, .needed = true}, {.name = "defaultFocus", .type = FOCUS_NODE},
          {.name = "aspect"}, {.name = "maxAspect"}, {.name = "set", .type = LIST},
        }};
        constexpr std::array<std::string_view, 4> ASPECT_MEMBERS = {"min", "max", "ratio", "fit"};
        constexpr std::array<form_field, 3> PROFILE_ENTRY_FIELDS = {{
          {.name = "node", .type = NODE, .needed = true}, {.name = "prop", .type = STRING, .needed = true},
          {.name = "value", .needed = true},
        }};
        constexpr std::array<form_field, 3> PROFILE_TRANSITION_FIELDS = {{
          {.name = "duration", .type = FLOAT_VALUE, .low = 0.0}, {.name = "curve", .type = CHOICE, .choices = CURVES},
          {.name = "reducedMotion", .type = NAME},
        }};
        constexpr std::array<form_field, 5> PROMPT_FIELDS = {{
          {.name = "action", .type = ACTION_NAME, .needed = true}, {.name = "label", .type = LABEL},
          {.name = "order", .type = WHOLE, .low = -32768.0, .high = 32767.0}, {.name = "when", .type = STRING},
          {.name = "hidden", .type = FLAG},
        }};
        constexpr std::array<form_field, 3> ROUTE_PROMPT_FIELDS = {{
          {.name = "label", .type = LABEL}, {.name = "order", .type = WHOLE, .low = -32768.0, .high = 32767.0},
          {.name = "when", .type = STRING},
        }};

        constexpr std::array<form_field, 3> MEMBERS_FIELDS = {{
          {.name = "properties"}, {.name = "events"}, {.name = "functions"},
        }};
        constexpr std::array<form_field, 13> MEMBER_PROPERTY_FIELDS = {{
          {.name = "id"}, {.name = "name", .needed = true},                      // both are the declarer's to read
          {.name = "kind", .type = NAME, .needed = true}, {.name = "enum", .type = NAME},
          {.name = "record", .type = NAME}, {.name = "row", .type = NAME}, {.name = "assetType", .type = NAME},
          {.name = "default"}, {.name = "maxBytes", .type = WHOLE, .low = 1.0},
          {.name = "maxRows", .type = WHOLE, .low = 1.0},
          {.name = "access", .type = CHOICE, .choices = MEMBER_ACCESS}, {.name = "notes", .type = STRING},
          {.name = "overridable", .type = FLAG},
        }};
        constexpr std::array<form_field, 5> MEMBER_EVENT_FIELDS = {{
          {.name = "id"}, {.name = "name", .needed = true},
          {.name = "payload", .type = LIST}, {.name = "access", .type = CHOICE, .choices = MEMBER_ACCESS},
          {.name = "notes", .type = STRING},
        }};
        constexpr std::array<form_field, 8> MEMBER_FUNCTION_FIELDS = {{
          {.name = "id"}, {.name = "name", .needed = true},
          {.name = "params", .type = LIST}, {.name = "completes", .type = NAME}, {.name = "body", .needed = true},
          {.name = "access", .type = CHOICE, .choices = MEMBER_ACCESS}, {.name = "overridable", .type = FLAG},
          {.name = "notes", .type = STRING},
        }};

        constexpr std::array<form_field, 4> NAV_FIELDS = {{
          {.name = "up", .type = NODE_OR_NULL}, {.name = "down", .type = NODE_OR_NULL},
          {.name = "left", .type = NODE_OR_NULL}, {.name = "right", .type = NODE_OR_NULL},
        }};
        constexpr std::array<form_field, 2> A11Y_FIELDS = {{
          {.name = "role", .type = CHOICE, .choices = ROLES}, {.name = "name"},
        }};
        constexpr std::array<form_field, 1> A11Y_BIND_FIELDS = {{{.name = "bind", .type = STRING, .needed = true}}};
        constexpr std::string_view HOLD_REPEAT_RANGE = "UI_HOLD_REPEAT_RANGE";
        constexpr std::array<form_field, 4> HOLD_REPEAT_FIELDS = {{
          {.name = "delay", .type = NUMBER, .low = 0.05, .high = 5.0, .code = HOLD_REPEAT_RANGE},
          {.name = "startRate", .type = NUMBER, .low = 0.5, .high = 30.0, .code = HOLD_REPEAT_RANGE},
          {.name = "endRate", .type = NUMBER, .low = 0.5, .high = 30.0, .code = HOLD_REPEAT_RANGE},
          {.name = "rampTime", .type = NUMBER, .low = 0.0, .high = 30.0, .code = HOLD_REPEAT_RANGE},
        }};
        constexpr std::array<form_field, 3> FOCUS_SCOPE_FIELDS = {{
          {.name = "enter", .type = CHOICE, .choices = SCOPE_ENTERS}, {.name = "default", .type = FOCUS_NODE},
          {.name = "trap", .type = FLAG},
        }};
        constexpr std::array<form_field, 5> TOGGLE_GROUP_FIELDS = {{
          {.name = "mode", .type = STRING}, {.name = "required", .type = BOOL_VALUE},
          {.name = "limit", .type = INT_VALUE, .low = 0.0}, {.name = "member", .type = NAME},
          {.name = "selectedIndex", .type = STRING},
        }};
        constexpr std::array<form_field, 3> MARQUEE_FIELDS = {{
          {.name = "speed", .type = FLOAT_VALUE, .low = 0.0}, {.name = "pause", .type = FLOAT_VALUE, .low = 0.0},
          {.name = "gap", .type = FLOAT_VALUE, .low = 0.0},
        }};
        constexpr std::array<form_field, 2> TWO_WAY_BIND_FIELDS = {{
          {.name = "source", .type = STRING, .needed = true}, {.name = "mode", .type = NAME},
        }};

        // An action, and what it takes beside "do".
        struct action_form {
            std::string_view name = {};
            std::span<const form_field> fields = {};
        };

        constexpr std::array<form_field, 4> SET_FIELDS = {{
          {.name = "target", .type = STRING}, {.name = "node", .type = NODE}, {.name = "prop", .type = STRING},
          {.name = "value", .needed = true},
        }};
        constexpr std::array<form_field, 2> PLAY_TRANSITION_FIELDS = {{
          {.name = "node", .type = NODE, .needed = true}, {.name = "name", .type = IDENTIFIER, .needed = true},
        }};
        constexpr std::array<form_field, 3> CALL_FIELDS = {{
          {.name = "function", .type = NAME, .needed = true}, {.name = "node", .type = NODE},
          {.name = "args", .type = LITERALS},
        }};
        constexpr std::array<form_field, 1> CALL_BASE_FIELDS = {{{.name = "args", .type = LITERALS}}};
        constexpr std::array<form_field, 2> EMIT_FIELDS = {{
          {.name = "event", .type = EVENT, .needed = true}, {.name = "args", .type = VALUES},
        }};
        constexpr std::array<form_field, 1> FOCUS_FIELDS = {{{.name = "node", .type = NODE, .needed = true}}};
        constexpr std::array<form_field, 1> INSTANCE_FIELDS = {{{.name = "instance", .type = NAME, .needed = true}}};
        constexpr std::array<form_field, 2> SET_STATE_FIELDS = {{
          {.name = "node", .type = NODE, .needed = true}, {.name = "state", .type = IDENTIFIER, .needed = true},
        }};
        constexpr std::array<form_field, 1> SCRIPT_CALL_FIELDS = {{{.name = "method", .type = NAME, .needed = true}}};
        constexpr std::array<form_field, 2> EDIT_FIELDS = {{
          {.name = "node", .type = NODE, .needed = true}, {.name = "select", .type = CHOICE, .choices = EDIT_SELECT},
        }};
        constexpr std::array<form_field, 9> SPAWN_FIELDS = {{
          {.name = "use", .type = ASSET}, {.name = "kind", .type = CHOICE, .choices = SPAWN_KINDS},
          {.name = "into", .type = NODE, .needed = true}, {.name = "name", .type = STRING},
          {.name = "placement", .type = OBJECT}, {.name = "set", .type = LITERALS}, {.name = "bind"},
          {.name = "expose"}, {.name = "style", .type = OBJECT},
        }};
        constexpr std::array<form_field, 2> EXPOSE_FIELDS = {{{.name = "widget"}, {.name = "properties"}}};
        constexpr std::array<form_field, 2> EXPOSED_PROPERTY_FIELDS = {{
          {.name = "member", .type = NAME, .needed = true}, {.name = "as", .type = STRING, .needed = true},
        }};
        constexpr std::array<form_field, 4> REMOVE_FIELDS = {{
          {.name = "target"}, {.name = "into", .type = NODE},
          {.name = "which", .type = CHOICE, .choices = REMOVE_WHICH}, {.name = "keep", .type = INT_VALUE, .low = 0.0},
        }};

        constexpr std::array<action_form, 17> ACTION_FORMS = {{
          {"set", SET_FIELDS}, {"play_transition", PLAY_TRANSITION_FIELDS}, {"call", CALL_FIELDS},
          {"call_base", CALL_BASE_FIELDS}, {"emit", EMIT_FIELDS}, {"focus", FOCUS_FIELDS}, {"show", INSTANCE_FIELDS},
          {"push", INSTANCE_FIELDS}, {"pop", {}}, {"overlay", INSTANCE_FIELDS}, {"hide", INSTANCE_FIELDS},
          {"back", {}}, {"set_state", SET_STATE_FIELDS}, {"script", SCRIPT_CALL_FIELDS}, {"edit", EDIT_FIELDS},
          {"spawn", SPAWN_FIELDS}, {"remove", REMOVE_FIELDS},
        }};

        [[nodiscard]] std::string_view behaviour_text(yyjson_val *value) noexcept {
            return {yyjson_get_str(value), yyjson_get_len(value)};
        }

        // What a member's generated C# depends on beside its name (7.5's signature).
        constexpr std::array<std::string_view, 5> PROPERTY_SIGNATURE = {"kind", "enum", "record", "row", "assetType"};
        constexpr std::array<std::string_view, 1> EVENT_SIGNATURE = {"payload"};
        constexpr std::array<std::string_view, 2> FUNCTION_SIGNATURE = {"params", "completes"};
        constexpr std::array<std::string_view, 6> PARAMETER_SIGNATURE = {
          "name", "kind", "enum", "record", "row", "assetType"
        };

        void behaviour_sign(std::string &out, yyjson_val *value) {
            const std::string_view text = yyjson_is_str(value) ? behaviour_text(value) : std::string_view();
            out += std::format("{}:{}", text.size(), text);
        }

        // Gives a member the signature of those of 'members' that 'names' lists: a text with its length before it, a
        // list ("params" and "payload") with its count before its items, a parameter as the texts of its type. A
        // member left out is an empty text or an empty list.
        void behaviour_sign_member(
          own_member &out,
          std::span<const json_member> members,
          std::span<const std::string_view> names
        ) {
            const auto sign = [&out](std::string_view name, yyjson_val *value) {
                behaviour_sign(out.signature, value);
                if (yyjson_is_str(value) && (name == "enum" || name == "record" || name == "row")) {
                    out.types.emplace_back(behaviour_text(value));
                }
            };
            for (const std::string_view name : names) {
                const json_member *member = find_member(members, name);
                yyjson_val *value = member != nullptr ? member->value : nullptr;
                if (name != "params" && name != "payload") {
                    sign(name, value);
                    continue;
                }
                out.signature += std::format("{}[", yyjson_arr_size(value));
                yyjson_arr_iter iterator = yyjson_arr_iter_with(value);
                while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                    for (const std::string_view part : PARAMETER_SIGNATURE) {
                        sign(part, yyjson_obj_getn(item, part.data(), part.size()));
                    }
                }
            }
        }

        // A name that stays in the document, such as a state's: a letter or '_', then letters, digits and '_'.
        [[nodiscard]] bool is_identifier(std::string_view name) noexcept {
            const auto is_digit = [](char character) { return character >= '0' && character <= '9'; };
            const auto allowed = [&is_digit](char character) {
                return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
                  is_digit(character) || character == '_';
            };
            return !name.empty() && name.size() <= REGISTRATION_NAME_MAX_BYTES && !is_digit(name.front()) &&
              std::all_of(name.begin(), name.end(), allowed);
        }

        // "Gameplay.Vehicle.Full": up to six segments, each a capital letter and up to 31 letters and digits.
        [[nodiscard]] bool is_profile_name(std::string_view name) noexcept {
            usize segments = 0;
            while (true) {
                const usize dot = name.find('.');
                const std::string_view segment = name.substr(0, dot);
                const bool shaped = !segment.empty() && segment.size() <= PROFILE_SEGMENT_MAX_BYTES &&
                  segment[0] >= 'A' && segment[0] <= 'Z' &&
                  std::all_of(segment.begin(), segment.end(), [](char character) {
                      return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
                        (character >= '0' && character <= '9');
                  });
                if (!shaped || ++segments > PROFILE_MAX_SEGMENTS) {
                    return false;
                }
                if (dot == std::string_view::npos) {
                    return true;
                }
                name = name.substr(dot + 1);
            }
        }
    }

    /*---------------------------------------------------------------------------*/
    // The aspect frame of a document or a profile (11.3)

    void read_aspect_frame(
      json_reader &reader,
      std::span<const json_member> members,
      const std::string &pointer,
      f32 &low,
      f32 &high
    ) {
        const json_member *aspect = find_member(members, "aspect");
        const json_member *maxAspect = find_member(members, "maxAspect");
        const auto refuse = [&reader](const json_member &member, const std::string &at, std::string message) {
            reader.fail("UI_ASPECT_INVALID", at, reader.line_of(member.key, 1), std::move(message));
        };
        // A bound or a ratio: a width over a height.
        const auto read_ratio = [&refuse](const json_member &member, const std::string &at, f32 &out) {
            const f64 value = yyjson_get_num(member.value);
            if (!yyjson_is_num(member.value) || !(value > 0.0) ||
                value > static_cast<f64>(std::numeric_limits<f32>::max()) || !(static_cast<f32>(value) > 0.0f)) {
                refuse(
                  member,
                  at,
                  std::format("\"{}\" must be a number above 0, width over height", member.name)
                );
                return;
            }
            out = static_cast<f32>(value);
        };
        if (maxAspect != nullptr) {
            if (aspect != nullptr) {
                refuse(*maxAspect, pointer + "/maxAspect", "use \"aspect\" or \"maxAspect\", not both");
                return;
            }
            read_ratio(*maxAspect, pointer + "/maxAspect", high);
            return;
        }
        if (aspect == nullptr) {
            return;
        }
        if (!yyjson_is_obj(aspect->value)) {
            const u32 line = reader.line_of(aspect->key, 1);
            reader.fail("UI_SCHEMA", pointer + "/aspect", line, "\"aspect\" must be a JSON object");
            return;
        }
        const std::vector<json_member> forms = reader.members(
          aspect->value,
          pointer + "/aspect",
          ASPECT_MEMBERS,
          {},
          "an aspect frame"
        );
        const json_member *least = find_member(forms, "min");
        const json_member *most = find_member(forms, "max");
        const json_member *ratio = find_member(forms, "ratio");
        if (yyjson_obj_size(aspect->value) == 0) {
            refuse(*aspect, pointer + "/aspect", "an \"aspect\" needs \"min\", \"max\" or \"ratio\"");
            return;
        }
        if (ratio != nullptr && (least != nullptr || most != nullptr)) {
            refuse(*ratio, pointer + "/aspect/ratio", "an \"aspect\" has a \"ratio\" or bounds, not both");
            return;
        }
        if (const json_member *fit = find_member(forms, "fit")) {
            const bool contain = yyjson_is_str(fit->value) && behaviour_text(fit->value) == "CONTAIN";
            if (ratio == nullptr || !contain) {
                refuse(
                  *fit,
                  pointer + "/aspect/fit",
                  ratio == nullptr ? "\"fit\" goes with \"ratio\"" : "\"fit\" must be CONTAIN"
                );
                return;
            }
        }
        if (ratio != nullptr) {
            read_ratio(*ratio, pointer + "/aspect/ratio", low);
            high = low;
            return;
        }
        if (least != nullptr) {
            read_ratio(*least, pointer + "/aspect/min", low);
        }
        if (most != nullptr) {
            read_ratio(*most, pointer + "/aspect/max", high);
        }
        if (high > 0.0f && low > high) {
            refuse(*least, pointer + "/aspect/min", "\"min\" is above \"max\"");
        }
    }

    /*---------------------------------------------------------------------------*/
    // Forms by their table

    std::vector<json_member> stored_form_reader::read_fields(
      yyjson_val *value,
      const std::string &pointer,
      u32 line,
      std::string_view where,
      std::span<const form_field> fields,
      bool action
    ) {
        if (!yyjson_is_obj(value)) {
            mReader.fail("UI_SCHEMA", pointer, line, std::format("{} must be a JSON object", where));
            return {};
        }
        std::vector<std::string_view> known = {};
        if (action) {
            known.emplace_back("do");
        }
        for (const form_field &field : fields) {
            known.push_back(field.name);
        }
        const std::vector<json_member> members = mReader.members(value, pointer, known, {}, where);
        for (const form_field &field : fields) {
            if (const json_member *member = find_member(members, field.name)) {
                read_field(*member, std::format("{}/{}", pointer, field.name), field);
            } else if (field.needed) {
                need(members, {field.name}, pointer, line, where);
            }
        }
        return members;
    }

    void stored_form_reader::read_field(
      const json_member &member,
      const std::string &pointer,
      const form_field &field
    ) {
        const u32 line = mReader.line_of(member.key, 1);
        const auto in_range = [&](std::optional<f64> number) {
            if (number && (*number < field.low || *number > field.high)) {
                const std::string range = field.high < std::numeric_limits<f64>::max()
                  ? std::format("from {} to {}", field.low, field.high)
                  : std::format("{} or more", field.low);
                mReader.fail(field.code, pointer, line, std::format("\"{}\" is {}", member.name, range));
            }
        };
        switch (field.type) {
            case FLAG:
                (void) mReader.read_bool(member, pointer);
                break;
            case WHOLE:
                if (!yyjson_is_int(member.value)) {
                    mReader.fail("UI_SCHEMA", pointer, line, std::format("\"{}\" is a whole number", member.name));
                } else {
                    in_range(yyjson_get_num(member.value));
                }
                break;
            case NUMBER:
                if (mReader.read_number(member, pointer).has_value()) {
                    in_range(yyjson_get_num(member.value));
                }
                break;
            case CHOICE:
                (void) mReader.read_choice(member, pointer, field.choices);
                break;
            case STRING:
                (void) mReader.read_string(member, pointer);
                break;
            case NAME:
            case IDENTIFIER: {
                const std::optional<std::string_view> name = mReader.read_string(member, pointer);
                if (name && !(field.type == NAME ? is_registration_name(*name) : is_identifier(*name))) {
                    mReader.fail("UI_NAME_INVALID", pointer, line, std::format("'{}' is not a name", *name));
                }
                break;
            }
            case ASSET: {
                const std::optional<std::string_view> path = mReader.read_string(member, pointer);
                if (path && !is_asset_path(*path)) {
                    const std::string problem = std::format("'{}' is not an asset path", *path);
                    mReader.fail("UI_ASSET_PATH_INVALID", pointer, line, problem);
                } else if (path) {
                    mOut.assets.push_back(asset_site{
                      .path = std::string(*path), .pointer = pointer, .line = line, .required = true
                    });
                }
                break;
            }
            case ID:
                if (!yyjson_is_uint(member.value) || yyjson_get_uint(member.value) == 0 ||
                    yyjson_get_uint(member.value) >= DOCUMENT_ID_LIMIT) {
                    mReader.fail("UI_ID_INVALID", pointer, line, "an id is a whole number above 0");
                }
                break;
            case NODE_OR_NULL:
                if (yyjson_is_null(member.value)) {
                    break;
                }
                read_node_reference(member, pointer, "UI_UNKNOWN_NODE", false);
                break;
            case NODE:
                read_node_reference(member, pointer, "UI_UNKNOWN_NODE", false);
                break;
            case FOCUS_NODE:
                read_node_reference(member, pointer, "UI_UNKNOWN_NODE", true);
                break;
            case EVENT: {
                const std::optional<std::string_view> name = mReader.read_string(member, pointer);
                if (name && !is_event(*name)) {
                    mReader.fail("UI_UNKNOWN_EVENT", pointer, line, std::format("'{}' is not an event here", *name));
                }
                break;
            }
            case ACTION_NAME:
                (void) read_action_name(member, pointer);
                break;
            case BOOL_VALUE:
                (void) read_form(member.value, pointer, line, program_kind::BOOL);
                break;
            case INT_VALUE:
                in_range(read_form(member.value, pointer, line, program_kind::INT));
                break;
            case FLOAT_VALUE:
                in_range(read_form(member.value, pointer, line, program_kind::FLOAT));
                break;
            case VALUES:
            case LITERALS:
                read_values(member, pointer, field.type == LITERALS);
                break;
            case LABEL:
                read_label(member, pointer, true);
                break;
            case ACTIONS:
                read_action_list(member, pointer);
                break;
            case LIST:
                if (!yyjson_is_arr(member.value)) {
                    mReader.fail("UI_SCHEMA", pointer, line, std::format("\"{}\" must be an array", member.name));
                }
                break;
            case OBJECT:
                if (!yyjson_is_obj(member.value)) {
                    mReader.fail("UI_SCHEMA", pointer, line, std::format("\"{}\" must be a JSON object", member.name));
                }
                break;
            case OTHER:
                break;
        }
    }

    // A node another part of the document names. With 'focus' it has to be one that can take the focus.
    void stored_form_reader::read_node_reference(
      const json_member &member,
      const std::string &pointer,
      std::string_view code,
      bool focus
    ) {
        const u32 line = mReader.line_of(member.key, 1);
        const std::optional<u32> id = read_node_id(member.value, pointer, line);
        if (!id) {
            return;
        }
        mReferences.emplace_back([this, pointer, line, code, focus, wanted = *id] {
            const std::optional<u16> node = mOut.find_node(wanted);
            if (!node) {
                mReader.fail(code, pointer, line, "it names no node of the document");
            } else if (focus && mFacts[*node].unfocusable) {
                mReader.fail(
                  "UI_FOCUS_TARGET_NOT_FOCUSABLE",
                  pointer,
                  line,
                  "the node says \"focusable\": false, so it never takes the focus"
                );
            }
        });
    }

    // A text a person reads: a LOCALISED_TEXT literal, or with 'named' the name of a member that holds one.
    void stored_form_reader::read_label(const json_member &member, const std::string &pointer, bool named) {
        if (named && yyjson_is_str(member.value) && yyjson_get_len(member.value) > 0) {
            return;
        }
        (void) read_literal(
          mReader,
          mOut.program.contract,
          member.value,
          literal_type{.kind = program_kind::LOCALISED_TEXT},
          pointer,
          mReader.line_of(member.key, 1),
          mOut.assets
        );
    }

    bool stored_form_reader::is_row_node(u16 node) const noexcept {
        return mFacts[node].templateOf != PROGRAM_NONE;
    }

    bool stored_form_reader::is_untyped(u16 node) const noexcept {
        return mFacts[node].textInput || mFacts[node].nested;
    }

    bool stored_form_reader::is_event(std::string_view name) const {
        const u16 member = mOut.find_member(name);
        const bool exposed = member != PROGRAM_NONE && member >= mOut.program.contract.properties.size();
        const own_member *own = mOut.find_own(name);
        return exposed || (own != nullptr && own->sort == member_sort::EVENT);
    }

    bool stored_form_reader::denied(std::string_view name, std::string pointer, u32 line) {
        return deny_access(mReader, mOut.find_own(name), name, std::move(pointer), line);
    }

    /*---------------------------------------------------------------------------*/
    // The root's forms

    void stored_form_reader::read_root(std::span<const json_member> members) {
        const auto refused = [this](const json_member &member, std::string_view what) {
            refuse("/" + std::string(member.name), mReader.line_of(member.key, 1), what);
        };
        for (const program_property &property : mOut.program.contract.properties) {
            mReactive.insert(property.id);
        }
        for (const program_event &event : mOut.program.contract.events) {
            mReactive.insert(event.id);
        }
        if (const json_member *own = find_member(members, "members")) {
            read_bodies();
            refused(*own, "a member below EXPOSED (\"members\")");
        }
        const json_member *focusable = find_member(members, "focusable");
        if (focusable != nullptr && mKind != "OVERLAY") {
            const u32 line = mReader.line_of(focusable->key, 1);
            mReader.fail("UI_SCHEMA", "/focusable", line, "only an OVERLAY document says that it is \"focusable\"");
        }
        constexpr std::array<form_field, 9> SIMPLE = {{
          {.name = "navigation", .type = CHOICE, .choices = NAVIGATION_MODES},
          {.name = "overlayLayer", .type = CHOICE, .choices = OVERLAY_LAYERS},
          {.name = "blocksInput", .type = FLAG}, {.name = "closeOnBack", .type = FLAG},
          {.name = "exit", .type = CHOICE, .choices = EXIT_RULES}, {.name = "defaultFocus", .type = FOCUS_NODE},
          {.name = "focusable", .type = FLAG}, {.name = "onReplaced", .type = CHOICE, .choices = REPLACED_RULES},
          {.name = "clock", .type = CHOICE, .choices = CLOCKS},
        }};
        for (const form_field &field : SIMPLE) {
            if (const json_member *member = find_member(members, field.name)) {
                read_field(*member, std::format("/{}", field.name), field);
                if (field.name == "navigation") {
                    mOut.program.capture = yyjson_is_str(member->value) &&
                      behaviour_text(member->value) == "CAPTURE";
                } else if (field.name == "blocksInput") {
                    mOut.program.blocksInput = yyjson_is_true(member->value);
                } else if (field.name == "closeOnBack") {
                    if (!mOut.program.modal && yyjson_is_bool(member->value)) {
                        mReader.fail("UI_SCHEMA", "/closeOnBack", mReader.line_of(member->key, 1),
                          "only a MODAL can close on Back");
                    }
                    mOut.program.closeOnBack = yyjson_is_true(member->value);
                } else if (field.name == "exit") {
                    mOut.program.backendExit = yyjson_is_str(member->value) &&
                      behaviour_text(member->value) == "BACKEND";
                } else if (field.name == "defaultFocus") {
                    mOut.program.defaultFocus = mReader.read_id_value(member->value).value_or(0);
                } else {
                    refused(*member, std::format("\"{}\"", field.name));
                }
            }
        }
        mOut.program.capture = mOut.program.modal || mOut.program.capture;
        if (const json_member *back = find_member(members, "back")) {
            const auto parts = read_fields(
              back->value, "/back", mReader.line_of(back->key, 1), "a document's \"back\"", BACK_FIELDS
            );
            if (const json_member *emit = find_member(parts, "emit"); emit != nullptr && yyjson_is_str(emit->value)) {
                if (!mOut.program.capture && is_event(behaviour_text(emit->value))) {
                    mReader.fail("UI_SCHEMA", "/back", mReader.line_of(back->key, 1),
                      "only a document that captures navigation can handle Back");
                }
                mOut.program.backEvent = mOut.find_member(behaviour_text(emit->value));
                if (mOut.program.backEvent == PROGRAM_NONE && is_event(behaviour_text(emit->value))) {
                    refused(*back, "an event below EXPOSED");
                }
            }
        }
        if (const json_member *script = find_member(members, "script")) {
            const u32 line = mReader.line_of(script->key, 1);
            read_fields(script->value, "/script", line, "a document's \"script\"", SCRIPT_FIELDS);
            refused(*script, "a UI script");
        }
        if (const json_member *spawns = find_member(members, "spawns")) {
            read_items(*spawns, "/spawns", [this](yyjson_val *item, const std::string &pointer, u32 line) {
                if (!yyjson_is_str(item) || !is_asset_path(behaviour_text(item))) {
                    mReader.fail("UI_ASSET_PATH_INVALID", pointer, line, "\"spawns\" lists paths of WIDGET documents");
                } else if (behaviour_text(item) == mReader.file()) {
                    // Its own entry, or one of a base of it: a document loads before what spawns it (6.8).
                    const std::string problem = std::format("'{}' cannot spawn itself", mReader.file());
                    mReader.fail("UI_SPAWN_CYCLE", pointer, line, problem);
                } else {
                    mOut.assets.push_back(asset_site{
                      .path = std::string(behaviour_text(item)), .pointer = pointer, .line = line, .required = true
                    });
                }
            });
            refused(*spawns, "\"spawns\"");
        }
        if (const json_member *prompts = find_member(members, "prompts")) {
            read_prompts(*prompts, "/prompts");
            refused(*prompts, "a document's \"prompts\"");
        }
        if (const json_member *reactions = find_member(members, "reactions")) {
            std::unordered_set<u32> ids = {};
            const auto read = [&](yyjson_val *item, const std::string &pointer, u32 line) {
                read_reaction(item, pointer, line);
                read_unique_id(yyjson_obj_get(item, "id"), pointer, line, ids);
            };
            read_items(*reactions, "/reactions", read, BEHAVIOUR_MAX_ENTRIES);
            refused(*reactions, "a reaction");
        }
        if (const json_member *states = find_member(members, "visualStates")) {
            read_items(*states, "/visualStates", [this](yyjson_val *item, const std::string &pointer, u32 line) {
                read_fields(item, pointer, line, "a visual state", VISUAL_STATE_FIELDS);
            });
            refused(*states, "a visual state");
        }
        if (const json_member *timers = find_member(members, "timers")) {
            std::unordered_set<u32> ids = {};
            const auto read = [&](yyjson_val *item, const std::string &pointer, u32 line) {
                read_fields(item, pointer, line, "a timer", TIMER_FIELDS);
                read_unique_id(yyjson_obj_get(item, "id"), pointer, line, ids);
            };
            read_items(*timers, "/timers", read, BEHAVIOUR_MAX_ENTRIES);
            refused(*timers, "a timer");
        }
        if (const json_member *profiles = find_member(members, "profiles")) {
            read_profiles(*profiles);
            refused(*profiles, "a document's \"profiles\"");
        }
        if (const json_member *transition = find_member(members, "profileTransition")) {
            const u32 line = mReader.line_of(transition->key, 1);
            const std::string where = "a \"profileTransition\"";
            read_fields(transition->value, "/profileTransition", line, where, PROFILE_TRANSITION_FIELDS);
            refused(*transition, where);
        }
    }

    // Reactions and timers each have ids of their own, used once.
    void stored_form_reader::read_unique_id(
      yyjson_val *id,
      const std::string &pointer,
      u32 line,
      std::unordered_set<u32> &ids
    ) {
        const std::optional<u32> value = yyjson_is_uint(id) ? mReader.read_id_value(id) : std::nullopt;
        if (value && !ids.insert(*value).second) {      // another value is reported where it is read
            const std::string problem = std::format("id {} is used twice", yyjson_get_uint(id));
            mReader.fail("UI_DUPLICATE_ID", pointer + "/id", line, problem);
        }
    }

    void stored_form_reader::add_own_member(
      own_member member,
      std::span<const json_member> members,
      const std::string &pointer,
      u32 line,
      bool sound
    ) {
        const json_member *access = find_member(members, "access");
        const std::string_view level =
          access != nullptr && yyjson_is_str(access->value) ? behaviour_text(access->value) : std::string_view();
        const auto choice = std::find(MEMBER_ACCESS.begin(), MEMBER_ACCESS.end(), level);
        const bool event = member.sort == member_sort::EVENT;
        if (choice != MEMBER_ACCESS.end()) {
            member.access = static_cast<member_access>(choice - MEMBER_ACCESS.begin());
        } else {
            member.access = event ? member_access::PUBLIC : member_access::PRIVATE;
        }
        const json_member *overridable = find_member(members, "overridable");
        const bool overridden = overridable != nullptr && yyjson_is_true(overridable->value);

        const bool widget = mKind == "WIDGET";      // other documents nest and extend no other kind
        std::string_view problem = {};
        const json_member *at = access;
        if (event && !widget) {
            problem = "no document nests this one, so its events stand in the \"contract\"";
        } else if (event && member.access != member_access::PUBLIC) {
            problem = "nothing receives an event below PUBLIC";
        } else if (!widget && member.access != member_access::PRIVATE) {
            problem = "no document nests or extends this one, so a member is PRIVATE or stands in the \"contract\"";
        } else if (overridden) {
            at = overridable;
            if (member.sort != member_sort::FUNCTION) {
                problem = "only a function is overridable";
            } else if (!widget) {
                problem = "no document extends this one, so none of its functions is overridable";
            } else if (member.access == member_access::PRIVATE) {
                problem = "an overridable function is PROTECTED at least";
            }
        }
        if (sound && !problem.empty()) {
            const std::string where = at != nullptr ? pointer + "/" + std::string(at->name) : pointer;
            const u32 atLine = at != nullptr ? mReader.line_of(at->key, line) : line;
            const std::string message =
              std::format("'{}' is {}: {}", member.name, MEMBER_ACCESS[static_cast<usize>(member.access)], problem);
            mReader.fail("UI_ACCESS_NOT_APPLICABLE", where, atLine, message);
        }
        if (!member.name.empty()) {
            mOut.ownIndices.try_emplace(member.name, mOut.ownMembers.size());
            mOut.ownIds.try_emplace(member.id, mOut.ownMembers.size());
            mOut.ownMembers.push_back(std::move(member));
        }
    }

    // The members' kinds are checked where members below EXPOSED come to run.
    void stored_form_reader::declare_members(const json_member &member, const member_declarer &declare) {
        const u32 line = mReader.line_of(member.key, 1);
        const std::vector<json_member> lists =
          read_fields(member.value, "/members", line, "a document's \"members\"", MEMBERS_FIELDS);
        const std::vector<program_record> &records = mOut.program.contract.records;
        if (const json_member *properties = find_member(lists, "properties")) {
            read_items(*properties, "/members/properties", [&](yyjson_val *item, const std::string &pointer, u32 at) {
                const usize problems = mReader.problem_count();
                const std::vector<json_member> members =
                  read_fields(item, pointer, at, "a property", MEMBER_PROPERTY_FIELDS);
                declared_member declared = declare(members, pointer, at);
                mReactive.insert(declared.id);
                const json_member *kind = find_member(members, "kind");
                const json_member *row = find_member(members, "row");
                own_member property = {.id = declared.id, .name = std::move(declared.name)};
                if (kind != nullptr && yyjson_is_str(kind->value)) {
                    property.kind = find_kind(behaviour_text(kind->value));
                }
                if (row != nullptr && yyjson_is_str(row->value)) {
                    const auto named = [name = behaviour_text(row->value)](const program_record &record) {
                        return record.name == name;
                    };
                    const auto record = std::find_if(records.begin(), records.end(), named);
                    property.record = record != records.end() ? static_cast<u16>(record - records.begin())
                                                              : PROGRAM_NONE;
                }
                behaviour_sign_member(property, members, PROPERTY_SIGNATURE);
                add_own_member(std::move(property), members, pointer, at, mReader.problem_count() == problems);
            });
        }
        if (const json_member *events = find_member(lists, "events")) {
            read_items(*events, "/members/events", [&](yyjson_val *item, const std::string &pointer, u32 at) {
                const usize problems = mReader.problem_count();
                const std::vector<json_member> members =
                  read_fields(item, pointer, at, "an event", MEMBER_EVENT_FIELDS);
                declared_member declared = declare(members, pointer, at);
                mReactive.insert(declared.id);
                own_member event = {
                  .id = declared.id,
                  .name = std::move(declared.name),
                  .sort = member_sort::EVENT,
                };
                behaviour_sign_member(event, members, EVENT_SIGNATURE);
                add_own_member(std::move(event), members, pointer, at, mReader.problem_count() == problems);
            });
        }
        if (const json_member *functions = find_member(lists, "functions")) {
            read_items(*functions, "/members/functions", [&](yyjson_val *item, const std::string &pointer, u32 at) {
                const usize problems = mReader.problem_count();
                const std::vector<json_member> members =
                  read_fields(item, pointer, at, "a function", MEMBER_FUNCTION_FIELDS);
                declared_member declared = declare(members, pointer, at);
                if (const json_member *body = find_member(members, "body")) {
                    const json_member *id = find_member(members, "id");
                    mBodies.push_back(function_body{
                      .member = *body,
                      .pointer = pointer + "/body",
                      .overriding = id != nullptr && mReader.source_of(id->value) != mReader.source_of(body->value),
                    });
                }
                own_member function = {
                  .id = declared.id,
                  .name = std::move(declared.name),
                  .sort = member_sort::FUNCTION,
                };
                behaviour_sign_member(function, members, FUNCTION_SIGNATURE);
                add_own_member(std::move(function), members, pointer, at, mReader.problem_count() == problems);
            });
        }
        mReactive.erase(0);         // the id of what was refused
    }

    void stored_form_reader::read_bodies() {
        for (const function_body &body : mBodies) {
            if (!yyjson_is_str(body.member.value)) {
                mOverriding = body.overriding;
                read_action_list(body.member, body.pointer);
                mOverriding = false;
            } else if (behaviour_text(body.member.value) != "SCRIPT" || !mScripted) {
                mReader.fail(
                  "UI_SCHEMA",
                  body.pointer,
                  mReader.line_of(body.member.key, 1),
                  "a function's \"body\" is a list of actions, or \"SCRIPT\" in a document with a \"script\""
                );
            }
        }
    }

    void stored_form_reader::read_reaction(yyjson_val *item, const std::string &pointer, u32 line) {
        const std::vector<json_member> members = read_fields(item, pointer, line, "a reaction", REACTION_FIELDS);
        const json_member *on = find_member(members, "on");
        if (on == nullptr) {
            return;
        }
        const std::string onPointer = pointer + "/on";
        const u32 onLine = mReader.line_of(on->key, line);
        if (yyjson_is_arr(on->value)) {
            const auto read = [this](yyjson_val *id, const std::string &at, u32 idLine) {
                const std::optional<u32> member = mReader.read_id_value(id);
                // Only "^4" names a member of another document.
                const own_member *own = member && yyjson_is_str(id) ? mOut.find_own(*member) : nullptr;
                if (own != nullptr && deny_access(mReader, own, behaviour_text(id), at, idLine)) {
                    return;
                }
                if (!member || !mReactive.contains(*member)) {
                    const std::string problem = "a reaction names properties and events by their ids";
                    mReader.fail("UI_UNKNOWN_MEMBER", at, idLine, problem);
                }
            };
            read_items(*on, onPointer, read, REACTION_MAX_MEMBERS);
            if (yyjson_arr_size(on->value) == 0) {
                mReader.fail("UI_SCHEMA", onPointer, onLine, "a reaction runs on one member at least");
            }
            return;
        }
        const bool action = yyjson_is_obj(on->value) && yyjson_obj_get(on->value, "action") != nullptr;
        if (!action) {
            const std::vector<json_member> element =
              read_fields(on->value, onPointer, onLine, "what a reaction runs on", REACTION_ELEMENT_FIELDS);
            read_reaction_event(element, onPointer, onLine);
            return;
        }
        const std::vector<json_member> trigger =
          read_fields(on->value, onPointer, onLine, "what a reaction runs on", REACTION_ACTION_FIELDS);
        read_trigger(trigger, onPointer);
    }

    // The event a reaction waits for is one its node raises, as a route's is. What a nested widget and the rows of a
    // WIDGET template raise is in another document.
    void stored_form_reader::read_reaction_event(
      std::span<const json_member> members,
      const std::string &pointer,
      u32 line
    ) {
        const json_member *node = find_member(members, "node");
        const json_member *event = find_member(members, "event");
        const std::optional<u32> on = node != nullptr ? mReader.read_id_value(node->value) : std::nullopt;
        if (!on || event == nullptr || !yyjson_is_str(event->value)) {
            return;     // reported where it is read
        }
        const u32 eventLine = mReader.line_of(event->key, line);
        const std::string_view name = behaviour_text(event->value);
        // After the references of the popups, which say what raises the hover events.
        mReferences.emplace_back([this, pointer, eventLine, name, id = *on] {
            const std::optional<u16> found = mOut.find_node(id);
            const auto &later = ELEMENT_EVENTS_LATER;
            if (!found || mFacts[*found].opaque || std::find(later.begin(), later.end(), name) != later.end()) {
                return;
            }
            const bool button = mOut.program.nodes[*found].type == node_type::BUTTON;
            const bool raised = name == "clicked" ? button : raises(*found, name).value_or(false);
            if (!raised) {
                const std::string problem = std::format("this node does not raise \"{}\"", name);
                mReader.fail("UI_ROUTE_INVALID", pointer + "/event", eventLine, problem);
            }
        });
    }

    void stored_form_reader::read_trigger(std::span<const json_member> members, const std::string &pointer) {
        const json_member *action = find_member(members, "action");
        if (const json_member *focused = find_member(members, "focused")) {
            read_node_reference(*focused, pointer + "/focused", "UI_FOCUSED_TRIGGER_NODE", false);
            refuse(pointer + "/focused", mReader.line_of(focused->key, 1), "a focused trigger");
        }
        if (const json_member *prompt = find_member(members, "prompt")) {
            const u32 line = mReader.line_of(prompt->key, 1);
            const std::vector<json_member> parts =
              read_fields(prompt->value, pointer + "/prompt", line, "a \"prompt\"", ROUTE_PROMPT_FIELDS);
            check_prompt_label(action, parts, pointer + "/prompt", line);
            refuse(pointer + "/prompt", line, "an action's \"prompt\"");
        }
    }

    // Only CONFIRM and CANCEL have a label of the library's (14.16).
    void stored_form_reader::check_prompt_label(
      const json_member *action,
      std::span<const json_member> prompt,
      const std::string &pointer,
      u32 line
    ) {
        const std::string_view name =
          action != nullptr && yyjson_is_str(action->value) ? behaviour_text(action->value) : std::string_view();
        const json_member *hidden = find_member(prompt, "hidden");
        const bool shown = hidden == nullptr || !yyjson_get_bool(hidden->value);
        const bool labelled = name.empty() || name == "CONFIRM" || name == "CANCEL";
        if (!labelled && shown && find_member(prompt, "label") == nullptr) {
            mReader.fail("UI_PROMPT_NO_LABEL", pointer, line, std::format("a prompt for {} needs a \"label\"", name));
        }
    }

    void stored_form_reader::read_prompts(const json_member &member, const std::string &pointer) {
        read_items(member, pointer, [this](yyjson_val *item, const std::string &at, u32 line) {
            const std::vector<json_member> members = read_fields(item, at, line, "a prompt", PROMPT_FIELDS);
            check_prompt_label(find_member(members, "action"), members, at, line);
        });
    }

    void stored_form_reader::read_profiles(const json_member &member) {
        usize entries = 0;
        read_items(member, "/profiles", [this, &entries](yyjson_val *item, const std::string &pointer, u32 line) {
            const std::vector<json_member> members = read_fields(item, pointer, line, "a profile", PROFILE_FIELDS);
            const json_member *name = find_member(members, "profile");
            if (name != nullptr && yyjson_is_str(name->value) && !is_profile_name(behaviour_text(name->value))) {
                mReader.fail(
                  "UI_NAME_INVALID",
                  pointer + "/profile",
                  mReader.line_of(name->key, line),
                  "a profile is named by up to 6 words with a point between them, such as Gameplay.Vehicle"
                );
            }
            f32 low = 0.0f;
            f32 high = 0.0f;
            read_aspect_frame(mReader, members, pointer, low, high);
            const json_member *set = find_member(members, "set");
            if (set == nullptr || !yyjson_is_arr(set->value)) {
                return;
            }
            entries += yyjson_arr_size(set->value);
            read_items(*set, pointer + "/set", [this](yyjson_val *entry, const std::string &at, u32 entryLine) {
                const std::vector<json_member> parts =
                  read_fields(entry, at, entryLine, "a profile's override", PROFILE_ENTRY_FIELDS);
                const json_member *prop = find_member(parts, "prop");
                const std::string_view property =
                  prop != nullptr && yyjson_is_str(prop->value) ? behaviour_text(prop->value) : std::string_view();
                if (property == "popup" || property.starts_with("popup.")) {
                    mReader.fail(
                      "UI_POPUP_PROFILED",
                      at + "/prop",
                      mReader.line_of(prop->key, entryLine),
                      "a profile does not change a popup's form"
                    );
                }
            });
        });
        if (entries > PROFILE_MAX_ENTRIES) {
            mReader.fail(
              "UI_SCHEMA",
              "/profiles",
              mReader.line_of(member.key, 1),
              std::format("a document's profiles hold at most {} overrides", PROFILE_MAX_ENTRIES)
            );
        }
    }

    /*---------------------------------------------------------------------------*/
    // Actions

    void stored_form_reader::read_action_list(const json_member &member, const std::string &pointer) {
        const usize count = yyjson_arr_size(member.value);
        const bool full = mActions <= BEHAVIOUR_MAX_ACTIONS && mActions + count > BEHAVIOUR_MAX_ACTIONS;
        mActions += count;
        if (full) {
            mReader.fail(
              "UI_SCHEMA",
              pointer,
              mReader.line_of(member.key, 1),
              std::format("a document's reactions, timers and functions hold at most {} actions", BEHAVIOUR_MAX_ACTIONS)
            );
        }
        if (mActions > BEHAVIOUR_MAX_ACTIONS) {
            return;
        }
        read_items(member, pointer, [this](yyjson_val *action, const std::string &at, u32 line) {
            yyjson_val *op = yyjson_is_obj(action) ? yyjson_obj_get(action, "do") : nullptr;
            if (!yyjson_is_str(op)) {
                mReader.fail("UI_SCHEMA", at, line, "an action is an object with \"do\"");
                return;
            }
            const u32 opLine = mReader.line_of(op, line);
            if (!check_action(behaviour_text(op), action, at, opLine)) {
                report_unread_action(behaviour_text(op), at, opLine);
            }
        });
    }

    void stored_form_reader::report_unread_action(std::string_view name, const std::string &pointer, u32 line) {
        const bool later = std::find(ACTIONS_LATER.begin(), ACTIONS_LATER.end(), name) != ACTIONS_LATER.end();
        mReader.fail(
          later ? "UI_NOT_YET_SUPPORTED" : "UI_SCHEMA",
          pointer + "/do",
          line,
          later ? std::format("the action '{}' is not supported in this version of the engine", name)
                : std::format("'{}' is not an action", name)
        );
    }

    bool stored_form_reader::read_behaviour_action(
      std::string_view name,
      yyjson_val *action,
      const std::string &pointer,
      u32 line
    ) {
        const auto form = std::find_if(ACTION_FORMS.begin(), ACTION_FORMS.end(), [name](const action_form &entry) {
            return entry.name == name;
        });
        if (form == ACTION_FORMS.end()) {
            return false;
        }
        const usize problems = mReader.problem_count();
        const std::string where = std::format("a \"{}\" action", name);
        const std::vector<json_member> members = read_fields(action, pointer, line, where, form->fields, true);
        const auto has = [&members](std::string_view field) { return find_member(members, field) != nullptr; };
        if (name == "set") {
            read_set(members, pointer, line);
        } else if (name == "call_base") {
            if (!mOverriding && mReader.problem_count() == problems) {
                const std::string problem = "\"call_base\" stands in a body that overrides an inherited function";
                mReader.fail("UI_CALL_BASE_NO_BASE", pointer, line, problem);
            }
        } else if (name == "call") {
            const json_member *function = find_member(members, "function");
            if (function != nullptr && !has("node") && yyjson_is_str(function->value)) {
                const u32 functionLine = mReader.line_of(function->key, line);
                (void) denied(behaviour_text(function->value), pointer + "/function", functionLine);
            }
        } else if (name == "spawn") {
            read_spawn(members, pointer, line);
        } else if (name == "remove") {
            const json_member *target = find_member(members, "target");
            const bool self =
              target != nullptr && yyjson_is_str(target->value) && behaviour_text(target->value) == "SELF";
            if (target != nullptr && !self) {
                mReader.fail(
                  "UI_REMOVE_AUTHORED",
                  pointer + "/target",
                  mReader.line_of(target->key, line),
                  "a widget of the document is hidden, never removed; \"target\" is \"SELF\""
                );
            } else if ((target != nullptr) == has("into") || has("into") != has("which")) {
                mReader.fail(
                  "UI_SCHEMA",
                  pointer,
                  line,
                  "\"remove\" has a \"target\", \"SELF\", or \"into\" and \"which\": \"OLDEST\""
                );
            }
        }
        return true;
    }

    // "set" writes a member of the document or of a nested widget, or one property of a node.
    void stored_form_reader::read_set(std::span<const json_member> members, const std::string &pointer, u32 line) {
        const json_member *target = find_member(members, "target");
        const bool node = find_member(members, "node") != nullptr;
        if ((target != nullptr) == node || node != (find_member(members, "prop") != nullptr)) {
            const std::string problem = "\"set\" names a member as \"target\", or a \"node\" and its \"prop\"";
            mReader.fail("UI_SCHEMA", pointer, line, problem);
            return;
        }
        const std::string_view name =
          target != nullptr && yyjson_is_str(target->value) ? behaviour_text(target->value) : std::string_view();
        if (name.empty() || name.find('.') != std::string_view::npos) {
            return;     // a path into a nested widget is looked up when the action runs
        }
        if (denied(name, pointer + "/target", mReader.line_of(target->key, line))) {
            return;
        }
        const std::optional<member_facts> facts = mOut.find_property(name);
        if (!facts || facts->input) {
            mReader.fail(
              facts ? "UI_WRITE_TO_INPUT" : "UI_UNKNOWN_MEMBER",
              pointer + "/target",
              mReader.line_of(target->key, line),
              facts ? std::format("only Game code writes '{}', whose direction is \"in\"", name)
                    : std::format("'{}' is not a property of the document", name)
            );
        }
    }

    void stored_form_reader::read_spawn(std::span<const json_member> members, const std::string &pointer, u32 line) {
        const json_member *use = find_member(members, "use");
        if ((use != nullptr) == (find_member(members, "kind") != nullptr)) {
            mReader.fail("UI_SCHEMA", pointer, line, "\"spawn\" adds a WIDGET (\"use\") or an element (\"kind\")");
        } else if (use != nullptr) {
            check_spawned(*use, pointer + "/use");
        }
        if (const json_member *bind = find_member(members, "bind")) {
            read_bind_map(*bind, pointer + "/bind");
        }
        if (const json_member *expose = find_member(members, "expose")) {
            read_exposed(*expose, pointer + "/expose", use != nullptr);
        }
        const json_member *into = find_member(members, "into");
        const std::optional<u32> target = into != nullptr ? mReader.read_id_value(into->value) : std::nullopt;
        if (!target) {
            return;
        }
        const u32 intoLine = mReader.line_of(into->key, line);
        mReferences.emplace_back([this, pointer, intoLine, id = *target] {
            const std::optional<u16> node = mOut.find_node(id);
            if (!node) {
                return;     // reported as an unknown node
            }
            const node_type type = mOut.program.nodes[*node].type;
            if (mFacts[*node].textInput || (type != node_type::PANEL && type != node_type::BUTTON)) {
                const std::string problem = "\"into\" is a node that holds children: a panel, a button or a container";
                mReader.fail("UI_NOT_A_PARENT", pointer + "/into", intoLine, problem);
            }
        });
    }

    // What Game code finds of an added widget (6.8): the widget by a name of its own, and its properties by theirs.
    void stored_form_reader::read_exposed(const json_member &member, const std::string &pointer, bool widget) {
        const u32 line = mReader.line_of(member.key, 1);
        if (yyjson_is_obj(member.value) && yyjson_obj_size(member.value) == 0) {
            mReader.fail("UI_EXPOSE_EMPTY", pointer, line, "\"expose\" names a \"widget\" or its \"properties\"");
            return;
        }
        const std::vector<json_member> members =
          read_fields(member.value, pointer, line, "a \"spawn\"'s \"expose\"", EXPOSE_FIELDS);
        const json_member *whole = find_member(members, "widget");
        if (whole != nullptr && !yyjson_is_true(whole->value)) {
            (void) mReader.read_string(*whole, pointer + "/widget");
        }
        const json_member *properties = find_member(members, "properties");
        if (properties == nullptr) {
            return;
        }
        if (!widget) {
            mReader.fail(
              "UI_EXPOSE_BUILTIN_PROPERTY",
              pointer + "/properties",
              mReader.line_of(properties->key, line),
              "an element of a built-in kind is exposed as a whole, by \"widget\""
            );
            return;
        }
        const std::string listPointer = pointer + "/properties";
        read_items(*properties, listPointer, [this](yyjson_val *item, const std::string &at, u32 itemLine) {
            read_fields(item, at, itemLine, "an exposed property", EXPOSED_PROPERTY_FIELDS);
        });
    }

    // A widget that is added at run time is one the document lists, so that it is loaded with it.
    void stored_form_reader::check_spawned(const json_member &member, const std::string &pointer) {
        if (!yyjson_is_str(member.value)) {
            return;
        }
        const std::string_view widget = behaviour_text(member.value);
        if (mSpawns.contains(widget)) {
            return;
        }
        mReader.fail(
          "UI_SPAWN_UNDECLARED",
          pointer,
          mReader.line_of(member.key, 1),
          std::format("'{}' is not in the document's \"spawns\"", widget)
        );
    }

    // A nested widget's members, each bound to a value (one way) or to a member both sides write (18.4).
    void stored_form_reader::read_bind_map(const json_member &member, const std::string &pointer) {
        const u32 line = mReader.line_of(member.key, 1);
        if (!yyjson_is_obj(member.value)) {
            mReader.fail("UI_SCHEMA", pointer, line, "\"bind\" must be a JSON object");
            return;
        }
        check_keys(member.value, pointer, line);
        yyjson_obj_iter iterator = yyjson_obj_iter_with(member.value);
        while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
            yyjson_val *value = yyjson_obj_iter_get_val(key);
            const std::string at = std::format("{}/{}", pointer, pointer_token(behaviour_text(key)));
            const u32 keyLine = mReader.line_of(key, line);
            if (yyjson_is_str(value)) {
                continue;
            }
            const std::vector<json_member> parts =
              read_fields(value, at, keyLine, "a bound member", TWO_WAY_BIND_FIELDS);
            const json_member *mode = find_member(parts, "mode");
            const std::string_view name =
              mode != nullptr && yyjson_is_str(mode->value) ? behaviour_text(mode->value) : "ONE_WAY";
            if (name != "ONE_WAY" && name != "TWO_WAY") {
                mReader.fail("UI_SCHEMA", at + "/mode", keyLine, "\"mode\" must be ONE_WAY or TWO_WAY");
            }
        }
    }

    /*---------------------------------------------------------------------------*/
    // The node's forms

    void stored_form_reader::read_node_behaviour(
      std::span<const json_member> members,
      const std::string &pointer,
      u32 line,
      u16 index
    ) {
        program_node &node = mOut.program.nodes[index];
        const auto at = [&pointer](std::string_view name) { return std::format("{}/{}", pointer, name); };
        const auto line_of = [this, line](const json_member &member) { return mReader.line_of(member.key, line); };
        const auto set_aside = [&](const json_member &member, std::string_view what) {
            refuse(at(member.name), line_of(member), what);
        };
        struct table_form {
            std::string_view name = {};
            std::string_view what = {};
            std::span<const form_field> fields = {};
        };
        const std::array<table_form, 5> forms = {{
          {"nav", "a node's \"nav\"", NAV_FIELDS}, {"holdRepeat", "a \"holdRepeat\"", HOLD_REPEAT_FIELDS},
          {"focusScope", "a \"focusScope\"", FOCUS_SCOPE_FIELDS},
          {"toggleGroup", "a \"toggleGroup\"", TOGGLE_GROUP_FIELDS}, {"marquee", "a \"marquee\"", MARQUEE_FIELDS},
        }};
        const json_member *wraps = node.type == node_type::PANEL ? find_member(members, "wrap") : nullptr;
        if (wraps != nullptr) {
            if (mReader.read_bool(*wraps, at("wrap")).value_or(false)) {
                node.wrapFocus = true;
            }
        }
        for (const table_form &form : forms) {
            const json_member *member = find_member(members, form.name);
            if (member != nullptr && form.name == "holdRepeat" && node.type != node_type::BUTTON) {
                const std::string problem = "only a button repeats while it is held";
                mReader.fail("UI_HOLD_REPEAT_NOT_BUTTON", at(form.name), line_of(*member), problem);
            } else if (member != nullptr) {
                const auto parts = read_fields(member->value, at(form.name), line_of(*member), form.what, form.fields);
                if (form.name == "nav") {
                    for (usize way = 0; way < NAV_FIELDS.size(); ++way) {
                        if (const json_member *part = find_member(parts, NAV_FIELDS[way].name)) {
                            node.nav[way] = mReader.read_id_value(part->value).value_or(~0u);
                        }
                    }
                } else if (form.name == "focusScope") {
                    node.focusScope = true;
                    if (const json_member *part = find_member(parts, "default")) {
                        node.focusDefault = mReader.read_id_value(part->value).value_or(0);
                    }
                    if (const json_member *part = find_member(parts, "enter")) {
                        node.lastFocus = yyjson_is_str(part->value) && behaviour_text(part->value) == "LAST";
                    }
                    if (const json_member *part = find_member(parts, "trap")) {
                        node.trapFocus = yyjson_is_true(part->value);
                    }
                } else {
                    set_aside(*member, form.what);
                }
            }
        }
        mFacts[index].group = find_member(members, "toggleGroup") != nullptr;
        if (const json_member *a11y = find_member(members, "a11y")) {
            const std::vector<json_member> parts =
              read_fields(a11y->value, at("a11y"), line_of(*a11y), "a node's \"a11y\"", A11Y_FIELDS);
            const json_member *name = find_member(parts, "name");
            const std::string namePointer = at("a11y") + "/name";
            if (name != nullptr && yyjson_is_obj(name->value) && yyjson_obj_get(name->value, "bind") != nullptr) {
                read_fields(name->value, namePointer, line_of(*name), "a bound name", A11Y_BIND_FIELDS);
            } else if (name != nullptr) {
                read_label(*name, namePointer, false);
            }
            set_aside(*a11y, "a node's \"a11y\"");
        }
        if (const json_member *states = find_member(members, "states")) {
            read_states(*states, at("states"), node);
        }
        if (const json_member *prompts = find_member(members, "prompts")) {
            read_prompts(*prompts, at("prompts"));
            set_aside(*prompts, "a node's \"prompts\"");
        }
        if (const json_member *values = find_member(members, "testValues")) {
            read_values(*values, at("testValues"), false);
            set_aside(*values, "\"testValues\"");
        }
        if (const json_member *hit = find_member(members, "hitTest")) {
            if (mReader.read_choice(*hit, at("hitTest"), HIT_TESTS)) {
                set_aside(*hit, "\"hitTest\"");
            }
        }
        if (const json_member *rich = find_member(members, "richText")) {
            if (node.type != node_type::LABEL) {
                const std::string problem = "only a label draws text with markup";
                mReader.fail("UI_RICH_TEXT_NOT_TEXT", at("richText"), line_of(*rich), problem);
            } else if (mReader.read_bool(*rich, at("richText")).value_or(false)) {
                set_aside(*rich, "\"richText\"");
            }
        }
        if (const json_member *fling = find_member(members, "fling")) {
            if (mReader.read_bool(*fling, at("fling")).value_or(false)) {
                set_aside(*fling, "\"fling\"");
            }
        }
        if (const json_member *focusable = find_member(members, "focusable")) {
            if (!mReader.read_bool(*focusable, at("focusable")).value_or(true)) {
                mFacts[index].unfocusable = true;
                mFacts[index].focusable = false;
                node.focusable = false;
            }
        }
        if (const json_member *shown = find_member(members, "showForInput")) {
            read_show_for_input(*shown, at("showForInput"), node.type == node_type::PANEL && !mFacts[index].textInput);
            set_aside(*shown, "\"showForInput\"");
        }
        if (const json_member *use = find_member(members, "use")) {
            mFacts[index].opaque = true;
            mFacts[index].nested = true;
            read_field(*use, at("use"), form_field{.name = "use", .type = ASSET});
            if (const json_member *set = find_member(members, "set")) {
                read_values(*set, at("set"), true);
            }
            if (const json_member *bind = find_member(members, "bind")) {
                read_bind_map(*bind, at("bind"));
            }
            set_aside(*use, "a nested widget");
        }
    }

    // A group's members are the toggles among its children and its rows (14.17). The text is searched, because a toggle
    // is not read yet.
    bool stored_form_reader::read_group_member(yyjson_val *toggle, const std::string &pointer, u32 line, u16 parent) {
        if (parent == PROGRAM_NONE || !mFacts[parent].group) {
            return false;
        }
        const auto holds_group = [](const auto &self, yyjson_val *node, u32 depth) -> bool {
            if (!yyjson_is_obj(node) || depth > PROGRAM_MAX_DEPTH) {
                return false;
            }
            if (yyjson_obj_get(node, "toggleGroup") != nullptr) {
                return true;
            }
            yyjson_arr_iter iterator = yyjson_arr_iter_with(yyjson_obj_get(node, "children"));
            while (yyjson_val *child = yyjson_arr_iter_next(&iterator)) {
                if (self(self, child, depth + 1)) {
                    return true;
                }
            }
            return self(self, yyjson_obj_get(yyjson_obj_get(node, "repeat"), "template"), depth + 1);
        };
        if (!holds_group(holds_group, toggle, 0)) {
            return false;
        }
        mReader.fail("UI_GROUP_NESTED", pointer, line, "a member of a toggle group holds no other toggle group");
        return true;
    }

    namespace {
        constexpr std::array<std::string_view, static_cast<usize>(control_state::COUNT)> STATE_NAMES = {
          "normal", "hovered", "focused", "selected", "pressed", "disabled"
        };

        std::optional<std::array<f32, 4>> behaviour_hex(std::string_view value) {
            if ((value.size() != 7 && value.size() != 9) || value.front() != '#') {
                return {};
            }
            std::array<f32, 4> channels = {0.0f, 0.0f, 0.0f, 1.0f};
            for (usize i = 0; i < value.size() / 2; ++i) {
                const char *part = value.data() + 1 + 2 * i;
                unsigned int byte = 0;
                const auto parsed = std::from_chars(part, part + 2, byte, 16);
                if (parsed.ec != std::errc{} || parsed.ptr != part + 2) {
                    return {};
                }
                const f32 unit = static_cast<f32>(byte) / 255.0f;
                channels[i] = i == 3 ? unit : unit <= 0.04045f
                  ? unit / 12.92f
                  : std::pow((unit + 0.055f) / 1.055f, 2.4f);
            }
            return channels;
        }
    }

    void stored_form_reader::read_states(const json_member &member, const std::string &pointer, program_node &node) {
        const u32 line = mReader.line_of(member.key, 1);
        if (!yyjson_is_obj(member.value)) {
            mReader.fail("UI_SCHEMA", pointer, line, "\"states\" must be a JSON object");
            return;
        }
        bool unsupported = false;
        check_keys(member.value, pointer, line);
        yyjson_obj_iter iterator = yyjson_obj_iter_with(member.value);
        while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
            const std::string_view name = behaviour_text(key);
            const std::string at = std::format("{}/{}", pointer, pointer_token(name));
            const u32 keyLine = mReader.line_of(key, line);
            if (!is_identifier(name)) {
                mReader.fail("UI_NAME_INVALID", at, keyLine, std::format("'{}' cannot name a state", name));
            } else if (!yyjson_is_obj(yyjson_obj_iter_get_val(key))) {
                mReader.fail("UI_SCHEMA", at, keyLine, "a state is an object of the properties it sets");
                continue;
            }
            const auto which = std::find(STATE_NAMES.begin(), STATE_NAMES.end(), name);
            if (which == STATE_NAMES.end()) {
                unsupported = true;
                continue;
            }
            program_look &look = node.looks.emplace_back();
            look.state = static_cast<control_state>(which - STATE_NAMES.begin());
            if (!node.supports_state(look.state)) {
                refuse(at, keyLine, "an interaction state outside a button or slider");
            }
            auto *properties = yyjson_obj_iter_get_val(key);
            check_keys(properties, at, keyLine);
            yyjson_obj_iter fields = yyjson_obj_iter_with(properties);
            while (yyjson_val *field = yyjson_obj_iter_next(&fields)) {
                const json_member prop = {behaviour_text(field), field, yyjson_obj_iter_get_val(field)};
                const auto path = at + "/" + pointer_token(prop.name);
                const u32 where = mReader.line_of(field, keyLine);
                if (prop.name == "opacity") {
                    look.opacity = mReader.read_number(prop, path);
                    if (look.opacity && (*look.opacity < 0.0f || *look.opacity > 1.0f)) {
                        mReader.fail("UI_SCHEMA", path, where, "opacity must be between 0 and 1");
                    }
                } else if (prop.name == "fill" || prop.name == "outline") {
                    if (prop.name == "fill" ? !node.supports_fill() : node.type != node_type::BUTTON) {
                        mReader.fail("UI_STYLE_PROPERTY_NOT_STYLEABLE", path, where, "not a property of this node");
                        continue;
                    }
                    auto &colour = prop.name == "fill" ? look.fill : look.outline;
                    if (yyjson_is_str(prop.value)) {
                        const auto text = behaviour_text(prop.value);
                        if (!text.starts_with('#')) {
                            unsupported = true;
                        } else if (!(colour = behaviour_hex(text))) {
                            mReader.fail("UI_SCHEMA", path, where, "expected #RRGGBB or #RRGGBBAA");
                        }
                    } else if (const auto value = read_literal(
                      mReader, mOut.program.contract, prop.value, literal_type{.kind = program_kind::COLOUR},
                      path, where, mOut.assets
                    )) {
                        colour = value->numbers;
                    }
                } else {
                    unsupported = true;
                }
            }
        }
        if (unsupported) {
            refuse(pointer, line, "custom states or style properties");
        }
    }

    void stored_form_reader::read_show_for_input(const json_member &member, const std::string &pointer, bool box) {
        const u32 line = mReader.line_of(member.key, 1);
        if (!box) {
            mReader.fail(
              "UI_SHOW_FOR_INPUT_NOT_CONTAINER",
              pointer,
              line,
              "only a panel or a container has \"showForInput\"; put this node in one"
            );
            return;
        }
        if (yyjson_is_arr(member.value) && yyjson_arr_size(member.value) == 0) {
            mReader.fail("UI_SHOW_FOR_INPUT_EMPTY", pointer, line, "\"showForInput\" names one way of input at least");
            return;
        }
        read_items(member, pointer, [this](yyjson_val *item, const std::string &at, u32 itemLine) {
            const std::string_view mode = yyjson_is_str(item) ? behaviour_text(item) : std::string_view();
            if (std::find(INPUT_MODES.begin(), INPUT_MODES.end(), mode) == INPUT_MODES.end()) {
                mReader.fail("UI_SCHEMA", at, itemLine, "a way of input is POINTER, KEYBOARD or GAMEPAD");
            }
        });
    }

    void stored_form_reader::read_chooser(
      std::string_view type,
      std::span<const json_member> members,
      const std::string &pointer,
      u32 line
    ) {
        if (type == "switcher") {
            need(members, {"index"}, pointer, line, "a switcher");
            (void) read_form(members, "index", pointer, program_kind::INT);
        } else {
            (void) read_name_of(members, "fit", pointer, SCALE_FITS);
            read_flag(members, "shrinkOnly", pointer);
            const json_member *children = find_member(members, "children");
            if (children != nullptr && yyjson_arr_size(children->value) > 1) {
                mReader.fail(
                  "UI_SCALE_BOX_CHILDREN",
                  pointer + "/children",
                  mReader.line_of(children->key, line),
                  "a scale_box scales one child; put several in a container inside it"
                );
            }
        }
        refuse(pointer + "/type", line, std::format("the type '{}'", type));
    }
}
