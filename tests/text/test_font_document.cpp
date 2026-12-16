#include "conjure/testing/doctest.h"

#include "conjure/text/font_document.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

// font_document.h (docs/design/19_ui_system.md 12.1.2, 21.1): the font document's strict schema, its diagnostics
// (code, JSON pointer and line), the refusals of members a later version adds and of the render modes this build
// cannot render, and the canonical writer's byte-for-byte round trip.

using namespace conjure;
using namespace conjure::text;

namespace {
    // Every member this build reads, in canonical form, with an inactive raster and SDF block kept.
    constexpr std::string_view FULL_DOCUMENT = R"json({
  "format": "conjure.font",
  "version": 1,
  "name": "Inter",
  "faces": {
    "regular": "Inter-Regular.ttf"
  },
  "licence": {
    "type": "OFL-1.1",
    "file": "LICENSE.txt",
    "copyright": "Copyright (c) 2016 The Inter Project Authors (https://github.com/rsms/inter)",
    "notice": "Credit line\nsecond line"
  },
  "render": {
    "mode": "DYNAMIC",
    "hinting": "LIGHT",
    "subpixelBelowPx": 24,
    "dynamic": {},
    "raster": {
      "sizes": "AUTO",
      "scales": [0.667, 1, 1.333, 2],
      "antialias": true
    },
    "sdf": {
      "bakeEmPx": 48,
      "spreadPx": 6
    }
  },
  "glyphs": {
    "sets": ["LATIN_1", "GENERAL_PUNCTUATION"]
  },
  "atlas": {
    "pageSize": 1024,
    "paddingPx": 1,
    "maxPages": 16
  },
  "notes": "A \"quoted\" note\twith a tab"
}
)json";

    constexpr std::string_view MINIMAL_DOCUMENT = R"json({
  "format": "conjure.font",
  "version": 1,
  "faces": {
    "regular": "fonts/Body.ttf"
  }
}
)json";

    /// <summary>
    /// Parses text that must fail and returns its diagnostics; checks the error carries the first one's code.
    /// </summary>
    [[nodiscard]] std::vector<font_diagnostic> refusals(std::string_view text) {
        std::vector<font_diagnostic> diagnostics = {};
        const core::result<font_document> parsed = parse_font_document(text, "fonts/test.font.json", diagnostics);
        REQUIRE_FALSE(parsed.has_value());
        REQUIRE_FALSE(diagnostics.empty());
        CHECK(parsed.get_error().is(diagnostics.front().code));
        for (const font_diagnostic &diagnostic : diagnostics) {
            CHECK(diagnostic.file == "fonts/test.font.json");
        }
        return diagnostics;
    }

    /// <summary>
    /// The one diagnostic of a refused text.
    /// </summary>
    [[nodiscard]] font_diagnostic refusal(std::string_view text) {
        const std::vector<font_diagnostic> diagnostics = refusals(text);
        CHECK(diagnostics.size() == 1);
        return diagnostics.front();
    }

    /// <summary>
    /// A minimal document with 'members' (each line ending in a comma) placed after the faces.
    /// </summary>
    [[nodiscard]] std::string with_members(std::string_view members) {
        std::string text = "{\n  \"format\": \"conjure.font\",\n  \"version\": 1,\n";
        text += "  \"faces\": {\"regular\": \"Body.ttf\"},\n";
        text += members;
        text += "  \"notes\": \"\"\n}\n";
        return text;
    }
}

TEST_SUITE("text/font_document") {
    TEST_CASE("font_document - a canonical document round-trips byte for byte") {
        std::vector<font_diagnostic> diagnostics = {};
        core::result<font_document> parsed = parse_font_document(FULL_DOCUMENT, "inter.font.json", diagnostics);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(diagnostics.empty());
        CHECK(write_font_document(parsed.value()) == FULL_DOCUMENT);

        core::result<font_document> minimal = parse_font_document(MINIMAL_DOCUMENT, "body.font.json");
        CONJURE_REQUIRE_OK(minimal);
        CHECK(write_font_document(minimal.value()) == MINIMAL_DOCUMENT);
    }

    TEST_CASE("font_document - every member is read into the model") {
        core::result<font_document> parsed = parse_font_document(FULL_DOCUMENT, "inter.font.json");
        CONJURE_REQUIRE_OK(parsed);
        const font_document &document = parsed.value();
        CHECK(document.name == "Inter");
        CHECK(document.faces.regular == "Inter-Regular.ttf");
        REQUIRE(document.licence.has_value());
        CHECK(document.licence->type == font_licence_type::OFL_1_1);
        CHECK(document.licence->file == "LICENSE.txt");
        CHECK(document.licence->notice == "Credit line\nsecond line");
        REQUIRE(document.render.has_value());
        CHECK(document.render->mode == font_render_mode::DYNAMIC);
        CHECK(document.render->hinting == font_hinting::LIGHT);
        CHECK(document.render->subpixelBelowPx == 24u);
        CHECK(document.render->dynamic.has_value());
        REQUIRE(document.render->raster.has_value());
        REQUIRE(document.render->raster->sizes.has_value());
        CHECK(document.render->raster->sizes->automatic);
        CHECK(document.render->raster->scales == std::vector<f64>{0.667, 1.0, 1.333, 2.0});
        CHECK(document.render->raster->antialias == true);
        REQUIRE(document.render->sdf.has_value());
        CHECK(document.render->sdf->bakeEmPx == 48u);
        CHECK(document.render->sdf->spreadPx == 6u);
        REQUIRE(document.glyphs.has_value());
        CHECK(document.glyphs->sets ==
          std::vector<font_glyph_set>{font_glyph_set::LATIN_1, font_glyph_set::GENERAL_PUNCTUATION});
        REQUIRE(document.atlas.has_value());
        CHECK(document.atlas->pageSize == 1024u);
        CHECK(document.atlas->paddingPx == 1u);
        CHECK(document.atlas->maxPages == 16u);
        CHECK(document.notes == "A \"quoted\" note\twith a tab");
    }

    TEST_CASE("font_document - a document without the optional members takes every default") {
        core::result<font_document> parsed = parse_font_document(MINIMAL_DOCUMENT, "body.font.json");
        CONJURE_REQUIRE_OK(parsed);
        const font_document &document = parsed.value();
        CHECK_FALSE(document.name.has_value());
        CHECK_FALSE(document.render.has_value());
        CHECK(document.effective_mode() == font_render_mode::DYNAMIC);
        CHECK(document.effective_hinting() == font_hinting::LIGHT);
        CHECK(document.effective_subpixel_below_px() == DEFAULT_SUBPIXEL_BELOW_PX);
        CHECK(document.effective_glyph_sets() ==
          std::vector<font_glyph_set>{font_glyph_set::LATIN_1, font_glyph_set::GENERAL_PUNCTUATION});
        CHECK(document.effective_licence_type() == font_licence_type::UNDECLARED);
    }

    TEST_CASE("font_document - any member order and spacing is written back in canonical form") {
        constexpr std::string_view SCRAMBLED =
          R"json({"render":{"raster":{"sizes":[12,16.5],"antialias":false},"hinting":"NONE"},)json"
          R"json("faces":{"regular":"a/b.ttf"},"version":1,"glyphs":{"sets":[]},)json"
          R"json("format":"conjure.font","name":"Body"})json";
        constexpr std::string_view CANONICAL = R"json({
  "format": "conjure.font",
  "version": 1,
  "name": "Body",
  "faces": {
    "regular": "a/b.ttf"
  },
  "render": {
    "hinting": "NONE",
    "raster": {
      "sizes": [12, 16.5],
      "antialias": false
    }
  },
  "glyphs": {
    "sets": []
  }
}
)json";
        core::result<font_document> parsed = parse_font_document(SCRAMBLED, "body.font.json");
        CONJURE_REQUIRE_OK(parsed);
        const std::string written = write_font_document(parsed.value());
        CHECK(written == CANONICAL);
        core::result<font_document> reparsed = parse_font_document(written, "body.font.json");
        CONJURE_REQUIRE_OK(reparsed);
        CHECK(reparsed.value() == parsed.value());
        CHECK(parsed.value().effective_glyph_sets().empty());
    }

    TEST_CASE("font_document - the writer escapes control characters, and they read back") {
        core::result<font_document> parsed = parse_font_document(MINIMAL_DOCUMENT, "body.font.json");
        CONJURE_REQUIRE_OK(parsed);
        font_document document = parsed.value();
        document.notes = std::string("bell\x07, nul") + '\0' + ", unit\x1F, \"quote\" \\ tab\t line\r\n";
        const std::string written = write_font_document(document);
        constexpr std::string_view ESCAPED =
          R"json("notes": "bell\u0007, nul\u0000, unit\u001f, \"quote\" \\ tab\t line\r\n")json";
        CHECK(written.find(ESCAPED) != std::string::npos);
        // No raw control character but the line ends.
        CHECK(std::none_of(written.begin(), written.end(), [](char character) {
            return static_cast<u8>(character) < 0x20u && character != '\n';
        }));
        core::result<font_document> reparsed = parse_font_document(written, "body.font.json");
        CONJURE_REQUIRE_OK(reparsed);
        CHECK(reparsed.value() == document);
        CHECK(write_font_document(reparsed.value()) == written);
    }

    TEST_CASE("font_document - render mode RASTER is refused as not supported, naming the pointer, line and a "
              "later version") {
        const font_diagnostic diagnostic = refusal(with_members("  \"render\": {\n    \"mode\": \"RASTER\"\n  },\n"));
        CHECK(diagnostic.code == font_error::FONT_MODE_NOT_SUPPORTED);
        CHECK(diagnostic.pointer == "/render/mode");
        CHECK(diagnostic.line == 6);
        CHECK(diagnostic.message.find("RASTER") != std::string::npos);
        CHECK(diagnostic.message.find("a later version of Conjure") != std::string::npos);
        CHECK(diagnostic.message.find("wave") == std::string::npos);
    }

    TEST_CASE("font_document - render mode SDF is refused as not supported, naming the pointer, line and a later "
              "version") {
        const font_diagnostic diagnostic = refusal(with_members("  \"render\": {\"mode\": \"SDF\"},\n"));
        CHECK(diagnostic.code == font_error::FONT_MODE_NOT_SUPPORTED);
        CHECK(diagnostic.pointer == "/render/mode");
        CHECK(diagnostic.line == 5);
        CHECK(diagnostic.message.find("SDF") != std::string::npos);
        CHECK(diagnostic.message.find("a later version of Conjure") != std::string::npos);
        CHECK(diagnostic.message.find("wave") == std::string::npos);
    }

    TEST_CASE("font_document - a reserved mode is not supported and an unknown one is an invalid value") {
        const font_diagnostic reserved = refusal(with_members("  \"render\": {\"mode\": \"MSDF\"},\n"));
        CHECK(reserved.code == font_error::FONT_MODE_NOT_SUPPORTED);
        CHECK(reserved.pointer == "/render/mode");

        const font_diagnostic unknown = refusal(with_members("  \"render\": {\"mode\": \"VECTOR\"},\n"));
        CHECK(unknown.code == font_error::FONT_VALUE_INVALID);
        CHECK(unknown.pointer == "/render/mode");
        CHECK(unknown.message.find("DYNAMIC, RASTER or SDF") != std::string::npos);
    }

    TEST_CASE("font_document - a newer version is UNSUPPORTED_VERSION and the rest is not read") {
        const font_diagnostic diagnostic =
          refusal("{\n  \"format\": \"conjure.font\",\n  \"version\": 2,\n  \"surprise\": true\n}\n");
        CHECK(diagnostic.code == font_error::UNSUPPORTED_VERSION);
        CHECK(diagnostic.pointer == "/version");
        CHECK(diagnostic.line == 3);

        CHECK(refusal(R"json({"format": "conjure.font", "version": 0, "faces": {"regular": "a.ttf"}})json").code ==
          font_error::FONT_VALUE_INVALID);
        CHECK(refusal(R"json({"format": "conjure.font", "version": "1", "faces": {"regular": "a.ttf"}})json").code ==
          font_error::FONT_VALUE_INVALID);
        CHECK(refusal(R"json({"format": "conjure.font", "faces": {"regular": "a.ttf"}})json").code ==
          font_error::FONT_MEMBER_MISSING);
    }

    TEST_CASE("font_document - a missing or foreign format is FONT_FORMAT_INVALID") {
        const font_diagnostic missing = refusal(R"json({"version": 1, "faces": {"regular": "a.ttf"}})json");
        CHECK(missing.code == font_error::FONT_FORMAT_INVALID);
        CHECK(missing.pointer == "/format");

        const font_diagnostic foreign =
          refusal("{\n\"format\": \"conjure.ui\", \"version\": 1, \"faces\": {\"regular\": \"a.ttf\"}}");
        CHECK(foreign.code == font_error::FONT_FORMAT_INVALID);
        CHECK(foreign.line == 2);
    }

    TEST_CASE("font_document - text that is not JSON names its line") {
        const font_diagnostic diagnostic = refusal("{\n  \"format\": \"conjure.font\",\n  \"version\": 1,\n}\n");
        CHECK(diagnostic.code == font_error::FONT_JSON_INVALID);
        CHECK(diagnostic.pointer.empty());
        CHECK(diagnostic.line == 3);       // the trailing comma

        CHECK(refusal("[1, 2]").code == font_error::FONT_VALUE_INVALID);

        // Text that is not UTF-8 (a lone 0xFF byte in a string) is not JSON either.
        const font_diagnostic notUtf8 = refusal(with_members("  \"name\": \"Bad\xFF\",\n"));
        CHECK(notUtf8.code == font_error::FONT_JSON_INVALID);
        CHECK(notUtf8.line == 5);
        CHECK(refusal("").code == font_error::FONT_JSON_INVALID);
    }

    TEST_CASE("font_document - unknown and repeated members fail with their pointers") {
        const font_diagnostic root = refusal(with_members("  \"colour\": \"red\",\n"));
        CHECK(root.code == font_error::FONT_MEMBER_UNKNOWN);
        CHECK(root.pointer == "/colour");
        CHECK(root.line == 5);

        const font_diagnostic nested = refusal(with_members("  \"render\": {\"sdf\": {\"bake/em\": 4}},\n"));
        CHECK(nested.code == font_error::FONT_MEMBER_UNKNOWN);
        CHECK(nested.pointer == "/render/sdf/bake~1em");
        const font_diagnostic tilde = refusal(with_members("  \"render\": {\"sdf\": {\"bake~/em\": 4}},\n"));
        CHECK(tilde.code == font_error::FONT_MEMBER_UNKNOWN);
        CHECK(tilde.pointer == "/render/sdf/bake~0~1em");

        const font_diagnostic repeated = refusal(with_members("  \"name\": \"A\",\n  \"name\": \"B\",\n"));
        CHECK(repeated.code == font_error::FONT_MEMBER_DUPLICATE);
        CHECK(repeated.pointer == "/name");
        CHECK(repeated.line == 6);
    }

    TEST_CASE("font_document - faces must name the regular face") {
        const font_diagnostic noFaces = refusal(R"json({"format": "conjure.font", "version": 1})json");
        CHECK(noFaces.code == font_error::FONT_MEMBER_MISSING);
        CHECK(noFaces.pointer == "/faces");

        const font_diagnostic noRegular = refusal("{\"format\": \"conjure.font\", \"version\": 1,\n\"faces\": {}}");
        CHECK(noRegular.code == font_error::FONT_MEMBER_MISSING);
        CHECK(noRegular.pointer == "/faces/regular");
        CHECK(noRegular.line == 2);

        const font_diagnostic notObject =
          refusal(R"json({"format": "conjure.font", "version": 1, "faces": "a.ttf"})json");
        CHECK(notObject.code == font_error::FONT_VALUE_INVALID);
        CHECK(notObject.pointer == "/faces");
    }

    TEST_CASE("font_document - file paths stay inside the document's folder") {
        for (const std::string_view path : {"../Other.ttf", "a/../b.ttf", "/fonts/a.ttf", "C:/a.ttf", "a\\\\b.ttf", "",
               "a//b.ttf", "./a.ttf", "fonts/", "a\\u0000b.ttf", "a\\tb.ttf", "a\\u001fb.ttf"}) {
            CAPTURE(path);
            std::string text = "{\"format\": \"conjure.font\", \"version\": 1, \"faces\": {\"regular\": \"";
            text += path;
            text += "\"}}";
            const font_diagnostic diagnostic = refusal(text);
            CHECK(diagnostic.code == font_error::FONT_PATH_INVALID);
            CHECK(diagnostic.pointer == "/faces/regular");
        }
        const font_diagnostic licence = refusal(with_members("  \"licence\": {\"file\": \"../OFL.txt\"},\n"));
        CHECK(licence.code == font_error::FONT_PATH_INVALID);
        CHECK(licence.pointer == "/licence/file");
    }

    TEST_CASE("font_document - members a later version adds are refused naming the member and that version") {
        struct later_member {
            std::string_view members = {};
            std::string_view pointer = {};
        };
        for (const later_member &later : {
               later_member{"  \"origin\": {\"from\": \"PROJECT\"},\n", "/origin"},
               later_member{"  \"fallback\": [],\n", "/fallback"},
               later_member{"  \"glyphs\": {\"ranges\": [[8364, 8364]]},\n", "/glyphs/ranges"},
               later_member{"  \"glyphs\": {\"closure\": true},\n", "/glyphs/closure"},
               later_member{"  \"licence\": {\"noticeFile\": \"NOTICE\"},\n", "/licence/noticeFile"},
               later_member{"  \"render\": {\"dynamic\": {\"prewarm\": \"CLOSURE\"}},\n", "/render/dynamic/prewarm"},
             }) {
            CAPTURE(later.pointer);
            const font_diagnostic diagnostic = refusal(with_members(later.members));
            CHECK(diagnostic.code == font_error::FONT_NOT_YET_SUPPORTED);
            CHECK(diagnostic.pointer == later.pointer);
            CHECK(diagnostic.line == 5);
            CHECK(diagnostic.message.find("a later version of Conjure") != std::string::npos);
            CHECK(diagnostic.message.find("wave") == std::string::npos);
        }
        const font_diagnostic bold = refusal(
          R"json({"format": "conjure.font", "version": 1, "faces": {"regular": "R.ttf", "bold": "B.ttf"}})json"
        );
        CHECK(bold.code == font_error::FONT_NOT_YET_SUPPORTED);
        CHECK(bold.pointer == "/faces/bold");
        CHECK(bold.message.find("'bold'") != std::string::npos);
    }

    TEST_CASE("font_document - values outside their type or range are refused") {
        struct bad_value {
            std::string_view members = {};
            std::string_view pointer = {};
        };
        for (const bad_value &bad : {
               bad_value{"  \"name\": \"\",\n", "/name"},
               bad_value{"  \"name\": 3,\n", "/name"},
               bad_value{"  \"licence\": {\"type\": \"GPL-3.0\"},\n", "/licence/type"},
               bad_value{"  \"licence\": {\"copyright\": \"line one\\nline two\"},\n", "/licence/copyright"},
               bad_value{"  \"render\": {\"hinting\": \"FULL\"},\n", "/render/hinting"},
               bad_value{"  \"render\": {\"subpixelBelowPx\": -1},\n", "/render/subpixelBelowPx"},
               bad_value{"  \"render\": {\"subpixelBelowPx\": 24.5},\n", "/render/subpixelBelowPx"},
               bad_value{"  \"render\": {\"dynamic\": []},\n", "/render/dynamic"},
               bad_value{"  \"render\": {\"raster\": {\"sizes\": []}},\n", "/render/raster/sizes"},
               bad_value{"  \"render\": {\"raster\": {\"sizes\": \"ALL\"}},\n", "/render/raster/sizes"},
               bad_value{"  \"render\": {\"raster\": {\"scales\": [1, 0]}},\n", "/render/raster/scales"},
               bad_value{"  \"render\": {\"raster\": {\"antialias\": 1}},\n", "/render/raster/antialias"},
               bad_value{"  \"render\": {\"sdf\": {\"spreadPx\": 1}},\n", "/render/sdf/spreadPx"},
               bad_value{"  \"render\": {\"sdf\": {\"spreadPx\": 33}},\n", "/render/sdf/spreadPx"},
               bad_value{"  \"render\": {\"sdf\": {\"bakeEmPx\": 0}},\n", "/render/sdf/bakeEmPx"},
               bad_value{"  \"render\": {\"sdf\": {\"bakeEmPx\": 4097}},\n", "/render/sdf/bakeEmPx"},
               bad_value{"  \"glyphs\": {\"sets\": [\"KLINGON\"]},\n", "/glyphs/sets/0"},
               bad_value{"  \"glyphs\": {\"sets\": [\"GREEK\", \"GREEK\"]},\n", "/glyphs/sets/1"},
               bad_value{"  \"glyphs\": {\"sets\": \"GREEK\"},\n", "/glyphs/sets"},
               bad_value{"  \"atlas\": {\"pageSize\": 768},\n", "/atlas/pageSize"},
               bad_value{"  \"atlas\": {\"pageSize\": 8192},\n", "/atlas/pageSize"},
               bad_value{"  \"atlas\": {\"paddingPx\": 9},\n", "/atlas/paddingPx"},
               bad_value{"  \"atlas\": {\"maxPages\": 0},\n", "/atlas/maxPages"},
             }) {
            CAPTURE(bad.pointer);
            const font_diagnostic diagnostic = refusal(with_members(bad.members));
            CHECK(diagnostic.code == font_error::FONT_VALUE_INVALID);
            CHECK(diagnostic.pointer == bad.pointer);
            CHECK(diagnostic.line == 5);
        }
    }

    TEST_CASE("font_document - one parse reports every failure, in line order") {
        const std::string text = with_members(
          "  \"render\": {\"mode\": \"SDF\", \"hinting\": \"FULL\"},\n  \"origin\": {},\n  \"extra\": 1,\n"
        );
        std::vector<font_diagnostic> diagnostics = {};
        const core::result<font_document> parsed = parse_font_document(text, "a.font.json", diagnostics);
        REQUIRE_FALSE(parsed.has_value());
        REQUIRE(diagnostics.size() == 4);
        // The root's members are checked before the render block's; the report reads in line order.
        CHECK(diagnostics[0].pointer == "/render/mode");
        CHECK(diagnostics[1].pointer == "/render/hinting");
        CHECK(diagnostics[2].pointer == "/origin");
        CHECK(diagnostics[3].pointer == "/extra");
        CHECK(diagnostics[0].line == 5);
        CHECK(diagnostics[1].line == 5);
        CHECK(diagnostics[2].line == 6);
        CHECK(diagnostics[3].line == 7);
        CHECK(parsed.get_error().is(font_error::FONT_MODE_NOT_SUPPORTED));
        CHECK(parsed.get_error().message() ==
          format_diagnostic(diagnostics[0]) + "\n" + format_diagnostic(diagnostics[1]) + "\n" +
            format_diagnostic(diagnostics[2]) + "\n" + format_diagnostic(diagnostics[3]));

        std::vector<font_diagnostic> cleared = diagnostics;
        CONJURE_CHECK_OK(parse_font_document(MINIMAL_DOCUMENT, "a.font.json", cleared));
        CHECK(cleared.empty());
    }

    TEST_CASE("font_document - an escaped line break in a string does not move later lines") {
        const font_diagnostic diagnostic = refusal(
          "{\"format\": \"conjure.font\", \"version\": 1, \"notes\": \"a\\nb\\nc\",\n\"faces\": {\"regular\": \"\"}}"
        );
        CHECK(diagnostic.code == font_error::FONT_PATH_INVALID);
        CHECK(diagnostic.line == 2);
    }

    TEST_CASE("font_document - a diagnostic formats as file, line, pointer and sentence") {
        const font_diagnostic member = {
            .code = font_error::FONT_VALUE_INVALID,
            .file = "fonts/a.font.json",
            .pointer = "/render/mode",
            .line = 7,
            .message = "'mode' must be DYNAMIC, RASTER or SDF",
        };
        CHECK(format_diagnostic(member) == "fonts/a.font.json:7: /render/mode: 'mode' must be DYNAMIC, RASTER or SDF");
        font_diagnostic document = member;
        document.pointer.clear();
        CHECK(format_diagnostic(document).starts_with("fonts/a.font.json:7: /: "));
    }

    TEST_CASE("font_document - names, licence display names and glyph set ranges") {
        CHECK(font_error_name(font_error::FONT_MODE_NOT_SUPPORTED) == "FONT_MODE_NOT_SUPPORTED");
        CHECK(font_error_name(font_error::UNSUPPORTED_VERSION) == "UNSUPPORTED_VERSION");
        CHECK(font_error_name(font_error::FONT_FACE_MISSING) == "FONT_FACE_MISSING");
        CHECK(font_error_name(font_error::FONT_FACE_INVALID) == "FONT_FACE_INVALID");
        CHECK(font_error_name(font_error::FONT_LICENCE_INVALID) == "FONT_LICENCE_INVALID");
        CHECK(font_error_name(font_error::FONT_RASTERISER_MISMATCH) == "FONT_RASTERISER_MISMATCH");
        CHECK(font_error_name(font_error::COUNT).empty());
        CHECK(core::make_error(font_error::FONT_PATH_INVALID).category_name() == "text.font");

        CHECK(to_string(font_render_mode::SDF) == "SDF");
        CHECK(to_string(font_hinting::NONE) == "NONE");
        CHECK(to_string(font_glyph_set::HANGUL) == "HANGUL");
        CHECK(to_string(font_licence_type::OFL_1_1) == "OFL-1.1");
        CHECK(to_string(font_licence_type::COUNT).empty());
        CHECK(display_name(font_licence_type::OFL_1_1) == "SIL Open Font License 1.1");
        CHECK(display_name(font_licence_type::COUNT).empty());

        CHECK(glyph_set_ranges(font_glyph_set::LATIN_1).size() == 2);
        CHECK(glyph_set_ranges(font_glyph_set::LATIN_1)[1] == code_point_range{0x00A0, 0x00FF});
        CHECK(glyph_set_ranges(font_glyph_set::GENERAL_PUNCTUATION)[0] == code_point_range{0x2000, 0x206F});
        CHECK(glyph_set_ranges(font_glyph_set::COUNT).empty());
        for (u32 set = 0; set < static_cast<u32>(font_glyph_set::COUNT); ++set) {
            CAPTURE(set);
            const font_glyph_set named = static_cast<font_glyph_set>(set);
            CHECK_FALSE(to_string(named).empty());
            CHECK_FALSE(glyph_set_ranges(named).empty());
            for (const code_point_range &range : glyph_set_ranges(named)) {
                CHECK(range.first <= range.last);
            }
        }
    }
}
