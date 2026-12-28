#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"

#include "editor/ui/display_text.h"
#include "editor/ui/path_text.h"

#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"

#include <algorithm>
#include <array>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

// editor/ui/display_text.h (04b 3.16.12): the private header that words what the editor shows, the names people see
// (a component's title, a field's label), a value in short, a guid shortened and a path shown in a width. The Persist
// panel and the hierarchy are its first users.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

TEST_SUITE("editor/ui/display_text") {

    TEST_CASE("display_text - sentence_words reads an identifier in sentence case, acronyms in capitals") {
        CHECK(display::sentence_words("position") == "Position");
        CHECK(display::sentence_words("fieldOfView") == "Field of view");
        CHECK(display::sentence_words("uvRect") == "UV rect");
        CHECK(display::sentence_words("WORLD_SPACE") == "World space");
        CHECK(display::sentence_words("HDRColour") == "HDR colour");
        CHECK(display::sentence_words("isMain") == "Is main");
        CHECK(display::sentence_words("local_transform") == "Local transform");
        CHECK(display::sentence_words("castsShadows2") == "Casts shadows2");
        CHECK(display::sentence_words("ai-port") == "AI port");
        CHECK(display::sentence_words("x") == "X");
        // Nothing to read: no word.
        CHECK(display::sentence_words("").empty());
        CHECK(display::sentence_words("__").empty());
        CHECK(display::sentence_words("._ -").empty());
    }

    TEST_CASE("display_text - #469 time_ago says how long ago in the largest whole unit, one of them in the singular") {
        struct time_case {
            i64 seconds = 0;
            std::string_view text = {};
        };
        constexpr i64 HOUR = 3600;
        constexpr i64 DAY = 24 * HOUR;
        constexpr i64 NOW = 1800000000;
        for (const time_case &sample : std::to_array<time_case>({
          {0, "just now"},
          {59, "just now"},
          {60, "1 minute ago"},
          {4 * 60 + 59, "4 minutes ago"},
          {HOUR - 1, "59 minutes ago"},
          {HOUR, "1 hour ago"},
          {DAY - 1, "23 hours ago"},
          {DAY, "1 day ago"},
          {3 * DAY, "3 days ago"},
          {7 * DAY, "1 week ago"},
          {29 * DAY, "4 weeks ago"},
          {30 * DAY, "1 month ago"},
          {364 * DAY, "12 months ago"},
          {365 * DAY, "1 year ago"},
          {800 * DAY, "2 years ago"},
          {NOW, "57 years ago"},
          // A clock that was put back, or a time nobody could have written.
          {-1, "just now"},
          {-3 * DAY, "just now"},
        })) {
            CAPTURE(sample.seconds);
            CHECK(display::time_ago(NOW - sample.seconds, NOW) == sample.text);
        }
        CHECK(display::time_ago(std::numeric_limits<i64>::max(), NOW) == "just now");
    }

    TEST_CASE("regression - real-window v13-4: a unit symbol in a name keeps its case, Project Settings' Fixed Hz") {
        // The real window: Project Settings read "Fixed hz" for time.fixed_hz. A unit symbol is written as the symbol
        // is, wherever it stands in the name, first too; the other words keep sentence case.
        CHECK(display::field_title("fixed_hz") == "Fixed Hz");
        CHECK(display::sentence_words("sampleRateHz") == "Sample rate Hz");
        CHECK(display::sentence_words("hz_cap") == "Hz cap");
        CHECK(display::sentence_words("FILTER_KHZ") == "Filter kHz");
        CHECK(display::sentence_words("clock_mhz") == "Clock MHz");
        CHECK(display::sentence_words("ghz") == "GHz");
        // Only a whole word: a word that holds the letters stays a word.
        CHECK(display::sentence_words("hzone") == "Hzone");
        CHECK(display::sentence_words("width_px") == "Width px");
    }

    TEST_CASE("sentence_words - the rendering acronyms keep their capitals") {
        // The rendering settings' fields and enumerators, as the Project Settings window's Defaults rows and the
        // Inspector show them: an acronym reads in capitals wherever it stands, first or not, in camelCase or in upper
        // case.
        constexpr std::array<std::pair<std::string_view, std::string_view>, 12> NAMES = {{
            {"manualEv100", "Manual EV100"},
            {"minEv100", "Min EV100"},
            {"msaaSampleCount", "MSAA sample count"},
            {"fxaaSubpixel", "FXAA subpixel"},
            {"FXAA", "FXAA"},
            {"pcfRadiusTexels", "PCF radius texels"},
            {"ACES_FITTED", "ACES fitted"},
            {"PCSS", "PCSS"},
            {"AGX", "AGX"},
            {"agxLook", "AGX look"},
            {"ssao", "SSAO"},
            {"post_process", "Post process"},
        }};
        for (const auto &[identifier, expected] : NAMES) {
            CAPTURE(identifier);
            CHECK(display::sentence_words(identifier) == expected);
        }
        // Only a whole word: a word that merely holds the letters stays a word.
        CHECK(display::sentence_words("acesses") == "Acesses");
        CHECK(display::sentence_words("ev1000") == "Ev1000");
        CHECK(display::sentence_words("pcfx") == "Pcfx");
        // The list is lower case and sorted, as is_acronym's readers expect to find it.
        CHECK(std::is_sorted(display::detail::ACRONYMS.begin(), display::detail::ACRONYMS.end()));
        for (const std::string_view acronym : display::detail::ACRONYMS) {
            CAPTURE(acronym);
            CHECK(std::none_of(acronym.begin(), acronym.end(), [](char c) {
                return c >= 'A' && c <= 'Z';
            }));
        }
    }

    TEST_CASE("display_text - component_title gives the inspector's section title, script_title a class's name") {
        CHECK(display::component_title("conjure.scene.local_transform") == "Transform");
        CHECK(display::component_title("conjure.renderer.sprite") == "Sprite");
        CHECK(display::component_title("conjure.scripting.script_component") == "Script");
        CHECK(display::component_title("conjure.physics.rigid_body") == "Rigid body");
        CHECK(display::component_title("conjure.scene.world_transform") == "World transform");
        CHECK(display::component_title("mygame.camera") == "Camera");
        CHECK(display::component_title("plain") == "Plain");
        // Only a suffix after a name goes.
        CHECK(display::component_title("x._component") == "Component");
        CHECK(display::component_title("").empty());
        CHECK(display::component_name("conjure.scene.local_transform") == "local_transform");
        CHECK(display::component_name("ends.with.").empty());
        CHECK(display::script_title("Game.CellBehaviour") == "CellBehaviour");
        CHECK(display::script_title("Solo") == "Solo");
        CHECK(display::script_title("").empty());
    }

    TEST_CASE("display_text - asset_type_title and asset_status_title name an asset's type and status as people do") {
        // The Assets panel's Type column: a registered type's own name in sentence words, never its id.
        CHECK(display::asset_type_title("conjure.renderer.material") == "Material");
        CHECK(display::asset_type_title("conjure.renderer.texture") == "Texture");
        CHECK(display::asset_type_title("conjure.scene.scene") == "Scene");
        CHECK(display::asset_type_title("conjure.scene.prefab") == "Prefab");
        CHECK(display::asset_type_title("conjure.renderer.environment") == "Environment");
        // A clip alone could be any kind: the audio module's reads "Audio clip".
        CHECK(display::asset_type_title("conjure.audio.clip") == "Audio clip");
        CHECK(display::asset_type_title("mygame.audio.clip") == "Clip");
        // A script is a script to its maker, and the generated UI code's list has the name the UI goes by.
        CHECK(display::asset_type_title("conjure.scripting.script_source") == "Script");
        CHECK(display::asset_type_title("conjure.ui.contracts_manifest") == "UI contracts");
        // An importer's id (an asset whose type is not registered) reads the same way.
        CHECK(display::asset_type_title("conjure.texture_importer") == "Texture importer");
        CHECK(display::asset_type_title("plain") == "Plain");
        CHECK(display::asset_type_title("").empty());
        // The Status column: OK as it is, the others in sentence words, UUID in capitals.
        CHECK(display::asset_status_title("OK") == "OK");
        CHECK(display::asset_status_title("MISSING_SOURCE") == "Missing source");
        CHECK(display::asset_status_title("META_INVALID") == "Meta invalid");
        CHECK(display::asset_status_title("DUPLICATE_UUID") == "Duplicate UUID");
        CHECK(display::asset_status_title("IMPORT_FAILED") == "Import failed");
        CHECK(display::asset_status_title("NO_IMPORTER") == "No importer");
        CHECK(display::asset_status_title("CYCLIC_DEPENDENCY") == "Cyclic dependency");
        CHECK(display::asset_status_title("").empty());
        CHECK(display::sentence_words("assetUuid") == "Asset UUID");
    }

    TEST_CASE("display_text - noun_for and append_count word a count as people read it, never with (s)") {
        CHECK(display::noun_for(1, "agent", "agents") == "agent");
        CHECK(display::noun_for(0, "agent", "agents") == "agents");
        CHECK(display::noun_for(2, "agent", "agents") == "agents");
        CHECK(display::noun_for(11, "entry", "entries") == "entries");
        CHECK(display::noun_for(~u64{0}, "byte", "bytes") == "bytes");
        static_assert(display::noun_for(1, "a", "b") == "a", "noun_for is constexpr");
        std::string text = "Running, ";
        display::append_count(text, 1, "agent", "agents");
        text += ", ";
        display::append_count(text, 2, "connection", "connections");
        CHECK(text == "Running, 1 agent, 2 connections");
        text.clear();
        display::append_count(text, 0, "agent", "agents");
        CHECK(text == "0 agents");
        text.clear();
        display::append_count(text, 18446744073709551615ull, "byte", "bytes");
        CHECK(text == "18446744073709551615 bytes");
        // A text rebuilt each frame into the memory it holds allocates nothing once that memory suffices.
        text.reserve(64);
        text.clear();
        CONJURE_CHECK_NO_ALLOCATIONS(display::append_count(text, 3, "connection", "connections"));
        CHECK(text == "3 connections");
    }

    TEST_CASE("display_text - field_title and path_title give the row labels, an index kept in brackets") {
        CHECK(display::field_title("position") == "Position");
        CHECK(display::path_title("position") == "Position");
        CHECK(display::path_title("uvRect") == "UV rect");
        CHECK(display::path_title("materials[2].tint") == "Materials [2] > Tint");
        CHECK(display::path_title("[3]") == "[3]");
        CHECK(display::path_title("a..b") == "A > B");
        CHECK(display::path_title("").empty());
    }

    TEST_CASE("display_text - short_guid keeps a guid's first group and the ellipsis, names_colour the colour rule") {
        CHECK(display::short_guid("992d13ba-ae68-543d-9022-dcd65e29b0aa") == "992d13ba\xE2\x80\xA6");
        CHECK(display::short_guid("992d13ba") == "992d13ba");
        CHECK(display::short_guid("abc") == "abc");
        CHECK(display::short_guid("").empty());
        CHECK(display::names_colour("colour"));
        CHECK(display::names_colour("baseColor"));
        CHECK(display::names_colour("tint"));
        CHECK(display::names_colour("edgeTint"));
        CHECK(display::names_colour("Colour"));
        CHECK_FALSE(display::names_colour("position"));
        CHECK_FALSE(display::names_colour("collar"));
        CHECK_FALSE(display::names_colour(""));
    }

    TEST_CASE("display_text - short_guid of a uuid writes the same text into a buffer, allocating nothing") {
        // What the hierarchy names an unnamed entity by every frame: short_guid's text, without a std::string.
        for (const std::string_view text : {
                 std::string_view("992d13ba-ae68-543d-9022-dcd65e29b0aa"),
                 std::string_view("00000000-0000-0000-0000-000000000001"),
                 std::string_view("ffffffff-ffff-4fff-bfff-ffffffffffff"),
                 std::string_view("0a1b2c3d-0000-0000-0000-000000000000"),
             }) {
            CAPTURE(text);
            const core::uuid guid = *core::uuid::parse(text);
            std::array<char, display::SHORT_GUID_TEXT> buffer = {};
            std::string_view written = {};
            CONJURE_CHECK_NO_ALLOCATIONS(written = display::short_guid(buffer, guid));
            CHECK(written == display::short_guid(guid.to_string()));
            CHECK(written.data() == buffer.data());
            CHECK(written.size() == display::SHORT_GUID_TEXT);
        }
    }

    TEST_CASE("display_text - value_text writes numbers shortest, a whole number without a point, never JSON") {
        const core::json::document values = core::json::object({
          {"three", 3},
          {"half", 1.5},
          {"zero", 0.0},
          {"negativeZero", -0.0},
          {"widened", static_cast<f64>(0.2f)},
          {"huge", 1e300},
          {"negative", -5},
          {"most", std::numeric_limits<u64>::max()},
          {"yes", true},
          {"no", false},
          {"nothing", nullptr},
          {"text", "Player"},
          {"space", "WORLD_SPACE"},
          {"guid", "992d13ba-ae68-543d-9022-dcd65e29b0aa"},
          {"notGuid", "992d13ba"},
          {"vector", core::json::array({-1.25, -0.5, 0.0})},
          {"empty", core::json::array({})},
          {"nested", core::json::array({core::json::array({1})})},
          {"words", core::json::array({"A", "B"})},
          {"object", core::json::object({{"x", 1}})},
        });
        const core::json::value root = values.root();
        using display::value_form;
        CHECK(display::value_text(root["three"]) == "3");
        CHECK(display::value_text(root["half"]) == "1.5");
        CHECK(display::value_text(root["zero"]) == "0");
        CHECK(display::value_text(root["negativeZero"]) == "0");
        // An f32's widened double: in full as a double, shortest as a single.
        CHECK(display::value_text(root["widened"]) == "0.20000000298023224");
        CHECK(display::value_text(root["widened"], value_form::SINGLE) == "0.2");
        // A number no single holds stays a double, even where singles are expected.
        CHECK(display::value_text(root["huge"], value_form::SINGLE) == "1e+300");
        CHECK(display::value_text(root["negative"]) == "-5");
        CHECK(display::value_text(root["most"]) == "18446744073709551615");
        CHECK(display::value_text(root["yes"]) == "true");
        CHECK(display::value_text(root["no"]) == "false");
        CHECK(display::value_text(root["nothing"]) == "none");
        CHECK(display::value_text(root["text"]) == "\"Player\"");
        CHECK(display::value_text(root["space"], value_form::ENUMERATION) == "World space");
        CHECK(display::value_text(root["guid"], value_form::REFERENCE) == "992d13ba\xE2\x80\xA6");
        CHECK(display::value_text(root["notGuid"], value_form::REFERENCE) == "\"992d13ba\"");
        CHECK(display::value_text(root["vector"], value_form::SINGLE) == "(-1.25, -0.5, 0)");
        CHECK(display::value_text(root["empty"]) == "()");
        CHECK(display::value_text(root["words"]) == "(\"A\", \"B\")");
        // No short form: an object, or a list holding a list.
        CHECK(display::value_text(root["nested"]).empty());
        CHECK(display::value_text(root["object"]).empty());
        CHECK(display::value_text(core::json::value()).empty());
    }

    TEST_CASE("regression - phase3a polish-4 value_text escapes a string's control characters, keeping one line") {
        const core::json::document values = core::json::object({
          {"lines", "Line one\nLine two"},
          {"tabbed", "a\tb\r"},
          {"bell", std::string("ring\x07") + std::string(1, '\x7f')},
          {"plain", "Cell (19)"},
        });
        const core::json::value root = values.root();
        CHECK(display::value_text(root["lines"]) == "\"Line one\\nLine two\"");
        CHECK(display::value_text(root["tabbed"]) == "\"a\\tb\\r\"");
        CHECK(display::value_text(root["bell"]) == "\"ring\\u0007\\u007f\"");
        CHECK(display::value_text(root["plain"]) == "\"Cell (19)\"");
        for (const char *name : {"lines", "tabbed", "bell"}) {
            CAPTURE(name);
            const std::string text = display::value_text(root[name]);
            CHECK(text.find('\n') == std::string::npos);
            CHECK(text.find('\t') == std::string::npos);
            CHECK(text.find('\r') == std::string::npos);
        }
    }

    TEST_CASE("regression - F759 a 0.7 colour channel rounds as the stored single for both JSON spellings") {
        // 0.7 as a double scales to exactly 178.5. The single lies just below the half and rounds to 178.
        constexpr f64 WIDENED = static_cast<f64>(0.7f);
        const core::json::document current = core::json::array({0.7, 0.7, 0.7, 0.7});
        const core::json::document legacy = core::json::array({WIDENED, WIDENED, WIDENED, WIDENED});
        REQUIRE(current.root()[0].as_f64() != legacy.root()[0].as_f64());
        CHECK(display::value_text(current.root(), display::value_form::COLOUR) == "#b2b2b2b2");
        CHECK(display::value_text(legacy.root(), display::value_form::COLOUR) == "#b2b2b2b2");
    }

    TEST_CASE("display_text - value_text writes a colour as #rrggbb, its alpha when not opaque, and cuts long text") {
        const core::json::document values = core::json::object({
          {"cream", core::json::array({1.0, 0.886, 0.722, 1.0})},
          {"translucent", core::json::array({1.0, 0.886, 0.722, 0.5})},
          {"rgb", core::json::array({0.0, 0.0, 1.0})},
          {"bright", core::json::array({1.5, 0.2, 0.2, 1.0})},
          {"pair", core::json::array({0.5, 0.5})},
          {"named", core::json::array({"a", "b", "c"})},
          {"long", std::string(100, 'a')},
          {"accents", "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9"},
        });
        const core::json::value root = values.root();
        using display::value_form;
        // The mockup's sprite colour.
        CHECK(display::value_text(root["cream"], value_form::COLOUR) == "#ffe2b8");
        CHECK(display::value_text(root["translucent"], value_form::COLOUR) == "#ffe2b880");
        CHECK(display::value_text(root["rgb"], value_form::COLOUR) == "#0000ff");
        // Not a colour of three or four channels in 0..1: the numbers, as singles.
        CHECK(display::value_text(root["bright"], value_form::COLOUR) == "(1.5, 0.2, 0.2, 1)");
        CHECK(display::value_text(root["pair"], value_form::COLOUR) == "(0.5, 0.5)");
        CHECK(display::value_text(root["named"], value_form::COLOUR) == "(\"a\", \"b\", \"c\")");
        // Cut at maxLength bytes, the ellipsis included, never inside a character; too short for it, nothing.
        CHECK(display::value_text(root["long"], value_form::PLAIN, 10) == "\"aaaaaa\xE2\x80\xA6");
        CHECK(display::value_text(root["long"]).size() <= display::VALUE_TEXT_LENGTH);
        CHECK(display::value_text(root["accents"], value_form::PLAIN, 9) == "\"\xC3\xA9\xC3\xA9\xE2\x80\xA6");
        CHECK(display::value_text(root["long"], value_form::PLAIN, 2).empty());
    }

    TEST_CASE("display_text - elide_path keeps the end of a path that tells it apart, the start giving way") {
        // MONO_SMALL is 11 px: 6.6 px a character.
        const kit::fixed_text_metrics metrics(0.6f, 1.0f);
        constexpr kit::type_role ROLE = kit::type_role::MONO_SMALL;
        const f32 cell = 11.0f * 0.6f;
        // Half a character more than the cells asked for, so a float's rounding never decides what fits.
        const auto cells = [cell](f32 count) {
            return cell * count + cell * 0.5f;
        };
        const std::string path = "A:/Users/jarod/Documents/build/lane_a4/t/grid_sweeper";
        const std::string ellipsis = "\xE2\x80\xA6";
        // Whole where it fits.
        CHECK(display::elide_path(path, cells(60.0f), ROLE, metrics) == path);
        // The head, the ellipsis and as many last folders as fit (30 characters: the head and 26 more).
        CHECK(display::elide_path(path, cells(30.0f), ROLE, metrics) == "A:/" + ellipsis + "/lane_a4/t/grid_sweeper");
        // Without the head where only the last name fits.
        CHECK(display::elide_path(path, cells(15.0f), ROLE, metrics) == ellipsis + "/grid_sweeper");
        // Then the end of the last name.
        CHECK(display::elide_path(path, cells(6.0f), ROLE, metrics) == ellipsis + "eeper");
        CHECK(display::elide_path(path, cells(1.0f), ROLE, metrics) == ellipsis);
        CHECK(display::elide_path(path, cell * 0.5f, ROLE, metrics).empty());
        CHECK(display::elide_path(path, 0.0f, ROLE, metrics).empty());
        // Backslashes separate too, and a path that starts at the root keeps its first folder.
        const std::string windows = "C:\\Projects\\Games\\Level";
        CHECK(display::elide_path(windows, cells(12.0f), ROLE, metrics) == "C:\\" + ellipsis + "\\Level");
        const std::string unix = "/home/user/projects/game";
        CHECK(display::elide_path(unix, cells(17.0f), ROLE, metrics) == "/home/" + ellipsis + "/game");
        // A name without separators gives way from its start; a character is never cut.
        CHECK(display::elide_path("grid_sweeper_level", cells(7.0f), ROLE, metrics) == ellipsis + "_level");
        const std::string accented = "A:/caf\xC3\xA9s";
        CHECK(display::elide_path(accented, cells(3.0f), ROLE, metrics) == ellipsis + "\xC3\xA9s");
        CHECK(display::elide_path("", 0.0f, ROLE, metrics).empty());
        CHECK(display::elide_path("", cells(1.0f), ROLE, metrics).empty());
    }
}
