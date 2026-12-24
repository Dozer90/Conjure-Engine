#include "conjure/testing/doctest.h"

#include "conjure/text/font_document.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

// font_document.h (docs/design/19_ui_system.md 12.1.2, 21.1): the font document's strict schema, its diagnostics
// (code, JSON pointer and line), the refusal of a render mode with no renderer, the settings' defaults, and the
// canonical writer's byte-for-byte round trip; and the generated glyph list beside a document (12.1.13).

using namespace conjure;
using namespace conjure::text;

namespace {
    // Every member this build reads, in canonical form, with an inactive raster and SDF block kept.
    constexpr std::string_view FULL_DOCUMENT = R"json({
  "format": "conjure.font",
  "version": 1,
  "name": "Inter",
  "faces": {
    "regular": "Inter-Regular.ttf",
    "bold": "Inter-Bold.ttf",
    "italic": "Inter-Italic.ttf",
    "boldItalic": "slanted/Inter-BoldItalic.ttf"
  },
  "licence": {
    "type": "OFL-1.1",
    "file": "LICENSE.txt",
    "copyright": "Copyright (c) 2016 The Inter Project Authors (https://github.com/rsms/inter)",
    "notice": "Credit line\nsecond line",
    "noticeFile": "NOTICE"
  },
  "origin": {
    "from": "LIBRARY",
    "entry": "inter-4.100-9883fd",
    "sha256": {
      "Inter-Regular.ttf": "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
      "LICENSE.txt": "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855"
    }
  },
  "render": {
    "mode": "DYNAMIC",
    "hinting": "LIGHT",
    "subpixelBelowPx": 24,
    "dynamic": {
      "prewarm": "CLOSURE"
    },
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
    "sets": ["LATIN_1", "GENERAL_PUNCTUATION"],
    "ranges": [[8364, 8364], [0, 1114111]],
    "closure": true
  },
  "atlas": {
    "pageSize": 1024,
    "paddingPx": 1,
    "maxPages": 16
  },
  "fallback": ["assets://fonts/noto_sans_jp/noto_sans_jp.font.json", "engine://fonts/inter/inter.font.json"],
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
        CHECK(document.faces.bold == "Inter-Bold.ttf");
        CHECK(document.faces.italic == "Inter-Italic.ttf");
        CHECK(document.faces.boldItalic == "slanted/Inter-BoldItalic.ttf");
        CHECK(document.faces.path_of(font_face_style::REGULAR) == &document.faces.regular);
        CHECK(CONJURE_REQUIRE_NOT_NULL(document.faces.path_of(font_face_style::BOLD)) == "Inter-Bold.ttf");
        CHECK(CONJURE_REQUIRE_NOT_NULL(document.faces.path_of(font_face_style::ITALIC)) == "Inter-Italic.ttf");
        CHECK(
          CONJURE_REQUIRE_NOT_NULL(document.faces.path_of(font_face_style::BOLD_ITALIC)) ==
          "slanted/Inter-BoldItalic.ttf"
        );
        CHECK(document.faces.path_of(font_face_style::COUNT) == nullptr);
        REQUIRE(document.licence.has_value());
        CHECK(document.licence->type == font_licence_type::OFL_1_1);
        CHECK(document.licence->file == "LICENSE.txt");
        CHECK(document.licence->notice == "Credit line\nsecond line");
        CHECK(document.licence->noticeFile == "NOTICE");
        REQUIRE(document.origin.has_value());
        CHECK(document.origin->from == font_origin_source::LIBRARY);
        CHECK(document.origin->entry == "inter-4.100-9883fd");
        REQUIRE(document.origin->sha256.has_value());
        REQUIRE(document.origin->sha256->size() == 2);
        CHECK(document.origin->sha256->front().path == "Inter-Regular.ttf");
        CHECK(document.origin->sha256->front().sha256.starts_with("ba7816bf"));
        REQUIRE(document.render.has_value());
        CHECK(document.render->mode == font_render_mode::DYNAMIC);
        CHECK(document.render->hinting == font_hinting::LIGHT);
        CHECK(document.render->subpixelBelowPx == 24u);
        REQUIRE(document.render->dynamic.has_value());
        CHECK(document.render->dynamic->prewarm == font_prewarm::CLOSURE);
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
        CHECK(document.glyphs->ranges == std::vector<code_point_range>{{0x20AC, 0x20AC}, {0, 0x10FFFF}});
        CHECK(document.glyphs->closure == true);
        CHECK(document.fallback == std::vector<std::string>{
          "assets://fonts/noto_sans_jp/noto_sans_jp.font.json", "engine://fonts/inter/inter.font.json"});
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
        CHECK(document.effective_closure());
        CHECK(document.faces.path_of(font_face_style::BOLD) == nullptr);
        CHECK_FALSE(document.fallback.has_value());
        CHECK_FALSE(document.origin.has_value());

        core::result<font_document> without =
          parse_font_document(with_members("  \"glyphs\": {\"closure\": false},\n"), "body.font.json");
        CONJURE_REQUIRE_OK(without);
        CHECK_FALSE(without.value().effective_closure());
    }

    TEST_CASE("font_document - any member order and spacing is written back in canonical form") {
        constexpr std::string_view SCRAMBLED =
          R"json({"render":{"raster":{"sizes":[12,16.5],"antialias":false},"hinting":"NONE"},)json"
          R"json("faces":{"italic":"i.ttf","regular":"a/b.ttf"},"version":1,"fallback":[],)json"
          R"json("glyphs":{"closure":false,"ranges":[ [65,90] ],"sets":[]},"origin":{"from":"PROJECT"},)json"
          R"json("format":"conjure.font","name":"Body"})json";
        constexpr std::string_view CANONICAL = R"json({
  "format": "conjure.font",
  "version": 1,
  "name": "Body",
  "faces": {
    "regular": "a/b.ttf",
    "italic": "i.ttf"
  },
  "origin": {
    "from": "PROJECT"
  },
  "render": {
    "hinting": "NONE",
    "raster": {
      "sizes": [12, 16.5],
      "antialias": false
    }
  },
  "glyphs": {
    "sets": [],
    "ranges": [[65, 90]],
    "closure": false
  },
  "fallback": []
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

    TEST_CASE("font_document - RASTER and SDF parse with their settings, and every bake setting has its default") {
        const core::result<font_document> minimal = parse_font_document(MINIMAL_DOCUMENT, "body.font.json");
        CONJURE_REQUIRE_OK(minimal);
        const font_document &plain = minimal.value();
        CHECK(plain.effective_raster_sizes().automatic);
        CHECK(plain.effective_raster_scales() == std::vector<f64>{0.667, 0.833, 1.0, 1.333, 2.0});
        CHECK(plain.effective_antialias());
        CHECK(plain.effective_bake_em_px() == 48);
        CHECK(plain.effective_spread_px() == 6);
        CHECK(plain.effective_page_size() == 1024);
        CHECK(plain.effective_padding_px() == 1);
        CHECK(plain.effective_max_pages() == 16);

        const core::result<font_document> raster = parse_font_document(
          with_members(
            "  \"render\": {\"mode\": \"RASTER\", "
            "\"raster\": {\"sizes\": [12, 20], \"scales\": [1, 1.5], \"antialias\": false}},\n"
            "  \"atlas\": {\"pageSize\": 512, \"paddingPx\": 0, \"maxPages\": 3},\n"
          ),
          "body.font.json"
        );
        CONJURE_REQUIRE_OK(raster);
        CHECK(raster.value().effective_mode() == font_render_mode::RASTER);
        CHECK(raster.value().effective_hinting() == font_hinting::LIGHT);
        CHECK_FALSE(raster.value().effective_raster_sizes().automatic);
        CHECK(raster.value().effective_raster_sizes().pixels == std::vector<f64>{12.0, 20.0});
        CHECK(raster.value().effective_raster_scales() == std::vector<f64>{1.0, 1.5});
        CHECK_FALSE(raster.value().effective_antialias());
        CHECK(raster.value().effective_page_size() == 512);
        CHECK(raster.value().effective_padding_px() == 0);
        CHECK(raster.value().effective_max_pages() == 3);

        const core::result<font_document> sdf = parse_font_document(
          with_members("  \"render\": {\"mode\": \"SDF\", \"sdf\": {\"bakeEmPx\": 64, \"spreadPx\": 8}},\n"),
          "body.font.json"
        );
        CONJURE_REQUIRE_OK(sdf);
        CHECK(sdf.value().effective_mode() == font_render_mode::SDF);
        CHECK(sdf.value().effective_bake_em_px() == 64);
        CHECK(sdf.value().effective_spread_px() == 8);
    }

    TEST_CASE("font_document - an SDF family is unhinted, and one that asks for LIGHT hinting is refused") {
        const core::result<font_document> unhinted =
          parse_font_document(with_members("  \"render\": {\"mode\": \"SDF\"},\n"), "body.font.json");
        CONJURE_REQUIRE_OK(unhinted);
        CHECK(unhinted.value().effective_hinting() == font_hinting::NONE);
        CONJURE_CHECK_OK(parse_font_document(
          with_members("  \"render\": {\"mode\": \"SDF\", \"hinting\": \"NONE\"},\n"),
          "body.font.json"
        ));

        // The mode may come after the hinting it does not go with.
        const font_diagnostic diagnostic = refusal(
          with_members("  \"render\": {\n    \"hinting\": \"LIGHT\",\n    \"mode\": \"SDF\"\n  },\n")
        );
        CHECK(diagnostic.code == font_error::FONT_VALUE_INVALID);
        CHECK(diagnostic.pointer == "/render/hinting");
        CHECK(diagnostic.line == 6);
        CHECK(diagnostic.message.find("NONE") != std::string::npos);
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
        const font_diagnostic notice = refusal(with_members("  \"licence\": {\"noticeFile\": \"/NOTICE\"},\n"));
        CHECK(notice.code == font_error::FONT_PATH_INVALID);
        CHECK(notice.pointer == "/licence/noticeFile");
        for (const std::string_view style : {"bold", "italic", "boldItalic"}) {
            CAPTURE(style);
            std::string text = "{\"format\": \"conjure.font\", \"version\": 1,\n";
            text += "\"faces\": {\"regular\": \"R.ttf\",\n\"";
            text += style;
            text += "\": \"../Other.ttf\"}}";
            const font_diagnostic face = refusal(text);
            CHECK(face.code == font_error::FONT_PATH_INVALID);
            CHECK(face.pointer == "/faces/" + std::string(style));
            CHECK(face.line == 3);
        }
    }

    TEST_CASE("font_document - a fallback list holds font document paths, each once") {
        struct bad_fallback {
            std::string_view item = {};
            font_error code = font_error::NONE;
        };
        for (const bad_fallback &bad : {
               bad_fallback{"\"fonts/a.font.json\"", font_error::FONT_PATH_INVALID},
               bad_fallback{"\"files://a.font.json\"", font_error::FONT_PATH_INVALID},
               bad_fallback{"\"assets://../a.font.json\"", font_error::FONT_PATH_INVALID},
               bad_fallback{"\"assets:///a.font.json\"", font_error::FONT_PATH_INVALID},
               bad_fallback{"\"assets://fonts/a.ttf\"", font_error::FONT_PATH_INVALID},
               bad_fallback{"\"assets://fonts/.font.json\"", font_error::FONT_PATH_INVALID},
               bad_fallback{"\"assets://\"", font_error::FONT_PATH_INVALID},
               bad_fallback{"\"assets://b.font.json\"", font_error::FONT_VALUE_INVALID},
               bad_fallback{"7", font_error::FONT_VALUE_INVALID},
             }) {
            CAPTURE(bad.item);
            std::string members = "  \"fallback\": [\"assets://b.font.json\",\n    ";
            members += bad.item;
            members += "],\n";
            const font_diagnostic diagnostic = refusal(with_members(members));
            CHECK(diagnostic.code == bad.code);
            CHECK(diagnostic.pointer == "/fallback/1");
            // A value that is not a string has no place in the text, so its line is the list's.
            CHECK(diagnostic.line == (bad.item == "7" ? 5u : 6u));
        }
    }

    TEST_CASE("font_document - a document cannot be its own fallback") {
        const std::string text =
          with_members("  \"fallback\": [\"assets://b.font.json\",\n    \"assets://a.font.json\"],\n");
        CONJURE_CHECK_OK(parse_font_document(text, "assets://c.font.json"));
        std::vector<font_diagnostic> diagnostics = {};
        const core::result<font_document> parsed = parse_font_document(text, "assets://a.font.json", diagnostics);
        CONJURE_CHECK_ERROR(parsed, font_error::FONT_VALUE_INVALID);
        REQUIRE(diagnostics.size() == 1);
        CHECK(diagnostics.front().pointer == "/fallback/1");
        CHECK(diagnostics.front().line == 6);
    }

    TEST_CASE("font_document - an origin names its source, a library entry and the files' SHA-256") {
        struct bad_origin {
            std::string_view origin = {};
            std::string_view pointer = {};
            font_error code = font_error::NONE;
        };
        for (const bad_origin &bad : {
               bad_origin{"{}", "/origin/from", font_error::FONT_MEMBER_MISSING},
               bad_origin{"[]", "/origin", font_error::FONT_VALUE_INVALID},
               bad_origin{R"({"from": "INTERNET"})", "/origin/from", font_error::FONT_VALUE_INVALID},
               bad_origin{R"({"from": "PROJECT", "url": "x"})", "/origin/url", font_error::FONT_MEMBER_UNKNOWN},
               bad_origin{R"({"from": "LIBRARY"})", "/origin/entry", font_error::FONT_MEMBER_MISSING},
               bad_origin{R"({"from": "LIBRARY", "entry": ""})", "/origin/entry", font_error::FONT_VALUE_INVALID},
               bad_origin{R"({"from": "ENGINE", "entry": "a"})", "/origin/entry", font_error::FONT_VALUE_INVALID},
               bad_origin{R"({"from": "ENGINE", "sha256": 1})", "/origin/sha256", font_error::FONT_VALUE_INVALID},
               bad_origin{
                 R"({"from": "PROJECT", "sha256": {"a.ttf": "12"}})",
                 "/origin/sha256/a.ttf",
                 font_error::FONT_VALUE_INVALID
               },
               bad_origin{
                 R"({"from": "PROJECT", "sha256": {"../a.ttf": "12"}})",
                 "/origin/sha256/..~1a.ttf",
                 font_error::FONT_PATH_INVALID
               },
             }) {
            CAPTURE(bad.origin);
            const font_diagnostic diagnostic =
              refusal(with_members("  \"origin\": " + std::string(bad.origin) + ",\n"));
            CHECK(diagnostic.code == bad.code);
            CHECK(diagnostic.pointer == bad.pointer);
            CHECK(diagnostic.line == 5);
        }
        const std::string digest(64, 'a');
        const std::string pair = "\"a.ttf\": \"" + digest + "\"";
        const font_diagnostic repeated = refusal(with_members(
          "  \"origin\": {\"from\": \"PROJECT\", \"sha256\": {" + pair + ",\n" + pair + "}},\n"
        ));
        CHECK(repeated.code == font_error::FONT_MEMBER_DUPLICATE);
        CHECK(repeated.pointer == "/origin/sha256/a.ttf");
        CHECK(repeated.line == 6);
    }

    TEST_CASE("font_document - an origin without a source it can read still reports its other failures") {
        for (const std::string_view from : {"\"from\": \"INTERNET\",", ""}) {
            CAPTURE(from);
            std::string members = "  \"origin\": {";
            members += from;
            members += "\n\"entry\": 7,\n\"sha256\": {\"../a.ttf\": \"12\"}},\n";
            const std::vector<font_diagnostic> diagnostics = refusals(with_members(members));
            REQUIRE(diagnostics.size() == 3);
            CHECK(diagnostics[0].pointer == "/origin/from");
            CHECK(diagnostics[1].pointer == "/origin/entry");
            CHECK(diagnostics[2].pointer == "/origin/sha256/..~1a.ttf");
        }
        // Whether an entry belongs there cannot be said without the source, so the entry alone adds no failure.
        CHECK(refusal(with_members("  \"origin\": {\"entry\": \"a\"},\n")).pointer == "/origin/from");
    }

    TEST_CASE("font_document - an origin of thousands of files reads, and a repeated one is found with its line") {
        const std::string digest(64, 'a');
        std::string members = "  \"origin\": {\"from\": \"PROJECT\", \"sha256\": {\n";
        for (u32 file = 0; file < 3000; ++file) {
            members += "\"" + std::to_string(file) + ".ttf\": \"" + digest + "\",\n";
        }
        const core::result<font_document> parsed =
          parse_font_document(with_members(members + "\"last.ttf\": \"" + digest + "\"}},\n"), "a.font.json");
        CONJURE_REQUIRE_OK(parsed);
        REQUIRE(parsed.value().origin.has_value());
        REQUIRE(parsed.value().origin->sha256.has_value());
        CHECK(parsed.value().origin->sha256->size() == 3001);

        // The first file is on line 6, so the entry after the 3000 is on line 3006.
        const font_diagnostic repeated = refusal(with_members(members + "\"7.ttf\": \"" + digest + "\"}},\n"));
        CHECK(repeated.code == font_error::FONT_MEMBER_DUPLICATE);
        CHECK(repeated.pointer == "/origin/sha256/7.ttf");
        CHECK(repeated.line == 3006);
    }

    TEST_CASE("font_document - an engine document may not hold glyphs.closure, true or false") {
        CHECK(is_engine_font_document("engine://fonts/inter/inter.font.json"));
        CHECK_FALSE(is_engine_font_document("assets://engine/inter.font.json"));
        for (const std::string_view value : {"true", "false"}) {
            CAPTURE(value);
            const std::string text = with_members("  \"glyphs\": {\"closure\": " + std::string(value) + "},\n");
            CONJURE_CHECK_OK(parse_font_document(text, "assets://fonts/a.font.json"));
            std::vector<font_diagnostic> diagnostics = {};
            const core::result<font_document> parsed =
              parse_font_document(text, "engine://fonts/a.font.json", diagnostics);
            CONJURE_CHECK_ERROR(parsed, font_error::FONT_VALUE_INVALID);
            REQUIRE(diagnostics.size() == 1);
            CHECK(diagnostics.front().pointer == "/glyphs/closure");
            CHECK(diagnostics.front().line == 5);
        }
    }

    TEST_CASE("font_document - a glyph list is read into its characters, sizes and outline widths") {
        const core::result<font_glyph_list> parsed = parse_font_glyph_list(
          R"json({"format": "conjure.font_glyphs", "version": 1, "characters": [0, 65, 8364, 1114111],)json"
          R"json( "sizesPx": [12, 16.5], "outlinesPx": [1]})json",
          "assets://fonts/body.glyphs.json"
        );
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().characters == std::vector<char32_t>{0, U'A', U'\u20AC', 0x10FFFF});
        CHECK(parsed.value().sizesPx == std::vector<f64>{12.0, 16.5});
        CHECK(parsed.value().outlinesPx == std::vector<f64>{1.0});

        const core::result<font_glyph_list> empty = parse_font_glyph_list(
          R"json({"format": "conjure.font_glyphs", "version": 1, "characters": []})json",
          "a.glyphs.json"
        );
        CONJURE_REQUIRE_OK(empty);
        CHECK(empty.value() == font_glyph_list{});

        // A family drawn without outlines: the list is written with the empty array.
        const core::result<font_glyph_list> withoutOutlines = parse_font_glyph_list(
          R"json({"format": "conjure.font_glyphs", "version": 1, "characters": [65], "sizesPx": [],)json"
          R"json( "outlinesPx": []})json",
          "a.glyphs.json"
        );
        CONJURE_REQUIRE_OK(withoutOutlines);
        CHECK(withoutOutlines.value() == font_glyph_list{.characters = {U'A'}});
    }

    TEST_CASE("font_document - a glyph list is refused naming the file, the line and the member") {
        struct bad_list {
            std::string_view members = {};
            std::string_view place = {};
            font_error code = font_error::NONE;
        };
        for (const bad_list &bad : {
               bad_list{"\"characters\": [65, 65]", "3: /characters/1: ", font_error::FONT_VALUE_INVALID},
               bad_list{"\"characters\": [66, 65]", "3: /characters/1: ", font_error::FONT_VALUE_INVALID},
               bad_list{"\"characters\": [1114112]", "3: /characters/0: ", font_error::FONT_VALUE_INVALID},
               bad_list{"\"characters\": [4294967361]", "3: /characters/0: ", font_error::FONT_VALUE_INVALID},
               bad_list{"\"characters\": [-1]", "3: /characters/0: ", font_error::FONT_VALUE_INVALID},
               bad_list{"\"characters\": \"A\"", "3: /characters: ", font_error::FONT_VALUE_INVALID},
               bad_list{"\"sizesPx\": [12]", "1: /characters: ", font_error::FONT_MEMBER_MISSING},
               bad_list{
                 "\"characters\": [], \"sizesPx\": [16, 12]", "3: /sizesPx: ", font_error::FONT_VALUE_INVALID
               },
               bad_list{
                 "\"characters\": [], \"outlinesPx\": [0]", "3: /outlinesPx: ", font_error::FONT_VALUE_INVALID
               },
               bad_list{"\"characters\": [], \"glyphs\": []", "3: /glyphs: ", font_error::FONT_MEMBER_UNKNOWN},
               bad_list{"\"characters\": [", "3: /: ", font_error::FONT_JSON_INVALID},
             }) {
            CAPTURE(bad.members);
            std::string text = "{\"format\": \"conjure.font_glyphs\",\n\"version\": 1,\n";
            text += bad.members;
            text += "}";
            const core::result<font_glyph_list> parsed = parse_font_glyph_list(text, "body.glyphs.json");
            CONJURE_CHECK_ERROR(parsed, bad.code);
            const std::string expected = "body.glyphs.json:" + std::string(bad.place);
            CHECK(parsed.get_error().message().find(expected) != std::string_view::npos);
        }
        // One size more than a family may be baked at.
        std::string many = R"json({"format": "conjure.font_glyphs", "version": 1, "characters": [], "sizesPx": [1)json";
        for (usize size = 2; size <= MAX_FONT_SIZE_COUNT; ++size) {
            many += ", " + std::to_string(size);
        }
        CONJURE_CHECK_OK(parse_font_glyph_list(many + "]}", "a"));
        CONJURE_CHECK_ERROR(parse_font_glyph_list(many + ", 1000]}", "a"), font_error::FONT_VALUE_INVALID);
        // A font document is not a glyph list, and a newer list is not read.
        CONJURE_CHECK_ERROR(parse_font_glyph_list(MINIMAL_DOCUMENT, "a"), font_error::FONT_FORMAT_INVALID);
        CONJURE_CHECK_ERROR(
          parse_font_glyph_list(R"json({"format": "conjure.font_glyphs", "version": 2, "characters": []})json", "a"),
          font_error::UNSUPPORTED_VERSION
        );
    }

    TEST_CASE("font_document - 'sizes' and 'scales' hold 256 numbers at most, repeats counted") {
        for (const std::string_view member : {"sizes", "scales"}) {
            for (const usize count : {MAX_FONT_SIZE_COUNT, MAX_FONT_SIZE_COUNT + 1}) {
                CAPTURE(member);
                CAPTURE(count);
                std::string members = "  \"render\": {\"raster\": {\"" + std::string(member) + "\": [1";
                for (usize number = 1; number < count; ++number) {
                    members += ",1";
                }
                std::vector<font_diagnostic> diagnostics = {};
                const core::result<font_document> parsed =
                  parse_font_document(with_members(members + "]}},\n"), "assets://fonts/a.font.json", diagnostics);
                CHECK(parsed.has_value() == (count == MAX_FONT_SIZE_COUNT));
                if (!parsed.has_value()) {
                    REQUIRE(diagnostics.size() == 1);
                    CHECK(diagnostics.front().code == font_error::FONT_VALUE_INVALID);
                    CHECK(diagnostics.front().pointer == "/render/raster/" + std::string(member));
                }
            }
        }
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
               bad_value{"  \"render\": {\"raster\": {\"scales\": []}},\n", "/render/raster/scales"},
               bad_value{"  \"render\": {\"raster\": {\"antialias\": 1}},\n", "/render/raster/antialias"},
               bad_value{"  \"render\": {\"sdf\": {\"spreadPx\": 1}},\n", "/render/sdf/spreadPx"},
               bad_value{"  \"render\": {\"sdf\": {\"spreadPx\": 33}},\n", "/render/sdf/spreadPx"},
               bad_value{"  \"render\": {\"sdf\": {\"bakeEmPx\": 0}},\n", "/render/sdf/bakeEmPx"},
               bad_value{"  \"render\": {\"sdf\": {\"bakeEmPx\": 4097}},\n", "/render/sdf/bakeEmPx"},
               bad_value{"  \"glyphs\": {\"sets\": [\"KLINGON\"]},\n", "/glyphs/sets/0"},
               bad_value{"  \"glyphs\": {\"sets\": [\"GREEK\", \"GREEK\"]},\n", "/glyphs/sets/1"},
               bad_value{"  \"glyphs\": {\"sets\": \"GREEK\"},\n", "/glyphs/sets"},
               bad_value{"  \"glyphs\": {\"ranges\": 65},\n", "/glyphs/ranges"},
               bad_value{"  \"glyphs\": {\"ranges\": [65]},\n", "/glyphs/ranges/0"},
               bad_value{"  \"glyphs\": {\"ranges\": [[65, 90], [65]]},\n", "/glyphs/ranges/1"},
               bad_value{"  \"glyphs\": {\"ranges\": [[65, 66, 67]]},\n", "/glyphs/ranges/0"},
               bad_value{"  \"glyphs\": {\"ranges\": [[90, 65]]},\n", "/glyphs/ranges/0"},
               bad_value{"  \"glyphs\": {\"ranges\": [[-1, 65]]},\n", "/glyphs/ranges/0"},
               bad_value{"  \"glyphs\": {\"ranges\": [[65, 90.5]]},\n", "/glyphs/ranges/0"},
               bad_value{"  \"glyphs\": {\"ranges\": [[65, 1114112]]},\n", "/glyphs/ranges/0"},
               // 2^32 + 65 and 2^32 + 90: an end cut to 32 bits before the check would pass as A to Z.
               bad_value{"  \"glyphs\": {\"ranges\": [[4294967361, 4294967386]]},\n", "/glyphs/ranges/0"},
               bad_value{"  \"glyphs\": {\"closure\": 1},\n", "/glyphs/closure"},
               bad_value{"  \"render\": {\"dynamic\": {\"prewarm\": \"ALL\"}},\n", "/render/dynamic/prewarm"},
               bad_value{"  \"render\": {\"dynamic\": {\"prewarm\": true}},\n", "/render/dynamic/prewarm"},
               bad_value{"  \"licence\": {\"noticeFile\": 1},\n", "/licence/noticeFile"},
               bad_value{"  \"fallback\": \"assets://a.font.json\",\n", "/fallback"},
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
          "  \"render\": {\"mode\": \"MSDF\", \"hinting\": \"FULL\"},\n  \"origin\": {},\n  \"extra\": 1,\n"
        );
        std::vector<font_diagnostic> diagnostics = {};
        const core::result<font_document> parsed = parse_font_document(text, "a.font.json", diagnostics);
        REQUIRE_FALSE(parsed.has_value());
        REQUIRE(diagnostics.size() == 4);
        // The root's members are checked before the render block's; the report reads in line order.
        CHECK(diagnostics[0].pointer == "/render/mode");
        CHECK(diagnostics[1].pointer == "/render/hinting");
        CHECK(diagnostics[2].pointer == "/origin/from");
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

    TEST_CASE("font_document - a long list of bad items reports the first ones and how many more there are") {
        std::string members = "  \"glyphs\": {\"ranges\": [0";
        for (u32 item = 1; item < 2000; ++item) {
            members += ", 0";
        }
        members += "]},\n  \"fallback\": [1, 2, 3],\n";
        std::vector<font_diagnostic> diagnostics = {};
        const core::result<font_document> parsed =
          parse_font_document(with_members(members), "a.font.json", diagnostics);
        CONJURE_CHECK_ERROR(parsed, font_error::FONT_VALUE_INVALID);
        REQUIRE(diagnostics.size() == MAX_FONT_DIAGNOSTICS + 1);
        CHECK(diagnostics.front().pointer == "/glyphs/ranges/0");
        CHECK(diagnostics[MAX_FONT_DIAGNOSTICS - 1].pointer == "/glyphs/ranges/99");
        CHECK(diagnostics.back().code == font_error::NONE);
        CHECK(diagnostics.back().message == "failures found after these, not listed: 1903");
        CHECK(parsed.get_error().message().ends_with(format_diagnostic(diagnostics.back())));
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
        CHECK(font_error_name(font_error::FONT_RASTERISER_MISSING) == "FONT_RASTERISER_MISSING");
        CHECK(font_error_name(font_error::FONT_BAKE_FAILED) == "FONT_BAKE_FAILED");
        CHECK(font_error_name(font_error::COUNT).empty());
        CHECK(core::make_error(font_error::FONT_PATH_INVALID).category_name() == "text.font");

        CHECK(to_string(font_render_mode::SDF) == "SDF");
        CHECK(to_string(font_hinting::NONE) == "NONE");
        CHECK(to_string(font_glyph_set::HANGUL) == "HANGUL");
        CHECK(to_string(font_licence_type::OFL_1_1) == "OFL-1.1");
        CHECK(to_string(font_face_style::BOLD_ITALIC) == "boldItalic");
        CHECK(to_string(font_face_style::COUNT).empty());
        CHECK(to_string(font_prewarm::CLOSURE) == "CLOSURE");
        CHECK(to_string(font_origin_source::ENGINE) == "ENGINE");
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
