#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "kit/golden/kit_golden.h"
#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/image.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/asset_properties_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/testing/temp_directory.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <functional>
#include <semaphore>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The Cut Sprite Sheet window (editor/ui/panels/sprite_sheet_window.h), opened and worked as a person does: from a
// picture's Properties, by its buttons, fields, and cells. Its preview's texture is in test_asset_pictures.cpp.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    /// <summary>
    /// The Properties of assets/fox.png, a new picture that is not cut yet.
    /// </summary>
    struct cutting_view {
        editor_test::headless_editor editor{editor_test::one_worker_options()};
        imgui_frame_scope scope{editor_ui_test::display_size()};
        editor_test::ui_kit uiKit{};
        asset_properties_panel panel{};

        cutting_view() :
            cutting_view(128, 64) {}

        cutting_view(u32 width, u32 height) {
            draw_fox(width, height);
            (void) editor.ok("asset.import", core::json::object({{"source", "fox.png"}}));
            const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto id = database.find_by_path("assets://fox.png");
            REQUIRE(id.has_value());
            panel.show(*id, true);
            wait_for([this] { return find("cut_sheet") != nullptr; });
            (void) editor.ok("history.clear");
            editor.clear_events();
        }

        [[nodiscard]] std::filesystem::path file(std::string_view name) const {
            return editor.project_directory() / "assets" / std::filesystem::path(name);
        }

        void draw_fox(u32 width, u32 height) const {
            core::image fox(width, height);
            fox.fill(core::rgba8{224, 122, 43, 255});
            CONJURE_REQUIRE_OK(fox.save_png(file("fox.png")));
        }

        [[nodiscard]] std::string meta() const {
            return editor_test::read_text_file(file("fox.png.meta"));
        }

        [[nodiscard]] core::json::document settings() const {
            const auto parsed = assets::parse_asset_meta(meta());
            CONJURE_REQUIRE_OK(parsed);
            return parsed.value().settings;
        }

        void frame(u32 count = 1) {
            for (u32 drawn = 0; drawn < count; ++drawn) {
                editor_ui_test::draw_kit_panel(editor, panel, scope);
            }
        }

        void wait_for(const std::function<bool()> &done) {
            frame();
            REQUIRE(editor_test::step_until([this] { frame(); }, done));
        }

        /// <summary>
        /// The window is drawn before the rest of Properties, so its widgets come first.
        /// </summary>
        [[nodiscard]] const kit::record_item *find(std::string_view key, usize skip = 0) {
            const auto &record = uiKit.kit().record();
            for (const auto &item : record.items()) {
                if (record.key_of(item) == key && skip-- == 0) {
                    return &item;
                }
            }
            return nullptr;
        }

        [[nodiscard]] const kit::record_item &at(std::string_view key, usize skip = 0) {
            const auto *item = find(key, skip);
            INFO(key);
            return CONJURE_REQUIRE_NOT_NULL(item);
        }

        [[nodiscard]] std::string text(std::string_view key, usize skip = 0) {
            return std::string(uiKit.kit().record().text_of(at(key, skip)));
        }

        [[nodiscard]] bool enabled(std::string_view key, usize skip = 0) {
            return !at(key, skip).has(kit::item_state_flags::DISABLED);
        }

        /// <summary>
        /// What the window says, above its buttons.
        /// </summary>
        [[nodiscard]] const kit::record_item *said(std::string_view words) {
            const auto &record = uiKit.kit().record();
            for (const auto &item : record.items()) {
                if (record.key_of(item) == "confirm") {
                    break;
                }
                if (record.text_of(item).find(words) != std::string_view::npos) {
                    return &item;
                }
            }
            return nullptr;
        }

        [[nodiscard]] bool says_problem(std::string_view words) {
            const auto *line = said(words);
            return line != nullptr && line->text == kit::colour_token::ERR;
        }

        /// <summary>
        /// The numbers on the cells, in their order.
        /// </summary>
        [[nodiscard]] std::vector<kit::record_item> numbers() {
            const auto area = at("cells").bounds;
            std::vector<kit::record_item> found = {};
            for (const auto &item : uiKit.kit().record().items()) {
                if (item.kind == kit::widget_kind::LABEL && item.role == kit::type_role::BADGE &&
                  area.contains(item.bounds.centre())) {
                    found.push_back(item);
                }
            }
            return found;
        }

        void press(std::string_view key, usize skip = 0) {
            const u32 id = at(key, skip).id;
            editor_ui_test::draw_kit_panel(editor, panel, scope, id);
            frame();
        }

        void add_clip(const char *words) {
            press("add_clip");
            frame();
            type(words);
        }

        void type(const char *words) {
            kit_test::type_text(words);
            frame();
            kit_test::key(ImGuiKey_Enter, true);
            frame();
            kit_test::key(ImGuiKey_Enter, false);
            frame(2);
        }

        void enter(std::string_view key, const char *words, usize skip = 0) {
            const kit::record_item field = at(key, skip);
            if (field.kind == kit::widget_kind::NUMBER_FIELD) {
                click(field.bounds.centre());
            } else {
                editor_ui_test::draw_kit_panel(editor, panel, scope, field.id);
                frame();
            }
            type(words);
        }

        void click(const math::vec2 &point) {
            for (const bool down : {false, false, true, false, false}) {
                scope.set_mouse(point, down);
                frame();
            }
        }

        /// <summary>
        /// A click on a pixel of the picture, which fills the width of its preview.
        /// </summary>
        void click_pixel(f32 x, f32 y, u32 width) {
            const auto area = at("cells").bounds;
            click(area.min + math::vec2(x, y) * (area.width() / static_cast<f32>(width)));
        }

        void choose(std::string_view way) {
            press("cut_by");
            const auto &record = uiKit.kit().record();
            const auto row = std::ranges::find_if(record.items(), [&](const kit::record_item &item) {
                const bool named = record.text_of(item).find(way) != std::string_view::npos;
                return named && item.kind == kit::widget_kind::LIST_ROW;
            });
            REQUIRE(row != record.items().end());
            editor_ui_test::draw_kit_panel(editor, panel, scope, row->id);
            frame(2);
        }

        [[nodiscard]] bool shown() {
            return find("confirm") != nullptr;
        }

        void open() {
            // After an import a job reads the settings again, and their rows are back once it has.
            wait_for([this] { return find("cut_sheet") != nullptr; });
            press("cut_sheet");
            wait_for([this] { return find("cells") != nullptr && said("Reading the picture...") == nullptr; });
            frame(2);
            REQUIRE(shown());
        }

        void grid(const char *columns, const char *rows) {
            enter("##columns", columns);
            enter("##rows", rows);
        }

        void cells(const char *width, const char *height, const char *margin, const char *spacing) {
            choose("Cell Size");
            enter("##width", width);
            enter("##height", height);
            enter("##margin", margin);
            enter("##spacing", spacing);
        }

        void apply() {
            press("confirm");
            wait_for([this] { return !shown(); });
        }

        [[nodiscard]] usize imports() const {
            return static_cast<usize>(std::ranges::count_if(editor.events(), [](const auto &event) {
                return event.name == "asset.imported";
            }));
        }
    };
}

TEST_SUITE("editor/ui/panels/sprite_sheet_window") {
    TEST_CASE("sprite_sheet_window - a picture's Properties open it and a grid tells the size of a frame") {
        cutting_view view = {};
        CHECK(view.text("cut_sheet") == "Cut Sprite Sheet...");
        CHECK_FALSE(view.shown());
        view.open();
        for (const std::string_view words : {"Cut Sprite Sheet", "fox.png", "128 × 64 px", "Cut By", "Columns", "Rows",
               "128 × 64 px per frame", "Frame 1 of 1", "Name", "Clips"}) {
            CAPTURE(words);
            CHECK(view.said(words) != nullptr);
        }
        CHECK(view.said("First Frame") == nullptr);
        CHECK(view.text("cut_by") == "Grid");
        CHECK(view.text("add_clip") == "Add Clip");
        CHECK(view.text("confirm") == "Apply");
        CHECK(view.text("cancel") == "Cancel");
        CHECK(view.enabled("confirm"));

        view.grid("4", "2");
        CHECK(view.said("32 × 32 px per frame") != nullptr);
        CHECK(view.said("Frame 1 of 8") != nullptr);
        CHECK(view.said("ignored") == nullptr);
        CHECK(view.enabled("confirm"));

        view.enter("##columns", "3");
        const auto &problem = CONJURE_REQUIRE_NOT_NULL(view.said("The grid must divide the picture exactly."));
        CHECK(problem.text == kit::colour_token::ERR);
        CHECK(view.said("px per frame") == nullptr);
        CHECK(view.said("No Frames") != nullptr);
        CHECK(view.numbers().empty());
        CHECK_FALSE(view.enabled("confirm"));
        CHECK_FALSE(view.enabled("previous"));
        CHECK_FALSE(view.enabled("next"));
        CHECK_FALSE(view.enabled("##frame_name"));
        view.enter("##columns", "2");
        CHECK(view.said("64 × 32 px per frame") != nullptr);
        CHECK(view.said("The grid must") == nullptr);
        CHECK(view.enabled("confirm"));
        CHECK_FALSE(view.settings().root()["spriteSheet"].is_object());
    }

    TEST_CASE("sprite_sheet_window - Cell Size counts whole cells and says what is left of the picture") {
        cutting_view view(146, 74);
        view.open();
        view.cells("32", "32", "2", "2");
        CHECK(view.text("cut_by") == "Cell Size");
        for (const std::string_view words : {"Width", "Height", "Margin", "Spacing", "Pixels", "146 × 74 px",
               "4 × 2 frames", "Frame 1 of 8"}) {
            CAPTURE(words);
            CHECK(view.said(words) != nullptr);
        }
        CHECK(view.said("Columns") == nullptr);
        const auto &unused = CONJURE_REQUIRE_NOT_NULL(
          view.said("10 px on the right and 6 px at the bottom will be ignored.")
        );
        CHECK(unused.text == kit::colour_token::WARNING);
        CHECK(view.enabled("confirm"));

        SUBCASE("one side alone") {
            view.enter("##margin", "0");
            view.enter("##spacing", "0");
            view.enter("##height", "37");
            const auto &right = CONJURE_REQUIRE_NOT_NULL(view.said("will be ignored."));
            CHECK(view.uiKit.kit().record().text_of(right) == "18 px on the right will be ignored.");
            view.enter("##width", "73");
            CHECK(view.said("will be ignored.") == nullptr);
            view.enter("##height", "32");
            const auto &bottom = CONJURE_REQUIRE_NOT_NULL(view.said("will be ignored."));
            CHECK(view.uiKit.kit().record().text_of(bottom) == "10 px at the bottom will be ignored.");
        }
        SUBCASE("no whole cell") {
            view.enter("##width", "145");
            CHECK(view.says_problem("No whole cell fits after the margin."));
            CHECK_FALSE(view.enabled("confirm"));
        }
        SUBCASE("more frames than a sheet can have") {
            view.enter("##margin", "0");
            view.enter("##spacing", "0");
            view.enter("##width", "1");
            view.enter("##height", "1");
            CHECK(view.says_problem("A sheet can have at most 4096 frames."));
            CHECK_FALSE(view.enabled("confirm"));
        }
        SUBCASE("Apply writes all four numbers") {
            view.apply();
            const auto expected = core::json::object({
              {"mode", "cell"}, {"x", 32}, {"y", 32}, {"margin", 2}, {"spacing", 2}, {"clips", core::json::array({})}
            });
            CHECK(view.settings().root()["spriteSheet"] == expected.root());
            view.open();
            CHECK(view.text("##margin") == "2");
            CHECK(view.said("4 × 2 frames") != nullptr);
        }
    }

    TEST_CASE("sprite_sheet_window - the other way to cut starts from the same cells") {
        cutting_view view = {};
        view.open();
        view.grid("4", "2");
        view.choose("Cell Size");
        CHECK(view.text("##width") == "32");
        CHECK(view.text("##height") == "32");
        CHECK(view.text("##margin") == "0");
        CHECK(view.text("##spacing") == "0");
        CHECK(view.said("4 × 2 frames") != nullptr);
        view.enter("##width", "64");
        view.choose("Grid");
        CHECK(view.text("##columns") == "2");
        CHECK(view.text("##rows") == "2");
        // Numbers that cut nothing are nothing to start from. The other way keeps its own.
        view.enter("##columns", "3");
        view.choose("Cell Size");
        CHECK(view.text("##width") == "64");
        CHECK(view.said("2 × 2 frames") != nullptr);
        // Cells that are no squares.
        view.choose("Grid");
        view.grid("4", "1");
        view.choose("Cell Size");
        CHECK(view.text("##width") == "32");
        CHECK(view.text("##height") == "64");
        CHECK(view.said("4 × 1 frames") != nullptr);
    }

    TEST_CASE("sprite_sheet_window - its rows stand where they were drawn") {
        cutting_view view(146, 74);
        view.open();
        view.add_clip("Run");
        const auto left = view.at("cut").bounds.min.x;
        const auto span = [&](std::string_view key) {
            const auto &bounds = view.at(key).bounds;
            return math::vec2(bounds.min.x - left, bounds.max.x - left);
        };
        CHECK(view.at("cut").bounds.width() == 512.0f);
        CHECK(span("cut_by") == math::vec2(46.0f, 146.0f));
        CHECK(span("##columns") == math::vec2(220.0f, 266.0f));
        CHECK(span("##rows") == math::vec2(317.0f, 363.0f));
        CHECK(CONJURE_REQUIRE_NOT_NULL(view.said("px per frame")).bounds.max.x == left + 512.0f);
        view.cells("32", "32", "2", "2");
        CHECK(span("##width") == math::vec2(220.0f, 266.0f));
        CHECK(span("##height") == math::vec2(339.0f, 385.0f));
        CHECK(span("##margin") == span("##width"));
        CHECK(span("##spacing") == span("##height"));
        CHECK(view.at("##margin").bounds.min.y - view.at("##width").bounds.min.y == 33.0f);
        CHECK(CONJURE_REQUIRE_NOT_NULL(view.said("4 × 2 frames")).bounds.max.x == left + 512.0f);
        CHECK(CONJURE_REQUIRE_NOT_NULL(view.said("Pixels")).bounds.max.x == left + 512.0f);

        CHECK(view.at("next").bounds.min.x - view.at("previous").bounds.min.x == 31.0f);
        CHECK(view.at("##frame_name").bounds.max.x == left + 512.0f);
        CHECK(view.at("add_clip").bounds.max.x == left + 512.0f);
        CHECK(span("##clip_name") == math::vec2(0.0f, 201.0f));
        CHECK(span("##first") == math::vec2(209.0f, 301.0f));
        CHECK(span("##last") == math::vec2(309.0f, 401.0f));
        CHECK(span("##fps") == math::vec2(409.0f, 478.0f));
        CHECK(span("delete") == math::vec2(486.0f, 512.0f));
        const std::array captions = {
            std::pair{"First Frame", 209.0f}, std::pair{"Last Frame", 309.0f}, std::pair{"FPS", 409.0f}
        };
        for (const auto &[caption, column] : captions) {
            CAPTURE(caption);
            const auto &item = CONJURE_REQUIRE_NOT_NULL(view.said(caption));
            CHECK(item.bounds.min.x == left + column);
            CHECK(item.text == kit::colour_token::MUTED);
        }

        // From top to bottom: the numbers, the picture, what is left of it, the frame, a line, and the clips.
        const auto unused = CONJURE_REQUIRE_NOT_NULL(view.said("will be ignored.")).bounds;
        const auto rows = {
            view.at("cut").bounds, view.at("cells").bounds, unused, view.at("frame").bounds, view.at("rule").bounds,
            view.at("clips").bounds, view.at("##clip_name").bounds, view.at("confirm").bounds
        };
        CHECK(std::ranges::adjacent_find(rows, [](const kit::rect &above, const kit::rect &below) {
            return above.max.y > below.min.y;
        }) == rows.end());
        CHECK(view.at("confirm").bounds.max.x < view.at("cancel").bounds.min.x);
        const auto &size = CONJURE_REQUIRE_NOT_NULL(view.said("146 × 74 px"));
        CHECK(size.bounds.max.y < view.at("cut").bounds.min.y);
        CHECK(size.bounds.max.x < view.at("prompt_close").bounds.min.x);
    }

    TEST_CASE("sprite_sheet_window - a click or the arrows select a frame and Name names it") {
        cutting_view view(146, 74);
        view.open();
        view.cells("32", "32", "2", "2");
        CHECK(view.numbers().front().text == kit::colour_token::ACCENT_FILL_TEXT);
        CHECK_FALSE(view.enabled("previous"));
        view.click_pixel(52.0f, 52.0f, 146);
        CHECK(view.said("Frame 6 of 8") != nullptr);
        const auto numbers = view.numbers();
        REQUIRE(numbers.size() == 8);
        for (usize index = 0; index < numbers.size(); ++index) {
            CAPTURE(index);
            CHECK(view.uiKit.kit().record().text_of(numbers[index]) == std::to_string(index + 1));
            const bool selected = index == 5;
            CHECK((numbers[index].text == kit::colour_token::ACCENT_FILL_TEXT) == selected);
        }
        // Between two cells, on the margin, and on what is ignored there is no frame.
        const std::array nowhere = {
            math::vec2(35.0f, 16.0f), math::vec2(16.0f, 35.0f), math::vec2(1.0f, 16.0f), math::vec2(141.0f, 16.0f),
            math::vec2(16.0f, 72.0f)
        };
        for (const auto &pixel : nowhere) {
            CAPTURE(pixel.x);
            CAPTURE(pixel.y);
            view.click_pixel(pixel.x, pixel.y, 146);
            CHECK(view.said("Frame 6 of 8") != nullptr);
        }

        CHECK(view.text("##frame_name") == "Frame 6");
        view.enter("##frame_name", "Jump");
        CHECK(view.text("##frame_name") == "Jump");
        view.press("next");
        CHECK(view.said("Frame 7 of 8") != nullptr);
        CHECK(view.text("##frame_name") == "Frame 7");
        view.press("next");
        CHECK(view.said("Frame 8 of 8") != nullptr);
        CHECK_FALSE(view.enabled("next"));
        view.press("previous");
        view.press("previous");
        CHECK(view.text("##frame_name") == "Jump");
        view.apply();
        const auto names = view.settings();
        const auto list = names.root()["spriteSheet"]["names"];
        REQUIRE(list.size() == 8);
        CHECK(list[0].as_string() == "Frame 1");
        CHECK(list[5].as_string() == "Jump");
        CHECK(list[7].as_string() == "Frame 8");

        // With its number for a name again, no frame has one, and the setting lists none.
        view.open();
        view.click_pixel(52.0f, 52.0f, 146);
        CHECK(view.text("##frame_name") == "Jump");
        view.enter("##frame_name", "Frame 6");
        view.apply();
        CHECK_FALSE(view.settings().root()["spriteSheet"].contains("names"));
        CHECK(view.settings().root()["spriteSheet"]["margin"].as_u64() == 2);
    }

    TEST_CASE("sprite_sheet_window - cells too small for their numbers show none") {
        cutting_view view = {};
        view.open();
        view.grid("4", "2");
        CHECK(view.numbers().size() == 8);
        view.grid("64", "32");
        CHECK(view.said("Frame 1 of 2048") != nullptr);
        CHECK(view.numbers().empty());
        CHECK(view.enabled("confirm"));
        // The fourth cell of the third row.
        view.click_pixel(7.0f, 5.0f, 128);
        CHECK(view.said("Frame 132 of 2048") != nullptr);
    }

    TEST_CASE("sprite_sheet_window - clips are added, checked, and deleted in the window") {
        cutting_view view = {};
        view.open();
        view.grid("4", "2");
        view.add_clip("Run");
        CHECK(view.text("##clip_name") == "Run");
        CHECK(view.text("##first") == "1");
        CHECK(view.text("##last") == "8");
        CHECK(view.text("##fps") == "12");
        view.add_clip("Idle");
        CHECK(view.text("##clip_name", 1) == "Idle");
        CHECK(view.enabled("confirm"));

        view.enter("##first", "5", 1);
        view.enter("##last", "3", 1);
        CHECK(view.says_problem("Clip 'Idle' ends before it starts."));
        CHECK_FALSE(view.enabled("confirm"));
        view.enter("##last", "9", 1);
        CHECK(view.says_problem("Clip 'Idle' ends at frame 9, but the picture has 8 frames."));
        CHECK_FALSE(view.enabled("confirm"));
        view.enter("##last", "7", 1);
        view.enter("##fps", "24", 1);
        CHECK_FALSE(view.says_problem("Clip"));
        CHECK(view.enabled("confirm"));

        view.press("delete");
        CHECK(view.find("##clip_name", 1) == nullptr);
        CHECK(view.text("##clip_name") == "Idle");
        CHECK(view.text("##first") == "5");
        view.enter("##rows", "1");
        CHECK(view.says_problem("Clip 'Idle' ends at frame 7, but the picture has 4 frames."));
        view.enter("##rows", "2");
        view.apply();
        const auto idle = core::json::object({{"name", "Idle"}, {"first", 5}, {"last", 7}, {"fps", 24}});
        const auto settings = view.settings();
        const auto clips = settings.root()["spriteSheet"]["clips"];
        REQUIRE(clips.size() == 1);
        CHECK(clips[0] == idle.root());
    }

    TEST_CASE("sprite_sheet_window - a refused name has the parser's own words") {
        cutting_view view = {};
        view.open();
        view.grid("4", "2");
        SUBCASE("a frame like another") {
            view.enter("##frame_name", "Frame 2");
            CHECK(view.says_problem("Use distinct, nonblank frame names of up to 64 bytes"));
            CHECK_FALSE(view.enabled("confirm"));
            view.enter("##frame_name", "Stand");
            CHECK_FALSE(view.says_problem("Use distinct"));
        }
        SUBCASE("a clip like another") {
            view.add_clip("Run");
            view.add_clip("Run");
            CHECK(view.says_problem("Use distinct, nonblank clip names of up to 64 bytes"));
            CHECK_FALSE(view.enabled("confirm"));
            view.enter("##clip_name", "Run Left", 1);
            CHECK_FALSE(view.says_problem("Use distinct"));
        }
        SUBCASE("a name that scenes read as a number") {
            view.add_clip("#0123456789abcdef");
            CHECK(view.says_problem("Rename clip 1 '#0123456789abcdef'."));
            CHECK_FALSE(view.enabled("confirm"));
            view.enter("##clip_name", "Run");
            CHECK_FALSE(view.says_problem("Rename clip"));
        }
        CHECK(view.enabled("confirm"));
    }

    TEST_CASE("sprite_sheet_window - a long list of clips scrolls to the new one") {
        cutting_view view = {};
        view.open();
        for (u32 count = 1; count <= 9; ++count) {
            view.press("add_clip");
            view.frame(2);
            REQUIRE(view.find("##clip_name", count - 1) != nullptr);
        }
        view.type("Last");
        CHECK(view.text("##clip_name", 8) == "Last");
        CHECK(view.at("##clip_name", 8).has(kit::item_state_flags::VISIBLE));
        CHECK_FALSE(view.at("##clip_name").has(kit::item_state_flags::VISIBLE));
        CHECK(view.at("##clip_name", 8).bounds.max.y < view.at("confirm").bounds.min.y);
        // The list is as tall as the rows it shows, not as all nine.
        CHECK(view.at("confirm").bounds.min.y - view.at("clips").bounds.max.y < 6.0f * 32.0f);
        CHECK(view.enabled("confirm"));
    }

    TEST_CASE("sprite_sheet_window - Apply imports once with the edits that wait, and one Undo takes it back") {
        cutting_view view = {};
        const auto before = view.meta();
        REQUIRE(view.panel.stage(view.editor.context(), "pixelsPerUnit", core::json::init_value(65).to_document()));
        view.open();
        view.grid("4", "2");
        view.add_clip("Run");
        CHECK(view.meta() == before);
        CHECK(view.imports() == 0);
        view.press("confirm");
        CHECK(view.said("Importing fox.png...") != nullptr);
        CHECK_FALSE(view.enabled("confirm"));
        CHECK_FALSE(view.enabled("##columns"));
        CHECK_FALSE(view.enabled("add_clip"));
        CHECK(view.meta() == before);
        view.wait_for([&view] { return !view.shown(); });
        view.frame(3);
        CHECK(view.imports() == 1);
        const auto expected = core::json::object({
          {"mode", "grid"},
          {"x", 4},
          {"y", 2},
          {"clips", core::json::array({core::json::object({{"name", "Run"}, {"first", 1}, {"last", 8}, {"fps", 12}})})}
        });
        CHECK(view.settings().root()["spriteSheet"] == expected.root());
        CHECK(view.settings().root()["pixelsPerUnit"].as_f64() == 65.0);
        CHECK_FALSE(view.panel.can_undo_waiting(view.editor.context()));
        CHECK(view.editor.context().undo().size() == 1);
        (void) view.editor.ok("history.undo");
        CHECK(view.meta() == before);
        view.frame(2);
        view.open();
        CHECK(view.text("##columns") == "1");
        CHECK(view.find("##clip_name") == nullptr);
    }

    TEST_CASE("sprite_sheet_window - a refused save explains the read-only settings file and keeps the cut") {
        cutting_view view = {};
        view.open();
        view.grid("4", "2");
        const auto before = view.meta();
        const auto file = view.file("fox.png.meta");
        std::error_code error = {};
        const auto saved = std::filesystem::status(file, error).permissions();
        REQUIRE_FALSE(error);
        std::filesystem::permissions(file, std::filesystem::perms::owner_read, error);
        REQUIRE_FALSE(error);
        view.editor.log().allow_errors();
        view.press("confirm");
        view.frame(4);
        std::filesystem::permissions(file, saved, error);
        REQUIRE_FALSE(error);
        REQUIRE(view.shown());
        CHECK(view.says_problem("assets://fox.png.meta"));
        CHECK(view.says_problem("The file is read-only."));
        CHECK(view.says_problem("try again."));
        CHECK_FALSE(view.says_problem("IO_ERROR"));
        CHECK_FALSE(view.says_problem("replace '"));
        CHECK(view.text("##columns") == "4");
        CHECK(view.meta() == before);
        CHECK(view.editor.context().undo().size() == 0);
    }

    TEST_CASE("sprite_sheet_window - Apply without a change closes it and imports nothing") {
        cutting_view view = {};
        view.open();
        view.grid("4", "2");
        view.apply();
        const auto before = view.meta();
        view.editor.clear_events();
        view.open();
        CHECK(view.text("##columns") == "4");
        view.apply();
        CHECK(view.meta() == before);
        CHECK(view.imports() == 0);
        CHECK(view.editor.context().undo().size() == 1);
    }

    TEST_CASE("sprite_sheet_window - Cancel, Escape, and closing Properties lose only its own edits") {
        cutting_view view = {};
        auto &context = view.editor.context();
        const auto before = view.meta();
        REQUIRE(view.panel.stage(context, "pixelsPerUnit", core::json::init_value(65).to_document()));
        view.open();
        view.grid("4", "2");
        SUBCASE("Cancel") {
            view.press("cancel");
        }
        SUBCASE("Escape") {
            kit_test::key(ImGuiKey_Escape, true);
            view.frame();
            kit_test::key(ImGuiKey_Escape, false);
            view.frame();
        }
        SUBCASE("Cancel while the import waits") {
            editor_ui_test::draw_kit_panel(view.editor, view.panel, view.scope, view.at("confirm").id);
            view.press("cancel");
        }
        SUBCASE("closing Properties") {
            view.panel.set_open(false);
            view.frame(2);
            view.panel.set_open(true);
        }
        view.frame(3);
        CHECK_FALSE(view.shown());
        CHECK(view.meta() == before);
        CHECK(view.imports() == 0);
        CHECK(view.panel.can_undo_waiting(context));
        view.open();
        CHECK(view.text("##columns") == "1");
    }

    TEST_CASE("sprite_sheet_window - closing Properties discards a cut just before import") {
        cutting_view view = {};
        const auto before = view.meta();
        view.open();
        view.grid("4", "2");
        view.press("confirm");
        REQUIRE(view.said("Importing fox.png...") != nullptr);
        // The second progress frame makes the cut due on the next update, even without another draw.
        view.frame();
        REQUIRE(view.imports() == 0);
        view.panel.set_open(false);
        view.panel.update(view.editor.context());
        CHECK(view.imports() == 0);
        CHECK(view.meta() == before);
    }

    TEST_CASE("sprite_sheet_window - Apply overwrites nothing when the picture is another one by now") {
        std::string sidecar = "fox.png.meta";
        std::string_view reason = {};
        std::function<void(cutting_view &)> change = {};
        SUBCASE("drawn again") {
            reason = "fox.png has changed since this window opened.";
            change = [](cutting_view &view) { view.draw_fox(256, 64); };
        }
        SUBCASE("renamed") {
            sidecar = "hare.png.meta";
            reason = "fox.png was renamed or moved.";
            change = [](cutting_view &view) {
                (void) view.editor.ok("asset.move", core::json::object({{"moves", core::json::array({
                  core::json::object({{"from", "assets://fox.png"}, {"to", "assets://hare.png"}})
                })}}));
            };
        }
        SUBCASE("deleted") {
            reason = "fox.png was deleted or moved.";
            change = [](cutting_view &view) {
                std::error_code failure = {};
                REQUIRE(std::filesystem::remove(view.file("fox.png"), failure));
            };
        }
        SUBCASE("imported with other settings") {
            reason = "The import settings of fox.png have changed";
            change = [](cutting_view &view) {
                const auto options = core::json::object({{"filter", "point"}});
                (void) view.editor.ok("asset.import", core::json::object({
                  {"source", "fox.png"}, {"options", options}
                }));
            };
        }
        // The click is checked, and so is the moment of the import after it.
        for (const bool afterClick : {false, true}) {
            CAPTURE(afterClick);
            cutting_view view = {};
            view.open();
            view.grid("4", "2");
            if (afterClick) {
                editor_ui_test::draw_kit_panel(view.editor, view.panel, view.scope, view.at("confirm").id);
            }
            change(view);
            const auto before = editor_test::read_text_file(view.file(sidecar));
            const auto entries = view.editor.context().undo().size();
            view.editor.clear_events();
            if (!afterClick) {
                view.press("confirm");
            }
            view.frame(4);
            REQUIRE(view.shown());
            CHECK(view.says_problem(reason));
            CHECK_FALSE(view.enabled("confirm"));
            CHECK(editor_test::read_text_file(view.file(sidecar)) == before);
            CHECK(view.imports() == 0);
            CHECK(view.editor.context().undo().size() == entries);
            view.press("cancel");
            CHECK_FALSE(view.shown());
        }
    }

    TEST_CASE("sprite_sheet_window - a picture that cannot be shown is still cut by numbers") {
        cutting_view view = {};
        const auto path = view.file("fox.png");
        const auto written = std::filesystem::last_write_time(path);
        const auto fox = editor_test::read_text_file(path);
        const auto before = view.meta();
        auto &files = view.editor.context().filesystem();
        const auto write = [&](std::string_view bytes) {
            CONJURE_REQUIRE_OK(files.write_text_file("assets://fox.png", bytes));
            std::filesystem::last_write_time(path, written);
        };
        write(std::string(fox.size(), 'x'));
        view.open();
        CHECK(view.said("This picture can't be shown. You can still cut it by numbers.") != nullptr);
        CHECK(view.said(" px") == nullptr);
        view.grid("4", "2");
        CHECK(view.said("Frame 1 of 8") != nullptr);
        CHECK(view.enabled("confirm"));

        SUBCASE("the import can read it") {
            write(fox);
            view.press("next");
            view.enter("##frame_name", "Leap");
            view.apply();
            const auto settings = view.settings();
            CHECK(settings.root()["spriteSheet"]["x"].as_u64() == 4);
            CHECK(settings.root()["spriteSheet"]["names"][1].as_string() == "Leap");
        }
        SUBCASE("the import refuses the numbers, and the window keeps them") {
            write(fox);
            view.editor.log().allow_errors();
            view.enter("##columns", "3");
            CHECK(view.enabled("confirm"));
            view.press("confirm");
            view.frame(4);
            REQUIRE(view.shown());
            CHECK(view.says_problem("The grid must divide the picture exactly."));
            CHECK(view.text("##columns") == "3");
            CHECK(view.meta() == before);
            CHECK(view.editor.context().undo().size() == 0);
            CHECK_FALSE(view.panel.can_undo_waiting(view.editor.context()));
            view.enter("##columns", "4");
            CHECK(view.said("The grid must") == nullptr);
            view.apply();
            CHECK(view.settings().root()["spriteSheet"]["x"].as_u64() == 4);
        }
    }

    TEST_CASE("sprite_sheet_window - the editor goes on while a job reads the picture") {
        cutting_view view = {};
        auto &jobs = CONJURE_REQUIRE_NOT_NULL(view.editor.context().engine_context().jobs);
        REQUIRE(jobs.worker_count() == 1);
        std::binary_semaphore entered(0);
        std::binary_semaphore release(0);
        const auto held = jobs.schedule([&] {
            entered.release();
            release.acquire();
        });
        entered.acquire();
        view.press("cut_sheet");
        view.frame(3);
        CHECK(view.said("Reading the picture...") != nullptr);
        CHECK_FALSE(view.enabled("confirm"));
        // What is typed meanwhile stays.
        view.enter("##columns", "4");
        bool closed = false;
        SUBCASE("then shows it") {}
        SUBCASE("closed before it is read") {
            closed = true;
            view.press("cancel");
            CHECK_FALSE(view.shown());
        }
        release.release();
        jobs.wait(held);
        if (closed) {
            view.open();
            CHECK(view.text("##columns") == "1");
            return;
        }
        view.wait_for([&view] { return view.said("Reading the picture...") == nullptr; });
        view.frame();
        CHECK(view.said("32 × 64 px per frame") != nullptr);
        CHECK(view.enabled("confirm"));
    }

    // Both approved drawings of the window, without the picture itself, which only a renderer has: compared with
    // tests/editor/data/kit_golden/dialogs/cut_sprite_sheet_<way>/<variant>.jxl under the kit's limits. Each render
    // also leaves review.png in the test output.
    TEST_CASE("sprite_sheet_window - both ways to cut in Midnight at 100 and 150 % match [kit_visual]") {
        // bundled_font_folder() starts an editor of its own: it is asked for before this case's.
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        bool byCell = false;
        std::string name = "dialogs/cut_sprite_sheet_grid";
        SUBCASE("Grid") {}
        SUBCASE("Cell Size") {
            byCell = true;
            name = "dialogs/cut_sprite_sheet_cell";
        }
        cutting_view view(byCell ? 146 : 128, byCell ? 74 : 64);
        std::vector<std::pair<std::string, core::image>> renders = {};
        for (const f32 scale : kit_test::GOLDEN_SCALES) {
            CAPTURE(scale);
            view.scope.set_display_size(math::vec2(std::floor(1280.0f * scale), std::floor(800.0f * scale)));
            kit_test::show_builtin_theme(view.editor, view.uiKit.kit(), "Midnight", scale, fonts);
            view.scope.set_mouse(math::vec2(-100000.0f, -100000.0f), false);
            view.frame(3);
            view.open();
            if (byCell) {
                view.cells("32", "32", "2", "2");
            } else {
                view.grid("4", "2");
            }
            for (u32 next = 0; next < 5; ++next) {
                view.press("next");
            }
            view.add_clip("Idle");
            view.enter("##last", "4");
            view.add_clip("Run");
            view.enter("##first", "5", 1);
            // Nothing is edited or pointed at in the drawings.
            view.click(view.at("rule").bounds.centre());
            view.scope.set_mouse(math::vec2(-100000.0f, -100000.0f), false);
            view.frame(8);
            const kit_test::frame_capture capture = kit_test::capture_frame(
              view.uiKit.kit().tokens().colour(kit::colour_token::PANEL)
            );
            CHECK(capture.stats.unknownTextures == 0);
            CHECK(capture.stats.outOfRangeTriangles == 0);
            CHECK(capture.stats.callbacksSkipped == 0);
            // The window, from its first row and its last button: its title is 20 high, with a gap of 12 below it.
            const f32 around = 16.0f * scale;
            const math::vec2 corner = view.at("cut").bounds.min - math::vec2(around, around + 32.0f * scale);
            const math::vec2 end = view.at("cancel").bounds.max + math::vec2(around, around);
            const core::image dialog = kit_test::crop(capture.image, kit::rect{corner, end});
            REQUIRE_FALSE(dialog.is_empty());
            const std::string variant = kit_test::golden_variant("midnight", scale);
            const auto folder = kit_test::golden_output_root() / std::filesystem::path(name) / variant;
            std::error_code failure = {};
            std::filesystem::create_directories(folder, failure);
            REQUIRE_MESSAGE(!failure, failure.message());
            CONJURE_CHECK_OK(dialog.save_png(folder / "review.png"));
            renders.emplace_back(variant, dialog);
            view.press("cancel");
            REQUIRE_FALSE(view.shown());
        }
        for (const auto &[variant, image] : renders) {
            CAPTURE(variant);
            const kit_test::golden_check check = kit_test::check_golden(name, variant, image);
            CHECK_MESSAGE(check.passed, check.message);
        }
    }

    TEST_CASE("sprite_sheet_window - without frames there is none to go to, and the chosen one is kept") {
        cutting_view view = {};
        view.open();
        view.grid("4", "2");
        view.press("next");
        view.press("next");
        REQUIRE(view.said("Frame 3 of 8") != nullptr);
        view.enter("##columns", "3");
        CHECK(view.said("No Frames") != nullptr);
        CHECK_FALSE(view.enabled("previous"));
        CHECK_FALSE(view.enabled("next"));
        view.enter("##columns", "4");
        CHECK(view.said("Frame 3 of 8") != nullptr);
        CHECK(view.enabled("previous"));
        CHECK(view.enabled("next"));
        // A cut without the chosen frame goes to its last one.
        view.grid("2", "1");
        CHECK(view.said("Frame 2 of 2") != nullptr);
        CHECK(view.text("##frame_name") == "Frame 2");
        CHECK(view.enabled("previous"));
        CHECK_FALSE(view.enabled("next"));
    }

    TEST_CASE("sprite_sheet_window - no frame's number and no frame's size is cut") {
        const std::filesystem::path fonts = editor_test::bundled_font_folder();
        const auto needed = [](cutting_view &view, kit::type_role role, std::string_view words) {
            return view.uiKit.kit().metrics().measure(role, words).x;
        };
        SUBCASE("where one in the middle is wider than the last") {
            cutting_view view(1100, 20);
            kit_test::show_builtin_theme(view.editor, view.uiKit.kit(), "Midnight", 1.0f, fonts);
            view.open();
            const std::array wide = {std::pair{"11", "Frame 10 of 11"}, std::pair{"110", "Frame 104 of 110"}};
            for (const auto &[columns, middle] : wide) {
                CAPTURE(columns);
                view.grid(columns, "1");
                const auto &place = CONJURE_REQUIRE_NOT_NULL(view.said("Frame 1 of"));
                CHECK(needed(view, kit::type_role::CONTROL, middle) <= place.bounds.width());
            }
        }
        SUBCASE("the size of a large one") {
            cutting_view view(2048, 1024);
            kit_test::show_builtin_theme(view.editor, view.uiKit.kit(), "Midnight", 1.0f, fonts);
            view.open();
            view.grid("2", "1");
            const auto &large = CONJURE_REQUIRE_NOT_NULL(view.said("1024 × 1024 px"));
            const auto words = view.uiKit.kit().record().text_of(large);
            CHECK(needed(view, kit::type_role::BODY, words) <= large.bounds.width());
            CHECK(words == "1024 × 1024 px");
            view.grid("4", "2");
            CHECK(view.said("512 × 512 px per frame") != nullptr);
            // The widest one that keeps all of its words.
            const f32 most = needed(view, kit::type_role::BODY, "640 × 480 px per frame");
            CHECK(most <= CONJURE_REQUIRE_NOT_NULL(view.said("px per frame")).bounds.width());
        }
    }

    TEST_CASE("sprite_sheet_window - its buttons stay on the screen however many clips there are") {
        cutting_view view = {};
        // What Windows leaves of 1920 × 1080 pixels at 150 %.
        constexpr math::vec2 SCREEN(1280.0f, 720.0f);
        view.scope.set_display_size(SCREEN);
        view.frame(2);
        view.open();
        for (u32 clips = 0; clips < 7; ++clips) {
            CAPTURE(clips);
            CHECK(view.at("confirm").bounds.max.y <= SCREEN.y);
            CHECK(view.at("cut").bounds.min.y >= 0.0f);
            view.press("add_clip");
            view.frame(2);
        }
        CHECK(view.at("confirm").bounds.max.y <= SCREEN.y);
        view.press("cancel");
        CHECK_FALSE(view.shown());
    }

    TEST_CASE("sprite_sheet_window - another project closes it, a copy of this one too") {
        cutting_view view = {};
        const conjure::testing::temp_directory folder{};
        const auto other = folder.path() / "Other";
        std::error_code failed = {};
        std::filesystem::copy(
          view.editor.project_directory(), other, std::filesystem::copy_options::recursive, failed
        );
        REQUIRE_FALSE(failed);
        view.editor.trust_project(other);
        const auto original = CONJURE_REQUIRE_NOT_NULL(view.editor.context().project()).root_directory();
        view.open();
        view.grid("4", "2");
        // In the editor, the panel and its search for the files that use the picture go before the old project does.
        // This panel stays, so let the search end first: it reads the old project in a thread of its own.
        view.wait_for([&view] {
            const auto &record = view.uiKit.kit().record();
            return std::ranges::any_of(record.items(), [&record](const kit::record_item &item) {
                return record.text_of(item) == "Not used by any scene or prefab";
            });
        });
        SUBCASE("while it stands open") {}
        SUBCASE("while the import waits") {
            editor_ui_test::draw_kit_panel(view.editor, view.panel, view.scope, view.at("confirm").id);
        }
        (void) view.editor.ok(
          "project.open", core::json::object({{"path", other.generic_string()}, {"discard", true}})
        );
        view.editor.pump(1);
        REQUIRE(CONJURE_REQUIRE_NOT_NULL(view.editor.context().project()).root_directory() != original);
        view.frame(6);
        CHECK_FALSE(view.shown());
        CHECK_FALSE(kit::any_modal_open());
        CHECK(view.imports() == 0);
        const auto copied = assets::parse_asset_meta(
          editor_test::read_text_file(other / "assets" / "fox.png.meta")
        );
        CONJURE_REQUIRE_OK(copied);
        CHECK_FALSE(copied.value().settings.root()["spriteSheet"].is_object());
    }

    TEST_CASE("sprite_sheet_window - the keyboard alone cuts a picture") {
        cutting_view view = {};
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        view.open();
        const auto tap = [&view](ImGuiKey key) {
            kit_test::key(key, true);
            view.frame();
            kit_test::key(key, false);
            view.frame(3);
        };
        const auto go = [&](std::string_view key) {
            for (int step = 0; step < 30 && !view.at(key).has(kit::item_state_flags::FOCUSED); ++step) {
                tap(ImGuiKey_Tab);
            }
            CAPTURE(key);
            REQUIRE(view.at(key).has(kit::item_state_flags::FOCUSED));
        };
        // A field Tab reaches can be typed in at once.
        const auto fill = [&](std::string_view key, const char *words) {
            go(key);
            view.type(words);
        };
        fill("##columns", "4");
        fill("##rows", "2");
        go("next");
        tap(ImGuiKey_Space);
        CHECK(view.said("Frame 2 of 8") != nullptr);
        fill("##frame_name", "Jump");
        go("add_clip");
        tap(ImGuiKey_Space);
        view.type("Run");
        fill("##last", "4");
        // Escape in a field takes only its edit back.
        go("##fps");
        kit_test::type_text("99");
        view.frame();
        tap(ImGuiKey_Escape);
        REQUIRE(view.shown());
        CHECK(view.text("##fps") == "12");
        go("confirm");
        tap(ImGuiKey_Space);
        view.wait_for([&view] { return !view.shown(); });
        const auto expected = core::json::object({
          {"mode", "grid"}, {"x", 4}, {"y", 2},
          {"names", core::json::array({
            "Frame 1", "Jump", "Frame 3", "Frame 4", "Frame 5", "Frame 6", "Frame 7", "Frame 8"
          })},
          {"clips", core::json::array({core::json::object({
            {"name", "Run"}, {"first", 1}, {"last", 4}, {"fps", 12}
          })})}
        });
        CHECK(view.settings().root()["spriteSheet"] == expected.root());
    }

    TEST_CASE("sprite_sheet_window - the most a sheet can have: 4096 frames with names, and 128 clips") {
        cutting_view view(1024, 1024);
        auto clips = core::json::document::array();
        for (u32 clip = 1; clip <= 128; ++clip) {
            clips.push_back(core::json::object({
              {"name", std::format("Clip {}", clip)}, {"first", 1}, {"last", 4096}, {"fps", 12}
            }));
        }
        auto names = core::json::document::array();
        for (u32 name = 1; name <= 4096; ++name) {
            names.push_back(std::format("Pose {}", name));
        }
        const auto sheet = core::json::object({
          {"mode", "grid"}, {"x", 64}, {"y", 64}, {"names", names}, {"clips", clips}
        });
        const auto options = core::json::object({{"spriteSheet", sheet}});
        (void) view.editor.ok("asset.import", core::json::object({{"source", "fox.png"}, {"options", options}}));
        view.open();
        CHECK(view.said("Frame 1 of 4096") != nullptr);
        CHECK(view.text("##frame_name") == "Pose 1");
        CHECK(view.enabled("confirm"));
        REQUIRE(view.find("##clip_name", 127) != nullptr);
        CHECK_FALSE(view.enabled("add_clip"));
        // One goes, and a new one takes a name that is free.
        view.press("delete");
        CHECK(view.text("##clip_name") == "Clip 2");
        REQUIRE(view.find("##clip_name", 126) != nullptr);
        CHECK(view.find("##clip_name", 127) == nullptr);
        view.press("add_clip");
        view.frame(3);
        kit_test::key(ImGuiKey_Enter, true);
        view.frame();
        kit_test::key(ImGuiKey_Enter, false);
        view.frame(2);
        CHECK(view.text("##clip_name", 127) == "Clip 129");
        CHECK(view.enabled("confirm"));
        CHECK_FALSE(view.enabled("add_clip"));
        view.enter("##fps", "999", 127);
        CHECK(view.text("##fps", 127) == "120");
    }

    TEST_CASE("sprite_sheet_window - it starts from a cut that waits in Properties") {
        cutting_view view = {};
        const auto cut = core::json::object({{"mode", "grid"}, {"x", 2}, {"y", 1}});
        REQUIRE(view.panel.stage(view.editor.context(), "spriteSheet", cut));
        view.open();
        CHECK(view.text("##columns") == "2");
        CHECK(view.said("Frame 1 of 2") != nullptr);
    }
}

#endif
