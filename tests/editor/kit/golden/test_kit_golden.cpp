#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"

#include "editor_test_support.h"

#include "kit/golden/grid_sweeper_layout.h"
#include "kit/golden/kit_golden.h"
#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"

#include "editor/kit/typography.h"

#include "conjure/core/image.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/console_buffer.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/viewport_panel.h"
#include "conjure/editor/ui/panels/widget_gallery_panel.h"
#include "conjure/editor/ui/status_bar.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/jpeg_xl.h"
#endif

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The widget kit's goldens (docs/design/04b_editor_widget_kit.md 3.16.10 item 5, "Visual"; kit_golden.h): every section
// of the Widget gallery, and the default layout on the Grid Sweeper fixture the structural comparison uses
// (grid_sweeper_layout.h), drawn headless with the bundled fonts in the six golden themes (kit_test::GOLDEN_THEMES) at
// 100 and 150 %, rasterised by soft_raster and compared with their references in tests/editor/data/kit_golden, lossless
// JPEG XL, under the kit's own limits (kit_golden.h, KIT_LIMITS). They need no GPU, but the renderer module reads and
// writes the references, so they compile with it only. The cases whose name carries [kit_visual] are labelled
// kit_visual and kit_conformance (tests/editor/CMakeLists.txt), which the test presets leave out by name; CI runs them
// by label on its Windows legs. Regenerate the references (every one whose pixels changed is rewritten) with:
//
//   bin/conjure_editor_tests -tc="*[kit_visual]*" --conjure-update-golden
//
// and review the changed images before committing them (08_testing.md 6.2). Every run also leaves each layout's
// unmasked render as review.png beside its masked render.png, the image the owner approves (editor UX round 2,
// section 0: the editor's own renders are the reference, the mockup triptych is retired). The helpers' own cases come
// first.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    /// <summary>
    /// A Widget gallery section by its title, and the folder its goldens take under gallery/.
    /// </summary>
    struct gallery_section_file {
        std::string_view title = {};
        std::string_view file = {};
    };

    /// <summary>
    /// Every section the gallery draws, in its order (widget_gallery_panel::draw_contents).
    /// </summary>
    constexpr std::array<gallery_section_file, 12> GALLERY_SECTIONS = {{
        {"Buttons", "buttons"},
        {"Icon buttons and toggles", "toggles"},
        {"Dropdowns", "dropdowns"},
        {"Fields", "fields"},
        {"Field marks", "marks"},
        {"Passive widgets", "passive"},
        {"Icons", "icons"},
        {"Toolbar and status strips", "strips"},
        {"Menus and popups", "popups"},
        {"Data views", "views"},
        {"Colours and charts", "colours"},
        {"Inspector, picture", "inspector"},
    }};

    /// <summary>
    /// The gallery's window at 100 %, times the scale: wide enough for its widest section and tall enough for all of
    /// them, so nothing is clipped or scrolled away.
    /// </summary>
    constexpr f32 GALLERY_WIDTH = 1200.0f;
    constexpr f32 GALLERY_HEIGHT = 5600.0f;

    /// <summary>
    /// The space a crop keeps below the gallery's last section and right of a section's content, at 100 % (times the
    /// scale).
    /// </summary>
    constexpr f32 GALLERY_BOTTOM_MARGIN = 8.0f;
    constexpr f32 GALLERY_RIGHT_MARGIN = 8.0f;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    /// <summary>
    /// The space a crop keeps around an opened field and its list, at 100 % (times the scale).
    /// </summary>
    constexpr f32 OPEN_LIST_MARGIN = 8.0f;

    /// <summary>
    /// The page of everyday Latin in each type role, at 100 % (times the scale), and what it says: names of Europe and
    /// Vietnam, African and American languages, then signs and shapes. The last words of the second line hold accents
    /// stored apart from their letter, with and without a character of their own.
    /// </summary>
    constexpr f32 LATIN_PAGE_WIDTH = 860.0f;
    constexpr f32 LATIN_PAGE_HEIGHT = 840.0f;
    constexpr f32 LATIN_PAGE_MARGIN = 12.0f;
    constexpr f32 LATIN_LINE_HEIGHT = 20.0f;
    constexpr std::array<std::string_view, 3> LATIN_LINES = {
      "\u0141\u00F3d\u017A Dvo\u0159\u00E1k \u015Ei\u015Fli \u0130zmir \u021Aar\u0103 \u0126al \u1E9E\u00DF "
      "\u0122\u0137\u013C \u0174yn \u01FF Ti\u1EBFng Vi\u1EC7t: Nguy\u1EC5n H\u1EEFu \u01AF\u1EDBc",
      "\u0181ar\u0257a \u0199wai \u0186\u0254 \u0190\u025B \u014A\u014B \u01C2Khoe \u1E63\u1ECD\u1EB9 "
      "n\u01D0 h\u01CEo \u02BBokina Cafe\u0301 \u1ECD\u0300run e\u0328\u0301 v\u0301 V\u0301 "
      "i\u0307 j\u0301 \u012F\u0301 Vi\u00EA\u0323t",
      "\u201C\u20AC \u20BA \u20B9 \u20BF\u201D \u2013 \u2014 \u2026 \u2030 \u2116 \u2122 \u2153 x\u00B2 "
      "H\u2082O \u2264 \u2260 \u2248 \u221E \u221A \u03C0 \u2190 \u2191 \u2192 \u25A0 \u25CF \u2605 "
      "\u2713 \u2717 \u2318 \u23CE \u2300 \u2460",
    };
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// What the console's time column may draw past its 12 cells (a glyph's anti-aliased edge), masked with it.
    /// </summary>
    constexpr f32 TIME_COLUMN_BLEED = 1.0f;

    /// <summary>
    /// The configurations an editor build can be (Distribution has no editor): the names the status bar's BUILD segment
    /// can lead with.
    /// </summary>
    constexpr std::array<std::string_view, 2> EDITOR_CONFIGURATIONS = {"Debug", "Development"};
#endif

    /*-----------------------------------------------------------------------*/
    // Helpers of the cases

    [[nodiscard]] core::image filled(u32 width, u32 height, const core::rgba8 &colour) {
        core::image image(width, height);
        image.fill(colour);
        return image;
    }

    /// <summary>
    /// A small image whose every pixel differs from its neighbours (red = x, green = y).
    /// </summary>
    [[nodiscard]] core::image numbered(u32 width, u32 height) {
        core::image image(width, height);
        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                image.set_pixel(x, y, core::rgba8{static_cast<u8>(x), static_cast<u8>(y), 7, 255});
            }
        }
        return image;
    }

    [[nodiscard]] core::rgba8 rgba_of(const theme_colour &colour) noexcept {
        return core::rgba8{colour.r, colour.g, colour.b, colour.a};
    }

    /// <summary>
    /// Compares one golden, its reference decoded on 'jobs', and records its file, so the case can check it compared
    /// every reference of its folder.
    /// </summary>
    void compare_golden(
      std::string_view name,
      std::string_view variant,
      const core::image &actual,
      core::jobs::job_system *jobs,
      std::vector<std::string> &compared
    ) {
        const kit_test::golden_check verdict = kit_test::check_golden(name, variant, actual, jobs);
        CHECK_MESSAGE(verdict.passed, verdict.message);
        compared.push_back(std::format("{}/{}.jxl", name, variant));
    }

    /// <summary>
    /// Paints a box of an image in one colour.
    /// </summary>
    void paint_box(core::image &image, u32 left, u32 top, u32 width, u32 height, const core::rgba8 &colour) {
        for (u32 y = top; y < top + height; ++y) {
            for (u32 x = left; x < left + width; ++x) {
                image.set_pixel(x, y, colour);
            }
        }
    }

    /// <summary>
    /// The bytes of a file; empty when it cannot be read.
    /// </summary>
    [[nodiscard]] std::vector<char> file_bytes(const std::filesystem::path &path) {
        std::ifstream stream(path, std::ios::binary);
        return std::vector<char>(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    /// <summary>
    /// The gallery's icons section as a test draws it: a strip of 16 px glyphs over the panel, two rules across.
    /// </summary>
    [[nodiscard]] core::image icon_strip() {
        core::image strip = filled(1200, 107, core::rgba8{30, 32, 38, 255});
        paint_box(strip, 0, 34, 1200, 1, core::rgba8{48, 52, 60, 255});
        paint_box(strip, 0, 69, 1200, 1, core::rgba8{48, 52, 60, 255});
        for (u32 icon = 0; icon < 32; ++icon) {
            const u32 left = 180 + (icon % 16) * 36;
            const u32 top = icon < 16 ? 44 : 79;
            // A glyph's strokes: a frame and a bar, like the toolbar's play controls.
            paint_box(strip, left, top, 16, 2, core::rgba8{220, 222, 228, 255});
            paint_box(strip, left, top + 14, 16, 2, core::rgba8{220, 222, 228, 255});
            paint_box(strip, left + 6, top, 4, 16, core::rgba8{220, 222, 228, 255});
        }
        return strip;
    }

    /// <summary>
    /// Requires that a folder of references holds exactly the files a case compared: a section or a view that is gone
    /// leaves no reference behind, and every reference is one a case reads. Skipped in update mode, where the case
    /// has just written them.
    /// </summary>
    void check_reference_folder(std::string_view folder, std::vector<std::string> compared) {
        std::sort(compared.begin(), compared.end());
        const std::vector<std::string> present = kit_test::reference_files(folder);
        std::string missing = {};
        for (const std::string &file : compared) {
            if (!std::binary_search(present.begin(), present.end(), file)) {
                missing += file + " ";
            }
        }
        std::string extra = {};
        for (const std::string &file : present) {
            if (!std::binary_search(compared.begin(), compared.end(), file)) {
                extra += file + " ";
            }
        }
        CHECK_MESSAGE(missing.empty(), "references missing: " << missing);
        CHECK_MESSAGE(extra.empty(), "references no case compares: " << extra);
    }

    /*-----------------------------------------------------------------------*/
    // The Widget gallery

    /// <summary>
    /// A section of the gallery as drawn: its title and where it lies.
    /// </summary>
    struct gallery_section_box {
        std::string title = {};
        kit::rect bounds = {};
    };

    /// <summary>
    /// The sections of the gallery's last frame: each begins with its header (a SUB strip keyed "header" holding the
    /// title in HEADING) and runs to the next one; the last one to its lowest item and the margin. Each spans the
    /// window's width.
    /// </summary>
    [[nodiscard]] std::vector<gallery_section_box> gallery_sections(
      const kit::frame_record &record,
      f32 width,
      f32 margin
    ) {
        std::vector<gallery_section_box> sections = {};
        const auto title_in = [&record](const kit::rect &header) -> std::optional<std::string> {
            for (const kit::record_item &item : record.items()) {
                const bool inside = item.bounds.min.x >= header.min.x && item.bounds.min.y >= header.min.y &&
                  item.bounds.max.x <= header.max.x && item.bounds.max.y <= header.max.y;
                if (item.kind == kit::widget_kind::LABEL && item.role == kit::type_role::HEADING && inside) {
                    return std::string(record.text_of(item));
                }
            }
            return std::nullopt;
        };
        for (const kit::record_item &item : record.items()) {
            if (item.kind != kit::widget_kind::CONTAINER || record.key_of(item) != "header") {
                continue;
            }
            const std::optional<std::string> title = title_in(item.bounds);
            if (!title.has_value()) {
                continue;
            }
            sections.push_back({*title, kit::rect{math::vec2(0.0f, item.bounds.min.y), math::vec2(width, 0.0f)}});
        }
        for (usize index = 0; index + 1 < sections.size(); ++index) {
            sections[index].bounds.max.y = sections[index + 1].bounds.min.y;
        }
        if (!sections.empty()) {
            f32 lowest = sections.back().bounds.min.y;
            for (const kit::record_item &item : record.items()) {
                if (item.bounds.min.y >= sections.back().bounds.min.y && !item.bounds.empty()) {
                    lowest = std::max(lowest, item.bounds.max.y);
                }
            }
            sections.back().bounds.max.y = lowest + margin;
        }
        return sections;
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    /// <summary>
    /// The Widget gallery as its goldens draw it: a headless editor (whose workers decode the references), an ImGui
    /// frame scope of the gallery's size, a current kit context with the canary on, and the gallery open, drawn
    /// across the whole display.
    /// </summary>
    struct gallery_bench {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope{math::vec2(GALLERY_WIDTH, GALLERY_HEIGHT)};
        kit::kit_context kit = {};
        kit::current_kit_scope current{kit};
        widget_gallery_panel panel = {};

        gallery_bench() {
            // The whole gallery is one window, whose draw list passes 65536 vertices at 150 % with the bundled fonts
            // since the gallery gained its "Enum, a name disabled" row; without this flag ImGui asserts there (16-bit
            // indices). The editor's real renderer backend declares vertex offsets (imgui_renderer), and
            // capture_frame's rasteriser honours them, so the frame scope declares them as that backend does.
            ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
            kit.set_canary_enabled(true);
            panel.set_open(true);
        }

        /// <summary>
        /// One frame of the gallery.
        /// </summary>
        void frame() {
            panel.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(editor.context());
                const math::vec2 size = scope.display_size();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(size.x, size.y), ImGuiCond_Always);
                panel.draw(editor.context());
            }
            scope.end_frame();
        }

        /// <summary>
        /// Shows a built-in theme at a scale over the display that scale needs, the pointer away, and draws six
        /// frames, so everything has settled.
        /// </summary>
        void show(const std::filesystem::path &fonts, std::string_view theme, f32 scale) {
            kit_test::show_builtin_theme(editor, kit, theme, scale, fonts);
            scope.set_mouse(math::vec2(-FLT_MAX, -FLT_MAX), false);
            for (int index = 0; index < 6; ++index) {
                frame();
            }
        }
    };
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /*-----------------------------------------------------------------------*/
    // The default layout

    [[nodiscard]] bool inside(const kit::rect &outer, const kit::rect &inner) noexcept {
        return inner.min.x >= outer.min.x && inner.min.y >= outer.min.y && inner.max.x <= outer.max.x &&
          inner.max.y <= outer.max.y;
    }

    /// <summary>
    /// The first LABEL of the last frame inside 'area' whose text holds 'part'; nullptr when none.
    /// </summary>
    [[nodiscard]] const kit::record_item *label_holding(
      const kit::frame_record &record,
      const kit::rect &area,
      std::string_view part
    ) {
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kit::widget_kind::LABEL && inside(area, item.bounds) &&
                record.text_of(item).find(part) != std::string_view::npos) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// What the default layout draws that differs between runs or builds, which the golden masks:
    /// - each console line's time, the local time it was logged at (its 12-cell column, arrange_log_line);
    /// - the status bar from its first trailing segment to its right end: the build's configuration ("Debug",
    ///   "Development"), backend and GPU, and the frame rate ('build' is the status bar's BUILD segment);
    /// - the Scene view's stats card's "cpu" line, the frames' measured CPU time, when the card is drawn.
    /// </summary>
    [[nodiscard]] std::vector<kit::rect> volatile_areas(
      const kit::kit_context &kit,
      const kit_test::grid_sweeper_layout &layout,
      std::string_view build
    ) {
        std::vector<kit::rect> areas = {};
        const kit::frame_record &record = kit.record();
        usize lines = 0;
        for (const kit::record_item &item : record.items()) {
            if (item.kind != kit::widget_kind::LOG_ROW) {
                continue;
            }
            const kit::rect time = kit::arrange_log_line(item.bounds, true, kit.metrics(), kit.tokens()).time;
            areas.push_back(kit::rect{
              math::vec2(time.min.x - TIME_COLUMN_BLEED, item.bounds.min.y),
              math::vec2(time.max.x + TIME_COLUMN_BLEED, item.bounds.max.y),
            });
            ++lines;
        }
        // The fixture's console holds its six lines alone; its level filter at rest shows those of INFO and up.
        const auto shown = [](const kit_test::console_line &line) {
            return line.level >= core::log_level::INFO;
        };
        const auto expected = std::count_if(
          kit_test::GRID_SWEEPER_CONSOLE.begin(),
          kit_test::GRID_SWEEPER_CONSOLE.end(),
          shown
        );
        CHECK(lines == static_cast<usize>(expected));

        // editor UX round 2, item 17: the "persist on Stop" label the mask began after is gone; the mask begins at the
        // strip's first trailing LABEL, the configuration, backend and GPU, and runs to the strip's right end.
        const kit::record_item *strip = layout.find(kit::widget_kind::CONTAINER, status_bar::STRIP_KEY);
        REQUIRE(strip != nullptr);
        REQUIRE_FALSE(build.empty());
        const kit::record_item *trailing = label_holding(record, strip->bounds, build);
        REQUIRE(trailing != nullptr);
        // The trailing segments are right-aligned, so that label moves with the measured frame rate's digits to its
        // right. The mask begins where it stands beside the widest rate a frame shows, five digits ("99999 fps . 0.0
        // ms"), so one digit more or less does not move the mask's edge (the status-bar frame-rate flake).
        f32 left = trailing->bounds.min.x;
        const kit::record_item *rate = label_holding(record, strip->bounds, " fps");
        if (rate != nullptr) {
            const std::string_view rateText = record.text_of(*rate);
            const usize unit = rateText.find(" fps");
            const usize milliseconds = rateText.find_first_of("0123456789", unit);
            if (milliseconds != std::string_view::npos) {
                const std::string widest = std::format("99999{}0.0 ms", rateText.substr(unit, milliseconds - unit));
                const f32 grows = kit.metrics().measure(kit::type_role::MONO_SMALL, widest).x -
                  kit.metrics().measure(kit::type_role::MONO_SMALL, rateText).x;
                left -= std::max(0.0f, grows);
            }
        }
        // The label leads with the configuration's name, so its left edge also moves with the build ("Debug" is
        // narrower than "Development", which the references are made in). The mask begins where the label would
        // stand with the widest name an editor build shows, so every configuration masks the same span.
        const std::string_view configuration = CONJURE_CONFIGURATION_NAME;
        if (build.starts_with(configuration)) {
            const std::string_view rest = build.substr(configuration.size());
            const f32 drawn = kit.metrics().measure(kit::type_role::CAPTION, build).x;
            f32 grows = 0.0f;
            for (const std::string_view name : EDITOR_CONFIGURATIONS) {
                const std::string named = std::string(name).append(rest);
                grows = std::max(grows, kit.metrics().measure(kit::type_role::CAPTION, named).x - drawn);
            }
            left -= grows;
        }
        areas.push_back(kit::rect{math::vec2(left, strip->bounds.min.y), strip->bounds.max});

        // editor UX round 2, item 8: Info is off by default, so the stats card is masked only when it is drawn (the
        // card a cut-short overlay draw shows with Info off holds its partial line alone, no cpu line).
        const kit::record_item *stats = layout.find(kit::widget_kind::OVERLAY, viewport_panel::STATS_KEY);
        const kit::record_item *cpu = stats != nullptr ? label_holding(record, stats->bounds, "cpu ") : nullptr;
        if (cpu != nullptr) {
            areas.push_back(kit::rect{
              math::vec2(stats->bounds.min.x, cpu->bounds.min.y),
              math::vec2(stats->bounds.max.x, cpu->bounds.max.y),
            });
        }
        return areas;
    }
#endif
}

TEST_SUITE("editor/kit/golden") {

    /*===========================================================================*/
    /*===========================================================================*/
    // The helpers

    TEST_CASE("kit_golden - crop keeps a rectangle's pixels, its edges rounded outwards and clamped to the image") {
        const core::image source = numbered(6, 5);

        // Fractional edges take every pixel they touch.
        const core::image cropped = kit_test::crop(source, kit::rect{math::vec2(1.5f, 0.25f), math::vec2(3.2f, 2.0f)});
        REQUIRE(cropped.width() == 3);
        REQUIRE(cropped.height() == 2);
        for (u32 y = 0; y < 2; ++y) {
            for (u32 x = 0; x < 3; ++x) {
                CAPTURE(x);
                CAPTURE(y);
                CHECK(cropped.pixel(x, y) == source.pixel(x + 1, y));
            }
        }

        // An area past the image keeps what lies on it.
        const core::image clamped = kit_test::crop(source, kit::rect{math::vec2(-4.0f, 3.0f), math::vec2(40.0f, 9.0f)});
        REQUIRE(clamped.width() == 6);
        REQUIRE(clamped.height() == 2);
        CHECK(clamped.pixel(0, 0) == source.pixel(0, 3));
        CHECK(clamped.pixel(5, 1) == source.pixel(5, 4));

        // Nothing left: off the image, inverted, or not finite.
        CHECK(kit_test::crop(source, kit::rect{math::vec2(7.0f, 0.0f), math::vec2(9.0f, 2.0f)}).is_empty());
        CHECK(kit_test::crop(source, kit::rect{math::vec2(3.0f, 3.0f), math::vec2(1.0f, 4.0f)}).is_empty());
        CHECK(kit_test::crop(source, kit::rect{math::vec2(0.0f, 0.0f), math::vec2(NAN, 4.0f)}).is_empty());
    }

    TEST_CASE("kit_golden - mask_area hatches an area in two fixed greys by the image's coordinates, whatever it was") {
        core::image first = numbered(24, 16);
        core::image second = filled(24, 16, core::rgba8{200, 10, 90, 255});
        const kit::rect area{math::vec2(2.5f, 3.0f), math::vec2(18.0f, 12.2f)};
        kit_test::mask_area(first, area);
        kit_test::mask_area(second, area);

        // Inside (rounded outwards: x 2 to 17, y 3 to 12) both hold the same hatch, by the pixel's own coordinates.
        constexpr u32 BAND = kit_test::MASK_PERIOD / 2;
        for (u32 y = 3; y < 13; ++y) {
            for (u32 x = 2; x < 18; ++x) {
                CAPTURE(x);
                CAPTURE(y);
                const core::rgba8 expected = ((x + y) / BAND) % 2 == 0 ? kit_test::MASK_LIGHT : kit_test::MASK_DARK;
                CHECK(first.pixel(x, y) == expected);
                CHECK(second.pixel(x, y) == expected);
            }
        }
        // Both greys show.
        CHECK(first.pixel(2, 3) == kit_test::MASK_DARK);
        CHECK(first.pixel(5, 3) == kit_test::MASK_LIGHT);
        // Outside, nothing changed.
        CHECK(first.pixel(1, 3) == numbered(24, 16).pixel(1, 3));
        CHECK(first.pixel(18, 12) == numbered(24, 16).pixel(18, 12));
        CHECK(first.pixel(5, 13) == numbered(24, 16).pixel(5, 13));
        CHECK(second.pixel(2, 2) == core::rgba8{200, 10, 90, 255});

        // An area off the image, or not finite, paints nothing.
        core::image untouched = numbered(8, 8);
        kit_test::mask_area(untouched, kit::rect{math::vec2(9.0f, 0.0f), math::vec2(12.0f, 4.0f)});
        kit_test::mask_area(untouched, kit::rect{math::vec2(0.0f, 0.0f), math::vec2(INFINITY, 4.0f)});
        CHECK(untouched.pixels().size() == numbered(8, 8).pixels().size());
        CHECK(std::equal(untouched.pixels().begin(), untouched.pixels().end(), numbered(8, 8).pixels().begin()));
    }

    TEST_CASE("kit_golden - two frames that differ only where both are masked compare equal") {
        // A region that differs from run to run fails the comparison unmasked and compares to the pixel masked.
        core::image reference = filled(64, 64, core::rgba8{30, 32, 38, 255});
        core::image actual = reference;
        const kit::rect clock{math::vec2(4.0f, 4.0f), math::vec2(60.0f, 20.0f)};
        paint_box(actual, 4, 4, 56, 16, core::rgba8{240, 240, 240, 255});
        CHECK_FALSE(kit_test::compare_kit_images(reference, actual).passed);

        kit_test::mask_area(reference, clock);
        kit_test::mask_area(actual, clock);
        const kit_test::kit_comparison masked = kit_test::compare_kit_images(reference, actual);
        CHECK(masked.passed);
        CHECK(masked.identical);
        CHECK(masked.mismatchedPixels == 0);
        CHECK(masked.meanAbsoluteError == 0.0f);
    }

    TEST_CASE("kit_golden - the kit's limits fail four missing 16 px icons, which 08_testing.md D11's limits pass") {
        // The play controls of the gallery's icons section erased: 4 of its 32 glyphs, about 0.4 % of the strip, under
        // D11's 0.5 % (the review's measure of the first references), so a vanished icon passed them.
        const core::image reference = icon_strip();
        core::image actual = reference;
        for (u32 icon = 0; icon < 4; ++icon) {
            paint_box(actual, 180 + icon * 36, 79, 16, 16, core::rgba8{30, 32, 38, 255});
        }
        const kit_test::kit_comparison verdict = kit_test::compare_kit_images(reference, actual);
        CHECK_FALSE(verdict.passed);
        CHECK_FALSE(verdict.identical);
        CHECK(verdict.mismatchedPixels == 4 * (16 * 2 * 2 + 4 * 12));
        CHECK(verdict.largestCluster == 16 * 2 * 2 + 4 * 12);
        const f32 fraction = static_cast<f32>(verdict.mismatchedPixels) / (1200.0f * 107.0f);
        CHECK(fraction < 0.005f);

        // One icon alone fails too: it is one cluster of 112 pixels.
        core::image one = reference;
        paint_box(one, 180, 44, 16, 16, core::rgba8{30, 32, 38, 255});
        CHECK_FALSE(kit_test::compare_kit_images(reference, one).passed);

        // The layout's play border, 2 px around the Scene view's picture, gone.
        const core::image layout = filled(1600, 867, core::rgba8{18, 20, 24, 255});
        core::image bordered = layout;
        paint_box(bordered, 263, 130, 996, 2, core::rgba8{232, 162, 59, 255});
        paint_box(bordered, 263, 605, 996, 2, core::rgba8{232, 162, 59, 255});
        paint_box(bordered, 263, 130, 2, 477, core::rgba8{232, 162, 59, 255});
        paint_box(bordered, 1257, 130, 2, 477, core::rgba8{232, 162, 59, 255});
        CHECK_FALSE(kit_test::compare_kit_images(bordered, layout).passed);
    }

    TEST_CASE("kit_golden - the kit's limits pass scattered pixels and noise within the tolerance, never a cluster") {
        const core::image reference = icon_strip();

        // Edge noise as another processor's approximate square root gives: one level on every glyph edge pixel.
        core::image noisy = reference;
        for (u32 icon = 0; icon < 32; ++icon) {
            const u32 left = 180 + (icon % 16) * 36;
            const u32 top = icon < 16 ? 44 : 79;
            for (u32 x = left; x < left + 16; ++x) {
                noisy.set_pixel(x, top, core::rgba8{223, 222, 228, 255});
            }
        }
        const kit_test::kit_comparison noise = kit_test::compare_kit_images(reference, noisy);
        CHECK(noise.passed);
        CHECK_FALSE(noise.identical);
        CHECK(noise.mismatchedPixels == 0);
        CHECK(noise.meanAbsoluteError > 0.0f);

        // Scattered pixels wholly wrong, none touching another, up to the limit.
        core::image scattered = reference;
        for (u32 index = 0; index < kit_test::KIT_LIMITS.maxMismatchedPixels; ++index) {
            scattered.set_pixel(4 + (index % 32) * 3, 2 + (index / 32) * 3, core::rgba8{255, 0, 255, 255});
        }
        const kit_test::kit_comparison spread = kit_test::compare_kit_images(reference, scattered);
        CHECK(spread.passed);
        CHECK(spread.mismatchedPixels == kit_test::KIT_LIMITS.maxMismatchedPixels);
        CHECK(spread.largestCluster == 1);
        // One more fails.
        scattered.set_pixel(4, 20, core::rgba8{255, 0, 255, 255});
        CHECK_FALSE(kit_test::compare_kit_images(reference, scattered).passed);

        // A cluster: eight pixels touching at their corners pass, nine fail.
        core::image diagonal = reference;
        for (u32 index = 0; index < kit_test::KIT_LIMITS.maxCluster; ++index) {
            diagonal.set_pixel(10 + index, 2 + index, core::rgba8{255, 0, 255, 255});
        }
        const kit_test::kit_comparison eight = kit_test::compare_kit_images(reference, diagonal);
        CHECK(eight.passed);
        CHECK(eight.largestCluster == kit_test::KIT_LIMITS.maxCluster);
        diagonal.set_pixel(
          10 + kit_test::KIT_LIMITS.maxCluster,
          2 + kit_test::KIT_LIMITS.maxCluster,
          core::rgba8{255, 0, 255, 255}
        );
        const kit_test::kit_comparison nine = kit_test::compare_kit_images(reference, diagonal);
        CHECK_FALSE(nine.passed);
        CHECK(nine.largestCluster == kit_test::KIT_LIMITS.maxCluster + 1);

        // A whole fill shifted within the tolerance fails by its mean error over the colour channels alone.
        core::image shifted = reference;
        for (u32 y = 0; y < 107; ++y) {
            for (u32 x = 0; x < 1200; ++x) {
                core::rgba8 pixel = reference.pixel(x, y);
                pixel.r = static_cast<u8>(pixel.r + 1);
                shifted.set_pixel(x, y, pixel);
            }
        }
        const kit_test::kit_comparison tinted = kit_test::compare_kit_images(reference, shifted);
        CHECK(tinted.mismatchedPixels == 0);
        CHECK(tinted.meanAbsoluteError == doctest::Approx(1.0 / 3.0).epsilon(0.001));
        CHECK_FALSE(tinted.passed);

        // Another size fails at once.
        const kit_test::kit_comparison resized = kit_test::compare_kit_images(reference, filled(1200, 106, {}));
        CHECK(resized.dimensionMismatch);
        CHECK_FALSE(resized.passed);
    }

    TEST_CASE("kit_golden - golden_files_of names a reference by view, theme and scale, under the kit's limits") {
        CHECK(kit_test::golden_variant("midnight", 1.0f) == "midnight_100");
        CHECK(kit_test::golden_variant("deep_ocean", 1.5f) == "deep_ocean_150");
        CHECK(kit_test::golden_variant("high_contrast", 1.25f) == "high_contrast_125");

        const kit_test::golden_files files = kit_test::golden_files_of("gallery/buttons", "autumn_150");
        CHECK(files.reference == kit_test::golden_reference_root() / "gallery" / "buttons" / "autumn_150.jxl");
        CHECK(files.output == kit_test::golden_output_root() / "gallery" / "buttons" / "autumn_150");
        CHECK(kit_test::golden_reference_root() == std::filesystem::path(CONJURE_EDITOR_TEST_DATA_DIR) / "kit_golden");
        CHECK(kit_test::golden_output_root() == testing::environment().outputRoot / "kit_golden");
        CHECK(kit_test::KIT_LIMITS.channelTolerance == 3);
        CHECK(kit_test::KIT_LIMITS.maxMismatchedPixels == 64);
        CHECK(kit_test::KIT_LIMITS.maxCluster == 8);
        CHECK(kit_test::KIT_LIMITS.maxMeanAbsoluteError == 0.25f);

        // Every theme's file name, as the references are named.
        // editor UX round 2, section 0: the mockup renders are no longer read (the triptych is retired), so a golden
        // theme names no mockup render (was mockup_render_of(Deep Ocean) == <mockup dir>/deep-ocean.jxl).
        // editor UX round 2, OWNER ADDENDUM 'More built-in themes': the golden themes are the first six built-ins in
        // order; the added themes get no goldens (was GOLDEN_THEMES.size() == builtin_themes().size()).
        REQUIRE(builtin_themes().size() >= kit_test::GOLDEN_THEMES.size());
        for (usize index = 0; index < kit_test::GOLDEN_THEMES.size(); ++index) {
            CAPTURE(index);
            CHECK(kit_test::GOLDEN_THEMES[index].name == builtin_themes()[index].name);
        }
        for (const kit_test::golden_theme &theme : kit_test::GOLDEN_THEMES) {
            CAPTURE(theme.name);
            CHECK(find_builtin_theme(theme.name) != nullptr);
        }
        const kit_test::golden_theme &deepOcean = kit_test::GOLDEN_THEMES[2];
        CHECK(deepOcean.name == "Deep Ocean");
        CHECK(deepOcean.file == "deep_ocean");
    }

    TEST_CASE("kit_golden - content_width ends past the last column that differs from the rightmost one") {
        core::image section = filled(40, 6, core::rgba8{30, 32, 38, 255});
        CHECK(kit_test::content_width(section) == 0);
        // A rule across the whole width is no content of its own.
        paint_box(section, 0, 2, 40, 1, core::rgba8{48, 52, 60, 255});
        CHECK(kit_test::content_width(section) == 0);
        paint_box(section, 3, 4, 9, 1, core::rgba8{220, 222, 228, 255});
        CHECK(kit_test::content_width(section) == 12);
        // Content reaching the right edge keeps the whole width.
        section.set_pixel(38, 0, core::rgba8{220, 222, 228, 255});
        CHECK(kit_test::content_width(section) == 39);
        // The rightmost column is what the others are held to: content in it leaves the width one short of it, which
        // a crop's margin keeps.
        section.set_pixel(39, 5, core::rgba8{220, 222, 228, 255});
        CHECK(kit_test::content_width(section) == 39);
        CHECK(kit_test::content_width(core::image()) == 0);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("kit_golden - the Grid Sweeper fixture's console holds its six lines alone, whatever the build logged") {
        editor_test::headless_editor_options options = {};
        options.projectName = "grid_sweeper";
        editor_test::headless_editor editor(options);
        // A line logged before the fixture is built is not the fixture's.
        editor.context().console().push(core::log_level::WARN, "scripting", "a line the run logged");
        (void) kit_test::build_grid_sweeper(editor);
        const console_buffer &console = editor.context().console();
        REQUIRE(console.size() == kit_test::GRID_SWEEPER_CONSOLE.size());
        console_record record = {};
        usize index = 0;
        for (u64 seq = console.first_seq(); seq <= console.last_seq(); ++seq) {
            REQUIRE(console.read_one(seq, record));
            CAPTURE(index);
            const kit_test::console_line &expected = kit_test::GRID_SWEEPER_CONSOLE[index];
            CHECK(record.level == expected.level);
            CHECK(record.category == expected.category);
            CHECK(record.text == expected.text);
            ++index;
        }
        CHECK(index == kit_test::GRID_SWEEPER_CONSOLE.size());
        // One line of every level from TRACE to FATAL, and the badge counts WARN, ERR and FATAL.
        for (usize level = 0; level < kit_test::GRID_SWEEPER_CONSOLE.size(); ++level) {
            CHECK(static_cast<usize>(kit_test::GRID_SWEEPER_CONSOLE[level].level) == level);
        }
        CHECK(console.warning_count() == 3);
    }
#endif

    TEST_CASE("kit_golden - capture_frame rasterises the last frame with the font atlas, one frame to the same bytes") {
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        kit_test::kit_test_frame frame(math::vec2(320.0f, 120.0f));
        kit::kit_context &kit = frame.kit();
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {fonts};
        CONJURE_REQUIRE_OK(kit.type().try_rebuild(midnight, 1.0f, folders));
        kit.set_metrics(nullptr);

        const kit::rect block{math::vec2(10.0f, 10.0f), math::vec2(110.0f, 40.0f)};
        const kit::rect icon{math::vec2(130.0f, 12.0f), math::vec2(146.0f, 28.0f)};
        const kit::rect text{math::vec2(170.0f, 10.0f), math::vec2(300.0f, 40.0f)};
        const auto body = [&]() {
            const kit::painter paint = kit::painter::window();
            paint.fill(block, kit::colour_token::ACCENT);
            paint.icon("search", icon.min, icon.width(), kit::colour_token::BODY_TEXT);
            kit::label({"Golden", kit::type_role::HEADING, kit::colour_token::STRONG}, text);
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        const kit_test::frame_capture first = kit_test::capture_frame(midnight.colours.panel);
        const kit_test::frame_capture second = kit_test::capture_frame(midnight.colours.panel);
        REQUIRE(first.image.width() == 320);
        REQUIRE(first.image.height() == 120);
        CHECK(first.stats.triangles > 0);
        CHECK(first.stats.unknownTextures == 0);
        CHECK(first.stats.outOfRangeTriangles == 0);
        CHECK(first.stats.callbacksSkipped == 0);
        CHECK(std::equal(first.image.pixels().begin(), first.image.pixels().end(), second.image.pixels().begin()));

        // The block in the accent, the window's panel beside it, the label's glyphs (from the atlas) over the panel.
        const kit::token_set &tokens = kit.tokens();
        CHECK(first.image.pixel(60, 25) == rgba_of(tokens.colour(kit::colour_token::ACCENT)));
        CHECK(first.image.pixel(60, 80) == rgba_of(tokens.colour(kit::colour_token::PANEL)));
        usize inked = 0;
        for (u32 y = 10; y < 40; ++y) {
            for (u32 x = 170; x < 300; ++x) {
                inked += first.image.pixel(x, y) == rgba_of(tokens.colour(kit::colour_token::PANEL)) ? 0u : 1u;
            }
        }
        CHECK(inked > 50);
        // A frame drawn again, another theme over it, gives other bytes: the capture reads this frame's draw data.
        kit.apply_theme(kit_test::builtin("High contrast"));
        (void) frame.frame(body);
        const kit_test::frame_capture third = kit_test::capture_frame(midnight.colours.panel);
        CHECK_FALSE(std::equal(first.image.pixels().begin(), first.image.pixels().end(), third.image.pixels().begin()));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

    /*===========================================================================*/
    /*===========================================================================*/
    // The references

    TEST_CASE("kit_golden - a reference is lossless JPEG XL, the same bytes on workers, and nothing else is read") {
        const testing::temp_directory folder = {};
        // Every channel varies, alpha too, so a lossy or 8-bit-short path would show.
        core::image pattern(37, 23);
        for (u32 y = 0; y < pattern.height(); ++y) {
            for (u32 x = 0; x < pattern.width(); ++x) {
                const core::rgba8 colour = {
                  static_cast<u8>((x * 37u + y * 11u) % 256u),
                  static_cast<u8>((x * 5u + y * 29u + 7u) % 256u),
                  static_cast<u8>((x * y * 3u + 101u) % 256u),
                  static_cast<u8>((x * 13u + y * 61u) % 256u),
                };
                pattern.set_pixel(x, y, colour);
            }
        }

        // Written into a folder that does not exist yet, read back to the same pixels.
        const std::filesystem::path inlinePath = folder.file("nested/inline.jxl");
        CONJURE_REQUIRE_OK(kit_test::save_jpeg_xl(pattern, inlinePath));
        const std::vector<char> inlineBytes = file_bytes(inlinePath);
        CHECK(renderer::is_jpeg_xl(std::as_bytes(std::span(inlineBytes))));
        const core::result<core::image> readBack = kit_test::load_jpeg_xl(inlinePath);
        CONJURE_REQUIRE_OK(readBack);
        CHECK(kit_test::compare_kit_images(pattern, readBack.value()).identical);

        // On workers: the same file, and the same pixels decoded.
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 2;
        core::jobs::job_system jobs = {};
        CONJURE_REQUIRE_OK(jobs.start(desc));
        const std::filesystem::path workers = folder.file("workers.jxl");
        CONJURE_REQUIRE_OK(kit_test::save_jpeg_xl(pattern, workers, &jobs));
        CHECK(file_bytes(workers) == inlineBytes);
        const core::result<core::image> readOnJobs = kit_test::load_jpeg_xl(workers, &jobs);
        CONJURE_REQUIRE_OK(readOnJobs);
        CHECK(kit_test::compare_kit_images(pattern, readOnJobs.value()).identical);

        // A PNG under a reference's name is refused, though the renderer would decode it; so are a missing file and a
        // truncated one.
        const std::filesystem::path png = folder.file("png.jxl");
        CONJURE_REQUIRE_OK(pattern.save_png(png));
        const core::result<core::image> notJpegXl = kit_test::load_jpeg_xl(png);
        REQUIRE_FALSE(notJpegXl.has_value());
        CHECK(notJpegXl.get_error().is(core::error_code::INVALID_ARGUMENT));
        CHECK(notJpegXl.get_error().to_string().find("is not a JPEG XL file") != std::string::npos);
        const core::result<core::image> absent = kit_test::load_jpeg_xl(folder.file("absent.jxl"));
        REQUIRE_FALSE(absent.has_value());
        CHECK(absent.get_error().is(core::error_code::NOT_FOUND));
        const std::string_view half(inlineBytes.data(), inlineBytes.size() / 2);
        CONJURE_REQUIRE_OK(folder.write_text("truncated.jxl", half));
        CHECK_FALSE(kit_test::load_jpeg_xl(folder.file("truncated.jxl")).has_value());
    }

    TEST_CASE("kit_golden - a check removes the failure images an earlier run left, and a passing one writes none") {
        const testing::temp_directory folder = {};
        const kit_test::golden_files files{folder.file("reference/strip.jxl"), folder.file("output/strip")};
        const core::image reference = icon_strip();
        CONJURE_REQUIRE_OK(kit_test::save_jpeg_xl(reference, files.reference));

        // A failing run leaves both images.
        core::image broken = reference;
        paint_box(broken, 180, 44, 16, 16, core::rgba8{30, 32, 38, 255});
        const kit_test::golden_check failed = kit_test::check_golden_files(files, broken, false);
        CHECK_FALSE(failed.passed);
        CHECK(failed.actualPath == files.output / "actual.png");
        CHECK(failed.diffPath == files.output / "diff.png");
        CHECK(std::filesystem::is_regular_file(failed.actualPath));
        CHECK(std::filesystem::is_regular_file(failed.diffPath));

        // The next run passes: the old failure is gone, and nothing new is written.
        const kit_test::golden_check passed = kit_test::check_golden_files(files, reference, false);
        CHECK(passed.passed);
        CHECK(passed.actualPath.empty());
        CHECK_FALSE(std::filesystem::exists(files.output / "actual.png"));
        CHECK_FALSE(std::filesystem::exists(files.output / "diff.png"));

        // A missing reference fails without update mode and leaves the actual image alone.
        const kit_test::golden_files absent{folder.file("reference/absent.jxl"), folder.file("output/absent")};
        const kit_test::golden_check missing = kit_test::check_golden_files(absent, reference, false);
        CHECK_FALSE(missing.passed);
        CHECK(missing.message.find("--conjure-update-golden") != std::string::npos);
        CHECK(std::filesystem::is_regular_file(absent.output / "actual.png"));
        CHECK_FALSE(std::filesystem::exists(absent.output / "diff.png"));
        CHECK_FALSE(std::filesystem::exists(absent.reference));
    }

    TEST_CASE("kit_golden - update mode rewrites a reference that differs in any pixel, never one that is equal") {
        const testing::temp_directory folder = {};
        const kit_test::golden_files files{folder.file("reference/strip.jxl"), folder.file("output/strip")};
        const core::image reference = icon_strip();
        CONJURE_REQUIRE_OK(kit_test::save_jpeg_xl(reference, files.reference));
        const std::vector<char> before = file_bytes(files.reference);
        REQUIRE_FALSE(before.empty());
        testing::log_capture logs = {};

        // The same pixels: the reference is left as it is.
        const kit_test::golden_check same = kit_test::check_golden_files(files, reference, true);
        CHECK(same.passed);
        CHECK_FALSE(same.referenceWritten);
        CHECK(file_bytes(files.reference) == before);
        CHECK(logs.count(core::log_level::WARN) == 0);

        // A change the limits pass (a few scattered pixels) is written all the same, so the pull request shows it.
        core::image touched = reference;
        touched.set_pixel(10, 10, core::rgba8{255, 0, 255, 255});
        touched.set_pixel(30, 10, core::rgba8{255, 0, 255, 255});
        REQUIRE(kit_test::compare_kit_images(reference, touched).passed);
        const kit_test::golden_check rewritten = kit_test::check_golden_files(files, touched, true);
        CHECK(rewritten.passed);
        CHECK(rewritten.referenceWritten);
        CHECK(logs.contains(core::log_level::WARN, "was out of date"));
        const core::result<core::image> stored = kit_test::load_jpeg_xl(files.reference);
        CONJURE_REQUIRE_OK(stored);
        CHECK(kit_test::compare_kit_images(stored.value(), touched).identical);
        const std::vector<char> storedBytes = file_bytes(files.reference);
        CHECK(renderer::is_jpeg_xl(std::as_bytes(std::span(storedBytes))));
        CHECK_FALSE(std::filesystem::exists(files.output / "actual.png"));

        // A missing reference is written from the actual image.
        const kit_test::golden_files absent{folder.file("reference/absent.jxl"), folder.file("output/absent")};
        const kit_test::golden_check created = kit_test::check_golden_files(absent, reference, true);
        CHECK(created.passed);
        CHECK(created.referenceWritten);
        CHECK(std::filesystem::is_regular_file(absent.reference));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The goldens

    TEST_CASE("kit_golden - each Widget gallery section in six themes at 100 and 150 % matches [kit_visual]") {
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        gallery_bench bench;
        const kit::kit_context &kit = bench.kit;
        // The references decode on the editor's workers.
        core::jobs::job_system *jobs = bench.editor.context().engine_context().jobs;

        std::vector<std::string> compared = {};
        for (const f32 scale : kit_test::GOLDEN_SCALES) {
            const math::vec2 size(std::floor(GALLERY_WIDTH * scale), std::floor(GALLERY_HEIGHT * scale));
            bench.scope.set_display_size(size);
            for (const kit_test::golden_theme &entry : kit_test::GOLDEN_THEMES) {
                CAPTURE(entry.name);
                CAPTURE(scale);
                bench.show(fonts, entry.name, scale);
                const std::vector<gallery_section_box> sections = gallery_sections(
                  kit.record(),
                  size.x,
                  GALLERY_BOTTOM_MARGIN * scale
                );
                REQUIRE(sections.size() == GALLERY_SECTIONS.size());
                // The whole gallery fits its window, so no section is clipped: nothing reaches past its right edge,
                // and the last section ends above its bottom.
                f32 rightmost = 0.0f;
                for (const kit::record_item &item : kit.record().items()) {
                    rightmost = item.bounds.empty() ? rightmost : std::max(rightmost, item.bounds.max.x);
                }
                REQUIRE(rightmost <= size.x);
                REQUIRE(sections.back().bounds.max.y <= size.y);
                const theme_colour &backdrop = kit.tokens().colour(kit::colour_token::PANEL);
                const kit_test::frame_capture capture = kit_test::capture_frame(backdrop);
                CHECK(capture.stats.unknownTextures == 0);
                CHECK(capture.stats.outOfRangeTriangles == 0);
                CHECK(capture.stats.callbacksSkipped == 0);
                const std::string variant = kit_test::golden_variant(entry.file, scale);
                for (usize index = 0; index < sections.size(); ++index) {
                    const gallery_section_file &expected = GALLERY_SECTIONS[index];
                    CAPTURE(expected.title);
                    REQUIRE(sections[index].title == expected.title);
                    // Cropped to its content: right of it every column repeats the last (the panel, a rule).
                    const core::image whole = kit_test::crop(capture.image, sections[index].bounds);
                    REQUIRE_FALSE(whole.is_empty());
                    const f32 right = std::min(
                      static_cast<f32>(whole.width()),
                      static_cast<f32>(kit_test::content_width(whole)) + std::ceil(GALLERY_RIGHT_MARGIN * scale)
                    );
                    kit::rect content = sections[index].bounds;
                    content.max.x = content.min.x + right;
                    const core::image section = kit_test::crop(capture.image, content);
                    REQUIRE_FALSE(section.is_empty());
                    compare_golden(std::format("gallery/{}", expected.file), variant, section, jobs, compared);
                }
            }
        }
        if (!testing::environment().updateGoldens) {
            check_reference_folder("gallery", compared);
        }
    }

    TEST_CASE("kit_golden - the Widget gallery's enum list with a disabled name in six themes at 100 and 150 % matches "
      "[kit_visual]") {
        // The gallery's "Enum, a name disabled" field opened: its list with 8x greyed, as the Project Settings MSAA row
        // shows on a GPU without 8x. The list is a popup, which the section goldens never show open: this golden is
        // the opener and its list together. It is opened by ImGui's activation and closed without the keyboard, so no
        // keyboard navigation (and no focus ring it would draw in later variants) is turned on.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        gallery_bench bench;
        const kit::kit_context &kit = bench.kit;
        core::jobs::job_system *jobs = bench.editor.context().engine_context().jobs;

        std::vector<std::string> compared = {};
        for (const f32 scale : kit_test::GOLDEN_SCALES) {
            const math::vec2 size(std::floor(GALLERY_WIDTH * scale), std::floor(GALLERY_HEIGHT * scale));
            bench.scope.set_display_size(size);
            for (const kit_test::golden_theme &entry : kit_test::GOLDEN_THEMES) {
                CAPTURE(entry.name);
                CAPTURE(scale);
                bench.show(fonts, entry.name, scale);
                const kit::record_item *opener = kit.record().find("msaa");
                REQUIRE(opener != nullptr);
                ImGui::ActivateItemByID(opener->id);
                for (int index = 0; index < 3; ++index) {
                    bench.frame();
                }
                // The kit opens the list with BeginPopupEx, whose window is named "##Popup_%08x": the open popup
                // stack holds it.
                const ImGuiContext &imgui = *ImGui::GetCurrentContext();
                REQUIRE(imgui.OpenPopupStack.Size == 1);
                const ImGuiWindow *popup = imgui.OpenPopupStack[0].Window;
                REQUIRE(popup != nullptr);
                const kit::record_item *disabled = nullptr;
                for (const kit::record_item &item : kit.record().items()) {
                    if (item.kind == kit::widget_kind::LIST_ROW && kit.record().text_of(item) == "8x") {
                        disabled = &item;
                    }
                }
                REQUIRE(disabled != nullptr);
                CHECK(disabled->has(kit::item_state_flags::DISABLED));
                CHECK(disabled->text == kit::colour_token::DISABLED_TEXT);
                const kit::record_item *field = kit.record().find("msaa");
                REQUIRE(field != nullptr);

                const theme_colour &backdrop = kit.tokens().colour(kit::colour_token::PANEL);
                const kit_test::frame_capture capture = kit_test::capture_frame(backdrop);
                CHECK(capture.stats.unknownTextures == 0);
                CHECK(capture.stats.outOfRangeTriangles == 0);
                CHECK(capture.stats.callbacksSkipped == 0);
                // The opener and the list together, with a margin, on the image.
                const f32 margin = OPEN_LIST_MARGIN * scale;
                const math::vec2 popupMin(popup->Pos.x, popup->Pos.y);
                const math::vec2 popupMax(popup->Pos.x + popup->Size.x, popup->Pos.y + popup->Size.y);
                kit::rect area = {
                  math::vec2(std::min(field->bounds.min.x, popupMin.x), std::min(field->bounds.min.y, popupMin.y)),
                  math::vec2(std::max(field->bounds.max.x, popupMax.x), std::max(field->bounds.max.y, popupMax.y)),
                };
                area.min = math::vec2(std::max(0.0f, area.min.x - margin), std::max(0.0f, area.min.y - margin));
                area.max = math::vec2(std::min(size.x, area.max.x + margin), std::min(size.y, area.max.y + margin));
                const core::image open = kit_test::crop(capture.image, area);
                REQUIRE_FALSE(open.is_empty());
                const std::string variant = kit_test::golden_variant(entry.file, scale);
                compare_golden("gallery_open/choices", variant, open, jobs, compared);

                // Closed without the keyboard before the next variant.
                ImGui::ClosePopupToLevel(0, false);
                bench.frame();
                bench.frame();
                REQUIRE(imgui.OpenPopupStack.Size == 0);
            }
        }
        if (!testing::environment().updateGoldens) {
            check_reference_folder("gallery_open", compared);
        }
    }

    TEST_CASE("kit_golden - everyday Latin in every type role in Midnight at 100 and 150 % matches [kit_visual]") {
        // The characters the kit adds when a text first uses them (04b 3.16.2). One theme: the glyphs do not depend on
        // its colours. The render also leaves itself as review.png in the test output.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(math::vec2(LATIN_PAGE_WIDTH, LATIN_PAGE_HEIGHT));
        kit::kit_context kit = {};
        const kit::current_kit_scope current(kit);
        core::jobs::job_system *jobs = editor.context().engine_context().jobs;
        const kit_test::golden_theme &entry = kit_test::GOLDEN_THEMES.front();
        std::vector<std::string> compared = {};
        for (const f32 scale : kit_test::GOLDEN_SCALES) {
            CAPTURE(scale);
            scope.set_display_size(math::vec2(LATIN_PAGE_WIDTH * scale, LATIN_PAGE_HEIGHT * scale));
            kit_test::show_builtin_theme(editor, kit, entry.name, scale, fonts);
            const kit::typography &type = kit.type();
            const auto packed = [&kit](kit::colour_token token) {
                const theme_colour &colour = kit.tokens().colour(token);
                return IM_COL32(colour.r, colour.g, colour.b, colour.a);
            };
            const auto draw_page = [&]() {
                scope.begin_frame();
                ImDrawList *list = ImGui::GetForegroundDrawList();
                const f32 margin = LATIN_PAGE_MARGIN * scale;
                const f32 line = LATIN_LINE_HEIGHT * scale;
                math::vec2 pen(margin, margin);
                for (usize index = 0; index < kit::TYPE_ROLE_COUNT; ++index) {
                    const kit::type_role role = static_cast<kit::type_role>(index);
                    const std::string_view name = kit::to_string(role);
                    type.draw(list, kit::type_role::CAPTION, pen, packed(kit::colour_token::MUTED), name);
                    for (const std::string_view text : LATIN_LINES) {
                        const math::vec2 at(pen.x + 100.0f * scale, pen.y);
                        CHECK(at.x + type.measure(role, text).x <= LATIN_PAGE_WIDTH * scale);
                        type.draw(list, role, at, packed(kit::colour_token::STRONG), text);
                        pen.y += line;
                    }
                    pen.y += margin * 0.5f;
                }
                CHECK(pen.y <= LATIN_PAGE_HEIGHT * scale);
                scope.end_frame();
            };
            // The page brings more new characters than a frame is sure to have room for (text::MIN_FREE_GLYPHS): as in
            // the editor, the font texture grows between two frames and the next one draws what found no room.
            draw_page();
            while (kit.type().make_room()) {
                draw_page();
            }
            const theme_colour &backdrop = kit.tokens().colour(kit::colour_token::PANEL);
            const kit_test::frame_capture capture = kit_test::capture_frame(backdrop);
            CHECK(capture.stats.unknownTextures == 0);
            CHECK(capture.stats.outOfRangeTriangles == 0);
            const std::string variant = kit_test::golden_variant(entry.file, scale);
            const std::filesystem::path folder = kit_test::golden_output_root() / "latin" / variant;
            std::error_code failure = {};
            std::filesystem::create_directories(folder, failure);
            REQUIRE_MESSAGE(!failure, failure.message());
            CONJURE_CHECK_OK(capture.image.save_png(folder / "review.png"));
            compare_golden("latin/roles", variant, capture.image, jobs, compared);
        }
        if (!testing::environment().updateGoldens) {
            check_reference_folder("latin", compared);
        }
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("kit_golden - the Grid Sweeper default layout in six themes at 100 and 150 % matches [kit_visual]") {
        // The structural comparison's fixture and arrangement (its tabs open, its panels in front, the tree at its
        // top), at the client area times the scale. Each render also leaves itself in the test output twice, from the
        // same capture: render.png, masked as compared, and review.png, unmasked, what the editor really shows, which
        // the owner approves (editor UX round 2, section 0: it replaces the retired triptych's render and text mask).
        // Every render is made before any comparison: the console lists the log, and update mode logs a WARN for each
        // reference it writes, which a later render would show.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        editor_test::headless_editor_options options = {};
        options.projectName = "grid_sweeper";
        editor_test::headless_editor editor(options);
        core::jobs::job_system *jobs = editor.context().engine_context().jobs;
        const kit_test::grid_sweeper sweeper = kit_test::build_grid_sweeper(editor);
        imgui_frame_scope scope(math::vec2(kit_test::GRID_SWEEPER_WIDTH, kit_test::GRID_SWEEPER_HEIGHT));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        kit::kit_context kit;
        const kit::current_kit_scope current(kit);
        kit.set_canary_enabled(true);
        editor_workspace workspace;
        kit_test::grid_sweeper_layout layout(editor, workspace, scope, kit, fonts);

        std::vector<std::pair<std::string, core::image>> renders = {};
        for (const f32 scale : kit_test::GOLDEN_SCALES) {
            layout.arrange_golden(kit_test::GOLDEN_THEMES.front().name, scale);
            REQUIRE(editor.context().selection().primary().to_string() == sweeper.cell19);
            for (const kit_test::golden_theme &entry : kit_test::GOLDEN_THEMES) {
                CAPTURE(entry.name);
                CAPTURE(scale);
                layout.show(entry.name);
                layout.frames(2);
                const theme_colour &backdrop = kit.tokens().colour(kit::colour_token::PANEL);
                const kit_test::frame_capture capture = kit_test::capture_frame(backdrop);
                CHECK(capture.stats.unknownTextures == 0);
                CHECK(capture.stats.outOfRangeTriangles == 0);
                CHECK(capture.stats.callbacksSkipped == 0);
                core::image image = capture.image;
                const std::string_view build = workspace.status().segment(status_segment::BUILD);
                for (const kit::rect &area : volatile_areas(kit, layout, build)) {
                    kit_test::mask_area(image, area);
                }
                const std::string variant = kit_test::golden_variant(entry.file, scale);
                const std::filesystem::path folder = kit_test::golden_output_root() / "layout" / variant;
                std::error_code failure = {};
                std::filesystem::create_directories(folder, failure);
                REQUIRE_MESSAGE(!failure, failure.message());
                CONJURE_CHECK_OK(capture.image.save_png(folder / "review.png"));
                CONJURE_CHECK_OK(image.save_png(folder / "render.png"));
                renders.emplace_back(variant, std::move(image));
            }
        }
        std::vector<std::string> compared = {};
        for (const auto &[variant, image] : renders) {
            CAPTURE(variant);
            compare_golden("layout", variant, image, jobs, compared);
        }
        if (!testing::environment().updateGoldens) {
            check_reference_folder("layout", compared);
        }
    }
#endif

#endif
}
