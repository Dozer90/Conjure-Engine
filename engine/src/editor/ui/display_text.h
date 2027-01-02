#pragma once

#include "conjure/core/json/value.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>

// How the editor's UI words what it shows (docs/design/04b_editor_widget_kit.md 3.16.12): the names people see for
// components and fields (the inspector's section titles and row labels, in sentence case), a value in short as the
// Persist panel and the inspector show it ("(-1.25, -0.5, 0)", "#ffe2b8", never JSON), and a guid
// shortened. One place, so the surfaces that word a thing word it one way: the Persist panel's table and the hierarchy
// name an entity, its pinned targets and a value alike. Pure functions of their arguments: no ImGui, no editor state
// (the kit-only rule of tools/check_style.py lets a kit-drawn surface include this header), and nothing of the widget
// kit, because the commands word their undo steps with it too. path_text.h shortens a path to a width.

namespace conjure::editor::ui::display {

    /// <summary>
    /// The ellipsis a shortened text ends or starts with (U+2026, baked for every type role, 3.16.2).
    /// </summary>
    inline constexpr std::string_view ELLIPSIS = "\xE2\x80\xA6";

    /// <summary>
    /// The longest value_text, in bytes: a longer one is cut at a character boundary and ends in the ellipsis.
    /// </summary>
    inline constexpr usize VALUE_TEXT_LENGTH = 48;

    /// <summary>
    /// How many hex digits short_guid keeps before its ellipsis: a guid's first group.
    /// </summary>
    inline constexpr usize SHORT_GUID_DIGITS = 8;

    namespace detail {

        /// <summary>
        /// The words people read in an identifier written in upper case: acronyms keep their capitals ("UV rect"),
        /// the rendering settings' among them ("Manual EV100", "MSAA sample count", "ACES fitted", "PCSS").
        /// </summary>
        inline constexpr std::array<std::string_view, 29> ACRONYMS = {
            "2d", "3d", "aces", "agx", "ai", "ao", "cpu", "ev100", "fov", "fps", "fxaa", "gpu", "hdr", "id", "ik",
            "lod", "msaa", "pcf", "pcss", "rgb", "rgba", "ssao", "ui", "uri", "url", "uuid", "uv", "vr", "xr",
        };

        /// <summary>
        /// A unit symbol as people read it in an identifier: its lower-case spelling and the symbol as it is written.
        /// </summary>
        struct unit_symbol {
            std::string_view lower = {};
            std::string_view written = {};
        };

        /// <summary>
        /// The unit symbols whose case carries meaning: written as the symbol is wherever the word stands, the first
        /// word too, since a symbol never changes its case ("fixed_hz" is "Fixed Hz", never "Fixed hz").
        /// </summary>
        inline constexpr std::array<unit_symbol, 4> UNIT_SYMBOLS = {{
            {.lower = "hz", .written = "Hz"},
            {.lower = "khz", .written = "kHz"},
            {.lower = "mhz", .written = "MHz"},
            {.lower = "ghz", .written = "GHz"},
        }};

        [[nodiscard]] inline bool is_upper(char c) noexcept {
            return c >= 'A' && c <= 'Z';
        }

        [[nodiscard]] inline bool is_lower(char c) noexcept {
            return c >= 'a' && c <= 'z';
        }

        [[nodiscard]] inline bool is_digit(char c) noexcept {
            return c >= '0' && c <= '9';
        }

        [[nodiscard]] inline char lowered(char c) noexcept {
            return is_upper(c) ? static_cast<char>(c - 'A' + 'a') : c;
        }

        [[nodiscard]] inline char raised(char c) noexcept {
            return is_lower(c) ? static_cast<char>(c - 'a' + 'A') : c;
        }

        [[nodiscard]] inline bool is_acronym(std::string_view lowerWord) noexcept {
            return std::find(ACRONYMS.begin(), ACRONYMS.end(), lowerWord) != ACRONYMS.end();
        }

        /// <summary>
        /// Appends 'raw' with its control characters escaped as JSON writes them (a line break as \n, a tab as \t, a
        /// carriage return as \r, the others and DEL as \u00XX), so a text holding them stays on one line.
        /// </summary>
        inline void append_escaped(std::string &out, std::string_view raw) {
            constexpr std::string_view HEX = "0123456789abcdef";
            for (const char c : raw) {
                const u8 code = static_cast<u8>(c);
                if (c == '\n') {
                    out += "\\n";
                } else if (c == '\t') {
                    out += "\\t";
                } else if (c == '\r') {
                    out += "\\r";
                } else if (code < 0x20u || code == 0x7Fu) {
                    out += "\\u00";
                    out += HEX[code >> 4u];
                    out += HEX[code & 0x0Fu];
                } else {
                    out += c;
                }
            }
        }

        /// <summary>
        /// Appends one word in sentence case: an acronym in capitals, a unit symbol as it is written (UNIT_SYMBOLS),
        /// the first word capitalised, the rest in lower case.
        /// </summary>
        inline void append_word(std::string &out, std::string_view word, bool first) {
            std::string lower = {};
            lower.reserve(word.size());
            for (const char c : word) {
                lower += lowered(c);
            }
            if (!out.empty()) {
                out += ' ';
            }
            if (is_acronym(lower)) {
                for (const char c : lower) {
                    out += raised(c);
                }
                return;
            }
            for (const unit_symbol &symbol : UNIT_SYMBOLS) {
                if (lower == symbol.lower) {
                    out += symbol.written;
                    return;
                }
            }
            if (first && !lower.empty()) {
                lower[0] = raised(lower[0]);
            }
            out += lower;
        }

        /// <summary>
        /// The shortest text of a number that reads back the same, in the type that holds it: a single where
        /// 'single' and an f32 holds it exactly, else a double. A whole number shows no point ("0", "10"), negative
        /// zero shows as 0, and the C15 spellings stand for what JSON cannot hold ("inf", "-inf", "nan").
        /// </summary>
        [[nodiscard]] inline std::string number_text(f64 number, bool single) {
            if (std::isnan(number)) {
                return "nan";
            }
            if (std::isinf(number)) {
                return number < 0.0 ? "-inf" : "inf";
            }
            if (number == 0.0) {
                return "0";
            }
            std::array<char, 32> digits = {};
            std::to_chars_result written = {};
            const bool fitsSingle = std::abs(number) <= static_cast<f64>(std::numeric_limits<f32>::max()) &&
              static_cast<f64>(static_cast<f32>(number)) == number;
            if (single && fitsSingle) {
                written = std::to_chars(digits.data(), digits.data() + digits.size(), static_cast<f32>(number));
            } else {
                written = std::to_chars(digits.data(), digits.data() + digits.size(), number);
            }
            if (written.ec != std::errc()) {
                return {};
            }
            return std::string(digits.data(), written.ptr);
        }

        /// <summary>
        /// A colour channel in 0..1 as two hex digits.
        /// </summary>
        inline void append_channel(std::string &out, f64 channel) {
            constexpr std::string_view HEX = "0123456789abcdef";
            const auto level = static_cast<u32>(std::lround(std::clamp(channel, 0.0, 1.0) * 255.0));
            out += HEX[(level >> 4u) & 0xFu];
            out += HEX[level & 0xFu];
        }

        /// <summary>
        /// "#rrggbb" (or "#rrggbbaa" when a fourth channel is not opaque) for three or four finite channels in 0..1;
        /// "" for anything else, which shows as a list of numbers instead (an HDR colour).
        /// </summary>
        [[nodiscard]] inline std::string colour_text(const core::json::value &value) {
            const usize count = value.size();
            if (count < 3 || count > 4) {
                return {};
            }
            std::array<f64, 4> channels = {0.0, 0.0, 0.0, 1.0};
            for (usize index = 0; index < count; ++index) {
                const core::json::value channel = value[index];
                if (!channel.is_number()) {
                    return {};
                }
                const f64 level = channel.as_f64();
                if (!std::isfinite(level) || level < 0.0 || level > 1.0) {
                    return {};
                }
                // Restore the stored single before scaling in double precision. Multiplying 0.7f by
                // 255 in single precision would round it back up to the halfway point.
                channels[index] = static_cast<f64>(channel.as_f32());
            }
            std::string text = "#";
            for (usize index = 0; index < 3; ++index) {
                append_channel(text, channels[index]);
            }
            if (std::lround(channels[3] * 255.0) != 255) {
                append_channel(text, channels[3]);
            }
            return text;
        }

        /// <summary>
        /// The byte where the UTF-8 character holding byte 'at' starts.
        /// </summary>
        [[nodiscard]] inline usize character_start(std::string_view text, usize at) noexcept {
            while (at > 0 && at < text.size() && (static_cast<u8>(text[at]) & 0xC0u) == 0x80u) {
                --at;
            }
            return at;
        }
    }

    /*-----------------------------------------------------------------------*/
    // Names

    /// <summary>
    /// The words of an identifier as people read them, in sentence case: split at '_', '-', '.' and spaces, at a
    /// lower case letter or digit followed by a capital, and before the last capital of a run of them followed by a
    /// lower case letter; the first word capitalised, the others in lower case, acronyms in capitals
    /// (detail::ACRONYMS), unit symbols as they are written (detail::UNIT_SYMBOLS).
    /// "position" is "Position", "fieldOfView" "Field of view", "uvRect" "UV rect", "WORLD_SPACE" "World space",
    /// "HDRColour" "HDR colour", "fixed_hz" "Fixed Hz"; "" for an identifier without a letter or digit.
    /// </summary>
    [[nodiscard]] inline std::string sentence_words(std::string_view identifier) {
        std::string out = {};
        usize start = 0;
        bool first = true;
        const auto flush = [&](usize end) {
            if (end > start) {
                detail::append_word(out, identifier.substr(start, end - start), first);
                first = false;
            }
        };
        for (usize index = 0; index < identifier.size(); ++index) {
            const char c = identifier[index];
            if (c == '_' || c == '-' || c == '.' || c == ' ') {
                flush(index);
                start = index + 1;
                continue;
            }
            if (index == start || !detail::is_upper(c)) {
                continue;
            }
            const char before = identifier[index - 1];
            const bool afterLower = detail::is_lower(before) || detail::is_digit(before);
            const bool nextLower = index + 1 < identifier.size() && detail::is_lower(identifier[index + 1]);
            if (afterLower || (detail::is_upper(before) && nextLower)) {
                flush(index);
                start = index;
            }
        }
        flush(identifier.size());
        return out;
    }

    /// <summary>
    /// A registered component's own name, the last segment of its registered name ("local_transform" of
    /// "conjure.scene.local_transform"): the name the Persist panel's table and the commands' short forms use.
    /// </summary>
    [[nodiscard]] inline std::string_view component_name(std::string_view registered) noexcept {
        const usize dot = registered.rfind('.');
        return dot == std::string_view::npos ? registered : registered.substr(dot + 1);
    }

    /// <summary>
    /// The title people see for a registered component, as the inspector's section header shows it: its own name in
    /// sentence words without a trailing "component" ("conjure.renderer.sprite" is "Sprite",
    /// "conjure.scripting.script_component" "Script", "conjure.physics.rigid_body" "Rigid body"), and the local
    /// transform, the transform people edit, "Transform".
    /// </summary>
    [[nodiscard]] inline std::string component_title(std::string_view registered) {
        if (registered == "conjure.physics.moving_platform") {
            return "Moving Platform";
        }
        if (registered == "conjure.renderer.post_process_volume") {
            return "Post Process Volume";
        }
        if (registered == "conjure.renderer.post_process") {
            return "Post Process";
        }
        if (registered == "conjure.renderer.particle_emitter") {
            return "Particle Emitter";
        }
        std::string_view name = component_name(registered);
        if (name == "local_transform") {
            return "Transform";
        }
        constexpr std::string_view SUFFIX = "_component";
        if (name.size() > SUFFIX.size() && name.ends_with(SUFFIX)) {
            name.remove_suffix(SUFFIX.size());
        }
        return sentence_words(name);
    }

    /// <summary>
    /// The title people see for a registered asset type, as the Assets panel's Type column shows it: its own name in
    /// sentence words ("conjure.renderer.material" is "Material", "conjure.scene.prefab" "Prefab"), the audio module's
    /// clip "Audio clip" (a clip alone could be any kind), a C# file "Script" and the generated UI code's manifest "UI
    /// contracts". An importer's id, shown for an asset whose type is not registered, reads the same way
    /// ("conjure.texture_importer" is "Texture importer").
    /// </summary>
    [[nodiscard]] inline std::string asset_type_title(std::string_view registered) {
        if (registered == "conjure.audio.clip") {
            return "Audio clip";
        }
        if (registered == "conjure.scripting.script_source") {
            return "Script";
        }
        if (registered == "conjure.ui.contracts_manifest") {
            return "UI contracts";
        }
        return sentence_words(component_name(registered));
    }

    /// <summary>
    /// The title people see for an asset record's status, as the Assets panel's Status column shows it: "OK" as it is,
    /// any other in sentence words ("MISSING_SOURCE" is "Missing source", "DUPLICATE_UUID" "Duplicate UUID").
    /// </summary>
    [[nodiscard]] inline std::string asset_status_title(std::string_view status) {
        if (status == "OK") {
            return std::string(status);
        }
        return sentence_words(status);
    }

    /// <summary>
    /// The title of a script's section: its class's own name, as written ("CellBehaviour" of "Game.CellBehaviour"); a
    /// class name is a proper name, so its casing stays.
    /// </summary>
    [[nodiscard]] inline std::string script_title(std::string_view className) {
        const usize dot = className.rfind('.');
        return std::string(dot == std::string_view::npos ? className : className.substr(dot + 1));
    }

    /// <summary>
    /// A scene path or a qualified class name. The displayed names borrow the choices in their original order.
    /// Keep the full name wherever the short form could refer to more than one choice.
    /// </summary>
    [[nodiscard]] inline std::vector<std::string_view> prompt_choices(
      std::span<const std::string> values,
      char separator
    ) {
        const auto full = [&](std::string_view value) {
            if (separator == '/' && value.starts_with("assets://")) {
                value.remove_prefix(std::string_view("assets://").size());
            }
            if (separator == '/' && value.ends_with(".scene.json")) {
                value.remove_suffix(std::string_view(".scene.json").size());
            }
            return value;
        };
        std::unordered_map<std::string_view, usize> counts = {};
        std::vector<std::string_view> labels = {};
        labels.reserve(values.size());
        for (const auto &value : values) {
            const std::string_view name = full(value);
            const usize split = name.rfind(separator);
            const std::string_view leaf = split == std::string_view::npos ? name : name.substr(split + 1);
            labels.push_back(leaf);
            ++counts[leaf];
            if (leaf != name) {
                ++counts[name];
            }
        }
        for (usize i = 0; i < labels.size(); ++i) {
            if (labels[i].empty() || counts[labels[i]] > 1) {
                labels[i] = full(values[i]);
            }
        }
        return labels;
    }

    /// <summary>
    /// The label people see for a field, as the inspector's property row shows it: sentence_words of its name
    /// ("position" is "Position", "isMain" "Is main").
    /// </summary>
    [[nodiscard]] inline std::string field_title(std::string_view name) {
        return sentence_words(name);
    }

    /// <summary>
    /// True when a field's name says it holds a colour ("colour", "color" or "tint" in it, in lower case or
    /// capitalised: "colour", "baseColor", "tint"), the rule by which a VEC3 or VEC4 field is shown as a colour: a
    /// swatch in the inspector, "#rrggbb" in short.
    /// </summary>
    [[nodiscard]] inline bool names_colour(std::string_view name) noexcept {
        constexpr std::array<std::string_view, 6> WORDS = {"colour", "color", "tint", "Colour", "Color", "Tint"};
        return std::any_of(WORDS.begin(), WORDS.end(), [name](std::string_view word) {
            return name.find(word) != std::string_view::npos;
        });
    }

    /// <summary>
    /// A property path after its component as people read it: each segment's field_title, an index kept after it in
    /// brackets, joined by " > " ("position" is "Position", "materials[2].tint" "Materials [2] > Tint").
    /// </summary>
    [[nodiscard]] inline std::string path_title(std::string_view path) {
        std::string out = {};
        usize start = 0;
        while (start <= path.size()) {
            const usize dot = path.find('.', start);
            const usize end = dot == std::string_view::npos ? path.size() : dot;
            std::string_view segment = path.substr(start, end - start);
            std::string_view index = {};
            if (const usize bracket = segment.find('['); bracket != std::string_view::npos) {
                index = segment.substr(bracket);
                segment = segment.substr(0, bracket);
            }
            const std::string title = field_title(segment);
            if (!title.empty() || !index.empty()) {
                if (!out.empty()) {
                    out += " > ";
                }
                out += title;
                if (!index.empty()) {
                    out += title.empty() ? "" : " ";
                    out += index;
                }
            }
            if (dot == std::string_view::npos) {
                break;
            }
            start = dot + 1;
        }
        return out;
    }

    /// <summary>
    /// A guid shortened to its first SHORT_GUID_DIGITS characters and the ellipsis ("992d13ba..."); a text no longer
    /// than that as it is.
    /// </summary>
    [[nodiscard]] inline std::string short_guid(std::string_view guid) {
        if (guid.size() <= SHORT_GUID_DIGITS) {
            return std::string(guid);
        }
        std::string out(guid.substr(0, SHORT_GUID_DIGITS));
        out += ELLIPSIS;
        return out;
    }

    /// <summary>
    /// The bytes short_guid's text of a guid takes: its first group and the ellipsis.
    /// </summary>
    inline constexpr usize SHORT_GUID_TEXT = SHORT_GUID_DIGITS + ELLIPSIS.size();

    /// <summary>
    /// short_guid of a guid's canonical form ("992d13ba..."), written into 'out' without allocating: what a surface
    /// drawn every frame (the hierarchy's row of an unnamed entity) names an entity by. The text views 'out'.
    /// </summary>
    [[nodiscard]] inline std::string_view short_guid(
      std::array<char, SHORT_GUID_TEXT> &out,
      const core::uuid &guid
    ) noexcept {
        constexpr std::string_view HEX = "0123456789abcdef";
        // The canonical form's first group is the top 32 bits, most significant digit first.
        const u64 group = guid.high() >> 32u;
        for (usize index = 0; index < SHORT_GUID_DIGITS; ++index) {
            const u64 shift = static_cast<u64>((SHORT_GUID_DIGITS - 1 - index) * 4);
            out[index] = HEX[static_cast<usize>((group >> shift) & 0xFu)];
        }
        for (usize index = 0; index < ELLIPSIS.size(); ++index) {
            out[SHORT_GUID_DIGITS + index] = ELLIPSIS[index];
        }
        return std::string_view(out.data(), out.size());
    }

    /*-----------------------------------------------------------------------*/
    // Counts

    /// <summary>
    /// The noun a count takes as people read it: 'one' for exactly 1, 'many' for any other count, none included ("1
    /// agent", "0 agents", "2 agents"; never "agent(s)").
    /// </summary>
    [[nodiscard]] constexpr std::string_view noun_for(u64 count, std::string_view one, std::string_view many) noexcept {
        return count == 1 ? one : many;
    }

    /// <summary>
    /// Appends the count and its noun (noun_for) to 'out': "1 agent", "2 connections". A text rebuilt every frame
    /// reuses the memory 'out' already holds.
    /// </summary>
    inline void append_count(std::string &out, u64 count, std::string_view one, std::string_view many) {
        std::array<char, 24> digits = {};
        const std::to_chars_result written = std::to_chars(digits.data(), digits.data() + digits.size(), count);
        out.append(digits.data(), written.ptr);
        out += ' ';
        out += noun_for(count, one, many);
    }

    /*-----------------------------------------------------------------------*/
    // Values

    /// <summary>
    /// The caption of a known file in the asset picker. A compound extension names one kind.
    /// </summary>
    [[nodiscard]] inline std::string_view asset_stem(std::string_view name) noexcept {
        constexpr std::array<std::string_view, 6> DOUBLE_ENDINGS = {
            ".scene.json", ".prefab.json", ".ui.json", ".uiregistry.json", ".contracts.json", ".font.json",
        };
        for (const std::string_view ending : DOUBLE_ENDINGS) {
            if (name.size() > ending.size() && core::str::ends_with(name, ending)) {
                return name.substr(0, name.size() - ending.size());
            }
        }
        const usize dot = name.rfind('.');
        return dot == std::string_view::npos || dot == 0 ? name : name.substr(0, dot);
    }

    /// <summary>
    /// What a value holds as far as its text goes (from its field's description where there is one).
    /// </summary>
    enum class value_form : u8 {
        PLAIN = 0,          // as JSON holds it: a double's shortest text, a string in quotes
        SINGLE,             // numbers held in an f32: their shortest single text ("0.2", where JSON holds 0.2000000029)
        COLOUR,             // a colour of f32 channels in 0..1: "#rrggbb", "#rrggbbaa" when not opaque
        ENUMERATION,        // an enumerator's name: in sentence words ("WORLD" is "World")
        REFERENCE           // an entity or a guid: shortened (short_guid)
    };

    /// <summary>
    /// A value in short, as the editor shows a value on one line (never JSON): a number in its shortest text (a whole
    /// number without a point), true or false, none for null, a string in double quotes with its control characters
    /// escaped as JSON escapes them ("Line one\nLine two" stays one line), an enumerator in sentence
    /// words and a reference shortened by 'form', a list of numbers or other scalars in parentheses ("(-1.25, -0.5,
    /// 0)"), a colour as "#ffe2b8" (a list that is not three or four channels in 0..1 shows as numbers). An object, or
    /// a list holding lists or objects, has no short form: "" (a component pin's row shows no value). Cut to
    /// 'maxLength' bytes at a character boundary, ending in the ellipsis, when longer. "" for an invalid value.
    /// </summary>
    [[nodiscard]] inline std::string value_text(
      const core::json::value &value,
      value_form form = value_form::PLAIN,
      usize maxLength = VALUE_TEXT_LENGTH
    ) {
        std::string text = {};
        if (!value.is_valid() || value.is_object()) {
            return text;
        }
        if (value.is_array()) {
            if (form == value_form::COLOUR) {
                text = detail::colour_text(value);
            }
            if (text.empty()) {
                const value_form element = form == value_form::COLOUR ? value_form::SINGLE : form;
                text = "(";
                for (usize index = 0; index < value.size(); ++index) {
                    const core::json::value item = value[index];
                    if (item.is_array() || item.is_object()) {
                        return {};
                    }
                    if (index > 0) {
                        text += ", ";
                    }
                    text += value_text(item, element, std::numeric_limits<usize>::max());
                }
                text += ")";
            }
        } else if (value.is_null()) {
            text = "none";
        } else if (value.is_bool()) {
            text = value.as_bool() ? "true" : "false";
        } else if (value.is_integer()) {
            // An integer is an i64 when negative, a u64 otherwise.
            text = value.as_f64() < 0.0 ? std::to_string(value.as_i64()) : std::to_string(value.as_u64());
        } else if (value.is_number()) {
            const bool single = form == value_form::SINGLE || form == value_form::COLOUR;
            text = detail::number_text(value.as_f64(), single);
        } else if (value.is_string()) {
            const std::string_view raw = value.as_string();
            if (form == value_form::ENUMERATION) {
                text = sentence_words(raw);
            } else if (form == value_form::REFERENCE && core::uuid::parse(raw).has_value()) {
                text = short_guid(raw);
            } else {
                text = "\"";
                detail::append_escaped(text, raw);
                text += "\"";
            }
        }
        if (text.size() <= maxLength) {
            return text;
        }
        const usize room = maxLength > ELLIPSIS.size() ? maxLength - ELLIPSIS.size() : 0;
        text.resize(detail::character_start(text, room));
        text += ELLIPSIS;
        return text.size() <= maxLength ? text : std::string();
    }

    /// <summary>
    /// How long ago 'then' was at 'now', both in seconds since 1970, in the largest whole unit: "just now" within a
    /// minute (and for a time that has not come yet: a clock that was put back), "4 minutes ago", "1 hour ago",
    /// "3 days ago", "1 week ago", "2 months ago" (of 30 days), "1 year ago" (of 365). 'then' is not before 1970.
    /// </summary>
    [[nodiscard]] inline std::string time_ago(i64 then, i64 now) {
        struct span_unit {
            i64 seconds = 1;
            std::string_view name = {};
        };
        constexpr i64 MINUTE = 60;
        constexpr i64 DAY = 24 * 60 * MINUTE;
        constexpr std::array<span_unit, 6> UNITS = {{
            {.seconds = 365 * DAY, .name = "year"},
            {.seconds = 30 * DAY, .name = "month"},
            {.seconds = 7 * DAY, .name = "week"},
            {.seconds = DAY, .name = "day"},
            {.seconds = 60 * MINUTE, .name = "hour"},
            {.seconds = MINUTE, .name = "minute"},
        }};
        for (const span_unit &unit : UNITS) {
            if (then > now - unit.seconds) {
                continue;
            }
            const i64 count = (now - then) / unit.seconds;
            std::string text = std::to_string(count);
            text += ' ';
            text += unit.name;
            text += count == 1 ? " ago" : "s ago";
            return text;
        }
        return "just now";
    }
}
