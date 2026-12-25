#include "conjure/editor/theme.h"

#include "conjure/editor/log_category.h"
#include "conjure/editor/user_settings.h"
#include "editor/core/builtin_theme_data.h"
#include "editor/core/theme_colour_math.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Theme files (docs/design/04_editor.md 3.15): reading with every problem reported by path, writing, the rules, the
// built-in themes and the font fallback.

namespace conjure::editor {

    namespace {

        /*-------------------------------------------------------------------*/
        // Tables

        constexpr std::array<theme_colour_role, 31> COLOUR_ROLES = {
            theme_colour_role{"panel", &theme_colours::panel},
            theme_colour_role{"head", &theme_colours::head},
            theme_colour_role{"sunken", &theme_colours::sunken},
            theme_colour_role{"tabbar", &theme_colours::tabbar},
            theme_colour_role{"menu", &theme_colours::menu},
            theme_colour_role{"line", &theme_colours::line},
            theme_colour_role{"line2", &theme_colours::line2},
            theme_colour_role{"control", &theme_colours::control},
            theme_colour_role{"controlLine", &theme_colours::controlLine},
            theme_colour_role{"text", &theme_colours::text},
            theme_colour_role{"strong", &theme_colours::strong},
            theme_colour_role{"muted", &theme_colours::muted},
            theme_colour_role{"faint", &theme_colours::faint},
            theme_colour_role{"accent", &theme_colours::accent},
            theme_colour_role{"accentSoft", &theme_colours::accentSoft},
            theme_colour_role{"accentText", &theme_colours::accentText},
            theme_colour_role{"play", &theme_colours::play},
            theme_colour_role{"playSoft", &theme_colours::playSoft},
            theme_colour_role{"playText", &theme_colours::playText},
            theme_colour_role{"persist", &theme_colours::persist},
            theme_colour_role{"persistSoft", &theme_colours::persistSoft},
            theme_colour_role{"prefab", &theme_colours::prefab},
            theme_colour_role{"prefabSoft", &theme_colours::prefabSoft, true},
            theme_colour_role{"prefabLine", &theme_colours::prefabLine, true},
            theme_colour_role{"script", &theme_colours::script},
            theme_colour_role{"warning", &theme_colours::warning},
            theme_colour_role{"error", &theme_colours::error},
            theme_colour_role{"overlay", &theme_colours::overlay, true},
            theme_colour_role{"statusDim", &theme_colours::statusDim, true},
            theme_colour_role{"frame", &theme_colours::frame, true},
            theme_colour_role{"selectionOutline", &theme_colours::selectionOutline, true},
        };

        // Which roles of COLOUR_ROLES a document set (only the optional ones are tracked).
        using optional_role_set = std::array<bool, COLOUR_ROLES.size()>;

        constexpr std::array<std::string_view, 7> DOCUMENT_MEMBERS = {
            "schema_version", "name", "base", "colours", "chrome", "fonts", "metrics",
        };
        constexpr std::array<std::string_view, 6> CHROME_MEMBERS = {
            "title", "toolbar", "status", "viewportBackdrop", "grid", "gridMajor",
        };
        constexpr std::array<std::string_view, 3> FONT_MEMBERS = {"ui", "mono", "size"};
        constexpr std::array<std::string_view, 2> METRIC_MEMBERS = {"rounding", "density"};

        constexpr std::string_view COLOUR_FORM = "expected a colour \"#rrggbb\" or \"#rrggbbaa\"";
        constexpr std::string_view FILL_FORM =
          "expected a colour or an object with one of \"flat\", \"linear\" or \"radial\"";

        // The longest stem of a theme file name: room for a collision number and the extension on every platform.
        constexpr usize MAX_FILE_STEM_LENGTH = 48;

        [[nodiscard]] bool is_one_of(std::string_view key, std::span<const std::string_view> names) noexcept {
            for (const std::string_view name : names) {
                if (key == name) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] std::string child_path(std::string_view parent, std::string_view member) {
            if (parent.empty()) {
                return std::string(member);
            }
            return std::format("{}.{}", parent, member);
        }

        [[nodiscard]] std::string index_path(std::string_view parent, usize index) {
            return std::format("{}[{}]", parent, index);
        }

        [[nodiscard]] std::string_view json_type_name(const core::json::value &value) noexcept {
            return core::json::to_string(value.type());
        }

        [[nodiscard]] bool unit_interval(f32 value) noexcept {
            return std::isfinite(value) && value >= 0.0f && value <= 1.0f;
        }

        [[nodiscard]] u8 to_channel(f32 value) noexcept {
            if (!(value > 0.0f)) {
                return 0;
            }
            return static_cast<u8>(std::lround(std::min(value, 255.0f)));
        }

        [[nodiscard]] int hex_digit(char character) noexcept {
            if (character >= '0' && character <= '9') {
                return character - '0';
            }
            if (character >= 'a' && character <= 'f') {
                return character - 'a' + 10;
            }
            if (character >= 'A' && character <= 'F') {
                return character - 'A' + 10;
            }
            return -1;
        }

        /// <summary>
        /// A whole number as the integer the file writes for it ("size": 13); nullopt for any other value.
        /// </summary>
        [[nodiscard]] std::optional<i64> whole_number(f32 value) noexcept {
            const f64 widened = static_cast<f64>(value);
            if (!std::isfinite(widened) || std::trunc(widened) != widened || std::abs(widened) >= 1.0e15) {
                return std::nullopt;
            }
            return static_cast<i64>(widened);
        }

        /// <summary>
        /// The shortest decimal that reads back as the same f32, as a double: 0.45f is written "0.45", not as its
        /// widening 0.44999998807907104.
        /// </summary>
        [[nodiscard]] f64 shortest_real(f32 value) {
            return core::str::parse_double(std::format("{}", value)).value_or(static_cast<f64>(value));
        }

        // A number that is not finite (only a theme built in code can hold one) is written as null: the document
        // stores no NaN or infinity, and parse_theme refuses the null, as validate_theme refuses the number.
        void set_number(core::json::document &target, std::string_view key, f32 value) {
            if (!std::isfinite(value)) {
                target.set_null(key);
                return;
            }
            const std::optional<i64> whole = whole_number(value);
            if (whole.has_value()) {
                target.set(key, *whole);
                return;
            }
            target.set(key, shortest_real(value));
        }

        void push_number(core::json::document &target, f32 value) {
            if (!std::isfinite(value)) {
                target.push_back(nullptr);
                return;
            }
            const std::optional<i64> whole = whole_number(value);
            if (whole.has_value()) {
                target.push_back(*whole);
                return;
            }
            target.push_back(shortest_real(value));
        }

        /// <summary>
        /// floor(value * 100) / 100: a ratio printed as 4.49 when it is 4.499, so a message never shows a value equal
        /// to the minimum it says it falls below.
        /// </summary>
        [[nodiscard]] f64 floor_hundredths(f64 value) noexcept {
            return std::floor(value * 100.0) / 100.0;
        }

        /*-------------------------------------------------------------------*/
        // Reading

        /// <summary>
        /// The base a document's "base" names, or nullptr while Midnight itself is read.
        /// </summary>
        using base_lookup = std::function<const theme *(std::string_view base)>;

        /// <summary>
        /// One read of a theme document: the problems found so far and whether every member must be present (the
        /// built-in files, which never fall back).
        /// </summary>
        class theme_reader {
            private:
                std::vector<theme_problem> &mProblems;
                bool mRequireComplete = false;

            public:
                theme_reader(std::vector<theme_problem> &problems, bool requireComplete) :
                    mProblems(problems),
                    mRequireComplete(requireComplete) {}

            public:
                void problem(std::string path, std::string message) {
                    mProblems.push_back({theme_rule::DOCUMENT, std::move(path), std::move(message)});
                }

                void read(const core::json::value &root, const base_lookup &lookup, theme &target) {
                    if (!root.is_object()) {
                        problem("", std::format("expected a JSON object, found {}", json_type_name(root)));
                        (void) start_from_base(DARK_THEME_BASE, lookup, target);
                        target.name.clear();
                        return;
                    }
                    for (const core::json::member entry : root.members()) {
                        if (!is_one_of(entry.key, DOCUMENT_MEMBERS)) {
                            problem(std::string(entry.key), "unknown member");
                        }
                    }

                    const core::json::value base = root["base"];
                    std::string_view baseName = DARK_THEME_BASE;
                    if (base.is_valid() && !base.is_string()) {
                        problem("base", "expected a string: \"dark\" or the name of a built-in theme");
                    } else if (base.is_string()) {
                        baseName = base.as_string();
                    } else {
                        missing("base");
                    }
                    if (!start_from_base(baseName, lookup, target)) {
                        problem(
                          "base",
                          std::format("unknown base '{}': expected \"dark\" or the name of a built-in theme", baseName)
                        );
                        baseName = DARK_THEME_BASE;
                    }
                    target.base = std::string(baseName);
                    // The name is the document's own or none: a base's name would make a nameless file pass for it.
                    target.name.clear();

                    read_schema_version(root["schema_version"]);
                    read_name(root["name"], target);
                    const optional_role_set present = read_colours(root["colours"], target.colours);
                    read_chrome(root["chrome"], target.chrome);
                    read_fonts(root["fonts"], target.fonts);
                    read_metrics(root["metrics"], target.metrics);
                    derive_missing_roles(present, target);
                }

            private:
                /// <summary>
                /// Starts 'target' from the base's values; false (and the dark base) when the name is unknown.
                /// </summary>
                bool start_from_base(std::string_view baseName, const base_lookup &lookup, theme &target) {
                    const theme *found = lookup(baseName);
                    if (found == nullptr && !core::str::iequals(baseName, DARK_THEME_BASE)) {
                        found = lookup(DARK_THEME_BASE);
                        target = found != nullptr ? *found : theme{};
                        return false;
                    }
                    // Midnight itself is read with nothing to fall back to: every member is required then.
                    target = found != nullptr ? *found : theme{};
                    return true;
                }

                void missing(std::string_view path) {
                    if (mRequireComplete) {
                        problem(std::string(path), "missing member (a built-in theme lists every member)");
                    }
                }

                /// <summary>
                /// True when 'value' is an object; a problem otherwise (unless it is absent).
                /// </summary>
                bool expect_object(const core::json::value &value, std::string_view path) {
                    if (!value.is_valid()) {
                        missing(path);
                        return false;
                    }
                    if (!value.is_object()) {
                        problem(
                          std::string(path),
                          std::format("expected an object, found {}", json_type_name(value))
                        );
                        return false;
                    }
                    return true;
                }

                void unknown_members(
                  const core::json::value &object,
                  std::string_view path,
                  std::span<const std::string_view> known
                ) {
                    for (const core::json::member entry : object.members()) {
                        if (!is_one_of(entry.key, known)) {
                            problem(child_path(path, entry.key), "unknown member");
                        }
                    }
                }

                void read_schema_version(const core::json::value &value) {
                    if (!value.is_valid()) {
                        missing("schema_version");
                        return;
                    }
                    if (!value.is_integer() || value.as_i64(-1) != i64{THEME_SCHEMA_VERSION}) {
                        problem("schema_version", std::format("expected {}", THEME_SCHEMA_VERSION));
                    }
                }

                void read_name(const core::json::value &value, theme &target) {
                    if (!value.is_valid()) {
                        problem("name", "missing member: every theme has a name");
                        return;
                    }
                    if (!value.is_string()) {
                        problem("name", "expected a string");
                        return;
                    }
                    target.name = std::string(value.as_string());
                }

                bool read_colour(const core::json::value &value, std::string_view path, theme_colour &target) {
                    if (!value.is_string()) {
                        problem(
                          std::string(path),
                          std::format("{}, found {}", COLOUR_FORM, json_type_name(value))
                        );
                        return false;
                    }
                    const std::optional<theme_colour> colour = parse_theme_colour(value.as_string());
                    if (!colour.has_value()) {
                        problem(
                          std::string(path),
                          std::format("'{}' is not a colour: {}", value.as_string(), COLOUR_FORM)
                        );
                        return false;
                    }
                    target = *colour;
                    return true;
                }

                /// <summary>
                /// Reads a finite number that fits an f32.
                /// </summary>
                bool read_number(const core::json::value &value, std::string_view path, f32 &target) {
                    if (!value.is_number()) {
                        problem(
                          std::string(path),
                          std::format("expected a number, found {}", json_type_name(value))
                        );
                        return false;
                    }
                    const f64 number = value.as_f64();
                    const f64 largest = static_cast<f64>(std::numeric_limits<f32>::max());
                    if (!std::isfinite(number) || std::abs(number) > largest) {
                        problem(std::string(path), "the number is out of range");
                        return false;
                    }
                    target = static_cast<f32>(number);
                    return true;
                }

                /// <summary>
                /// Reads the colour roles; returns which of the optional roles the document gave a valid value.
                /// </summary>
                optional_role_set read_colours(const core::json::value &colours, theme_colours &target) {
                    optional_role_set present = {};
                    if (!expect_object(colours, "colours")) {
                        return present;
                    }
                    for (const core::json::member entry : colours.members()) {
                        usize roleIndex = COLOUR_ROLES.size();
                        for (usize index = 0; index < COLOUR_ROLES.size(); ++index) {
                            if (COLOUR_ROLES[index].name == entry.key) {
                                roleIndex = index;
                                break;
                            }
                        }
                        if (roleIndex == COLOUR_ROLES.size()) {
                            problem(child_path("colours", entry.key), "unknown colour role");
                            continue;
                        }
                        const theme_colour_role &role = COLOUR_ROLES[roleIndex];
                        const std::string path = child_path("colours", entry.key);
                        const bool read = read_colour(entry.item, path, target.*(role.member));
                        if (read && role.optional) {
                            present[roleIndex] = true;
                        }
                    }
                    for (const theme_colour_role &role : COLOUR_ROLES) {
                        if (!colours.contains(role.name)) {
                            missing(child_path("colours", role.name));
                        }
                    }
                    return present;
                }

                /// <summary>
                /// Gives every optional role the document did not set its value derived from the theme's own colours,
                /// never the base's (a file written before the role existed has its own panel and prefab colours).
                /// </summary>
                void derive_missing_roles(const optional_role_set &present, theme &target) const {
                    const theme_derived_roles derived = derive_theme_roles(target);
                    const std::array<std::pair<theme_colour theme_colours::*, const theme_colour *>, 6> values = {{
                        {&theme_colours::prefabSoft, &derived.prefabSoft},
                        {&theme_colours::prefabLine, &derived.prefabLine},
                        {&theme_colours::overlay, &derived.overlay},
                        {&theme_colours::statusDim, &derived.statusDim},
                        {&theme_colours::frame, &derived.frame},
                        {&theme_colours::selectionOutline, &derived.selectionOutline},
                    }};
                    for (usize index = 0; index < COLOUR_ROLES.size(); ++index) {
                        if (!COLOUR_ROLES[index].optional || present[index]) {
                            continue;
                        }
                        for (const auto &[member, value] : values) {
                            if (COLOUR_ROLES[index].member == member) {
                                target.colours.*member = *value;
                            }
                        }
                    }
                }

                void read_stops(
                  const core::json::value &stops,
                  std::string_view path,
                  std::vector<theme_gradient_stop> &target
                ) {
                    if (!stops.is_valid()) {
                        problem(std::string(path), "missing member: a gradient lists its stops");
                        return;
                    }
                    if (!stops.is_array()) {
                        problem(std::string(path), "expected an array of [colour, position] stops");
                        return;
                    }
                    std::vector<theme_gradient_stop> read = {};
                    bool usable = true;
                    usize index = 0;
                    for (const core::json::value stop : stops) {
                        const std::string stopPath = index_path(path, index);
                        ++index;
                        if (!stop.is_array() || stop.size() != 2) {
                            problem(stopPath, "expected [colour, position]");
                            usable = false;
                            continue;
                        }
                        theme_gradient_stop entry = {};
                        const bool colourRead = read_colour(stop[0], stopPath, entry.colour);
                        const bool positionRead = read_number(stop[1], stopPath, entry.position);
                        usable = usable && colourRead && positionRead;
                        read.push_back(entry);
                    }
                    if (usable) {
                        target = std::move(read);
                    }
                }

                /// <summary>
                /// Reads a chrome fill; 'text' receives the "text" member of the status fill (nullptr elsewhere, where
                /// "text" is unknown).
                /// </summary>
                void read_fill(
                  const core::json::value &value,
                  std::string_view path,
                  theme_fill &target,
                  theme_colour *text
                ) {
                    if (!value.is_valid()) {
                        missing(path);
                        return;
                    }
                    if (value.is_string()) {
                        theme_colour colour = {};
                        if (read_colour(value, path, colour)) {
                            target = theme_fill{};
                            target.colour = colour;
                        }
                        if (text != nullptr) {
                            missing(child_path(path, "text"));
                        }
                        return;
                    }
                    if (!value.is_object()) {
                        problem(std::string(path), std::format("{}, found {}", FILL_FORM, json_type_name(value)));
                        return;
                    }

                    usize forms = 0;
                    for (const core::json::member entry : value.members()) {
                        if (entry.key == "flat" || entry.key == "linear" || entry.key == "radial") {
                            ++forms;
                        } else if (!(entry.key == "text" && text != nullptr)) {
                            problem(child_path(path, entry.key), "unknown member");
                        }
                    }
                    if (text != nullptr) {
                        const core::json::value textValue = value["text"];
                        if (textValue.is_valid()) {
                            (void) read_colour(textValue, child_path(path, "text"), *text);
                        } else {
                            missing(child_path(path, "text"));
                        }
                    }
                    if (forms > 1) {
                        problem(std::string(path), "a fill is one of \"flat\", \"linear\" or \"radial\", not several");
                        return;
                    }
                    if (forms == 0) {
                        // The status fill may change only its text; any other fill object must say how it fills.
                        if (text == nullptr) {
                            problem(std::string(path), std::string(FILL_FORM));
                        } else {
                            missing(path);
                        }
                        return;
                    }

                    if (value.contains("flat")) {
                        theme_colour colour = {};
                        if (read_colour(value["flat"], child_path(path, "flat"), colour)) {
                            target = theme_fill{};
                            target.colour = colour;
                        }
                        return;
                    }
                    const bool linear = value.contains("linear");
                    const std::string formPath = child_path(path, linear ? "linear" : "radial");
                    const core::json::value form = value[linear ? "linear" : "radial"];
                    if (!form.is_object()) {
                        problem(formPath, std::format("expected an object, found {}", json_type_name(form)));
                        return;
                    }
                    theme_fill fill = {};
                    fill.kind = linear ? theme_fill_kind::LINEAR : theme_fill_kind::RADIAL;
                    bool usable = true;
                    for (const core::json::member entry : form.members()) {
                        const std::string_view placement = linear ? "angle" : "centre";
                        const bool known = entry.key == "stops" || entry.key == placement;
                        if (!known) {
                            problem(child_path(formPath, entry.key), "unknown member");
                        }
                    }
                    if (linear && form.contains("angle")) {
                        usable = read_number(form["angle"], child_path(formPath, "angle"), fill.angle) && usable;
                    }
                    if (!linear && form.contains("centre")) {
                        usable = read_centre(form["centre"], child_path(formPath, "centre"), fill.centre) && usable;
                    }
                    const usize before = mProblems.size();
                    read_stops(form["stops"], child_path(formPath, "stops"), fill.stops);
                    usable = usable && mProblems.size() == before;
                    if (usable) {
                        target = std::move(fill);
                    }
                }

                bool read_centre(const core::json::value &value, std::string_view path, math::vec2 &target) {
                    if (!value.is_array() || value.size() != 2) {
                        problem(std::string(path), "expected [x, y], fractions of the area");
                        return false;
                    }
                    math::vec2 centre = target;
                    const bool xRead = read_number(value[0], index_path(path, 0), centre.x);
                    const bool yRead = read_number(value[1], index_path(path, 1), centre.y);
                    if (xRead && yRead) {
                        target = centre;
                    }
                    return xRead && yRead;
                }

                void read_chrome(const core::json::value &chrome, theme_chrome &target) {
                    if (!expect_object(chrome, "chrome")) {
                        return;
                    }
                    unknown_members(chrome, "chrome", CHROME_MEMBERS);
                    read_fill(chrome["title"], "chrome.title", target.title, nullptr);
                    read_fill(chrome["toolbar"], "chrome.toolbar", target.toolbar, nullptr);
                    read_fill(chrome["status"], "chrome.status", target.status, &target.statusText);
                    read_fill(chrome["viewportBackdrop"], "chrome.viewportBackdrop", target.viewportBackdrop, nullptr);
                    for (const auto &[name, colour] : {
                           std::pair<std::string_view, theme_colour *>{"grid", &target.grid},
                           std::pair<std::string_view, theme_colour *>{"gridMajor", &target.gridMajor},
                         }) {
                        const core::json::value value = chrome[name];
                        if (!value.is_valid()) {
                            missing(child_path("chrome", name));
                            continue;
                        }
                        (void) read_colour(value, child_path("chrome", name), *colour);
                    }
                }

                void read_fonts(const core::json::value &fonts, theme_fonts &target) {
                    if (!expect_object(fonts, "fonts")) {
                        return;
                    }
                    unknown_members(fonts, "fonts", FONT_MEMBERS);
                    for (const auto &[name, family] : {
                           std::pair<std::string_view, std::string *>{"ui", &target.ui},
                           std::pair<std::string_view, std::string *>{"mono", &target.mono},
                         }) {
                        const core::json::value value = fonts[name];
                        if (!value.is_valid()) {
                            missing(child_path("fonts", name));
                        } else if (!value.is_string()) {
                            problem(child_path("fonts", name), "expected the name of a font family");
                        } else {
                            *family = std::string(value.as_string());
                        }
                    }
                    if (fonts.contains("size")) {
                        (void) read_number(fonts["size"], "fonts.size", target.size);
                    } else {
                        missing("fonts.size");
                    }
                }

                void read_metrics(const core::json::value &metrics, theme_metrics &target) {
                    if (!expect_object(metrics, "metrics")) {
                        return;
                    }
                    unknown_members(metrics, "metrics", METRIC_MEMBERS);
                    if (metrics.contains("rounding")) {
                        (void) read_number(metrics["rounding"], "metrics.rounding", target.rounding);
                    } else {
                        missing("metrics.rounding");
                    }
                    const core::json::value density = metrics["density"];
                    if (!density.is_valid()) {
                        missing("metrics.density");
                        return;
                    }
                    const std::optional<theme_density> parsed = density.is_string() ?
                      parse_theme_density(density.as_string()) :
                      std::nullopt;
                    if (!parsed.has_value()) {
                        problem("metrics.density", "expected \"compact\", \"comfortable\" or \"spacious\"");
                        return;
                    }
                    target.density = *parsed;
                }
        };

        [[nodiscard]] theme_parse_result parse_with(
          std::string_view text,
          const base_lookup &lookup,
          bool requireComplete
        ) {
            constexpr std::string_view UTF8_BOM = "\xEF\xBB\xBF";
            if (text.starts_with(UTF8_BOM)) {
                text.remove_prefix(UTF8_BOM.size());
            }
            theme_parse_result result = {};
            theme_reader reader(result.problems, requireComplete);
            core::result<core::json::document> document = core::json::document::parse(text);
            if (!document.has_value()) {
                reader.problem("", std::format("not JSON: {}", document.get_error().message()));
                const theme *dark = lookup(DARK_THEME_BASE);
                result.value = dark != nullptr ? *dark : theme{};
                result.value.name.clear();
                return result;
            }
            reader.read(document.value().root(), lookup, result.value);
            return result;
        }

        /*-------------------------------------------------------------------*/
        // Built-in themes

        struct builtin_set {
            std::vector<theme> themes = {};
            std::vector<builtin_theme_file> files = {};
        };

        [[nodiscard]] builtin_set load_builtins() {
            builtin_set set = {};
            const std::span<const builtin_theme_data::theme_file> embedded = builtin_theme_data::files();
            set.themes.reserve(embedded.size());
            for (const builtin_theme_data::theme_file &file : embedded) {
                const std::string_view text(reinterpret_cast<const char *>(file.json.data()), file.json.size());
                set.files.push_back({file.fileName, text});
            }
            for (const builtin_theme_file &file : set.files) {
                // The first file is Midnight, the dark base: it is read with nothing to fall back to, and every
                // later one may name it or a built-in read before it.
                const std::vector<theme> &loaded = set.themes;
                const base_lookup lookup = [&loaded](std::string_view base) -> const theme * {
                    if (loaded.empty()) {
                        return nullptr;
                    }
                    if (core::str::iequals(base, DARK_THEME_BASE)) {
                        return &loaded.front();
                    }
                    for (const theme &candidate : loaded) {
                        if (core::str::iequals(candidate.name, base)) {
                            return &candidate;
                        }
                    }
                    return nullptr;
                };
                theme_parse_result parsed = parse_with(file.text, lookup, true);
                std::vector<theme_problem> problems = std::move(parsed.problems);
                if (problems.empty()) {
                    problems = validate_theme(parsed.value);
                }
                // A broken built-in is a defect of the build (the editor tests parse and validate every one); it is
                // reported, never applied silently in a broken state.
                for (const theme_problem &problem : problems) {
                    CONJURE_LOG_ERROR(LOG_EDITOR, "built-in theme {}: {}", file.fileName, to_string(problem));
                }
                set.themes.push_back(std::move(parsed.value));
            }
            return set;
        }

        [[nodiscard]] const builtin_set &builtins() {
            static const builtin_set BUILTINS = load_builtins();
            return BUILTINS;
        }

        [[nodiscard]] const theme *public_base_lookup(std::string_view base) {
            if (core::str::iequals(base, DARK_THEME_BASE)) {
                const std::span<const theme> themes = builtin_themes();
                return themes.empty() ? nullptr : &themes.front();
            }
            return find_builtin_theme(base);
        }

        /*-------------------------------------------------------------------*/
        // Writing

        [[nodiscard]] core::json::document stops_document(const std::vector<theme_gradient_stop> &stops) {
            core::json::document list = core::json::document::array();
            for (const theme_gradient_stop &stop : stops) {
                core::json::document entry = core::json::document::array();
                entry.push_back(std::string_view(to_string(stop.colour)));
                push_number(entry, stop.position);
                list.push_back(entry);
            }
            return list;
        }

        /// <summary>
        /// A fill as an object ({"flat"}, {"linear"} or {"radial"}), with the status fill's "text" when given.
        /// </summary>
        [[nodiscard]] core::json::document fill_object(const theme_fill &fill, const theme_colour *text) {
            core::json::document document = core::json::document::object();
            if (fill.kind == theme_fill_kind::FLAT) {
                document.set("flat", std::string_view(to_string(fill.colour)));
            } else if (fill.kind == theme_fill_kind::LINEAR) {
                core::json::document linear = core::json::document::object();
                set_number(linear, "angle", fill.angle);
                linear.set("stops", stops_document(fill.stops));
                document.set("linear", linear);
            } else {
                core::json::document radial = core::json::document::object();
                core::json::document centre = core::json::document::array();
                push_number(centre, fill.centre.x);
                push_number(centre, fill.centre.y);
                radial.set("centre", centre);
                radial.set("stops", stops_document(fill.stops));
                document.set("radial", radial);
            }
            if (text != nullptr) {
                document.set("text", std::string_view(to_string(*text)));
            }
            return document;
        }

        /// <summary>
        /// Writes a fill in its shortest form: a flat fill is a colour string, unless it is the status fill, which
        /// stays an object so it can carry the text colour.
        /// </summary>
        void set_fill(
          core::json::document &chrome,
          std::string_view key,
          const theme_fill &fill,
          const theme_colour *text
        ) {
            if (fill.kind == theme_fill_kind::FLAT && text == nullptr) {
                chrome.set(key, std::string_view(to_string(fill.colour)));
                return;
            }
            chrome.set(key, fill_object(fill, text));
        }

        /*-------------------------------------------------------------------*/
        // Validation

        class theme_validator {
            private:
                const theme &mTheme;
                std::vector<theme_problem> mProblems = {};

            public:
                explicit theme_validator(const theme &value) :
                    mTheme(value) {}

            public:
                [[nodiscard]] std::vector<theme_problem> run() {
                    check_name();
                    check_fonts_and_metrics();
                    check_fill(mTheme.chrome.title, "chrome.title");
                    check_fill(mTheme.chrome.toolbar, "chrome.toolbar");
                    check_fill(mTheme.chrome.status, "chrome.status");
                    check_fill(mTheme.chrome.viewportBackdrop, "chrome.viewportBackdrop");
                    check_contrast_rules();
                    check_state_distinction();
                    return std::move(mProblems);
                }

            private:
                void add(theme_rule rule, std::string path, std::string message) {
                    mProblems.push_back({rule, std::move(path), std::move(message)});
                }

                void check_name() {
                    const std::string &name = mTheme.name;
                    if (name.empty()) {
                        add(theme_rule::NAME, "name", "a theme needs a name");
                        return;
                    }
                    if (name.size() > MAX_THEME_NAME_LENGTH) {
                        add(theme_rule::NAME, "name", std::format("longer than {} bytes", MAX_THEME_NAME_LENGTH));
                    }
                    if (!core::str::is_valid_utf8(name)) {
                        add(theme_rule::NAME, "name", "not UTF-8");
                        return;
                    }
                    for (const char character : name) {
                        const unsigned char byte = static_cast<unsigned char>(character);
                        if (byte < 0x20 || byte == 0x7F) {
                            add(theme_rule::NAME, "name", "holds a control character");
                            return;
                        }
                    }
                    if (core::str::trim(name) != std::string_view(name)) {
                        add(theme_rule::NAME, "name", "begins or ends with a space");
                    }
                }

                void check_fonts_and_metrics() {
                    if (core::str::trim(mTheme.fonts.ui).empty()) {
                        add(theme_rule::FONTS, "fonts.ui", "a font family is required");
                    }
                    if (core::str::trim(mTheme.fonts.mono).empty()) {
                        add(theme_rule::FONTS, "fonts.mono", "a font family is required");
                    }
                    const f32 size = mTheme.fonts.size;
                    if (!std::isfinite(size) || size < MIN_FONT_SIZE || size > MAX_FONT_SIZE) {
                        add(
                          theme_rule::FONTS,
                          "fonts.size",
                          std::format("{} is outside {} to {} pixels", size, MIN_FONT_SIZE, MAX_FONT_SIZE)
                        );
                    }
                    const f32 rounding = mTheme.metrics.rounding;
                    if (!std::isfinite(rounding) || rounding < 0.0f || rounding > MAX_ROUNDING) {
                        add(
                          theme_rule::METRICS,
                          "metrics.rounding",
                          std::format("{} is outside 0 to {} pixels", rounding, MAX_ROUNDING)
                        );
                    }
                }

                void check_fill(const theme_fill &fill, std::string_view path) {
                    if (fill.kind == theme_fill_kind::FLAT) {
                        return;
                    }
                    const bool linear = fill.kind == theme_fill_kind::LINEAR;
                    const std::string formPath = child_path(path, linear ? "linear" : "radial");
                    const usize maximum = linear ? MAX_LINEAR_STOPS : MAX_RADIAL_STOPS;
                    if (fill.stops.size() < MIN_GRADIENT_STOPS || fill.stops.size() > maximum) {
                        add(
                          theme_rule::GRADIENT,
                          child_path(formPath, "stops"),
                          std::format(
                            "a {} gradient takes {} to {} stops, found {}",
                            linear ? "linear" : "radial",
                            MIN_GRADIENT_STOPS,
                            maximum,
                            fill.stops.size()
                          )
                        );
                    }
                    if (linear && !std::isfinite(fill.angle)) {
                        add(theme_rule::GRADIENT, child_path(formPath, "angle"), "the angle is not a finite number");
                    }
                    if (!linear) {
                        const bool inside = unit_interval(fill.centre.x) && unit_interval(fill.centre.y);
                        if (!inside) {
                            add(
                              theme_rule::GRADIENT,
                              child_path(formPath, "centre"),
                              std::format(
                                "[{}, {}] is outside the area: x and y run from 0 to 1",
                                fill.centre.x,
                                fill.centre.y
                              )
                            );
                        }
                    }
                    for (usize index = 0; index < fill.stops.size(); ++index) {
                        const f32 position = fill.stops[index].position;
                        const std::string stopPath = index_path(child_path(formPath, "stops"), index);
                        if (!std::isfinite(position) || position < 0.0f || position > 1.0f) {
                            add(theme_rule::GRADIENT, stopPath, std::format("position {} is outside 0 to 1", position));
                            continue;
                        }
                        if (index > 0 && position < fill.stops[index - 1].position) {
                            add(
                              theme_rule::GRADIENT,
                              stopPath,
                              std::format(
                                "position {} comes before the previous stop's {}: positions ascend",
                                position,
                                fill.stops[index - 1].position
                              )
                            );
                        }
                    }
                }

                /// <summary>
                /// True when the colour may enter a contrast or difference rule; an ALPHA problem otherwise. Each
                /// path is reported once however many rules read it.
                /// </summary>
                bool opaque(const theme_colour &colour, std::string_view path) {
                    if (colour.is_opaque()) {
                        return true;
                    }
                    for (const theme_problem &existing : mProblems) {
                        if (existing.rule == theme_rule::ALPHA && existing.path == path) {
                            return false;
                        }
                    }
                    add(
                      theme_rule::ALPHA,
                      std::string(path),
                      std::format(
                        "{} is translucent; the contrast and difference rules read it, so it must be opaque",
                        to_string(colour)
                      )
                    );
                    return false;
                }

                void require_contrast(
                  const theme_colour &foreground,
                  std::string_view foregroundPath,
                  const theme_colour &background,
                  std::string_view backgroundPath,
                  f64 minimum
                ) {
                    const bool foregroundOpaque = opaque(foreground, foregroundPath);
                    const bool backgroundOpaque = opaque(background, backgroundPath);
                    if (!foregroundOpaque || !backgroundOpaque) {
                        return;
                    }
                    const f64 ratio = colour_math::contrast_ratio(foreground, background);
                    if (ratio >= minimum) {
                        return;
                    }
                    add(
                      theme_rule::CONTRAST,
                      std::string(foregroundPath),
                      std::format(
                        "{} on {} ({}) has contrast {:.2f}:1, below the {}:1 the rule asks for",
                        to_string(foreground),
                        backgroundPath,
                        to_string(background),
                        floor_hundredths(ratio),
                        minimum
                      )
                    );
                }

                void check_contrast_rules() {
                    const theme_colours &colours = mTheme.colours;
                    const std::array<std::pair<std::string_view, const theme_colour *>, 3> backgrounds = {{
                        {"colours.panel", &colours.panel},
                        {"colours.head", &colours.head},
                        {"colours.sunken", &colours.sunken},
                    }};
                    const std::array<std::pair<std::string_view, const theme_colour *>, 4> texts = {{
                        {"colours.text", &colours.text},
                        {"colours.strong", &colours.strong},
                        {"colours.muted", &colours.muted},
                        {"colours.faint", &colours.faint},
                    }};
                    for (const auto &[textPath, textColour] : texts) {
                        const f64 minimum = textColour == &colours.faint ? MIN_FAINT_CONTRAST : MIN_TEXT_CONTRAST;
                        for (const auto &[backgroundPath, backgroundColour] : backgrounds) {
                            require_contrast(*textColour, textPath, *backgroundColour, backgroundPath, minimum);
                        }
                    }
                    require_contrast(
                      colours.accentText,
                      "colours.accentText",
                      colours.accentSoft,
                      "colours.accentSoft",
                      MIN_TEXT_CONTRAST
                    );
                    require_contrast(
                      colours.playText,
                      "colours.playText",
                      colours.playSoft,
                      "colours.playSoft",
                      MIN_TEXT_CONTRAST
                    );
                    require_contrast(
                      colours.strong,
                      "colours.strong",
                      colours.prefabSoft,
                      "colours.prefabSoft",
                      MIN_TEXT_CONTRAST
                    );

                    // The status text and statusDim (the rule faint has on panels) on every colour of the status fill.
                    const theme_fill &status = mTheme.chrome.status;
                    const std::array<std::tuple<const theme_colour *, std::string_view, f64>, 2> statusTexts = {{
                        {&mTheme.chrome.statusText, "chrome.status.text", MIN_TEXT_CONTRAST},
                        {&colours.statusDim, "colours.statusDim", MIN_FAINT_CONTRAST},
                    }};
                    for (const auto &[textColour, textPath, minimum] : statusTexts) {
                        if (status.kind == theme_fill_kind::FLAT) {
                            require_contrast(*textColour, textPath, status.colour, "chrome.status.flat", minimum);
                            continue;
                        }
                        const std::string stopsPath = status.kind == theme_fill_kind::LINEAR ?
                          "chrome.status.linear.stops" :
                          "chrome.status.radial.stops";
                        for (usize index = 0; index < status.stops.size(); ++index) {
                            require_contrast(
                              *textColour,
                              textPath,
                              status.stops[index].colour,
                              index_path(stopsPath, index),
                              minimum
                            );
                        }
                    }
                }

                void check_state_distinction() {
                    const theme_colours &colours = mTheme.colours;
                    const std::array<std::pair<std::string_view, const theme_colour *>, 3> states = {{
                        {"colours.accent", &colours.accent},
                        {"colours.play", &colours.play},
                        {"colours.persist", &colours.persist},
                    }};
                    std::array<bool, 3> usable = {};
                    for (usize index = 0; index < states.size(); ++index) {
                        usable[index] = opaque(*states[index].second, states[index].first);
                    }
                    for (usize first = 0; first < states.size(); ++first) {
                        for (usize second = first + 1; second < states.size(); ++second) {
                            if (!usable[first] || !usable[second]) {
                                continue;
                            }
                            const colour_math::cielab firstLab = colour_math::to_cielab(*states[first].second);
                            const colour_math::cielab secondLab = colour_math::to_cielab(*states[second].second);
                            const f64 difference = colour_math::ciede2000(firstLab, secondLab);
                            const f64 lightness = std::abs(firstLab.lightness - secondLab.lightness);
                            const bool apart = difference >= MIN_STATE_COLOUR_DIFFERENCE &&
                              lightness >= MIN_STATE_LIGHTNESS_DIFFERENCE;
                            if (apart) {
                                continue;
                            }
                            add(
                              theme_rule::DISTINCTION,
                              std::string(states[second].first),
                              std::format(
                                "{} and {} ({}) differ by {:.2f} in CIEDE2000 and {:.2f} in lightness; the rule asks "
                                "for at least {} and {} so meaning never rests on hue alone",
                                to_string(*states[second].second),
                                states[first].first,
                                to_string(*states[first].second),
                                floor_hundredths(difference),
                                floor_hundredths(lightness),
                                MIN_STATE_COLOUR_DIFFERENCE,
                                MIN_STATE_LIGHTNESS_DIFFERENCE
                              )
                            );
                        }
                    }
                }
        };

        /*-------------------------------------------------------------------*/
        // Fonts

        [[nodiscard]] std::optional<std::string_view> find_family(
          std::string_view family,
          std::span<const std::string_view> available
        ) {
            for (const std::string_view candidate : available) {
                if (core::str::iequals(candidate, family)) {
                    return candidate;
                }
            }
            return std::nullopt;
        }

        /// <summary>
        /// The family to load for one font of a theme; records a replacement in 'replaced'.
        /// </summary>
        [[nodiscard]] std::string choose_family(
          std::string_view role,
          std::string_view requested,
          std::string_view fallback,
          std::span<const std::string_view> available,
          std::vector<std::string> &replaced
        ) {
            const std::optional<std::string_view> found = find_family(requested, available);
            if (found.has_value()) {
                return std::string(*found);
            }
            std::string chosen = {};
            const std::optional<std::string_view> fallbackFound = find_family(fallback, available);
            if (fallbackFound.has_value()) {
                chosen = std::string(*fallbackFound);
            } else if (!available.empty()) {
                chosen = std::string(available.front());
            }
            replaced.push_back(std::format(
              "the {} font '{}' is not available, {} is used instead",
              role,
              requested,
              chosen.empty() ? std::string("the built-in font") : std::format("'{}'", chosen)
            ));
            return chosen;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Colours

    std::optional<theme_colour> parse_theme_colour(std::string_view text) noexcept {
        if ((text.size() != 7 && text.size() != 9) || text.front() != '#') {
            return std::nullopt;
        }
        std::array<u8, 4> components = {0, 0, 0, 255};
        const usize count = (text.size() - 1) / 2;
        for (usize index = 0; index < count; ++index) {
            const int high = hex_digit(text[1 + index * 2]);
            const int low = hex_digit(text[2 + index * 2]);
            if (high < 0 || low < 0) {
                return std::nullopt;
            }
            components[index] = static_cast<u8>(high * 16 + low);
        }
        return theme_colour{components[0], components[1], components[2], components[3]};
    }

    std::string to_string(const theme_colour &colour) {
        if (colour.is_opaque()) {
            return std::format("#{:02x}{:02x}{:02x}", colour.r, colour.g, colour.b);
        }
        return std::format("#{:02x}{:02x}{:02x}{:02x}", colour.r, colour.g, colour.b, colour.a);
    }

    std::span<const theme_colour_role> theme_colour_roles() noexcept {
        return COLOUR_ROLES;
    }

    theme_colour mix_theme_colours(const theme_colour &from, const theme_colour &to, f32 amount) noexcept {
        const f32 fraction = std::isfinite(amount) ? std::clamp(amount, 0.0f, 1.0f) : 0.0f;
        const auto channel = [fraction](u8 start, u8 end) noexcept {
            const f32 value = static_cast<f32>(start) + (static_cast<f32>(end) - static_cast<f32>(start)) * fraction;
            return to_channel(value);
        };
        theme_colour mixed = {};
        mixed.r = channel(from.r, to.r);
        mixed.g = channel(from.g, to.g);
        mixed.b = channel(from.b, to.b);
        mixed.a = channel(from.a, to.a);
        return mixed;
    }

    theme_colour readable_mix(
      const theme_colour &from,
      const theme_colour &to,
      f32 amount,
      const theme_colour &text,
      f64 minimumContrast
    ) noexcept {
        const auto readable = [&text](const theme_colour &mixed) noexcept {
            return colour_math::contrast_ratio(text, mixed);
        };
        return colour_math::pull_back_mix(from, to, amount, minimumContrast, readable);
    }

    f64 theme_contrast_ratio(const theme_colour &first, const theme_colour &second) noexcept {
        return colour_math::contrast_ratio(first, second);
    }

    f64 theme_colour_difference(const theme_colour &first, const theme_colour &second) noexcept {
        return colour_math::ciede2000(colour_math::to_cielab(first), colour_math::to_cielab(second));
    }

    theme_derived_roles derive_theme_roles(const theme &value) noexcept {
        const theme_colours &colours = value.colours;
        theme_derived_roles derived = {};
        derived.prefabSoft = readable_mix(colours.panel, colours.prefab, PREFAB_SOFT_MIX, colours.strong);
        derived.prefabLine = mix_theme_colours(colours.panel, colours.prefab, PREFAB_LINE_MIX);
        derived.overlay = colours.sunken;
        derived.overlay.a = to_channel(static_cast<f32>(colours.sunken.a) * OVERLAY_OPACITY);
        derived.frame = colours.muted;
        derived.selectionOutline = colours.warning;

        // statusDim: the status text towards the mean of the status fill, as far as it keeps faint's contrast on every
        // colour of the fill. Opaque, whatever the text's alpha, because the rule reads it.
        const theme_fill &status = value.chrome.status;
        std::array<theme_colour, MAX_LINEAR_STOPS> statusColours = {};
        usize statusCount = 0;
        if (status.kind == theme_fill_kind::FLAT || status.stops.empty()) {
            statusColours[0] = status.colour;
            statusCount = 1;
        } else {
            statusCount = std::min(status.stops.size(), statusColours.size());
            for (usize index = 0; index < statusCount; ++index) {
                statusColours[index] = status.stops[index].colour;
            }
        }
        f32 red = 0.0f;
        f32 green = 0.0f;
        f32 blue = 0.0f;
        for (usize index = 0; index < statusCount; ++index) {
            red += static_cast<f32>(statusColours[index].r);
            green += static_cast<f32>(statusColours[index].g);
            blue += static_cast<f32>(statusColours[index].b);
        }
        const f32 count = static_cast<f32>(statusCount);
        const theme_colour mean = {to_channel(red / count), to_channel(green / count), to_channel(blue / count), 255};
        theme_colour text = value.chrome.statusText;
        text.a = 255;
        const auto weakest = [&statusColours, statusCount](const theme_colour &mixed) noexcept {
            f64 lowest = std::numeric_limits<f64>::max();
            for (usize index = 0; index < statusCount; ++index) {
                lowest = std::min(lowest, colour_math::contrast_ratio(mixed, statusColours[index]));
            }
            return lowest;
        };
        derived.statusDim = colour_math::pull_back_mix(text, mean, STATUS_DIM_MIX, MIN_FAINT_CONTRAST, weakest);
        return derived;
    }

    std::string_view to_string(theme_density density) noexcept {
        switch (density) {
            case theme_density::COMPACT:
                return "compact";
            case theme_density::COMFORTABLE:
                return "comfortable";
            case theme_density::SPACIOUS:
                return "spacious";
        }
        return "comfortable";
    }

    std::optional<theme_density> parse_theme_density(std::string_view text) noexcept {
        constexpr std::array<theme_density, 3> DENSITIES = {
            theme_density::COMPACT,
            theme_density::COMFORTABLE,
            theme_density::SPACIOUS,
        };
        for (const theme_density density : DENSITIES) {
            if (to_string(density) == text) {
                return density;
            }
        }
        return std::nullopt;
    }

    std::string_view to_string(theme_rule rule) noexcept {
        switch (rule) {
            case theme_rule::DOCUMENT:
                return "document";
            case theme_rule::NAME:
                return "name";
            case theme_rule::FONTS:
                return "fonts";
            case theme_rule::METRICS:
                return "metrics";
            case theme_rule::GRADIENT:
                return "gradient";
            case theme_rule::ALPHA:
                return "alpha";
            case theme_rule::CONTRAST:
                return "contrast";
            case theme_rule::DISTINCTION:
                return "distinction";
        }
        return "document";
    }

    std::string to_string(const theme_problem &problem) {
        if (problem.path.empty()) {
            return problem.message;
        }
        return std::format("{}: {}", problem.path, problem.message);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Reading, writing, checking

    theme_parse_result parse_theme(std::string_view text) {
        return parse_with(text, &public_base_lookup, false);
    }

    theme_parse_result parse_theme(const core::json::value &root) {
        theme_parse_result result = {};
        theme_reader reader(result.problems, false);
        reader.read(root, &public_base_lookup, result.value);
        return result;
    }

    core::json::document theme_to_json(const theme &value) {
        core::json::document document = core::json::document::object();
        document.set("schema_version", THEME_SCHEMA_VERSION);
        document.set("name", std::string_view(value.name));
        document.set("base", std::string_view(value.base));

        core::json::document colours = core::json::document::object();
        for (const theme_colour_role &role : COLOUR_ROLES) {
            colours.set(role.name, std::string_view(to_string(value.colours.*(role.member))));
        }
        document.set("colours", colours);

        core::json::document chrome = core::json::document::object();
        set_fill(chrome, "title", value.chrome.title, nullptr);
        set_fill(chrome, "toolbar", value.chrome.toolbar, nullptr);
        set_fill(chrome, "status", value.chrome.status, &value.chrome.statusText);
        set_fill(chrome, "viewportBackdrop", value.chrome.viewportBackdrop, nullptr);
        chrome.set("grid", std::string_view(to_string(value.chrome.grid)));
        chrome.set("gridMajor", std::string_view(to_string(value.chrome.gridMajor)));
        document.set("chrome", chrome);

        core::json::document fonts = core::json::document::object();
        fonts.set("ui", std::string_view(value.fonts.ui));
        fonts.set("mono", std::string_view(value.fonts.mono));
        set_number(fonts, "size", value.fonts.size);
        document.set("fonts", fonts);

        core::json::document metrics = core::json::document::object();
        set_number(metrics, "rounding", value.metrics.rounding);
        metrics.set("density", to_string(value.metrics.density));
        document.set("metrics", metrics);
        return document;
    }

    std::string serialise_theme(const theme &value) {
        std::string text = theme_to_json(value).to_string(true);
        text += '\n';
        return text;
    }

    std::vector<theme_problem> validate_theme(const theme &value) {
        theme_validator validator(value);
        return validator.run();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Built-in themes

    std::span<const theme> builtin_themes() {
        return builtins().themes;
    }

    const theme *find_builtin_theme(std::string_view name) {
        for (const theme &candidate : builtins().themes) {
            if (core::str::iequals(candidate.name, name)) {
                return &candidate;
            }
        }
        return nullptr;
    }

    std::span<const builtin_theme_file> builtin_theme_files() noexcept {
        return builtins().files;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Files and fonts

    std::string theme_file_name(std::string_view themeName) {
        std::string stem = {};
        bool separate = false;
        for (const char character : themeName) {
            const bool letter = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
            const bool digit = character >= '0' && character <= '9';
            if (!letter && !digit) {
                separate = true;
                continue;
            }
            if (separate && !stem.empty()) {
                stem += '-';
            }
            separate = false;
            stem += core::str::to_lower(character);
        }
        if (stem.size() > MAX_FILE_STEM_LENGTH) {
            stem.resize(MAX_FILE_STEM_LENGTH);
        }
        while (!stem.empty() && stem.back() == '-') {
            stem.pop_back();
        }
        if (stem.empty()) {
            stem = "theme";
        }
        // A device name stays one with any extension ("con.conjure-theme.json" opens the console on Windows).
        if (!core::vfs::path_utils::is_portable_name(stem + std::string(THEME_FILE_EXTENSION))) {
            stem += "-theme";
        }
        return stem + std::string(THEME_FILE_EXTENSION);
    }

    theme_fonts resolve_theme_fonts(const theme &value, std::span<const std::string_view> available) {
        theme_fonts fonts = value.fonts;
        std::vector<std::string> replaced = {};
        fonts.ui = choose_family("UI", value.fonts.ui, DEFAULT_UI_FONT, available, replaced);
        fonts.mono = choose_family("mono", value.fonts.mono, DEFAULT_MONO_FONT, available, replaced);
        if (!replaced.empty()) {
            std::string message = replaced.front();
            for (usize index = 1; index < replaced.size(); ++index) {
                message += "; ";
                message += replaced[index];
            }
            CONJURE_LOG_WARN(LOG_EDITOR, "theme '{}': {}", value.name, message);
        }
        return fonts;
    }
}
