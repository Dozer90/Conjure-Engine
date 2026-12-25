#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/user_settings.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// theme.h (docs/design/04_editor.md D18, 3.15): the theme data model, the file format with every problem reported by
// path, the rules of 3.15, the built-in themes and the font fallback. The eight cases the design names come first.

using namespace conjure;
using namespace conjure::editor;

namespace {
    [[nodiscard]] const theme &midnight() {
        REQUIRE_FALSE(builtin_themes().empty());
        return builtin_themes().front();
    }

    [[nodiscard]] theme_colour colour(std::string_view text) {
        const std::optional<theme_colour> parsed = parse_theme_colour(text);
        REQUIRE_MESSAGE(parsed.has_value(), text);
        return *parsed;
    }

    /// <summary>
    /// The problems of 'problems' that break 'rule' at 'path'.
    /// </summary>
    [[nodiscard]] std::vector<theme_problem> problems_at(
      const std::vector<theme_problem> &problems,
      theme_rule rule,
      std::string_view path
    ) {
        std::vector<theme_problem> found = {};
        for (const theme_problem &problem : problems) {
            if (problem.rule == rule && problem.path == path) {
                found.push_back(problem);
            }
        }
        return found;
    }

    [[nodiscard]] bool has_problem(const std::vector<theme_problem> &problems, theme_rule rule, std::string_view path) {
        return !problems_at(problems, rule, path).empty();
    }

    [[nodiscard]] std::string describe(const std::vector<theme_problem> &problems) {
        std::string text = {};
        for (const theme_problem &problem : problems) {
            text += std::format("[{}] {}\n", to_string(problem.rule), to_string(problem));
        }
        return text;
    }

    [[nodiscard]] theme_fill gradient(theme_fill_kind kind, std::initializer_list<theme_gradient_stop> stops) {
        theme_fill fill = {};
        fill.kind = kind;
        fill.stops = stops;
        return fill;
    }

    [[nodiscard]] std::vector<theme_gradient_stop> evenly_spaced(usize count) {
        std::vector<theme_gradient_stop> stops = {};
        for (usize index = 0; index < count; ++index) {
            const f32 position = count == 1 ? 0.0f : static_cast<f32>(index) / static_cast<f32>(count - 1);
            stops.push_back({colour("#2f4b7f"), position});
        }
        return stops;
    }
}

TEST_SUITE("editor/theme") {

    /*-------------------------------------------------------------------*/
    // The cases of 04_editor.md section 10

    TEST_CASE("theme - built-ins parse and validate") {
        testing::log_capture logs = {};
        const std::span<const builtin_theme_file> files = builtin_theme_files();
        const std::span<const theme> themes = builtin_themes();
        // editor UX round 2, OWNER ADDENDUM 'More built-in themes': nine simple dark built-ins follow High contrast,
        // 15 in all (was 6); the six originals keep their places.
        REQUIRE(files.size() == 15);
        REQUIRE(themes.size() == files.size());

        constexpr std::array<std::string_view, 15> NAMES = {
            "Midnight", "Autumn", "Deep Ocean", "Aurora", "Synthwave", "High contrast",
            "Emerald", "Citrine", "Amethyst", "Ruby", "Tangerine", "Teal", "Rose", "Sky", "Graphite",
        };
        for (usize index = 0; index < files.size(); ++index) {
            CAPTURE(files[index].fileName);
            CHECK(themes[index].name == NAMES[index]);
            CHECK(files[index].fileName == theme_file_name(NAMES[index]));
            const theme_parse_result parsed = parse_theme(files[index].text);
            CHECK_MESSAGE(parsed.ok(), describe(parsed.problems));
            CHECK(parsed.value == themes[index]);
            const std::vector<theme_problem> problems = validate_theme(parsed.value);
            CHECK_MESSAGE(problems.empty(), describe(problems));
        }
        // Midnight is the brand: its accent is the icon's ink (docs/handbook/brand.md, test_editor_icon.cpp).
        CHECK(midnight().name == DEFAULT_THEME_NAME);
        CHECK(midnight().colours.accent == theme_colour{0x4C, 0x8D, 0xFF, 0xFF});
        CHECK(midnight().base == DARK_THEME_BASE);
        // Loading the built-ins logged nothing: no built-in file lacks a member or breaks a rule.
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("theme - the added built-ins are dark variations of Midnight, each with its own accent") {
        // The OWNER ADDENDUM 'More built-in themes' (DESIGN 8a): after the six originals come simple colour themes on
        // the dark base, with Midnight's fonts and metrics, flat chrome and an accent of their own.
        const std::span<const builtin_theme_file> files = builtin_theme_files();
        const std::span<const theme> themes = builtin_themes();
        constexpr usize ORIGINALS = 6;
        REQUIRE(themes.size() == 15);
        REQUIRE(files.size() == themes.size());
        for (usize index = ORIGINALS; index < themes.size(); ++index) {
            const theme &value = themes[index];
            CAPTURE(value.name);
            CHECK(value.base == DARK_THEME_BASE);
            CHECK(value.fonts == midnight().fonts);
            CHECK(value.fonts.ui == "Inter");
            CHECK(value.fonts.mono == "Fira Code");
            CHECK(value.metrics == midnight().metrics);
            CHECK(files[index].fileName == theme_file_name(value.name));
            // Flat chrome: no gradient anywhere.
            CHECK(value.chrome.title.kind == theme_fill_kind::FLAT);
            CHECK(value.chrome.toolbar.kind == theme_fill_kind::FLAT);
            CHECK(value.chrome.status.kind == theme_fill_kind::FLAT);
            CHECK(value.chrome.viewportBackdrop.kind == theme_fill_kind::FLAT);
            // Its own panel tint, not Midnight's.
            CHECK_FALSE(value.colours.panel == midnight().colours.panel);
        }
        // No two of the 15 share an accent: every pair differs by at least a CIEDE2000 of 2, where
        // theme_colour_difference says a difference is seen at a glance (the nearest pair, Rose and Synthwave, is 3.3).
        constexpr f64 MIN_ACCENT_DIFFERENCE = 2.0;
        for (usize first = 0; first < themes.size(); ++first) {
            for (usize second = first + 1; second < themes.size(); ++second) {
                CAPTURE(themes[first].name);
                CAPTURE(themes[second].name);
                CHECK(theme_colour_difference(themes[first].colours.accent, themes[second].colours.accent) >=
                  MIN_ACCENT_DIFFERENCE);
            }
        }
    }

    TEST_CASE("theme - the built-ins and a new theme name the shipped families, Inter and Fira Code") {
        CHECK(DEFAULT_UI_FONT == "Inter");
        CHECK(DEFAULT_MONO_FONT == "Fira Code");
        for (const theme &value : builtin_themes()) {
            CAPTURE(value.name);
            CHECK(value.fonts.ui == DEFAULT_UI_FONT);
            CHECK(value.fonts.mono == DEFAULT_MONO_FONT);
            CHECK(value.fonts.size == 13.0f);
        }
        const theme_fonts fresh = {};
        CHECK(fresh.ui == DEFAULT_UI_FONT);
        CHECK(fresh.mono == DEFAULT_MONO_FONT);
    }

    TEST_CASE("theme - the contrast rule refuses low-contrast text") {
        SUBCASE("text, strong and muted need 4.5:1 on panel, head and sunken") {
            for (const std::string_view role : {"text", "strong", "muted"}) {
                CAPTURE(role);
                theme value = midnight();
                for (const theme_colour_role &entry : theme_colour_roles()) {
                    if (entry.name == role) {
                        value.colours.*(entry.member) = colour("#5a5f68");
                    }
                }
                const std::vector<theme_problem> problems = validate_theme(value);
                const std::string path = std::format("colours.{}", role);
                const std::vector<theme_problem> contrast = problems_at(problems, theme_rule::CONTRAST, path);
                // One problem per background, each naming it and the ratio; strong also reads on prefabSoft.
                REQUIRE(contrast.size() == (role == "strong" ? 4 : 3));
                CHECK(contrast[0].message.find("colours.panel (#1d2026)") != std::string::npos);
                CHECK(contrast[0].message.find("2.54:1") != std::string::npos);
                CHECK(contrast[1].message.find("colours.head") != std::string::npos);
                CHECK(contrast[2].message.find("colours.sunken") != std::string::npos);
            }
        }
        SUBCASE("faint needs 3:1, not 4.5:1") {
            theme value = midnight();
            // Midnight's faint is 3.57:1 on the panel: enough for hints.
            CHECK(validate_theme(value).empty());
            value.colours.faint = colour("#5f646d");
            const std::vector<theme_problem> problems = validate_theme(value);
            CHECK(has_problem(problems, theme_rule::CONTRAST, "colours.faint"));
            CHECK(problems_at(problems, theme_rule::CONTRAST, "colours.faint").front().message.find("3:1") !=
                  std::string::npos);
        }
        SUBCASE("accentText on accentSoft and playText on playSoft") {
            theme value = midnight();
            value.colours.accentText = colour("#3a5a90");
            value.colours.playText = colour("#5a4520");
            const std::vector<theme_problem> problems = validate_theme(value);
            CHECK(has_problem(problems, theme_rule::CONTRAST, "colours.accentText"));
            CHECK(has_problem(problems, theme_rule::CONTRAST, "colours.playText"));
        }
        SUBCASE("the status text on every stop of the status gradient") {
            theme value = midnight();
            value.chrome.status = gradient(
              theme_fill_kind::LINEAR,
              {{colour("#2f4b7f"), 0.0f}, {colour("#8a8f99"), 0.5f}, {colour("#2f4b7f"), 1.0f}}
            );
            const std::vector<theme_problem> problems = validate_theme(value);
            const std::vector<theme_problem> status = problems_at(problems, theme_rule::CONTRAST, "chrome.status.text");
            REQUIRE(status.size() == 1);
            CHECK(status.front().message.find("chrome.status.linear.stops[1]") != std::string::npos);
        }
        SUBCASE("a translucent role is an alpha problem, not a contrast one") {
            theme value = midnight();
            value.colours.text = colour("#c9ced880");
            const std::vector<theme_problem> problems = validate_theme(value);
            CHECK(problems_at(problems, theme_rule::ALPHA, "colours.text").size() == 1);
            CHECK_FALSE(has_problem(problems, theme_rule::CONTRAST, "colours.text"));
            value = midnight();
            value.colours.panel = colour("#1d202680");
            const std::vector<theme_problem> panel = validate_theme(value);
            // Reported once although four rules read the panel.
            CHECK(problems_at(panel, theme_rule::ALPHA, "colours.panel").size() == 1);
            CHECK(panel.size() == 1);
        }
    }

    TEST_CASE("theme - accent, play and persist must differ in lightness") {
        SUBCASE("a different hue at the same lightness is refused") {
            theme value = midnight();
            // CIEDE2000 37.8 from the accent, but only 4.5 apart in L*.
            value.colours.persist = colour("#d0607a");
            const std::vector<theme_problem> problems = validate_theme(value);
            const std::vector<theme_problem> found = problems_at(problems, theme_rule::DISTINCTION, "colours.persist");
            REQUIRE(found.size() == 1);
            CHECK(found.front().message.find("colours.accent") != std::string::npos);
            CHECK(found.front().message.find("in lightness") != std::string::npos);
            CHECK(problems.size() == 1);
        }
        SUBCASE("enough lightness but too little colour difference is refused") {
            theme value = midnight();
            // 11 apart in L*, but only 10.8 in CIEDE2000.
            value.colours.persist = colour("#2f6fe0");
            CHECK(has_problem(validate_theme(value), theme_rule::DISTINCTION, "colours.persist"));
        }
        SUBCASE("every pair is checked") {
            theme value = midnight();
            value.colours.play = value.colours.accent;
            value.colours.persist = value.colours.accent;
            const std::vector<theme_problem> problems = validate_theme(value);
            CHECK(problems_at(problems, theme_rule::DISTINCTION, "colours.play").size() == 1);
            CHECK(problems_at(problems, theme_rule::DISTINCTION, "colours.persist").size() == 2);
        }
        SUBCASE("a translucent state colour is an alpha problem") {
            theme value = midnight();
            value.colours.play = colour("#e8a23b80");
            const std::vector<theme_problem> problems = validate_theme(value);
            CHECK(has_problem(problems, theme_rule::ALPHA, "colours.play"));
            CHECK_FALSE(has_problem(problems, theme_rule::DISTINCTION, "colours.play"));
        }
    }

    TEST_CASE("theme - gradient stop counts") {
        for (usize count = 0; count <= 6; ++count) {
            CAPTURE(count);
            theme value = midnight();
            value.chrome.title.kind = theme_fill_kind::LINEAR;
            value.chrome.title.stops = evenly_spaced(count);
            value.chrome.viewportBackdrop.kind = theme_fill_kind::RADIAL;
            value.chrome.viewportBackdrop.stops = evenly_spaced(count);
            const std::vector<theme_problem> problems = validate_theme(value);
            const bool linearOk = count >= MIN_GRADIENT_STOPS && count <= MAX_LINEAR_STOPS;
            const bool radialOk = count >= MIN_GRADIENT_STOPS && count <= MAX_RADIAL_STOPS;
            CHECK(has_problem(problems, theme_rule::GRADIENT, "chrome.title.linear.stops") == !linearOk);
            CHECK(has_problem(problems, theme_rule::GRADIENT, "chrome.viewportBackdrop.radial.stops") == !radialOk);
        }
        // The count is a rule of the theme, not of the file: a file with five stops parses and is then refused.
        const theme_parse_result parsed = parse_theme(
          R"({"name": "Five", "chrome": {"title": {"linear": {"angle": 90, "stops": [["#000000", 0],)"
          R"( ["#000000", 0.25], ["#000000", 0.5], ["#000000", 0.75], ["#000000", 1]]}}}})"
        );
        CHECK_MESSAGE(parsed.ok(), describe(parsed.problems));
        CHECK(parsed.value.chrome.title.stops.size() == 5);
        const std::vector<theme_problem> problems = validate_theme(parsed.value);
        REQUIRE(problems.size() == 1);
        CHECK(problems.front().message == "a linear gradient takes 2 to 4 stops, found 5");
    }

    TEST_CASE("theme - missing roles fall back to the base") {
        const theme_parse_result sparse = parse_theme(
          R"({"name": "Sparse", "colours": {"prefab": "#ff00ff"}, "fonts": {"size": 15}})"
        );
        REQUIRE_MESSAGE(sparse.ok(), describe(sparse.problems));
        theme expected = midnight();
        expected.name = "Sparse";
        expected.colours.prefab = colour("#ff00ff");
        expected.fonts.size = 15.0f;
        // The optional roles are derived from this theme's own colours, including its magenta prefab.
        const theme_derived_roles derived = derive_theme_roles(expected);
        expected.colours.prefabSoft = derived.prefabSoft;
        expected.colours.prefabLine = derived.prefabLine;
        expected.colours.overlay = derived.overlay;
        expected.colours.statusDim = derived.statusDim;
        expected.colours.frame = derived.frame;
        CHECK(sparse.value == expected);
        CHECK(sparse.value.base == "dark");
        CHECK(sparse.value.colours.prefabSoft != midnight().colours.prefabSoft);

        SUBCASE("a built-in theme as the base") {
            const theme_parse_result ocean = parse_theme(R"({"name": "Ocean Copy", "base": "deep ocean"})");
            REQUIRE_MESSAGE(ocean.ok(), describe(ocean.problems));
            const theme *deepOcean = find_builtin_theme("Deep Ocean");
            REQUIRE(deepOcean != nullptr);
            theme_colours expectedColours = deepOcean->colours;
            const theme_derived_roles oceanRoles = derive_theme_roles(*deepOcean);
            expectedColours.prefabSoft = oceanRoles.prefabSoft;
            expectedColours.prefabLine = oceanRoles.prefabLine;
            expectedColours.overlay = oceanRoles.overlay;
            expectedColours.statusDim = oceanRoles.statusDim;
            expectedColours.frame = oceanRoles.frame;
            CHECK(ocean.value.colours == expectedColours);
            CHECK(ocean.value.chrome == deepOcean->chrome);
            CHECK(ocean.value.base == "deep ocean");
        }
        SUBCASE("only the status text of the status fill") {
            const theme_parse_result status = parse_theme(
              R"({"name": "Text", "chrome": {"status": {"text": "#ffffff"}}})"
            );
            REQUIRE_MESSAGE(status.ok(), describe(status.problems));
            CHECK(status.value.chrome.status == midnight().chrome.status);
            CHECK(status.value.chrome.statusText == colour("#ffffff"));
        }
        SUBCASE("a colour string for the status fill keeps the base's status text") {
            const theme_parse_result status = parse_theme(R"({"name": "Flat", "chrome": {"status": "#123456"}})");
            REQUIRE_MESSAGE(status.ok(), describe(status.problems));
            CHECK(status.value.chrome.status.kind == theme_fill_kind::FLAT);
            CHECK(status.value.chrome.status.colour == colour("#123456"));
            CHECK(status.value.chrome.statusText == midnight().chrome.statusText);
            // Written back, the status fill is an object carrying its text.
            const core::json::document written = theme_to_json(status.value);
            CHECK(written.root()["chrome"]["status"]["flat"].as_string() == "#123456");
            CHECK(written.root()["chrome"]["status"]["text"].as_string() == to_string(midnight().chrome.statusText));
        }
        SUBCASE("an unknown base is a problem, and the dark base fills in") {
            const theme_parse_result unknown = parse_theme(R"({"name": "Lost", "base": "light"})");
            REQUIRE(unknown.problems.size() == 1);
            CHECK(unknown.problems.front().path == "base");
            CHECK(unknown.value.colours.panel == midnight().colours.panel);
            CHECK(unknown.value.colours.prefabSoft == derive_theme_roles(midnight()).prefabSoft);
            CHECK(unknown.value.base == "dark");
        }
    }

    TEST_CASE("theme - a user theme saved and loaded round trips") {
        testing::log_capture logs = {};
        const testing::temp_directory folder = {};
        theme value = *find_builtin_theme("Aurora");
        value.name = "Aurora at Dusk";
        value.colours.prefab = colour("#7fb2fe");
        value.chrome.grid = colour("#ffffff0b");
        value.chrome.title.stops[1].position = 0.333f;
        value.fonts.size = 13.5f;
        value.metrics.density = theme_density::COMPACT;
        REQUIRE(validate_theme(value).empty());

        theme_library library = {};
        library.set_directory(folder.path());
        const core::result<std::string> saved = library.save(value);
        CONJURE_REQUIRE_OK(saved);
        CHECK(saved.value() == "aurora-at-dusk.conjure-theme.json");

        theme_library reader = {};
        reader.set_directory(folder.path());
        const theme_entry *entry = reader.find("aurora at dusk");
        REQUIRE(entry != nullptr);
        CHECK(entry->valid());
        CHECK(entry->parsed);
        CHECK_FALSE(entry->builtIn);
        CHECK(entry->fileName == saved.value());
        CHECK(entry->value == value);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("theme - a built-in is read-only") {
        testing::log_capture logs = {};
        const testing::temp_directory folder = {};
        theme_library library = {};
        library.set_directory(folder.path());

        theme copy = *find_builtin_theme("Synthwave");
        const core::result<std::string> overwrite = library.save(copy);
        CONJURE_CHECK_ERROR(overwrite, core::error_code::INVALID_ARGUMENT);
        CHECK(overwrite.get_error().message().find("built-in themes are read-only") != std::string::npos);
        copy.name = "midnight";
        CONJURE_CHECK_ERROR(library.save(copy), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(library.remove("Midnight"), core::error_code::INVALID_ARGUMENT);
        CHECK(std::filesystem::is_empty(folder.path()));

        // A file that claims a built-in's name is listed, refused, and leaves the built-in alone.
        CONJURE_REQUIRE_OK(folder.write_text("fake.conjure-theme.json", R"({"name": "AUTUMN"})"));
        library.reload();
        const theme_entry *builtIn = library.find("Autumn");
        REQUIRE(builtIn != nullptr);
        CHECK(builtIn->builtIn);
        const theme_entry &fake = library.entries().back();
        CHECK(fake.fileName == "fake.conjure-theme.json");
        CHECK_FALSE(fake.valid());
        CHECK(has_problem(fake.problems, theme_rule::NAME, "name"));
    }

    TEST_CASE("theme - an unknown font falls back with one warning") {
        constexpr std::array<std::string_view, 3> AVAILABLE = {"Inter", "JetBrains Mono", "Fira Code"};
        theme value = midnight();
        value.fonts.size = 15.0f;

        SUBCASE("known fonts resolve without a word, in the spelling the UI has") {
            testing::log_capture logs = {};
            value.fonts.mono = "jetbrains mono";
            const theme_fonts fonts = resolve_theme_fonts(value, AVAILABLE);
            CHECK(fonts.ui == "Inter");
            CHECK(fonts.mono == "JetBrains Mono");
            CHECK(fonts.size == 15.0f);
            CHECK(logs.count() == 0);
        }
        SUBCASE("unknown families fall back to the shipped ones with one warning") {
            testing::log_capture logs = {};
            value.name = "Odd";
            value.fonts.ui = "Comic Display";
            value.fonts.mono = "Typewriter";
            const theme_fonts fonts = resolve_theme_fonts(value, AVAILABLE);
            CHECK(fonts.ui == "Inter");
            CHECK(fonts.mono == "Fira Code");
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(logs.contains(core::log_level::WARN, "'Comic Display'"));
            CHECK(logs.contains(core::log_level::WARN, "'Typewriter'"));
            CHECK(logs.contains(core::log_level::WARN, "theme 'Odd'"));
        }
        SUBCASE("without the shipped fonts the first available one, without any the UI's own") {
            testing::log_capture logs = {};
            value.fonts.ui = "Comic Display";
            constexpr std::array<std::string_view, 1> ONLY = {"ProggyClean"};
            CHECK(resolve_theme_fonts(value, ONLY).ui == "ProggyClean");
            CHECK(resolve_theme_fonts(value, {}).ui.empty());
            CHECK(resolve_theme_fonts(value, {}).mono.empty());
            CHECK(logs.count(core::log_level::WARN) == 3);
        }
    }

    /*-------------------------------------------------------------------*/
    // Colours

    TEST_CASE("parse_theme_colour - reads #rrggbb and #rrggbbaa component by component") {
        CHECK(parse_theme_colour("#1d2026") == theme_colour{0x1D, 0x20, 0x26, 0xFF});
        CHECK(parse_theme_colour("#1D2026") == theme_colour{0x1D, 0x20, 0x26, 0xFF});
        // The alpha is the last pair, as CSS writes it, never a packed integer read the other way round.
        CHECK(parse_theme_colour("#78dcff10") == theme_colour{0x78, 0xDC, 0xFF, 0x10});
        CHECK(parse_theme_colour("#000000ff") == theme_colour{0, 0, 0, 255});
        CHECK(parse_theme_colour("#FfFfFf00") == theme_colour{255, 255, 255, 0});
    }

    TEST_CASE("parse_theme_colour - refuses every other spelling") {
        for (const std::string_view text : {
               "", "#", "1d2026", "#fff", "#ffff", "#1d202", "#1d20266", "#1d2026001", " #1d2026", "#1d2026 ",
               "#gg0000", "#1d20-6", "#+1d202", "0x1d2026", "rgb(1,2,3)", "##1d2026",
             }) {
            CAPTURE(text);
            CHECK_FALSE(parse_theme_colour(text).has_value());
        }
    }

    TEST_CASE("theme_colour - prints lower case, with alpha only when translucent") {
        CHECK(to_string(theme_colour{0x4C, 0x8D, 0xFF, 0xFF}) == "#4c8dff");
        CHECK(to_string(theme_colour{0x78, 0xDC, 0xFF, 0x10}) == "#78dcff10");
        CHECK(to_string(theme_colour{0, 0, 0, 0}) == "#00000000");
        CHECK(theme_colour{}.is_opaque());
        CHECK_FALSE(theme_colour{0, 0, 0, 254}.is_opaque());
        for (const std::string_view text : {"#000000", "#ffffff", "#78dcff10", "#12345678"}) {
            CHECK(to_string(colour(text)) == text);
        }
    }

    TEST_CASE("theme_colour_roles - lists every role of theme_colours once, in file order") {
        const std::span<const theme_colour_role> roles = theme_colour_roles();
        REQUIRE(roles.size() == 31);
        CHECK(roles.front().name == "panel");
        CHECK(roles[29].name == "frame");
        CHECK(roles.back().name == "selectionOutline");
        std::set<std::string_view> optional = {};
        for (const theme_colour_role &role : roles) {
            if (role.optional) {
                optional.insert(role.name);
            }
        }
        CHECK(optional == std::set<std::string_view>{
            "prefabSoft", "prefabLine", "overlay", "statusDim", "frame", "selectionOutline"
        });
        std::set<std::string_view> names = {};
        theme_colours probe = {};
        for (usize index = 0; index < roles.size(); ++index) {
            names.insert(roles[index].name);
            REQUIRE(roles[index].member != nullptr);
            // Every member is a different field: writing one leaves the ones before it untouched.
            probe.*(roles[index].member) = theme_colour{static_cast<u8>(index + 1), 0, 0, 255};
        }
        CHECK(names.size() == roles.size());
        for (usize index = 0; index < roles.size(); ++index) {
            CHECK(static_cast<usize>((probe.*(roles[index].member)).r) == index + 1);
        }
        CHECK(probe.accent.r == 14);
        CHECK(probe.error.r == 27);
        CHECK(probe.frame.r == 30);
    }

    TEST_CASE("theme_density - spellings round trip and nothing else parses") {
        constexpr std::array<theme_density, 3> DENSITIES = {
            theme_density::COMPACT,
            theme_density::COMFORTABLE,
            theme_density::SPACIOUS,
        };
        for (const theme_density density : DENSITIES) {
            CHECK(parse_theme_density(to_string(density)) == density);
        }
        CHECK(to_string(theme_density::COMFORTABLE) == "comfortable");
        CHECK_FALSE(parse_theme_density("Comfortable").has_value());
        CHECK_FALSE(parse_theme_density("").has_value());
        CHECK_FALSE(parse_theme_density("cosy").has_value());
    }

    TEST_CASE("theme_rule - every rule has a name and a problem prints with its path") {
        CHECK(to_string(theme_rule::DOCUMENT) == "document");
        CHECK(to_string(theme_rule::NAME) == "name");
        CHECK(to_string(theme_rule::FONTS) == "fonts");
        CHECK(to_string(theme_rule::METRICS) == "metrics");
        CHECK(to_string(theme_rule::GRADIENT) == "gradient");
        CHECK(to_string(theme_rule::ALPHA) == "alpha");
        CHECK(to_string(theme_rule::CONTRAST) == "contrast");
        CHECK(to_string(theme_rule::DISTINCTION) == "distinction");
        CHECK(to_string(theme_problem{theme_rule::CONTRAST, "colours.text", "too dim"}) == "colours.text: too dim");
        CHECK(to_string(theme_problem{theme_rule::DOCUMENT, "", "not JSON"}) == "not JSON");
    }

    /*-------------------------------------------------------------------*/
    // Reading

    TEST_CASE("parse_theme - reports every problem by the path of its member") {
        const theme_parse_result parsed = parse_theme(R"({
            "schema_version": 2,
            "name": "Broken",
            "colour": {},
            "colours": {"text": "#12345", "accnet": "#ffffff", "panel": 7},
            "chrome": {
                "title": {"linear": {"angle": "up", "stops": [["#000000", 0], ["#zzzzzz", 1]]}},
                "toolbar": {"flat": "#000000", "radial": {}},
                "status": {"linear": {"stops": [["#000000"]]}, "text": "#ffffff", "shadow": "#000000"},
                "viewportBackdrop": {"radial": {"centre": [0.5], "stops": [["#000000", 0], ["#111111", 1]]}},
                "grid": 3,
                "frame": "#000000"
            },
            "fonts": {"ui": 12, "size": "big"},
            "metrics": {"density": "cosy", "padding": 2}
        })");
        CHECK_FALSE(parsed.ok());
        constexpr std::array<std::string_view, 17> PATHS = {
            "schema_version",
            "colour",
            "colours.text",
            "colours.accnet",
            "colours.panel",
            "chrome.title.linear.angle",
            "chrome.title.linear.stops[1]",
            "chrome.toolbar",
            "chrome.status.shadow",
            "chrome.status.linear.stops[0]",
            "chrome.viewportBackdrop.radial.centre",
            "chrome.grid",
            "chrome.frame",
            "fonts.ui",
            "fonts.size",
            "metrics.density",
            "metrics.padding",
        };
        for (const std::string_view path : PATHS) {
            CAPTURE(path);
            CHECK(has_problem(parsed.problems, theme_rule::DOCUMENT, path));
        }
        CHECK_MESSAGE(parsed.problems.size() == PATHS.size(), describe(parsed.problems));
        // Everything that could be read was, and the rest kept the base's values.
        CHECK(parsed.value.name == "Broken");
        CHECK(parsed.value.colours.text == midnight().colours.text);
        CHECK(parsed.value.chrome.title == midnight().chrome.title);
        CHECK(parsed.value.chrome.statusText == colour("#ffffff"));
    }

    TEST_CASE("parse_theme - refuses what is not a theme document") {
        SUBCASE("not JSON") {
            const theme_parse_result parsed = parse_theme("{\"name\": ");
            REQUIRE(parsed.problems.size() == 1);
            CHECK(parsed.problems.front().path.empty());
            CHECK(parsed.problems.front().message.starts_with("not JSON"));
            CHECK(parsed.value.name.empty());
            CHECK(parsed.value.colours == midnight().colours);
        }
        SUBCASE("a root that is not an object") {
            const theme_parse_result parsed = parse_theme("[1, 2]");
            REQUIRE(parsed.problems.size() == 1);
            CHECK(parsed.problems.front().message == "expected a JSON object, found array");
        }
        SUBCASE("a missing or non-string name") {
            const theme_parse_result missing = parse_theme("{}");
            REQUIRE(missing.problems.size() == 1);
            CHECK(missing.problems.front().path == "name");
            // The base's name never stands in for a missing one.
            CHECK(missing.value.name.empty());
            const theme_parse_result number = parse_theme(R"({"name": 3})");
            CHECK(has_problem(number.problems, theme_rule::DOCUMENT, "name"));
        }
        SUBCASE("a fill with several forms or none") {
            const theme_parse_result parsed = parse_theme(
              R"({"name": "Fills", "chrome": {"title": {}, "toolbar": {"flat": "#000000", "linear": {"stops": []}},)"
              R"( "viewportBackdrop": [1]}})"
            );
            CHECK(has_problem(parsed.problems, theme_rule::DOCUMENT, "chrome.title"));
            CHECK(has_problem(parsed.problems, theme_rule::DOCUMENT, "chrome.toolbar"));
            CHECK(has_problem(parsed.problems, theme_rule::DOCUMENT, "chrome.viewportBackdrop"));
        }
        SUBCASE("a gradient without stops or with a malformed one") {
            const theme_parse_result parsed = parse_theme(
              R"({"name": "Stops", "chrome": {"title": {"linear": {"angle": 90}},)"
              R"( "toolbar": {"linear": {"stops": {"a": 1}}}, "status": {"radial": {"stops": [[0, "#000000"]]}}}})"
            );
            CHECK(has_problem(parsed.problems, theme_rule::DOCUMENT, "chrome.title.linear.stops"));
            CHECK(has_problem(parsed.problems, theme_rule::DOCUMENT, "chrome.toolbar.linear.stops"));
            CHECK(has_problem(parsed.problems, theme_rule::DOCUMENT, "chrome.status.radial.stops[0]"));
        }
        SUBCASE("a number out of the f32 range") {
            const theme_parse_result parsed = parse_theme(R"({"name": "Huge", "fonts": {"size": 1e300}})");
            REQUIRE(parsed.problems.size() == 1);
            CHECK(parsed.problems.front().path == "fonts.size");
            CHECK(parsed.value.fonts.size == midnight().fonts.size);
        }
    }

    TEST_CASE("parse_theme - reads every fill form and skips a byte order mark") {
        const theme_parse_result parsed = parse_theme(
          "\xEF\xBB\xBF"
          R"({"schema_version": 1, "name": "Fills", "chrome": {)"
          R"("title": "#101010",)"
          R"("toolbar": {"flat": "#202020"},)"
          R"("status": {"radial": {"centre": [0.25, 0.75], "stops": [["#2f4b7f", 0], ["#203050", 1]]},)"
          R"( "text": "#ffffff"},)"
          R"("viewportBackdrop": {"linear": {"stops": [["#000000", 0], ["#111111", 1]]}}}})"
        );
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        const theme_chrome &chrome = parsed.value.chrome;
        CHECK(chrome.title.kind == theme_fill_kind::FLAT);
        CHECK(chrome.title.colour == colour("#101010"));
        CHECK(chrome.toolbar.kind == theme_fill_kind::FLAT);
        CHECK(chrome.toolbar.colour == colour("#202020"));
        CHECK(chrome.status.kind == theme_fill_kind::RADIAL);
        CHECK(chrome.status.centre == math::vec2(0.25f, 0.75f));
        REQUIRE(chrome.status.stops.size() == 2);
        CHECK(chrome.status.stops[1].colour == colour("#203050"));
        CHECK(chrome.status.stops[1].position == 1.0f);
        CHECK(chrome.statusText == colour("#ffffff"));
        // A linear gradient without an angle runs downwards, as CSS's default does.
        CHECK(chrome.viewportBackdrop.kind == theme_fill_kind::LINEAR);
        CHECK(chrome.viewportBackdrop.angle == 180.0f);
        CHECK(validate_theme(parsed.value).empty());
    }

    TEST_CASE("parse_theme - reads a protocol argument like a file") {
        const core::result<core::json::document> document = core::json::document::parse(
          R"({"name": "Argument", "colours": {"script": "#c38bff"}})"
        );
        CONJURE_REQUIRE_OK(document);
        const theme_parse_result parsed = parse_theme(document.value().root());
        REQUIRE(parsed.ok());
        CHECK(parsed.value.colours.script == colour("#c38bff"));
        CHECK(parse_theme(core::json::value{}).problems.size() == 1);
    }

    /*-------------------------------------------------------------------*/
    // Writing

    TEST_CASE("serialise_theme - every built-in round trips exactly") {
        for (const theme &value : builtin_themes()) {
            CAPTURE(value.name);
            const theme_parse_result parsed = parse_theme(serialise_theme(value));
            CHECK_MESSAGE(parsed.ok(), describe(parsed.problems));
            CHECK(parsed.value == value);
        }
    }

    TEST_CASE("serialise_theme - a fill keeps the members of its kind and loses the others") {
        theme value = midnight();
        value.name = "Fills";
        value.chrome.title = gradient(theme_fill_kind::LINEAR, {{colour("#000000"), 0.0f}, {colour("#111111"), 1.0f}});
        value.chrome.title.angle = 90.0f;
        value.chrome.toolbar =
          gradient(theme_fill_kind::RADIAL, {{colour("#222222"), 0.0f}, {colour("#333333"), 1.0f}});
        value.chrome.toolbar.centre = math::vec2(0.25f, 0.75f);
        value.chrome.viewportBackdrop = theme_fill{};
        value.chrome.viewportBackdrop.colour = colour("#444444");
        // What parse_theme can produce (every fill holds only its own kind's members) round trips exactly.
        const theme_parse_result parsed = parse_theme(serialise_theme(value));
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        CHECK(parsed.value == value);

        // A member of another kind is not written: after a switch of kind in code it comes back as its default.
        theme switched = value;
        switched.chrome.title.colour = colour("#121418");
        switched.chrome.toolbar.angle = 45.0f;
        switched.chrome.viewportBackdrop.stops = evenly_spaced(2);
        const theme_parse_result reread = parse_theme(serialise_theme(switched));
        REQUIRE(reread.ok());
        CHECK_FALSE(reread.value == switched);
        CHECK(reread.value == value);
    }

    TEST_CASE("serialise_theme - writes whole numbers as integers and fractions as their shortest spelling") {
        theme value = *find_builtin_theme("Autumn");
        value.fonts.size = 13.5f;
        const std::string text = serialise_theme(value);
        CHECK(text.ends_with("\n"));
        CHECK(text.find("\"size\": 13.5") != std::string::npos);
        CHECK(text.find("\"rounding\": 5") != std::string::npos);
        CHECK(text.find("\"angle\": 90") != std::string::npos);
        // 0.45 as written, not the f64 widening of the f32 0.45 (0.44999998807907104).
        CHECK(text.find("0.45") != std::string::npos);
        CHECK(text.find("0.449999") == std::string::npos);
        CHECK(text.find("\"grid\": \"#ffbe8c0f\"") != std::string::npos);

        const core::json::document document = theme_to_json(*find_builtin_theme("Midnight"));
        const core::json::value root = document.root();
        CHECK(root["schema_version"].as_i64() == 1);
        // A flat fill is a colour; the status fill stays an object for its text.
        CHECK(root["chrome"]["title"].as_string() == "#121418");
        CHECK(root["chrome"]["status"]["flat"].as_string() == "#2f4b7f");
        CHECK(root["chrome"]["status"]["text"].as_string() == "#eef3fd");
        CHECK(root["colours"].size() == 31);
        CHECK(root["metrics"]["density"].as_string() == "comfortable");
    }

    TEST_CASE("theme_to_json - a number that is not finite is written as null and refused on reading") {
        theme value = midnight();
        value.name = "Broken Numbers";
        value.fonts.size = std::numeric_limits<f32>::quiet_NaN();
        value.chrome.title = gradient(
          theme_fill_kind::LINEAR,
          {{colour("#000000"), 0.0f}, {colour("#000000"), std::numeric_limits<f32>::infinity()}}
        );
        CHECK(has_problem(validate_theme(value), theme_rule::FONTS, "fonts.size"));
        CHECK(has_problem(validate_theme(value), theme_rule::GRADIENT, "chrome.title.linear.stops[1]"));
        const core::json::document document = theme_to_json(value);
        CHECK(document.root()["fonts"]["size"].is_null());
        CHECK(document.root()["chrome"]["title"]["linear"]["stops"][1][1].is_null());
        const theme_parse_result parsed = parse_theme(serialise_theme(value));
        CHECK(has_problem(parsed.problems, theme_rule::DOCUMENT, "fonts.size"));
        CHECK(has_problem(parsed.problems, theme_rule::DOCUMENT, "chrome.title.linear.stops[1]"));
    }

    /*-------------------------------------------------------------------*/
    // The other rules

    TEST_CASE("validate_theme - the name rules") {
        theme value = midnight();
        const auto name_problem = [&value](std::string name) {
            value.name = std::move(name);
            return has_problem(validate_theme(value), theme_rule::NAME, "name");
        };
        CHECK(name_problem(""));
        CHECK(name_problem(" Leading"));
        CHECK(name_problem("Trailing "));
        CHECK(name_problem("Tab\tinside"));
        CHECK(name_problem(std::string(MAX_THEME_NAME_LENGTH + 1, 'x')));
        CHECK(name_problem("\xC3\x28 not UTF-8"));
        CHECK_FALSE(name_problem(std::string(MAX_THEME_NAME_LENGTH, 'x')));
        CHECK_FALSE(name_problem("Caf\xC3\xA9 Noir"));
        CHECK_FALSE(name_problem("A"));
    }

    TEST_CASE("validate_theme - fonts, metrics and gradient geometry") {
        theme value = midnight();
        value.fonts.ui = "  ";
        value.fonts.mono = "";
        value.fonts.size = 7.5f;
        value.metrics.rounding = -1.0f;
        value.chrome.title = gradient(
          theme_fill_kind::LINEAR,
          {{colour("#000000"), 0.5f}, {colour("#000000"), 0.25f}, {colour("#000000"), 1.5f}}
        );
        value.chrome.viewportBackdrop = gradient(
          theme_fill_kind::RADIAL,
          {{colour("#000000"), 0.0f}, {colour("#000000"), 0.0f}}
        );
        value.chrome.viewportBackdrop.centre = math::vec2(1.25f, 0.5f);
        const std::vector<theme_problem> problems = validate_theme(value);
        CHECK(has_problem(problems, theme_rule::FONTS, "fonts.ui"));
        CHECK(has_problem(problems, theme_rule::FONTS, "fonts.mono"));
        CHECK(has_problem(problems, theme_rule::FONTS, "fonts.size"));
        CHECK(has_problem(problems, theme_rule::METRICS, "metrics.rounding"));
        CHECK(has_problem(problems, theme_rule::GRADIENT, "chrome.title.linear.stops[1]"));
        CHECK(has_problem(problems, theme_rule::GRADIENT, "chrome.title.linear.stops[2]"));
        CHECK(has_problem(problems, theme_rule::GRADIENT, "chrome.viewportBackdrop.radial.centre"));
        // Equal neighbouring positions are a hard edge, which is allowed.
        CHECK_FALSE(has_problem(problems, theme_rule::GRADIENT, "chrome.viewportBackdrop.radial.stops[1]"));
        CHECK_MESSAGE(problems.size() == 7, describe(problems));

        value = midnight();
        value.fonts.size = MAX_FONT_SIZE;
        value.metrics.rounding = MAX_ROUNDING;
        CHECK(validate_theme(value).empty());
        value.fonts.size = MAX_FONT_SIZE + 0.5f;
        value.metrics.rounding = MAX_ROUNDING + 0.5f;
        CHECK(validate_theme(value).size() == 2);
    }

    /*-------------------------------------------------------------------*/
    // Built-ins and file names

    TEST_CASE("find_builtin_theme - finds the built-ins without letter case and nothing else") {
        CHECK(find_builtin_theme("Deep Ocean") == &builtin_themes()[2]);
        CHECK(find_builtin_theme("HIGH CONTRAST") == &builtin_themes()[5]);
        CHECK(find_builtin_theme("dark") == nullptr);
        CHECK(find_builtin_theme("") == nullptr);
        CHECK(find_builtin_theme("Deep  Ocean") == nullptr);
    }

    TEST_CASE("theme_file_name - a portable file name from any theme name") {
        CHECK(theme_file_name("Deep Ocean") == "deep-ocean.conjure-theme.json");
        CHECK(theme_file_name("  My   Theme!! ") == "my-theme.conjure-theme.json");
        CHECK(theme_file_name("a--b__c") == "a-b-c.conjure-theme.json");
        CHECK(theme_file_name("Caf\xC3\xA9 Noir") == "caf-noir.conjure-theme.json");
        CHECK(theme_file_name("\xE5\xA4\x9C") == "theme.conjure-theme.json");
        CHECK(theme_file_name("") == "theme.conjure-theme.json");
        CHECK(theme_file_name("CON") == "con-theme.conjure-theme.json");
        CHECK(theme_file_name("lpt1") == "lpt1-theme.conjure-theme.json");
        const std::string longName = theme_file_name(std::string(60, 'a') + " b");
        CHECK(longName == std::string(48, 'a') + ".conjure-theme.json");
        // A cut never leaves a trailing dash.
        CHECK(theme_file_name(std::string(47, 'a') + " bcd") == std::string(47, 'a') + ".conjure-theme.json");
    }

    TEST_CASE("mix_theme_colours - interpolates each component in sRGB and clamps the amount") {
        const theme_colour black = colour("#000000");
        const theme_colour white = colour("#ffffff80");
        CHECK(mix_theme_colours(black, white, 0.0f) == black);
        CHECK(mix_theme_colours(black, white, 1.0f) == white);
        CHECK(mix_theme_colours(black, white, 0.5f) == colour("#808080c0"));
        CHECK(mix_theme_colours(black, white, -3.0f) == black);
        CHECK(mix_theme_colours(black, white, 7.0f) == white);
        CHECK(mix_theme_colours(black, white, std::numeric_limits<f32>::quiet_NaN()) == black);
    }

    TEST_CASE("readable_mix - mixes as far as the text keeps the contrast the theme rules ask for") {
        // High contrast's head towards its yellow selection under white text.
        const theme_colour head = colour("#0d0d0d");
        const theme_colour yellow = colour("#ffe100");
        const theme_colour white = colour("#ffffff");
        CHECK(readable_mix(head, yellow, 0.4f, white) == mix_theme_colours(head, yellow, 0.4f));
        const theme_colour limited = readable_mix(head, yellow, 0.7f, white);
        CHECK(theme_contrast_ratio(white, limited) >= MIN_TEXT_CONTRAST);
        CHECK(theme_contrast_ratio(white, mix_theme_colours(head, yellow, 0.7f)) < MIN_TEXT_CONTRAST);
        // The largest step that reads: one step further would not.
        bool found = false;
        for (u32 step = READABLE_MIX_STEPS; step > 0; --step) {
            const f32 amount = 0.7f * static_cast<f32>(step) / static_cast<f32>(READABLE_MIX_STEPS);
            if (mix_theme_colours(head, yellow, amount) == limited) {
                found = true;
                const f32 further = 0.7f * static_cast<f32>(step + 1) / static_cast<f32>(READABLE_MIX_STEPS);
                CHECK(theme_contrast_ratio(white, mix_theme_colours(head, yellow, further)) < MIN_TEXT_CONTRAST);
                break;
            }
        }
        CHECK(found);
        // When no step reads, the one that reads best: the full amount here, the start colour below.
        CHECK(readable_mix(white, colour("#e0e0e0"), 1.0f, white) == colour("#e0e0e0"));
        CHECK(readable_mix(colour("#f0f0f0"), white, 1.0f, white) == colour("#f0f0f0"));
        CHECK(readable_mix(head, yellow, std::numeric_limits<f32>::quiet_NaN(), white) == head);
    }

    TEST_CASE("readable_mix - takes a minimum of its own, and dims a colour towards a background it is read on") {
        // Midnight's faint (3.57:1) moved towards its panel and read on that panel. (The kit's disabled text is not
        // this: it holds faint's contrast class on five surfaces, and in Midnight stays faint.)
        const theme_colour faint = colour("#6f7682");
        const theme_colour panel = colour("#1d2026");
        // At the body-text minimum no step reads, so the start reads best and stays.
        CHECK(readable_mix(faint, panel, 1.0f, panel) == faint);
        CHECK(readable_mix(faint, panel, 1.0f, panel, MIN_TEXT_CONTRAST) == faint);
        // At the hints' 3:1 it dims as far as that holds, and one step further would not.
        const theme_colour dimmed = readable_mix(faint, panel, 1.0f, panel, MIN_FAINT_CONTRAST);
        CHECK(dimmed != faint);
        CHECK(theme_contrast_ratio(dimmed, panel) >= MIN_FAINT_CONTRAST);
        CHECK(theme_contrast_ratio(dimmed, panel) < theme_contrast_ratio(faint, panel));
        bool found = false;
        for (u32 step = READABLE_MIX_STEPS; step > 0; --step) {
            const f32 amount = static_cast<f32>(step) / static_cast<f32>(READABLE_MIX_STEPS);
            if (mix_theme_colours(faint, panel, amount) == dimmed) {
                found = true;
                const f32 further = static_cast<f32>(step + 1) / static_cast<f32>(READABLE_MIX_STEPS);
                CHECK(theme_contrast_ratio(mix_theme_colours(faint, panel, further), panel) < MIN_FAINT_CONTRAST);
                break;
            }
        }
        CHECK(found);
        // A minimum of 1 holds everywhere: the full amount.
        CHECK(readable_mix(faint, panel, 1.0f, panel, 1.0) == panel);
    }

    TEST_CASE("theme_colour_difference - CIEDE2000 between two colours, the DISTINCTION rule's measure") {
        const theme_colour black = colour("#000000");
        const theme_colour white = colour("#ffffff");
        CHECK(theme_colour_difference(black, black) == 0.0);
        CHECK(theme_colour_difference(black, white) == doctest::Approx(100.0).epsilon(0.001));
        CHECK(theme_colour_difference(white, colour("#ffffff00")) == 0.0);
        const theme_colour yellow = colour("#ffe100");
        const theme_colour paler = colour("#ffed66");
        CHECK(theme_colour_difference(yellow, paler) == theme_colour_difference(paler, yellow));
        CHECK(theme_colour_difference(yellow, paler) > 0.0);
        // validate_theme accepts Midnight, so its state colours lie at least MIN_STATE_COLOUR_DIFFERENCE apart by
        // this measure; moving play onto accent breaks the rule as the measure falls below it.
        const theme &value = midnight();
        CHECK(theme_colour_difference(value.colours.accent, value.colours.play) >= MIN_STATE_COLOUR_DIFFERENCE);
        // The two persist colours the lightness tests use: 10.8 and 37.8 from Midnight's accent.
        const theme_colour &accent = value.colours.accent;
        CHECK(theme_colour_difference(accent, colour("#2f6fe0")) == doctest::Approx(10.803).epsilon(1e-4));
        CHECK(theme_colour_difference(accent, colour("#d0607a")) == doctest::Approx(37.819).epsilon(1e-4));
        theme close = value;
        close.colours.play = mix_theme_colours(value.colours.accent, value.colours.play, 0.1f);
        CHECK(theme_colour_difference(close.colours.accent, close.colours.play) < MIN_STATE_COLOUR_DIFFERENCE);
        CHECK(has_problem(validate_theme(close), theme_rule::DISTINCTION, "colours.play"));
    }

    TEST_CASE("derive_theme_roles - the optional roles from a theme's own colours") {
        const theme &value = midnight();
        const theme_derived_roles derived = derive_theme_roles(value);
        CHECK(derived.prefabSoft == mix_theme_colours(value.colours.panel, value.colours.prefab, PREFAB_SOFT_MIX));
        CHECK(derived.prefabLine == mix_theme_colours(value.colours.panel, value.colours.prefab, PREFAB_LINE_MIX));
        theme_colour overlay = value.colours.sunken;
        overlay.a = 217;    // 0.85 x 255, rounded
        CHECK(derived.overlay == overlay);
        CHECK(derived.frame == value.colours.muted);
        CHECK(derived.statusDim.is_opaque());
        CHECK(derived.statusDim ==
          mix_theme_colours(value.chrome.statusText, value.chrome.status.colour, STATUS_DIM_MIX));
        // Every built-in's derived values pass the rules of the roles they stand in for.
        for (const theme &builtin : builtin_themes()) {
            CAPTURE(builtin.name);
            const theme_derived_roles roles = derive_theme_roles(builtin);
            CHECK(theme_contrast_ratio(builtin.colours.strong, roles.prefabSoft) >= MIN_TEXT_CONTRAST);
            theme copy = builtin;
            copy.colours.prefabSoft = roles.prefabSoft;
            copy.colours.statusDim = roles.statusDim;
            CHECK(problems_at(validate_theme(copy), theme_rule::CONTRAST, "colours.statusDim").empty());
        }
    }

    TEST_CASE("derive_theme_roles - a gradient's mean colour, and a mix that would break a rule pulled back") {
        theme value = midnight();
        value.chrome.status = theme_fill{};
        value.chrome.status.kind = theme_fill_kind::LINEAR;
        value.chrome.status.stops = {{colour("#000000"), 0.0f}, {colour("#202020"), 1.0f}};
        value.chrome.statusText = colour("#ffffff");
        const theme_derived_roles derived = derive_theme_roles(value);
        CHECK(derived.statusDim == mix_theme_colours(colour("#ffffff"), colour("#101010"), STATUS_DIM_MIX));

        // A gradient where the whole mix towards the mean breaks the 3:1 rule on one stop only: it reads on the first
        // stop and on the mean, so measuring either alone (or the best stop) would keep it. The mix is pulled back to
        // the largest step that reads on every stop.
        const theme_colour dark = colour("#000000");
        const theme_colour grey = colour("#8a8a8a");
        const theme_colour white = colour("#ffffff");
        const theme_colour mean = colour("#454545");
        value.chrome.status = theme_fill{};
        value.chrome.status.kind = theme_fill_kind::LINEAR;
        value.chrome.status.stops = {{dark, 0.0f}, {grey, 1.0f}};
        value.chrome.statusText = white;
        const theme_colour whole = mix_theme_colours(white, mean, STATUS_DIM_MIX);
        REQUIRE(theme_contrast_ratio(whole, dark) >= MIN_FAINT_CONTRAST);
        REQUIRE(theme_contrast_ratio(whole, mean) >= MIN_FAINT_CONTRAST);
        REQUIRE(theme_contrast_ratio(whole, grey) < MIN_FAINT_CONTRAST);
        const theme_colour pulled = derive_theme_roles(value).statusDim;
        CHECK(pulled != whole);
        CHECK(pulled.is_opaque());
        CHECK(theme_contrast_ratio(pulled, dark) >= MIN_FAINT_CONTRAST);
        CHECK(theme_contrast_ratio(pulled, grey) >= MIN_FAINT_CONTRAST);
        bool found = false;
        for (u32 step = READABLE_MIX_STEPS; step > 0; --step) {
            const f32 amount = STATUS_DIM_MIX * static_cast<f32>(step) / static_cast<f32>(READABLE_MIX_STEPS);
            if (mix_theme_colours(white, mean, amount) == pulled) {
                CAPTURE(step);
                found = true;
                // The step taken is a real pull-back towards the text, and one step further breaks the rule on grey.
                CHECK(step < READABLE_MIX_STEPS);
                const f32 further = STATUS_DIM_MIX * static_cast<f32>(step + 1) / static_cast<f32>(READABLE_MIX_STEPS);
                CHECK(theme_contrast_ratio(mix_theme_colours(white, mean, further), grey) < MIN_FAINT_CONTRAST);
                break;
            }
        }
        CHECK(found);

        // A status text that misses the 3:1 rule on the fill already: every mix towards the fill reads worse, so the
        // text itself is kept, the step that reads best.
        value.chrome.status = theme_fill{};
        value.chrome.status.colour = colour("#595959");
        value.chrome.statusText = colour("#000000");
        REQUIRE(theme_contrast_ratio(colour("#000000"), colour("#595959")) < MIN_FAINT_CONTRAST);
        CHECK(derive_theme_roles(value).statusDim == colour("#000000"));

        // A strong colour close to the panel: prefabSoft stays as near the panel as the 4.5:1 rule needs.
        value = midnight();
        value.colours.strong = colour("#8a8f99");
        value.colours.prefab = colour("#ffffff");
        const theme_derived_roles readable = derive_theme_roles(value);
        CHECK(theme_contrast_ratio(value.colours.strong, readable.prefabSoft) >= MIN_TEXT_CONTRAST);
        CHECK(readable.prefabSoft != mix_theme_colours(value.colours.panel, value.colours.prefab, PREFAB_SOFT_MIX));
    }

    TEST_CASE("parse_theme - a file without the optional roles gets them derived, and writing keeps them") {
        const theme_parse_result parsed = parse_theme(
          R"({"name": "Old", "colours": {"panel": "#202020", "prefab": "#40c0ff", "muted": "#a0a0a0"}})"
        );
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        const theme_derived_roles derived = derive_theme_roles(parsed.value);
        CHECK(parsed.value.colours.prefabSoft == derived.prefabSoft);
        CHECK(parsed.value.colours.prefabLine == derived.prefabLine);
        CHECK(parsed.value.colours.frame == colour("#a0a0a0"));
        CHECK(parsed.value.colours.overlay == derived.overlay);
        // serialise_theme writes the derived values, so the saved file holds them and reads back the same.
        const std::string text = serialise_theme(parsed.value);
        CHECK(text.find("\"prefabSoft\"") != std::string::npos);
        const theme_parse_result again = parse_theme(text);
        REQUIRE_MESSAGE(again.ok(), describe(again.problems));
        CHECK(again.value == parsed.value);

        // A file that gives one optional role keeps it; the others are still derived.
        const theme_parse_result partial = parse_theme(
          R"({"name": "Partial", "colours": {"frame": "#123456", "overlay": "#00000080"}})"
        );
        REQUIRE_MESSAGE(partial.ok(), describe(partial.problems));
        CHECK(partial.value.colours.frame == colour("#123456"));
        CHECK(partial.value.colours.overlay == colour("#00000080"));
        CHECK(partial.value.colours.prefabSoft == derive_theme_roles(partial.value).prefabSoft);
    }

    TEST_CASE("parse_theme - a Scene selection outline defaults to the file's warning and can be set separately") {
        const theme_parse_result older = parse_theme(R"({"name":"Older","colours":{"warning":"#feba67"}})");
        REQUIRE_MESSAGE(older.ok(), describe(older.problems));
        const core::json::document saved = theme_to_json(older.value);
        const core::json::value outline = saved.root()["colours"]["selectionOutline"];
        REQUIRE(outline.is_string());
        CHECK(outline.as_string() == "#feba67");

        const theme_parse_result custom = parse_theme(
          R"({"name":"Custom","colours":{"warning":"#feba67","selectionOutline":"#ffffff"}})"
        );
        REQUIRE_MESSAGE(custom.ok(), describe(custom.problems));
        const core::json::document written = theme_to_json(custom.value);
        CHECK(written.root()["colours"]["selectionOutline"].as_string() == "#ffffff");
        CHECK(written.root()["colours"]["warning"].as_string() == "#feba67");
        const theme_parse_result again = parse_theme(serialise_theme(custom.value));
        REQUIRE_MESSAGE(again.ok(), describe(again.problems));
        CHECK(again.value == custom.value);
    }

    TEST_CASE("validate_theme - strong on prefabSoft and statusDim on the status fill") {
        SUBCASE("strong needs 4.5:1 on the prefab banner") {
            theme value = midnight();
            value.colours.prefabSoft = colour("#b0b4bb");
            const std::vector<theme_problem> contrast =
              problems_at(validate_theme(value), theme_rule::CONTRAST, "colours.strong");
            REQUIRE(contrast.size() == 1);
            CHECK(contrast.front().message.find("colours.prefabSoft") != std::string::npos);
        }
        SUBCASE("statusDim needs 3:1 on every colour of the status fill and must be opaque") {
            theme value = midnight();
            value.colours.statusDim = colour("#3a5a90");
            std::vector<theme_problem> contrast =
              problems_at(validate_theme(value), theme_rule::CONTRAST, "colours.statusDim");
            REQUIRE(contrast.size() == 1);
            CHECK(contrast.front().message.find("chrome.status.flat") != std::string::npos);
            value.chrome.status = theme_fill{};
            value.chrome.status.kind = theme_fill_kind::RADIAL;
            value.chrome.status.stops = {{colour("#2f4b7f"), 0.0f}, {colour("#c4d5f5"), 1.0f}};
            value.colours.statusDim = colour("#ffffff");
            contrast = problems_at(validate_theme(value), theme_rule::CONTRAST, "colours.statusDim");
            REQUIRE(contrast.size() == 1);
            CHECK(contrast.front().message.find("chrome.status.radial.stops[1]") != std::string::npos);
            value = midnight();
            value.colours.statusDim = colour("#c4d5f580");
            CHECK(problems_at(validate_theme(value), theme_rule::ALPHA, "colours.statusDim").size() == 1);
        }
        SUBCASE("overlay, prefabLine and frame have no rule and may be translucent") {
            theme value = midnight();
            value.colours.overlay = colour("#00000010");
            value.colours.prefabLine = colour("#ffffff20");
            value.colours.frame = colour("#ff00ff30");
            CHECK(validate_theme(value).empty());
        }
    }
}
