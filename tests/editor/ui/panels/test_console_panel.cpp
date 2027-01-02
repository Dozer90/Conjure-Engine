#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/kit/edit_session.h"
#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/console_buffer.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/console_panel.h"
#include "conjure/editor/user_settings.h"
#include "conjure/platform/motion.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// console_panel.h: the console ring drawn with the widget kit (04b 3.16.3, 3.16.11 phase 3): the tool strip (levels,
// category, grouping, Auto-scroll, Clear), the lines in the LOG look read by number, the tab's
// badge, steady frames without an allocation and the enforcement sweep.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    constexpr std::chrono::system_clock::time_point LOGGED_AT(std::chrono::milliseconds(1'700'000'000'118));

    /// <summary>
    /// One kit frame of the panel in a window pinned at the origin, normally 900 x 400.
    /// </summary>
    void draw(
      editor_test::headless_editor &editor,
      console_panel &panel,
      imgui_frame_scope &scope,
      f32 width = 900.0f
    ) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(width, 400.0f), ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    void frames(editor_test::headless_editor &editor, console_panel &panel, imgui_frame_scope &scope, int count) {
        for (int frame = 0; frame < count; ++frame) {
            draw(editor, panel, scope);
        }
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    /// <summary>
    /// Presses a recorded control by id (keyboard navigation's way): activated now, pressed in the next frame.
    /// </summary>
    void choose(editor_test::headless_editor &editor, console_panel &panel, imgui_frame_scope &scope, u32 id) {
        ImGui::ActivateItemByID(id);
        frames(editor, panel, scope, 2);
    }

    [[nodiscard]] u32 id_of(std::string_view key) {
        const kit::record_item *item = record().find(key);
        REQUIRE_MESSAGE(item != nullptr, key);
        return item->id;
    }

    [[nodiscard]] kit::rect bounds_of(std::string_view key) {
        const kit::record_item *item = record().find(key);
        REQUIRE_MESSAGE(item != nullptr, key);
        return item->bounds;
    }

    [[nodiscard]] std::vector<kit::record_item> items_of(kit::widget_kind kind) {
        std::vector<kit::record_item> found = {};
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kind) {
                found.push_back(item);
            }
        }
        return found;
    }

    struct console_search {
        editor_test::headless_editor editor = {};
        console_panel panel = {};
        imgui_frame_scope scope{math::vec2(1440.0f, 800.0f)};
        editor_test::ui_kit uiKit = {};
        f32 width = 900.0f;

        explicit console_search(f32 initialWidth) :
            width(initialWidth) {
            ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            console_buffer &console = editor.context().console();
            console.clear();
            console.push(core::log_level::INFO, "script", "Relay board");
            console.push(core::log_level::ERR, "scene", "Board missing");
            console.push(core::log_level::INFO, "scene", "Loaded");
            advance(4);
        }

        void advance(int count = 1) {
            for (int frame = 0; frame < count; ++frame) {
                draw(editor, panel, scope, width);
            }
        }

        void resize(f32 nextWidth) {
            width = nextWidth;
            advance();
        }

        void click(std::string_view key) {
            const math::vec2 where = bounds_of(key).centre();
            scope.set_mouse(where, false);
            advance(2);
            scope.set_mouse(where, true);
            advance(2);
            scope.set_mouse(where, false);
            advance();
            scope.set_mouse(math::vec2(-100.0f, -100.0f), false);
            advance();
        }

        /// <summary>
        /// Clicks the list's row of this index as often as asked, fast enough to count as one double click.
        /// </summary>
        void click_row(usize index, int clicks = 1) {
            const auto rows = items_of(kit::widget_kind::LOG_ROW);
            REQUIRE(index < rows.size());
            const math::vec2 where = rows[index].bounds.centre();
            scope.set_mouse(where, false);
            advance(2);
            for (int count = 0; count < clicks; ++count) {
                scope.set_mouse(where, true);
                advance();
                scope.set_mouse(where, false);
                advance();
            }
            advance();
        }

        /// <summary>
        /// Lets enough time pass that the next click begins a new one.
        /// </summary>
        void pause() {
            scope.set_mouse(math::vec2(-100.0f, -100.0f), false);
            advance(40);
        }

        void key_press(ImGuiKey key, bool control = false) {
            ImGuiIO &io = ImGui::GetIO();
            const auto modifier = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
            if (control) {
                io.AddKeyEvent(modifier, true);
            }
            io.AddKeyEvent(key, true);
            advance();
            io.AddKeyEvent(key, false);
            if (control) {
                io.AddKeyEvent(modifier, false);
            }
            advance(2);
        }

        void type(const char *text) {
            ImGui::GetIO().AddInputCharactersUTF8(text);
            advance();
        }
    };

    /// <summary>
    /// How far the Console panel's body begins from its window's inner edge: 0 without window padding
    /// (kit::panel_shell::set_flush).
    /// </summary>
    [[nodiscard]] f32 body_inset() {
        const ImGuiWindow *content = editor_test::find_window_containing("Console/##panel_content");
        REQUIRE(content != nullptr);
        REQUIRE(content->ParentWindow != nullptr);
        return content->Pos.x - content->ParentWindow->InnerRect.Min.x;
    }

    /// <summary>
    /// The lines' child window, found by the list's record item.
    /// </summary>
    [[nodiscard]] ImGuiWindow *lines_window() {
        const u32 id = id_of(console_panel::LINES_KEY);
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->ChildId == id && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                return window;
            }
        }
        FAIL("the lines' window is missing");
        return nullptr;
    }

    [[nodiscard]] bool label_shown(std::string_view text) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LABEL && record().text_of(item) == text) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// Types a text into a kit field and leaves its edit open (a live field has taken it already).
    /// </summary>
    void type_into(
      editor_test::headless_editor &editor,
      console_panel &panel,
      imgui_frame_scope &scope,
      std::string_view key,
      std::string_view text
    ) {
        const kit::record_item *field = record().find("##" + std::string(key));
        REQUIRE_MESSAGE(field != nullptr, key);
        ImGui::ActivateItemByID(field->id);
        frames(editor, panel, scope, 2);
        ImGui::GetIO().AddInputCharactersUTF8(std::string(text).c_str());
        frames(editor, panel, scope, 2);
    }
}

TEST_SUITE("editor/ui/panels/console_panel") {
    TEST_CASE("console_panel - a failed preference save names the Console and preserves the system reason") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory directory = {};
        REQUIRE(std::filesystem::create_directories(directory.file(USER_SETTINGS_FILE_NAME)));
        editor.context().set_user_config_directory(directory.path());
        editor.context().set_keeps_column_widths(true);
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        choose(editor, panel, scope, id_of(console_panel::GROUP_KEY));
        CHECK(editor.log().contains(core::log_level::WARN, "Couldn't save Console preferences. "));
        CHECK(editor.log().contains(core::log_level::WARN, USER_SETTINGS_FILE_NAME));
    }


    TEST_CASE("console_panel - constructs open at the info level") {
        console_panel panel = {};
        CHECK(panel.title() == "Console");
        CHECK(panel.min_level() == core::log_level::INFO);
        CHECK(panel.lines_drawn() == 0);
        CHECK(panel.lines_listed() == 0);
        CHECK(panel.category_filter().empty());
        CHECK(panel.auto_scroll());
        panel.set_min_level(core::log_level::ERR);
        CHECK(panel.min_level() == core::log_level::ERR);
        panel.set_category_filter("scene");
        CHECK(panel.category_filter() == "scene");
    }

    TEST_CASE("console_panel - draws the records above the minimum level") {
        editor_test::headless_editor editor = {};
        editor.context().console().clear();
        // The headless editor runs at --log-level warn: only warnings and above reach the console ring.
        CONJURE_LOG_WARN(LOG_EDITOR, "console panel first warn line");
        CONJURE_LOG_WARN(LOG_EDITOR, "console panel second warn line");
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(panel.lines_drawn() >= 2);
        const std::vector<kit::record_item> lines = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(lines.size() >= 2);
        CHECK(record().text_of(lines[0]).find("console panel first warn line") != std::string_view::npos);
        panel.set_min_level(core::log_level::ERR);
        draw(editor, panel, scope);
        CHECK(panel.lines_drawn() == 0);
        CHECK(panel.lines_listed() == 0);
    }

    TEST_CASE("regression - F110 the console keeps showing new lines past 5,000 records") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        for (int index = 0; index < 5100; ++index) {
            console.push(core::log_level::WARN, "test", std::to_string(index));
        }
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(panel.newest_seq_shown() == console.last_seq());
        // Every line the ring holds is listed, past the old 5,000.
        CHECK(panel.lines_listed() == 5100);
        console.push(core::log_level::WARN, "test", "one more");
        draw(editor, panel, scope);
        CHECK(panel.newest_seq_shown() == console.last_seq());
        CHECK(panel.lines_listed() == 5101);
        // Following the newest line, the list shows it.
        frames(editor, panel, scope, 2);
        const std::vector<kit::record_item> lines = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE_FALSE(lines.empty());
        CHECK(record().text_of(lines.back()).find("one more") != std::string_view::npos);
    }

    TEST_CASE("console_panel - lines take the log look's level colours on the panel, in the code font") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        console_buffer &console = editor.context().console();
        console.clear();
        console.push(core::log_level::DEBUG, "test", "a debug line");
        console.push(core::log_level::INFO, "test", "an info line");
        console.push(core::log_level::WARN, "test", "a warning line");
        console.push(core::log_level::ERR, "test", "an error line");
        console_panel panel = {};
        panel.set_min_level(core::log_level::TRACE);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        uiKit.load_fonts(directory.path() / "fonts");
        frames(editor, panel, scope, 2);
        CHECK(panel.lines_drawn() == 4);
        const ImGuiWindow *lines = lines_window();
        REQUIRE(lines != nullptr);
        const kit::token_set &tokens = uiKit.kit().tokens();
        const auto drawn = [&](kit::colour_token token) {
            return editor_test::count_text_vertices(lines, tokens.colour(token));
        };
        // 3.16.3: DEBUG muted; INFO's level in accent and its message in text; WARN's in play and playText; ERROR's
        // all in error.
        CHECK(drawn(kit::colour_token::MUTED) > 0);
        CHECK(drawn(kit::colour_token::ACCENT) > 0);
        CHECK(drawn(kit::colour_token::BODY_TEXT) > 0);
        CHECK(drawn(kit::colour_token::PLAY) > 0);
        CHECK(drawn(kit::colour_token::PLAY_TEXT) > 0);
        CHECK(drawn(kit::colour_token::ERR) > 0);
        // The time column: each line's time in faint.
        CHECK(drawn(kit::colour_token::FAINT) > 0);
        // The lines lie on the panel (3.16.12, the owner's render): no sunken fill under the list in its parent's draw
        // list, whose only sunken paint is the tool row's fields above the lines.
        const ImDrawList &parent = *lines->ParentWindow->DrawList;
        usize sunkenUnder = 0;
        const theme_colour sunkenColour = tokens.colour(kit::colour_token::SUNKEN);
        const ImU32 sunken = IM_COL32(sunkenColour.r, sunkenColour.g, sunkenColour.b, sunkenColour.a);
        for (const ImDrawVert &vertex : parent.VtxBuffer) {
            const bool under = vertex.pos.y >= lines->Pos.y && vertex.pos.y <= lines->Pos.y + lines->Size.y &&
              vertex.pos.x >= lines->Pos.x && vertex.pos.x <= lines->Pos.x + lines->Size.x;
            if (under && vertex.col == sunken) {
                ++sunkenUnder;
            }
        }
        CHECK(sunkenUnder == 0);
        // Every glyph of a line is one of the wide code font's.
        const std::vector<f32> widths = editor_test::glyph_widths(lines, tokens.colour(kit::colour_token::ERR));
        REQUIRE_FALSE(widths.empty());
        for (const f32 width : widths) {
            CHECK(width > 8.0f);
        }
    }

    TEST_CASE("console_panel - each line shows the local time it was logged at, in the time column before its level") {
        editor_test::headless_editor editor = {};
        testing::temp_directory directory = {};
        console_buffer &console = editor.context().console();
        console.clear();
        const std::chrono::system_clock::time_point first(std::chrono::milliseconds(1'700'000'000'118));
        const std::chrono::system_clock::time_point second(std::chrono::milliseconds(1'700'000'007'402));
        console.push(core::log_level::INFO, "engine", "startup scene loaded", first);
        console.push(core::log_level::WARN, "audio", "clip not imported yet", second);
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        // The typography hands every text it draws to ImGui's log.
        uiKit.load_fonts(directory.path() / "fonts");
        frames(editor, panel, scope, 2);
        REQUIRE(panel.lines_drawn() == 2);

        // What the frame draws, as ImGui's log receives every text the kit draws.
        panel.update(editor.context());
        scope.begin_frame();
        std::string logged = {};
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(900.0f, 400.0f), ImGuiCond_Always);
            ImGui::LogToBuffer();
            panel.draw(editor.context());
            logged = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
        }
        scope.end_frame();
        const auto time_text = [](std::chrono::system_clock::time_point time) {
            std::array<char, core::LOG_TIME_LENGTH> text = {};
            const usize written = core::format_log_time(time, text);
            return std::string(text.data(), written);
        };
        const std::string firstTime = time_text(first);
        const std::string secondTime = time_text(second);
        REQUIRE(firstTime.size() == core::LOG_TIME_LENGTH);
        const usize firstAt = logged.find(firstTime);
        const usize secondAt = logged.find(secondTime);
        REQUIRE(firstAt != std::string::npos);
        REQUIRE(secondAt != std::string::npos);
        // Each time leads its own line: before its level, its category and its message, and after the line above.
        CHECK(firstAt < logged.find("startup scene loaded"));
        CHECK(firstAt < logged.find("INFO"));
        CHECK(secondAt > logged.find("startup scene loaded"));
        CHECK(secondAt < logged.find("clip not imported yet"));
    }

    TEST_CASE("console_panel - the time, level and category columns drag by edges ruled at rest, kept on reopen") {
        // #327, the owner's failed Inspector check (form 17c): the log's columns resize, and their edges show at rest.
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        console.push(core::log_level::WARN, "test", "a first line");
        console.push(core::log_level::WARN, "scripting", "a second line");
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const kit::token_set &tokens = uiKit.kit().tokens();
        const std::function<void()> frame = [&] {
            draw(editor, panel, scope);
        };
        frames(editor, panel, scope, 2);
        // The grips: SEPARATOR items keyed "resize" in the lines' window, after the time, level and category.
        const auto grips = [] {
            std::vector<kit::record_item> found = {};
            for (const kit::record_item &item : items_of(kit::widget_kind::SEPARATOR)) {
                if (record().key_of(item) == "resize") {
                    found.push_back(item);
                }
            }
            return found;
        };
        std::vector<kit::record_item> edges = grips();
        REQUIRE(edges.size() == 3);
        const std::vector<kit::record_item> lines = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(lines.size() >= 2);
        // At rest each shows a 1 px line2 rule down the lines.
        const f32 down = lines.back().bounds.max.y - lines.front().bounds.min.y;
        const ImGuiWindow *list = lines_window();
        for (const kit::record_item &edge : edges) {
            const kit::rect rule = editor_test::drawn_in(list, tokens.colour(kit::colour_token::LINE2), edge.bounds);
            CHECK(rule.width() == 1.0f);
            CHECK(rule.height() == doctest::Approx(down));
        }
        // Under the pointer: the resize arrows, and the rule still line2 (the owner's round 4 look made this test's
        // accent under the pointer faint; his round 5 look keeps it line2: "Keep the line using the dark accent colour,
        // I don't like the changing hovered or clicked.").
        const math::vec2 from(edges[2].bounds.centre().x, lines.front().bounds.centre().y);
        scope.set_mouse(from, false);
        frames(editor, panel, scope, 2);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        const ImGuiWindow *hovered = lines_window();
        CHECK(editor_test::drawn_in(hovered, tokens.colour(kit::colour_token::LINE2), edges[2].bounds).width() == 1.0f);
        CHECK(editor_test::drawn_in(hovered, tokens.colour(kit::colour_token::FAINT), edges[2].bounds).empty());
        // The category dragged 40 px wider: its edge moves, the level's stays.
        const f32 level = edges[1].bounds.min.x;
        const f32 category = edges[2].bounds.min.x;
        editor_ui_test::drag_with_mouse(from, from + math::vec2(40.0f, 0.0f), frame);
        edges = grips();
        REQUIRE(edges.size() == 3);
        CHECK(edges[1].bounds.min.x == level);
        CHECK(edges[2].bounds.min.x == category + 40.0f);
        // Closed and opened again, the list keeps the width.
        panel.set_open(false);
        frame();
        panel.set_open(true);
        frames(editor, panel, scope, 2);
        CHECK(grips()[2].bounds.min.x == category + 40.0f);
        // A double click on the edge gives the category its own width back.
        editor_ui_test::double_click(math::vec2(category + 40.0f + 5.0f, from.y), frame);
        CHECK(grips()[2].bounds.min.x == category);
    }

    TEST_CASE("console_panel - its tab's badge counts the warnings and errors since the last clear, in the play tone") {
        editor_test::headless_editor editor = {};
        editor.context().console().clear();
        console_panel panel = {};
        const auto badge = [&]() {
            kit::panel_chrome chrome("Console", "console");
            kit::panel_shell shell(chrome);
            panel.decorate(editor.context(), shell);
            return chrome.decoration();
        };
        // Nothing to report: no badge.
        editor.context().console().push(core::log_level::INFO, "test", "a line");
        CHECK(badge().badge.empty());
        editor.context().console().push(core::log_level::WARN, "test", "a warning");
        CHECK(badge().badge == "1");
        CHECK(badge().badgeTone == kit::tone::PLAY);
        editor.context().console().push(core::log_level::ERR, "test", "an error");
        CHECK(badge().badge == "2");
        // console.clear (the panel's Clear) starts the count again.
        (void) editor.ok("console.clear");
        CHECK(badge().badge.empty());
        // A count of many digits fits.
        for (int index = 0; index < 1234; ++index) {
            editor.context().console().push(core::log_level::WARN, "test", "w");
        }
        CHECK(badge().badge == "1234");
    }

    TEST_CASE("console_panel - Levels lists six independent ticks and saves their combination") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        console.push(core::log_level::INFO, "test", "info");
        console.push(core::log_level::ERR, "test", "error");
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const kit::record_item *level = record().find(console_panel::LEVEL_KEY);
        REQUIRE(level != nullptr);
        CHECK(record().text_of(*level).starts_with("Levels"));
        editor.context().set_keeps_column_widths(true);
        choose(editor, panel, scope, level->id);
        const auto rows = items_of(kit::widget_kind::CHECKBOX);
        REQUIRE(rows.size() == 8);  // Six levels, Group duplicates, and Auto-scroll.
        const std::array<std::string_view, 6> names = {"Trace", "Debug", "Info", "Warning", "Error", "Fatal"};
        for (usize index = 0; index < names.size(); ++index) {
            CAPTURE(index);
            CHECK(record().text_of(rows[index]) == names[index]);
            CHECK((rows[index].fill == kit::colour_token::SUNKEN) == (index < 2));
        }
        // Trace and Debug start off. Turning off Error leaves Info and Warning alone.
        CHECK(editor.context().user_settings().consoleLevels == 0b111100u);
        choose(editor, panel, scope, rows[4].id);
        CHECK(panel.min_level() == core::log_level::INFO);
        CHECK(panel.lines_listed() == 1);
        CHECK(record().text_of(*record().find(console_panel::LEVEL_KEY)).starts_with("Levels"));
        CHECK(load_user_settings(editor.user_config_directory()).settings.consoleLevels == 0b101100u);
        console.push(core::log_level::TRACE, "test", "trace");
        const auto again = items_of(kit::widget_kind::CHECKBOX);
        REQUIRE(again.size() == 8);
        CHECK(again[4].fill == kit::colour_token::SUNKEN);
        choose(editor, panel, scope, again[0].id);
        CHECK(panel.min_level() == core::log_level::TRACE);
        CHECK(panel.lines_listed() == 2);
        CHECK(load_user_settings(editor.user_config_directory()).settings.consoleLevels == 0b101101u);
        const auto lines = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(lines.size() == 2);
        CHECK(record().text_of(lines[0]).ends_with("info"));
        CHECK(record().text_of(lines[1]).ends_with("trace"));
    }

    TEST_CASE("console_panel - #276 Levels paints each label in its log colour and stays up on mouse clicks") {
        editor_test::headless_editor editor = {};
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        testing::temp_directory fonts;
        uiKit.load_fonts(fonts.path());
        frames(editor, panel, scope, 3);
        choose(editor, panel, scope, id_of(console_panel::LEVEL_KEY));
        using colour = kit::colour_token;
        const std::array tones = {colour::MUTED, colour::MUTED, colour::ACCENT, colour::PLAY, colour::ERR, colour::ERR};
        const auto rows = items_of(kit::widget_kind::CHECKBOX);
        REQUIRE(rows.size() == 8);
        const auto &stack = ImGui::GetCurrentContext()->OpenPopupStack;
        REQUIRE(stack.Size == 1);
        const auto *popup = stack.back().Window;
        REQUIRE(popup != nullptr);
        const auto &tokens = uiKit.kit().tokens();
        for (usize i = 0; i < tones.size(); ++i) {
            CAPTURE(i);
            auto label = rows[i].bounds;
            label.min.x += tokens.px(kit::metric::PAD_CONTROL) + tokens.px(kit::metric::CHECKBOX);
            CHECK_FALSE(editor_test::drawn_in(popup, tokens.colour(tones[i]), label).empty());
        }
        for (const usize i : {0u, 1u, 2u}) {
            const auto hit = rows[i].bounds.centre();
            scope.set_mouse(hit, false);
            draw(editor, panel, scope);
            scope.set_mouse(hit, true);
            draw(editor, panel, scope);
            scope.set_mouse(hit, false);
            frames(editor, panel, scope, 2);
            REQUIRE(stack.Size == 1);
            REQUIRE(items_of(kit::widget_kind::CHECKBOX).size() == 8);
        }
        CHECK(editor.context().user_settings().consoleLevels == 0b111011u);
    }

    TEST_CASE("console_panel - wide fields share the tool row and only the message has an inner clear button") {
        console_search view(900.0f);
        const kit::rect level = bounds_of(console_panel::LEVEL_KEY);
        const kit::rect message = bounds_of("##message");
        const kit::rect category = bounds_of("##category");
        const kit::rect group = bounds_of(console_panel::GROUP_KEY);
        const kit::rect follow = bounds_of(console_panel::FOLLOW_KEY);
        const kit::rect clear = bounds_of(console_panel::CLEAR_KEY);
        const f32 gap = view.uiKit.kit().tokens().px(kit::metric::GAP_HEADER);
        CHECK(message.min.x == doctest::Approx(level.max.x + gap));
        CHECK(message.width() >= 200.0f);
        CHECK(category.min.x == doctest::Approx(message.max.x + gap));
        CHECK(category.width() == doctest::Approx(110.0f));
        CHECK(group.min.x == doctest::Approx(category.max.x + gap));
        CHECK(follow.min.x == doctest::Approx(group.max.x + gap));
        CHECK(clear.min.x == doctest::Approx(follow.max.x + gap));
        const f32 right = bounds_of("tools").max.x - view.uiKit.kit().tokens().px(kit::metric::PAD_CONTROL);
        CHECK(clear.max.x == doctest::Approx(right));
        CHECK(record().find(console_panel::SEARCH_KEY) == nullptr);
        CHECK(record().find(console_panel::CLEAR_MESSAGE_KEY) == nullptr);
        CHECK(record().find(console_panel::CLEAR_SEARCH_KEY) == nullptr);
        CHECK(record().find("search_bar") == nullptr);

        view.click("##category");
        view.type("sce");
        CHECK(view.panel.lines_listed() == 2);
        view.click("##message");
        view.type("BOARD");
        CHECK(view.panel.lines_listed() == 1);
        view.advance();
        const kit::rect cross = bounds_of(console_panel::CLEAR_MESSAGE_KEY);
        CHECK(cross.min.x > message.centre().x);
        CHECK(cross.max.x <= message.max.x);
        CHECK(cross.min.y >= message.min.y);
        CHECK(cross.max.y <= message.max.y);
        const auto edit = view.uiKit.kit().edits().typing_area();
        REQUIRE(edit.has_value());
        CHECK(edit->max.x <= cross.min.x);
        CHECK(record().find(console_panel::CLEAR_SEARCH_KEY) == nullptr);
        CHECK(bounds_of(console_panel::GROUP_KEY).min.x == group.min.x);
        view.click(console_panel::CLEAR_MESSAGE_KEY);
        view.advance(2);
        CHECK(view.panel.message_filter().empty());
        CHECK(view.panel.category_filter() == "sce");
        CHECK(view.panel.lines_listed() == 2);
        CHECK(record().find(console_panel::CLEAR_MESSAGE_KEY) == nullptr);
        CHECK(record().find("##message") != nullptr);
    }

    TEST_CASE("console_panel - the scaled fit boundary has a 24 pixel return margin") {
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            console_search view(1200.0f);
            view.uiKit.kit().apply_theme(view.editor.context().themes().active(), scale);
            view.advance(2);
            const f32 minimum = 200.0f * scale;
            const f32 fit = std::ceil(view.width - bounds_of("##message").width() + minimum);
            const f32 reopen = fit + 24.0f * scale;
            view.resize(fit);
            CHECK(bounds_of("##message").width() >= minimum);
            CHECK(bounds_of("##message").width() < minimum + 1.0f);
            CHECK(bounds_of("##category").width() == doctest::Approx(110.0f * scale));
            view.resize(fit - 1.0f);
            CHECK(record().find(console_panel::SEARCH_KEY) != nullptr);
            CHECK(record().find("##message") == nullptr);
            view.resize(reopen - 1.0f);
            CHECK(record().find(console_panel::SEARCH_KEY) != nullptr);
            view.resize(reopen);
            CHECK(record().find(console_panel::SEARCH_KEY) == nullptr);
            CHECK(record().find("##message") != nullptr);
            view.resize(fit);
            CHECK(record().find("##message") != nullptr);
        }
    }

    TEST_CASE("console_panel - Ctrl F focuses either width and both fields keep their caret across the border") {
        for (const f32 width : {900.0f, 420.0f}) {
            CAPTURE(width);
            console_search view(width);
            view.click(console_panel::LINES_KEY);
            view.key_press(ImGuiKey_F, true);
            view.advance(12);
            const u32 message = id_of("##message");
            REQUIRE(ImGui::GetActiveID() == message);
            view.type("bard");
            view.key_press(ImGuiKey_LeftArrow);
            view.key_press(ImGuiKey_LeftArrow);
            view.key_press(ImGuiKey_LeftArrow);
            const f32 other = width > 500.0f ? 420.0f : 900.0f;
            view.resize(other);
            CHECK(ImGui::GetActiveID() == message);
            view.type("o");
            CHECK(view.panel.message_filter() == "board");
            CHECK(view.panel.lines_listed() == 2);
            view.click("##category");
            view.type("sct");
            view.key_press(ImGuiKey_LeftArrow);
            const u32 category = id_of("##category");
            view.resize(width);
            CHECK(ImGui::GetActiveID() == category);
            view.type("rip");
            CHECK(view.panel.category_filter() == "script");
            CHECK(view.panel.message_filter() == "board");
            CHECK(view.panel.lines_listed() == 1);
        }
    }

    TEST_CASE("console_panel - the narrow overlay takes focus and covers controls until clear or empty blur") {
        console_search view(420.0f);
        const f32 top = bounds_of(console_panel::LINES_KEY).min.y;
        CHECK(bounds_of(console_panel::SEARCH_KEY).min.x > bounds_of(console_panel::LEVEL_KEY).max.x);
        CHECK(record().find("##message") == nullptr);
        view.click(console_panel::SEARCH_KEY);
        view.advance(4);
        const f32 part = bounds_of("search_bar").width();
        view.advance(8);
        const f32 full = bounds_of("search_bar").width();
        CHECK((part == full) == platform::reduced_motion());
        CHECK(ImGui::GetActiveID() == id_of("##message"));
        CHECK(bounds_of("##category").width() == doctest::Approx(110.0f));
        CHECK(bounds_of(console_panel::LINES_KEY).min.y == top);
        CHECK(record().find(console_panel::GROUP_KEY) == nullptr);
        CHECK(record().find(console_panel::FOLLOW_KEY) == nullptr);
        CHECK(record().find(console_panel::CLEAR_KEY) == nullptr);
        view.resize(270.0f);
        CHECK(bounds_of("##message").width() == doctest::Approx(80.0f));
        CHECK(bounds_of("##category").width() >= 24.0f);
        CHECK(bounds_of("##category").width() < 110.0f);
        view.resize(420.0f);
        view.click("##category");
        view.advance(12);
        REQUIRE(record().find("##message") != nullptr);
        view.click(console_panel::LINES_KEY);
        view.advance(12);
        CHECK(record().find("##category") == nullptr);
        CHECK(record().find(console_panel::CLEAR_KEY) != nullptr);
        view.click(console_panel::SEARCH_KEY);
        view.advance(12);
        view.type("board");
        view.click("##category");
        view.type("script");
        view.click(console_panel::LINES_KEY);
        view.advance(12);
        CHECK(view.panel.lines_listed() == 1);
        CHECK(record().find(console_panel::CLEAR_MESSAGE_KEY) == nullptr);
        view.click(console_panel::CLEAR_SEARCH_KEY);
        view.advance(12);
        CHECK(view.panel.message_filter().empty());
        CHECK(view.panel.category_filter().empty());
        CHECK(view.panel.lines_listed() == 3);
        CHECK(record().find(console_panel::SEARCH_KEY) != nullptr);
    }

    TEST_CASE("console_panel - a hidden active Category keeps Clear search reachable") {
        console_search view(420.0f);
        view.panel.set_category_filter("script");
        view.advance(12);
        REQUIRE(view.panel.lines_listed() == 1);
        const f32 occupied = view.width - bounds_of("search_bar").width();
        SUBCASE("the message gives up space to the cross") {
            view.resize(occupied + 76.0f);
            CHECK(record().find("##category") == nullptr);
            const auto message = bounds_of("##message");
            CHECK(message.width() < 80.0f);
            CHECK(message.max.x <= bounds_of(console_panel::CLEAR_SEARCH_KEY).min.x);
            CHECK(record().find(console_panel::LEVEL_KEY) != nullptr);
        }
        SUBCASE("even Levels and the cross no longer fit together") {
            view.resize(occupied);
        }
        const auto cross = bounds_of(console_panel::CLEAR_SEARCH_KEY);
        const auto tools = bounds_of("tools");
        CHECK(cross.min.x >= tools.min.x);
        CHECK(cross.max.x <= tools.max.x);
        view.click(console_panel::CLEAR_SEARCH_KEY);
        view.advance(12);
        CHECK(view.panel.category_filter().empty());
        CHECK(view.panel.lines_listed() == 3);
        view.resize(occupied + 76.0f);
        view.panel.set_message_filter("Relay");
        view.advance(12);
        CHECK(record().find(console_panel::CLEAR_SEARCH_KEY) == nullptr);
        CHECK(bounds_of("##message").width() == doctest::Approx(76.0f));
    }

    TEST_CASE("console_panel - either filter holds the narrow search open after blur and an empty Escape closes") {
        console_search view(900.0f);
        view.panel.set_category_filter("script");
        view.advance();
        view.resize(420.0f);
        view.advance(12);
        CHECK(view.panel.lines_listed() == 1);
        REQUIRE(record().find("##category") != nullptr);
        view.click(console_panel::LINES_KEY);
        view.advance(12);
        CHECK(record().find("##category") != nullptr);
        view.click(console_panel::CLEAR_SEARCH_KEY);
        view.advance(12);
        view.click(console_panel::SEARCH_KEY);
        view.advance(12);
        view.type("bo");
        view.click(console_panel::LINES_KEY);
        view.advance(12);
        CHECK(view.panel.lines_listed() == 2);
        REQUIRE(record().find("##message") != nullptr);
        view.click(console_panel::CLEAR_SEARCH_KEY);
        view.advance(12);
        view.click(console_panel::SEARCH_KEY);
        view.advance(12);
        view.type("missing");
        view.key_press(ImGuiKey_Escape);
        view.advance(12);
        CHECK(view.panel.message_filter().empty());
        CHECK(record().find(console_panel::SEARCH_KEY) != nullptr);
    }

    TEST_CASE("console_panel - each key filters messages with levels and category including new repeats") {
        console_search view(900.0f);
        console_buffer &console = view.editor.context().console();
        view.click("##message");
        view.type("boa");
        CHECK(view.panel.lines_listed() == 2);
        view.type("rd m");
        CHECK(view.panel.lines_listed() == 1);
        view.type("y");
        CHECK(view.panel.lines_listed() == 0);
        const kit::record_item *empty = record().find(console_panel::NO_MATCH_KEY);
        REQUIRE(empty != nullptr);
        CHECK(record().text_of(*empty).find("No matching messages") != std::string_view::npos);
        console.push(core::log_level::INFO, "scene", "Board Mystery");
        console.push(core::log_level::WARN, "scene", "Board Mystery");
        console.push(core::log_level::WARN, "script", "Board Mystery");
        console.push(core::log_level::WARN, "scene", "Board Mystery");
        console.push(core::log_level::WARN, "scene", "Board missing");
        view.advance(2);
        CHECK(record().find(console_panel::NO_MATCH_KEY) == nullptr);
        CHECK(view.panel.lines_listed() == 4);
        CHECK(view.panel.lines_drawn() == 3);
        view.click("##category");
        view.type("CEN");
        CHECK(view.panel.lines_listed() == 3);
        view.panel.set_min_level(core::log_level::WARN);
        view.advance(2);
        CHECK(view.panel.lines_listed() == 2);
        CHECK(view.panel.newest_seq_shown() == console.last_seq() - 1);
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 1);
        CHECK(record().text_of(rows.front()).ends_with("(2) Board Mystery"));
        view.click(console_panel::GROUP_KEY);
        view.advance(2);
        CHECK(view.panel.lines_drawn() == 2);
        CHECK(console.size() == 8);
        CHECK(console.read({}).size() == 8);
    }

    TEST_CASE("console_panel - a search folds both Unicode fields and respects byte boundaries") {
        console_search view(900.0f);
        console_buffer &console = view.editor.context().console();
        console.push(core::log_level::INFO, "Scène", "Écran ouvert");
        view.panel.set_category_filter("ÈNE");
        view.panel.set_message_filter("écr");
        view.advance();
        CHECK(view.panel.lines_listed() == 1);
        view.panel.set_message_filter("\xA9");
        view.advance();
        CHECK(view.panel.lines_listed() == 0);
        console.push(core::log_level::INFO, "scène", "\xA9");
        view.advance();
        CHECK(view.panel.lines_listed() == 1);
        CHECK(view.panel.newest_seq_shown() == console.last_seq());
    }

    TEST_CASE("console_panel - a full ring refilters retained lines without rebuilding groups or reviving evictions") {
        console_search view(900.0f);
        console_buffer &console = view.editor.context().console();
        console.clear();
        console.push(core::log_level::INFO, "scene", "old");
        for (usize index = 1; index < console.entry_capacity(); ++index) {
            console.push(core::log_level::INFO, "script", "kept");
        }
        view.advance(4);
        view.panel.set_message_filter("old");
        view.advance(3);
        REQUIRE(view.panel.lines_listed() == 1);
        console.push(core::log_level::INFO, "script", "kept");
        view.advance();
        CHECK(view.panel.lines_listed() == 0);
        view.panel.set_message_filter("ke");
        view.advance(3);
        REQUIRE(view.panel.lines_listed() == console.entry_capacity());
        CHECK(view.panel.lines_drawn() == 1);
        view.panel.set_message_filter("kep");
        CONJURE_CHECK_NO_ALLOCATIONS(view.advance());
        CHECK(view.panel.lines_listed() == console.entry_capacity());
        view.panel.set_category_filter("scene");
        view.advance();
        CHECK(view.panel.lines_listed() == 0);
        console.clear();
        console.push(core::log_level::INFO, "scene", "kept");
        view.advance(2);
        CHECK(view.panel.lines_listed() == 1);
        CHECK(view.panel.newest_seq_shown() == console.last_seq());
    }

    TEST_CASE("console_panel - the category filter lists the matching categories' lines, applied as it is typed") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        console.push(core::log_level::INFO, "scene", "a scene line");
        console.push(core::log_level::INFO, "editor", "an editor line");
        console.push(core::log_level::INFO, "scene", "another scene line");
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(panel.lines_listed() == 3);
        // Typed, before the edit ends: the list narrows already; Enter keeps it.
        type_into(editor, panel, scope, console_panel::CATEGORY_KEY, "scene");
        CHECK(panel.category_filter() == "scene");
        CHECK(panel.lines_listed() == 2);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
        draw(editor, panel, scope);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
        frames(editor, panel, scope, 2);
        CHECK(panel.category_filter() == "scene");
        CHECK(panel.lines_listed() == 2);
        // New lines of the category join the list; others do not.
        console.push(core::log_level::INFO, "scene", "a third");
        console.push(core::log_level::INFO, "editor", "not listed");
        draw(editor, panel, scope);
        CHECK(panel.lines_listed() == 3);
        // A part of a category's name finds it, whatever its letter case (code sweep F531).
        panel.set_category_filter("scen");
        draw(editor, panel, scope);
        CHECK(panel.lines_listed() == 3);
        panel.set_category_filter("EDIT");
        draw(editor, panel, scope);
        CHECK(panel.lines_listed() == 2);
        panel.set_category_filter("scener");
        draw(editor, panel, scope);
        CHECK(panel.lines_listed() == 0);
        panel.set_category_filter("");
        draw(editor, panel, scope);
        CHECK(panel.lines_listed() == 5);
    }

    TEST_CASE("console_panel - Escape in the category filter puts back the filter from before the edit") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        console.push(core::log_level::INFO, "scene", "a scene line");
        console.push(core::log_level::INFO, "editor", "an editor line");
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // Typed, the list narrows; Escape takes the typing back, as the stock field did.
        type_into(editor, panel, scope, console_panel::CATEGORY_KEY, "scene");
        REQUIRE(panel.category_filter() == "scene");
        REQUIRE(panel.lines_listed() == 1);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        draw(editor, panel, scope);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        frames(editor, panel, scope, 2);
        CHECK(panel.category_filter().empty());
        CHECK(panel.lines_listed() == 2);
        // From a filter that was set, Escape goes back to it.
        panel.set_category_filter("editor");
        frames(editor, panel, scope, 2);
        const kit::record_item *field = record().find("##" + std::string(console_panel::CATEGORY_KEY));
        REQUIRE(field != nullptr);
        ImGui::ActivateItemByID(field->id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        frames(editor, panel, scope, 2);
        ImGui::GetIO().AddInputCharactersUTF8("scene");
        frames(editor, panel, scope, 2);
        REQUIRE(panel.category_filter() == "scene");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        draw(editor, panel, scope);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        frames(editor, panel, scope, 2);
        CHECK(panel.category_filter() == "editor");
        CHECK(panel.lines_listed() == 1);
    }

    TEST_CASE("console_panel - Auto-scroll keeps the list at its newest line, and off the list stays where it is") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        for (int index = 0; index < 200; ++index) {
            console.push(core::log_level::INFO, "test", std::to_string(index));
        }
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 3);
        const ImGuiWindow *lines = lines_window();
        CHECK(lines->Scroll.y == doctest::Approx(lines->ScrollMax.y));
        // Off: new lines arrive below and the list stays.
        choose(editor, panel, scope, id_of(console_panel::FOLLOW_KEY));
        CHECK_FALSE(panel.auto_scroll());
        const kit::record_item *follow = record().find(console_panel::FOLLOW_KEY);
        REQUIRE(follow != nullptr);
        CHECK(follow->kind == kit::widget_kind::CHECKBOX);
        const f32 kept = lines_window()->Scroll.y;
        for (int index = 0; index < 50; ++index) {
            console.push(core::log_level::INFO, "test", "later");
        }
        frames(editor, panel, scope, 3);
        CHECK(lines_window()->Scroll.y == doctest::Approx(kept));
        CHECK(lines_window()->Scroll.y < lines_window()->ScrollMax.y);
        // On again, the list goes to its newest line as soon as it is at the bottom, and stays there.
        choose(editor, panel, scope, id_of(console_panel::FOLLOW_KEY));
        CHECK(panel.auto_scroll());
        ImGui::SetScrollY(lines_window(), lines_window()->ScrollMax.y);
        frames(editor, panel, scope, 2);
        console.push(core::log_level::INFO, "test", "newest");
        frames(editor, panel, scope, 3);
        CHECK(lines_window()->Scroll.y == doctest::Approx(lines_window()->ScrollMax.y));
    }

    TEST_CASE("console_panel - Clear empties the ring through console.clear without a strip count") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        console.push(core::log_level::WARN, "test", "one");
        console.push(core::log_level::WARN, "test", "two");
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK_FALSE(label_shown(std::to_string(console.size()) + " entries"));
        CHECK(panel.lines_listed() == 2);
        choose(editor, panel, scope, id_of(console_panel::CLEAR_KEY));
        draw(editor, panel, scope);
        CHECK(console.size() == 0);
        CHECK(console.warning_count() == 0);
        CHECK(panel.lines_listed() == 0);
        CHECK_FALSE(label_shown("0 entries"));
    }

    TEST_CASE("regression - phase4b follow-6 the strip omits both singular and plural entry counts") {
        // The tab badge remains the only count beside the controls.
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        console.push(core::log_level::WARN, "test", "one");
        REQUIRE(console.size() == 1);
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK_FALSE(label_shown("1 entry"));
        CHECK_FALSE(label_shown("1 entries"));
        console.push(core::log_level::WARN, "test", "two");
        frames(editor, panel, scope, 2);
        CHECK_FALSE(label_shown("2 entries"));
    }

    TEST_CASE("console_panel - #276 intervening messages move a repeat to its latest time and expand newest first") {
        editor_test::headless_editor editor = {};
        editor.context().set_keeps_column_widths(true);
        console_buffer &console = editor.context().console();
        console.clear();
        const std::chrono::system_clock::time_point first(std::chrono::milliseconds(1'700'000'000'118));
        const auto second = first + std::chrono::seconds(1);
        const auto last = second + std::chrono::seconds(1);
        console.push(core::log_level::WARN, "game", "missing", first);
        console.push(core::log_level::INFO, "game", "missing", second);
        console.push(core::log_level::WARN, "other", "missing", second);
        console_panel panel;
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(panel.lines_drawn() == 3);
        console.push(core::log_level::WARN, "game", "missing", last);
        frames(editor, panel, scope, 2);
        const auto timestamp = [](std::chrono::system_clock::time_point time) {
            std::array<char, core::LOG_TIME_LENGTH> text = {};
            const usize length = core::format_log_time(time, text);
            return std::string(text.data(), length);
        };
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(rows.size() == 3);
        CHECK(record().text_of(rows[0]).find("INFO") != std::string_view::npos);
        CHECK(record().text_of(rows[1]).find("other") != std::string_view::npos);
        CHECK(record().text_of(rows[2]).starts_with(timestamp(last)));
        CHECK(record().text_of(rows[2]).ends_with("(2) missing"));
        const auto where = rows.back().bounds.centre();
        scope.set_mouse(where, false);
        draw(editor, panel, scope);
        scope.set_mouse(where, true);
        draw(editor, panel, scope);
        scope.set_mouse(where, false);
        frames(editor, panel, scope, 2);
        const auto details = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(details.size() == 5);
        CHECK(record().text_of(details[3]).starts_with(timestamp(last)));
        CHECK(record().text_of(details[4]).starts_with(timestamp(first)));
        CHECK(record().text_of(details[4]).find("WARN") == std::string_view::npos);
        CHECK(details[4].text == kit::colour_token::MUTED);
        console.push(core::log_level::WARN, "game", "missing", last);
        frames(editor, panel, scope, 2);
        CHECK(panel.lines_drawn() == 6);
        choose(editor, panel, scope, id_of(console_panel::GROUP_KEY));
        CHECK(panel.lines_drawn() == 5);
        CHECK_FALSE(load_user_settings(editor.user_config_directory()).settings.groupDuplicates);
        choose(editor, panel, scope, id_of(console_panel::GROUP_KEY));
        CHECK(panel.lines_drawn() == 3);
        CHECK(load_user_settings(editor.user_config_directory()).settings.groupDuplicates);
        console.clear();
        console.push(core::log_level::WARN, "game", "missing", last);
        frames(editor, panel, scope, 2);
        REQUIRE(panel.lines_drawn() == 1);
        CHECK(record().text_of(items_of(kit::widget_kind::LOG_ROW).front()).find('(') == std::string_view::npos);
    }

    TEST_CASE("console_panel - #554 a click selects a message and Ctrl+C copies it") {
        console_search search(900.0f);
        const auto rows = [] { return items_of(kit::widget_kind::LOG_ROW); };
        const auto marked = [&] {
            std::vector<usize> found = {};
            const auto shown = rows();
            for (usize index = 0; index < shown.size(); ++index) {
                const auto fill = shown[index].fill;
                if (fill == kit::colour_token::ACCENT_SOFT || fill == kit::colour_token::SELECTED_HOVERED) {
                    found.push_back(index);
                }
            }
            return found;
        };
        REQUIRE(rows().size() == 3);
        CHECK(marked().empty());
        search.key_press(ImGuiKey_C, true);
        CHECK(std::string_view(ImGui::GetClipboardText()).empty());
        search.click_row(1);
        CHECK(marked() == std::vector<usize>{1});
        search.key_press(ImGuiKey_C, true);
        CHECK(std::string_view(ImGui::GetClipboardText()) == "Board missing");
        search.click_row(2);
        CHECK(marked() == std::vector<usize>{2});
        search.key_press(ImGuiKey_C, true);
        CHECK(std::string_view(ImGui::GetClipboardText()) == "Loaded");
        // A new line leaves the selection on its message.
        search.editor.context().console().push(core::log_level::INFO, "scene", "Saved");
        search.advance(2);
        REQUIRE(rows().size() == 4);
        CHECK(marked() == std::vector<usize>{2});
        CHECK_FALSE(search.panel.take_goal().has_value());
        // In a search field Ctrl+C is the field's own.
        ImGui::ActivateItemByID(id_of("##" + std::string(console_panel::MESSAGE_KEY)));
        search.advance(2);
        search.type("Sav");
        search.key_press(ImGuiKey_A, true);
        search.key_press(ImGuiKey_C, true);
        CHECK(std::string_view(ImGui::GetClipboardText()) == "Sav");
    }

    TEST_CASE("console_panel - #554 a double click hands out what the message is about, once") {
        console_search search(900.0f);
        console_buffer &console = search.editor.context().console();
        const std::string sphere = search.editor.create_entity("Sphere");
        const core::log_subject subject = {core::uuid::parse(sphere).value()};
        console.clear();
        console.push(
          core::log_level::WARN, "physics", "no shape for 2:1 (Sphere)", LOGGED_AT, subject
        );
        console.push(core::log_level::INFO, "scene", "Loaded");
        search.advance(3);
        search.click_row(0);
        CHECK_FALSE(search.panel.take_goal().has_value());
        search.pause();
        search.click_row(0, 2);
        const auto goal = search.panel.take_goal();
        REQUIRE(goal.has_value());
        CHECK(goal->object == subject.object);
        CHECK(goal->path.empty());
        CHECK_FALSE(search.panel.take_goal().has_value());
        // A message about nothing stays selected and says nothing.
        search.pause();
        search.click_row(1, 2);
        CHECK_FALSE(search.panel.take_goal().has_value());
        // Two clicks on different rows are not a double click.
        search.pause();
        search.click_row(1);
        search.click_row(0);
        CHECK_FALSE(search.panel.take_goal().has_value());
        // The object went: its row says so until it is clicked again.
        const auto text = [](usize index) {
            return std::string(record().text_of(items_of(kit::widget_kind::LOG_ROW)[index]));
        };
        (void) search.editor.ok("entity.destroy", core::json::object({{"entity", sphere}}));
        search.pause();
        search.click_row(0, 2);
        CHECK_FALSE(search.panel.take_goal().has_value());
        CHECK(text(0).find("Not in this scene") != std::string::npos);
        CHECK(text(1).find("Not in this scene") == std::string::npos);
        search.pause();
        search.click_row(1);
        CHECK(text(0).find("Not in this scene") == std::string::npos);
    }

    TEST_CASE("console_panel - #554 a line that moves under the pointer between two clicks leads nowhere") {
        console_search search(900.0f);
        console_buffer &console = search.editor.context().console();
        const core::log_subject subject = {core::uuid::parse(search.editor.create_entity("Sphere")).value()};
        const auto push = [&](int number) {
            console.push(core::log_level::WARN, "physics", std::to_string(number), LOGGED_AT, subject);
        };
        console.clear();
        for (int number = 0; number < 100; ++number) {
            push(number);
        }
        search.advance(4);
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(rows.size() > 8);
        const usize middle = rows.size() / 2;
        search.click_row(middle);
        push(100);
        search.click_row(middle);
        CHECK_FALSE(search.panel.take_goal().has_value());
        search.pause();
        search.click_row(middle, 2);
        CHECK(search.panel.take_goal().has_value());
    }

    TEST_CASE("console_panel - #554 a double click leaves a group as it was and leads from its copies too") {
        console_search search(900.0f);
        console_buffer &console = search.editor.context().console();
        const std::string first = search.editor.create_entity("Crate");
        const std::string second = search.editor.create_entity("Crate");
        const auto push = [&](const std::string &guid) {
            console.push(
              core::log_level::WARN, "physics", "no shape", LOGGED_AT,
              {core::uuid::parse(guid).value()}
            );
        };
        console.clear();
        push(first);
        push(second);
        search.advance(3);
        const auto rows = [] { return items_of(kit::widget_kind::LOG_ROW).size(); };
        REQUIRE(rows() == 1);
        search.click_row(0, 2);
        CHECK(rows() == 1);
        // The headline stands for the latest copy.
        CHECK(search.panel.take_goal().value_or(console_goal{}).object.to_string() == second);
        search.pause();
        search.click_row(0);
        REQUIRE(rows() == 3);
        search.pause();
        search.click_row(2, 2);
        CHECK(rows() == 3);
        CHECK(search.panel.take_goal().value_or(console_goal{}).object.to_string() == first);
        search.pause();
        search.click_row(0, 2);
        CHECK(rows() == 3);
        CHECK(search.panel.take_goal().value_or(console_goal{}).object.to_string() == second);
    }

    TEST_CASE("console_panel - #554 over an open prefab a scene's object waits for Back") {
        console_search search(900.0f);
        console_buffer &console = search.editor.context().console();
        const std::string sphere = search.editor.create_entity("Sphere");
        const auto prefab = search.editor.ok("prefab.create", core::json::object({
          {"entity", sphere}, {"path", "Sphere"},
        }));
        console.clear();
        console.push(
          core::log_level::WARN, "physics", "no shape", LOGGED_AT,
          {core::uuid::parse(sphere).value()}
        );
        console.push(core::log_level::INFO, "scene", "Saved 'assets/scenes'");
        std::filesystem::create_directories(search.editor.project_directory() / "assets" / "scenes");
        CONJURE_REQUIRE_OK(search.editor.context().open_prefab(
          core::uuid::parse(prefab.root()["uuid"].as_string()).value()
        ));
        search.advance(3);
        search.click_row(0, 2);
        CHECK_FALSE(search.panel.take_goal().has_value());
        CHECK(record().text_of(items_of(kit::widget_kind::LOG_ROW)[0]).find("Choose Back to see it") !=
          std::string_view::npos);
        search.pause();
        search.click_row(1, 2);
        CHECK(search.panel.take_goal().value_or(console_goal{}).path == "assets/scenes");
    }

    TEST_CASE("console_panel - #276 expanding a long tail keeps the header and a scrolled timestamp in place") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        const std::chrono::system_clock::time_point start(std::chrono::milliseconds(1'700'000'000'118));
        for (int i = 0; i < 500; ++i) {
            console.push(core::log_level::WARN, "game", "repeat", start + std::chrono::seconds(i));
        }
        console_panel panel;
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 3);
        const auto heading = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(heading.size() == 1);
        const auto hit = heading.front().bounds.centre();
        scope.set_mouse(hit, false);
        draw(editor, panel, scope);
        scope.set_mouse(hit, true);
        draw(editor, panel, scope);
        scope.set_mouse(hit, false);
        frames(editor, panel, scope, 3);
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(rows.size() >= 2);
        CHECK(record().text_of(rows.front()).ends_with("(500) repeat"));
        CHECK(rows.front().bounds.min.y == heading.front().bounds.min.y);
        CHECK(lines_window()->Scroll.y == 0.0f);
        REQUIRE(lines_window()->ScrollMax.y > 1000.0f);
        SUBCASE("a new repeat leaves the header in sight") {
            console.push(core::log_level::WARN, "game", "repeat", start + std::chrono::seconds(500));
            frames(editor, panel, scope, 2);
            const auto now = items_of(kit::widget_kind::LOG_ROW);
            REQUIRE(now.size() >= 2);
            CHECK(record().text_of(now.front()).ends_with("(501) repeat"));
            CHECK(now.front().bounds.min.y == heading.front().bounds.min.y);
        }
        SUBCASE("a focused header submitted above the view does not anchor an incoming copy") {
            ImGui::SetScrollY(lines_window(), 803.0f);
            frames(editor, panel, scope, 2);
            const auto submitted = items_of(kit::widget_kind::LOG_ROW);
            REQUIRE(submitted.size() >= 3);
            REQUIRE(submitted.front().id == heading.front().id);
            REQUIRE(submitted.front().bounds.max.y <= lines_window()->InnerRect.Min.y);
            const f32 scroll = lines_window()->Scroll.y;
            console.push(core::log_level::WARN, "game", "repeat", start + std::chrono::seconds(500));
            draw(editor, panel, scope);
            CHECK(lines_window()->Scroll.y == doctest::Approx(scroll + submitted.front().bounds.height()));
        }
        SUBCASE("insertions above an occurrence preserve the time and partial row") {
            ImGui::SetScrollY(lines_window(), 803.0f);
            frames(editor, panel, scope, 2);
            const auto visible = items_of(kit::widget_kind::LOG_ROW);
            REQUIRE(visible.size() >= 3);
            const auto y = visible[2].bounds.min.y;
            const std::string time(record().text_of(visible[2]));
            REQUIRE_FALSE(time.empty());
            for (int i = 500; i < 510; ++i) {
                console.push(core::log_level::WARN, "game", "repeat", start + std::chrono::seconds(i));
                draw(editor, panel, scope);
                const auto now = items_of(kit::widget_kind::LOG_ROW);
                REQUIRE(now.size() >= 3);
                CHECK(now[2].bounds.min.y == y);
                CHECK(record().text_of(now[2]) == time);
            }
        }
    }

    TEST_CASE("console_panel - #276 Auto-scroll follows another message after an open group but holds for copies") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        for (int i = 0; i < 100; ++i) {
            console.push(core::log_level::INFO, "game", std::to_string(i));
        }
        console.push(core::log_level::INFO, "game", "repeat");
        console.push(core::log_level::INFO, "game", "repeat");
        console_panel panel;
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 3);
        const auto rows = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE_FALSE(rows.empty());
        REQUIRE(record().text_of(rows.back()).ends_with("(2) repeat"));
        const auto hit = rows.back().bounds.centre();
        scope.set_mouse(hit, false);
        draw(editor, panel, scope);
        scope.set_mouse(hit, true);
        draw(editor, panel, scope);
        scope.set_mouse(hit, false);
        frames(editor, panel, scope, 3);
        REQUIRE(lines_window()->Scroll.y < lines_window()->ScrollMax.y);
        ImGui::SetScrollY(lines_window(), lines_window()->ScrollMax.y);
        frames(editor, panel, scope, 2);
        const f32 bottom = lines_window()->ScrollMax.y;
        REQUIRE(lines_window()->Scroll.y == bottom);
        REQUIRE(panel.auto_scroll());
        SUBCASE("another group and its successor") {
            for (const auto *message : {"new group", "next group"}) {
                console.push(core::log_level::INFO, "game", message);
                draw(editor, panel, scope);
                CHECK(lines_window()->ScrollMax.y > bottom);
                CHECK(lines_window()->Scroll.y == lines_window()->ScrollMax.y);
                const auto now = items_of(kit::widget_kind::LOG_ROW);
                REQUIRE_FALSE(now.empty());
                CHECK(record().text_of(now.back()).ends_with(message));
            }
        }
        SUBCASE("one more copy in the open group") {
            console.push(core::log_level::INFO, "game", "repeat");
            frames(editor, panel, scope, 2);
            CHECK(lines_window()->ScrollMax.y > bottom);
            CHECK(lines_window()->Scroll.y == bottom);
        }
    }

    TEST_CASE("console_panel - #276 groups moving below a reader do not carry the row being read away") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        for (int i = 0; i < 200; ++i) {
            console.push(core::log_level::INFO, "game", std::to_string(i));
        }
        console_panel panel;
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 3);
        SUBCASE("Auto-scroll on but scrolled up") {}
        SUBCASE("Auto-scroll off") {
            choose(editor, panel, scope, id_of(console_panel::FOLLOW_KEY));
        }
        ImGui::SetScrollY(lines_window(), 1421.0f);
        frames(editor, panel, scope, 2);
        const auto before = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(before.size() > 2);
        const std::string reading(record().text_of(before[2]));
        for (int i = 0; i < 30; ++i) {
            console.push(core::log_level::INFO, "game", std::to_string(i));
        }
        frames(editor, panel, scope, 2);
        const auto after = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(after.size() > 2);
        CHECK(record().text_of(after[2]) == reading);
        CHECK(after[2].bounds.min.y == before[2].bounds.min.y);
        CHECK(lines_window()->Scroll.y == doctest::Approx(1421.0f - 30.0f * before[2].bounds.height()));
    }

    TEST_CASE("console_panel - #276 repeating the top message leaves the reader at its vacated slot") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        for (int i = 0; i < 200; ++i) {
            console.push(core::log_level::INFO, "game", "message " + std::to_string(i));
        }
        console_panel panel;
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 3);
        SUBCASE("Auto-scroll on") {}
        SUBCASE("Auto-scroll off") {
            choose(editor, panel, scope, id_of(console_panel::FOLLOW_KEY));
        }
        ImGui::SetScrollY(lines_window(), 1421.0f);
        frames(editor, panel, scope, 2);
        const auto before = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(before.size() > 2);
        const f32 scroll = lines_window()->Scroll.y;
        const usize index = static_cast<usize>(scroll / before.front().bounds.height());
        const std::string top = "message " + std::to_string(index);
        REQUIRE(record().text_of(before.front()).ends_with(top));
        const std::string next(record().text_of(before[1]));
        console.push(core::log_level::INFO, "game", top);
        frames(editor, panel, scope, 2);
        const auto after = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE_FALSE(after.empty());
        CHECK(lines_window()->Scroll.y == scroll);
        CHECK(after.front().bounds.min.y == before.front().bounds.min.y);
        CHECK(record().text_of(after.front()) == next);
    }

    TEST_CASE("console_panel - #276 eviction removes just the oldest occurrence and a wrapped ring stays ordered") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        console.push(core::log_level::INFO, "a", "twice");
        for (usize index = 1; index + 1 < console.entry_capacity(); ++index) {
            console.push(core::log_level::INFO, "a", "many");
        }
        console.push(core::log_level::INFO, "a", "twice");
        console_panel panel;
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 3);
        REQUIRE(panel.lines_drawn() == 2);
        CHECK(record().text_of(items_of(kit::widget_kind::LOG_ROW).back()).ends_with("(2) twice"));
        console.push(core::log_level::INFO, "a", "many");
        frames(editor, panel, scope, 3);
        const auto lines = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(lines.size() == 2);
        CHECK(record().text_of(lines[0]).ends_with("twice"));
        CHECK(record().text_of(lines[0]).find('(') == std::string_view::npos);
        const std::string count = "(" + std::to_string(console.entry_capacity() - 1) + ") many";
        CHECK(record().text_of(lines[1]).ends_with(count));
        CONJURE_CHECK_NO_ALLOCATIONS(draw(editor, panel, scope));
    }

    TEST_CASE("console_panel - #276 a full ring shrinking above the reader shifts the bottom once") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        constexpr usize DISTINCT = 200;
        REQUIRE(console.entry_capacity() > DISTINCT);
        for (usize index = 0; index < DISTINCT; ++index) {
            console.push(core::log_level::INFO, "game", std::to_string(index));
        }
        for (usize index = DISTINCT; index < console.entry_capacity(); ++index) {
            console.push(core::log_level::INFO, "game", "repeat");
        }
        console_panel panel;
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 3);
        choose(editor, panel, scope, id_of(console_panel::FOLLOW_KEY));
        REQUIRE_FALSE(panel.auto_scroll());
        const f32 bottom = lines_window()->ScrollMax.y;
        REQUIRE(lines_window()->Scroll.y == bottom);
        const auto before = items_of(kit::widget_kind::LOG_ROW);
        REQUIRE(before.size() > 2);
        const std::string reading(record().text_of(before[2]));
        const f32 height = before[2].bounds.height();
        for (const int burst : {1, 30}) {
            CAPTURE(burst);
            const f32 previous = lines_window()->ScrollMax.y;
            for (int i = 0; i < burst; ++i) {
                console.push(core::log_level::INFO, "game", "repeat");
            }
            draw(editor, panel, scope);
            CHECK(lines_window()->ScrollMax.y == doctest::Approx(previous - static_cast<f32>(burst) * height));
            CHECK(lines_window()->Scroll.y == lines_window()->ScrollMax.y);
            const auto now = items_of(kit::widget_kind::LOG_ROW);
            REQUIRE(now.size() > 2);
            CHECK(record().text_of(now[2]) == reading);
            CHECK(now[2].bounds.min.y == before[2].bounds.min.y);
        }
    }

    TEST_CASE("console_panel - lines the ring lets go leave the list, the newest stay listed") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        // More lines than the ring holds, over several frames: the oldest go, the panel follows.
        const usize capacity = console.entry_capacity();
        for (usize index = 0; index < capacity + 100; ++index) {
            console.push(core::log_level::WARN, "test", "x");
            if (index % 20000 == 0) {
                draw(editor, panel, scope);
            }
        }
        draw(editor, panel, scope);
        CHECK(panel.lines_listed() == console.size());
        CHECK(panel.newest_seq_shown() == console.last_seq());
    }

    TEST_CASE("console_panel - the filter strip and the lines run across the panel from edge to edge") {
        editor_test::headless_editor editor = {};
        console_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(body_inset() == doctest::Approx(0.0f));
    }

    TEST_CASE("console_panel - a steady frame allocates nothing and draws as many lines at any ring size") {
        // 04b 3.16.10: the console's steady frames allocate nothing; the lines are read by number, so the frame's
        // work follows the lines shown, not the ring.
        std::array<u32, 2> drawn = {};
        const std::array<int, 2> counts = {100, 20000};
        for (usize run = 0; run < counts.size(); ++run) {
            CAPTURE(counts[run]);
            editor_test::headless_editor editor = {};
            console_buffer &console = editor.context().console();
            console.clear();
            for (int index = 0; index < counts[run]; ++index) {
                console.push(core::log_level::WARN, "test", "a steady line of the console");
            }
            console_panel panel = {};
            imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
            editor_test::ui_kit uiKit;
            frames(editor, panel, scope, 4);
            CONJURE_CHECK_NO_ALLOCATIONS(draw(editor, panel, scope));
            drawn[run] = panel.lines_drawn();
        }
        CHECK(drawn[0] == drawn[1]);
    }

    TEST_CASE("console_panel - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        console.clear();
        console.push(core::log_level::DEBUG, "test", "debug");
        console.push(core::log_level::INFO, "test", "info");
        console.push(core::log_level::WARN, "test", "warn");
        console.push(core::log_level::ERR, "test", "error");
        console_panel panel = {};
        panel.set_min_level(core::log_level::TRACE);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // The level list open over the strip.
        choose(editor, panel, scope, id_of(console_panel::LEVEL_KEY));
        REQUIRE(items_of(kit::widget_kind::CHECKBOX).size() == 8);
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            for (const f32 scale : {1.0f, 1.5f}) {
                CAPTURE(name);
                CAPTURE(scale);
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                draw(editor, panel, scope);
                probe.reset();
                draw(editor, panel, scope);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.stock_labels().empty());
                CHECK(probe.kit_items() > 0);
                CHECK(uiKit.kit().canary_warnings() == 0);
            }
        }
    }
}
