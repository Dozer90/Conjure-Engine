#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/protocol/loopback_transport.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/history_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/scene/scene.h"
#include "editor/core/protocol/stdio_transport.h"
#include "editor/ui/ui_common.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// history_panel.h: the undo stack drawn with the widget kit (04b 3.16.5, 3.16.11 phase 4): the Start row, then one
// HISTORY row per entry with who made it (as told when it was pushed), the current entry and the undone ones, the list
// scrolled to the current entry as it comes into view and as the stack moves, a click (or the keyboard) stepping the
// stack to an entry or back to Start, Clear, the footer, play's frozen stack (readable rows, a click that sends
// nothing), the empty state and the enforcement sweep.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    /// <summary>
    /// update() and one kit frame of the panel in a window pinned at the origin, 600 x 400.
    /// </summary>
    void draw(editor_test::headless_editor &editor, history_panel &panel, imgui_frame_scope &scope) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(600.0f, 400.0f), ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    void frames(editor_test::headless_editor &editor, history_panel &panel, imgui_frame_scope &scope, int count) {
        for (int frame = 0; frame < count; ++frame) {
            draw(editor, panel, scope);
        }
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    /// <summary>
    /// The last frame's rows of the undo entries, oldest first (the Start row left out).
    /// </summary>
    [[nodiscard]] std::vector<kit::record_item> entries() {
        std::vector<kit::record_item> found = {};
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::HISTORY_ROW && record().text_of(item) != history_panel::START_LABEL) {
                found.push_back(item);
            }
        }
        return found;
    }

    /// <summary>
    /// The last frame's Start row, the first HISTORY row; nullptr when there is none.
    /// </summary>
    [[nodiscard]] const kit::record_item *start_row() {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::HISTORY_ROW) {
                return record().text_of(item) == history_panel::START_LABEL ? &item : nullptr;
            }
        }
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
    /// True when a label of the last frame holds 'text' (a tooltip of several lines holds each of them).
    /// </summary>
    [[nodiscard]] bool label_holds(std::string_view text) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LABEL && record().text_of(item).find(text) != std::string_view::npos) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// Presses a recorded control by id (keyboard navigation's way): activated now, pressed in the next frame.
    /// </summary>
    void choose(editor_test::headless_editor &editor, history_panel &panel, imgui_frame_scope &scope, u32 id) {
        ImGui::ActivateItemByID(id);
        frames(editor, panel, scope, 2);
    }

    /// <summary>
    /// A headless editor with three entities created: three undo entries, all applied.
    /// </summary>
    void make_three(editor_test::headless_editor &editor) {
        (void) editor.create_entity("a");
        (void) editor.create_entity("b");
        (void) editor.create_entity("c");
        REQUIRE(editor.context().undo().size() == 3);
        REQUIRE(editor.context().undo().cursor() == 3);
    }

    /// <summary>
    /// update() and one kit frame of the panel in a window pinned at the origin, 600 wide and 'height' tall; with a
    /// height of 0 no size is given, so a window that has just appeared measures its contents in a first frame ImGui
    /// keeps hidden (as a dock node does before the layout gives it its size).
    /// </summary>
    void draw_at(editor_test::headless_editor &editor, history_panel &panel, imgui_frame_scope &scope, f32 height) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            if (height > 0.0f) {
                ImGui::SetNextWindowSize(ImVec2(600.0f, height), ImGuiCond_Always);
            }
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    /// <summary>
    /// The list's own scrolling window (the HISTORY list view inside the panel's content).
    /// </summary>
    [[nodiscard]] ImGuiWindow *list_window() {
        const kit::record_item *item = record().find(history_panel::ENTRIES_KEY);
        REQUIRE(item != nullptr);
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->ChildId == item->id && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                return window;
            }
        }
        FAIL("the list's window is missing");
        return nullptr;
    }

    /// <summary>
    /// The last frame's row of the current entry (the selected look): nullptr when it was not drawn.
    /// </summary>
    [[nodiscard]] const kit::record_item *current_row() {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::HISTORY_ROW && item.fill == kit::colour_token::ACCENT_SOFT) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// True when the last frame drew the current entry's row whole inside the list's window, as the user sees it.
    /// </summary>
    [[nodiscard]] bool current_row_in_view() {
        const kit::record_item *row = current_row();
        if (row == nullptr || !row->has(kit::item_state_flags::VISIBLE)) {
            return false;
        }
        const ImGuiWindow *window = list_window();
        return row->bounds.min.y >= window->InnerRect.Min.y - 0.5f &&
          row->bounds.max.y <= window->InnerRect.Max.y + 0.5f;
    }

    /// <summary>
    /// 'count' entries more, each an entity created (one undo entry each).
    /// </summary>
    void make_entries(editor_test::headless_editor &editor, int count) {
        for (int index = 0; index < count; ++index) {
            (void) editor.create_entity(std::format("e{}", index));
        }
    }
}

TEST_SUITE("editor/ui/panels/history_panel") {

    TEST_CASE("history_panel - constructs closed by default") {
        history_panel panel = {};
        CHECK(panel.title() == "History");
        CHECK_FALSE(panel.is_open());
        CHECK(panel.entries_drawn() == 0);
    }

    TEST_CASE("history_panel - draws one row per undo entry: the current one selected, the undone ones dimmed") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("a");
        (void) editor.create_entity("b");
        (void) editor.ok("history.undo");
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(panel.entries_drawn() == 2);
        const std::vector<kit::record_item> rows = entries();
        REQUIRE(rows.size() == 2);
        // Oldest first: the first entry is applied and the current one (the selected look), the second undone.
        const std::vector<const undo_entry *> stack = editor.context().undo().entries();
        CHECK(record().text_of(rows[0]).starts_with(stack[0]->label));
        CHECK(rows[0].fill == kit::colour_token::ACCENT_SOFT);
        CHECK(rows[0].text == kit::colour_token::ACCENT_TEXT);
        CHECK(rows[1].fill == kit::colour_token::CLEAR);
        CHECK(rows[1].text == kit::colour_token::DIMMED_TEXT);
        // Its detail says who made it: the test's client here.
        std::array<char, 32> source = {};
        const std::string_view client = history_panel::source_text(stack[0]->source, stack[0]->clientId, source);
        CHECK(record().text_of(rows[0]).ends_with(client));
        // An edit of the editor's own UI (client 0) reads "Editor".
        support::fire_command(editor.context(), "entity.create", core::json::object({{"name", "Mine"}}));
        frames(editor, panel, scope, 2);
        const std::vector<kit::record_item> after = entries();
        REQUIRE(after.size() == 2);
        CHECK(record().text_of(after[1]).starts_with("Create 'Mine'"));
        CHECK(record().text_of(after[1]).ends_with("Editor"));
    }

    TEST_CASE("history_panel - a click on an entry steps the stack to it, back and forward, one command each") {
        editor_test::headless_editor editor = {};
        make_three(editor);
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const undo_stack &stack = editor.context().undo();

        // The first entry: the two after it are undone at once.
        u64 revision = editor.context().revision();
        choose(editor, panel, scope, entries()[0].id);
        CHECK(stack.cursor() == 1);
        CHECK(stack.size() == 3);
        CHECK(editor.context().revision() == revision + 2);
        CHECK(entries()[0].fill == kit::colour_token::ACCENT_SOFT);
        CHECK(entries()[2].text == kit::colour_token::DIMMED_TEXT);

        // The last: both redone.
        choose(editor, panel, scope, entries()[2].id);
        CHECK(stack.cursor() == 3);
        CHECK(entries()[2].fill == kit::colour_token::ACCENT_SOFT);

        // The current one: nothing is sent.
        revision = editor.context().revision();
        const testing::log_capture logs;
        choose(editor, panel, scope, entries()[2].id);
        CHECK(stack.cursor() == 3);
        CHECK(editor.context().revision() == revision);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("history_panel - step_to sends the undo or redo count that makes the entry the last one applied") {
        editor_test::headless_editor editor = {};
        make_three(editor);
        history_panel panel = {};
        const undo_stack &stack = editor.context().undo();
        CHECK(panel.step_to(editor.context(), 1));
        CHECK(stack.cursor() == 2);
        CHECK(panel.step_to(editor.context(), 0));
        CHECK(stack.cursor() == 1);
        CHECK(panel.step_to(editor.context(), 2));
        CHECK(stack.cursor() == 3);
        // The current entry, and an index past the entries: nothing.
        CHECK_FALSE(panel.step_to(editor.context(), 2));
        CHECK_FALSE(panel.step_to(editor.context(), 3));
        CHECK_FALSE(panel.step_to(editor.context(), 400));
        CHECK(stack.cursor() == 3);
    }

    TEST_CASE("history_panel - clicks count the edits in an open client group") {
        editor_test::headless_editor editor = {};
        make_three(editor);
        history_panel panel = {};
        auto &context = editor.context();
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Tools"}}));
        (void) editor.create_entity("d");
        REQUIRE(context.undo().cursor() == 3);
        SUBCASE("the first step") {
            REQUIRE(panel.step_to(context, 0));
            CHECK(context.undo().cursor() == 1);
            CHECK(editor.scene().world().entity_count() == 1);
        }
        SUBCASE("Start") {
            REQUIRE(panel.rewind(context));
            CHECK(context.undo().cursor() == 0);
            CHECK(editor.scene().world().entity_count() == 0);
        }
        REQUIRE(context.undo().size() == 4);
        CHECK(context.undo().entries().back()->label == "Tools");
        (void) editor.ok("editor.end_transaction");
    }

    TEST_CASE("regression - #341 history_panel stops at the chosen row after skipping a blocked import") {
        editor_test::headless_editor editor = {};
        const auto file = editor_test::write_tiny_png(editor.project_directory() / "assets" / "row.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "row.png"}}));

        // A, B, a metadata-only change, C, D. Each direction has an extra row beyond the target.
        (void) editor.create_entity("A");
        (void) editor.create_entity("B");
        const auto options = core::json::object({{"generateMips", false}});
        (void) editor.ok("asset.import", core::json::object({{"source", "row.png"}, {"options", options}}));
        (void) editor.create_entity("C");
        (void) editor.create_entity("D");
        const undo_stack &stack = editor.context().undo();
        REQUIRE(stack.size() == 5);
        REQUIRE(stack.cursor() == 5);
        REQUIRE(stack.entries()[2]->single_command_name() == "asset.restore");

        const auto retry = [&](bool undo) {
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(file, error));
            history_panel panel = {};
            const usize target = undo ? 0u : 3u;
            const u64 revision = editor.context().revision();
            REQUIRE(panel.step_to(editor.context(), target));
            CHECK(stack.size() == 5);
            CHECK(stack.cursor() == (undo ? 3u : 2u));
            CHECK(editor.context().revision() == revision + 2);
            CHECK_FALSE(editor.scene().find_path("A").is_null());
            CHECK_FALSE(editor.scene().find_path("B").is_null());
            CHECK(editor.scene().find_path("C").is_null());
            CHECK(editor.scene().find_path("D").is_null());

            // The retry crosses two rows. Dropping the import leaves just B to undo or C to redo.
            REQUIRE(panel.step_to(editor.context(), target));
            CHECK(stack.size() == 4);
            CHECK(stack.cursor() == (undo ? 1u : 3u));
            CHECK(editor.context().revision() == revision + 3);
            CHECK_FALSE(editor.scene().find_path("A").is_null());
            CHECK(editor.scene().find_path("B").is_null() == undo);
            CHECK(editor.scene().find_path("C").is_null() == undo);
            CHECK(editor.scene().find_path("D").is_null());
        };
        SUBCASE("undo to A") {
            retry(true);
        }
        SUBCASE("redo to C") {
            (void) editor.ok("history.undo", core::json::object({{"count", 5}}));
            REQUIRE(stack.cursor() == 0);
            retry(false);
        }
    }

    TEST_CASE("history_panel - the keyboard steps too: the arrows move between rows, Enter steps to the row") {
        editor_test::headless_editor editor = {};
        make_three(editor);
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        frames(editor, panel, scope, 2);
        // A click on the last row (the current entry: it sends nothing) leaves the keyboard there; then Up twice and
        // Enter.
        const kit::rect last = entries()[2].bounds;
        const math::vec2 point(last.min.x + 40.0f, last.centre().y);
        scope.set_mouse(point, false);
        draw(editor, panel, scope);
        scope.set_mouse(point, true);
        draw(editor, panel, scope);
        scope.set_mouse(point, false);
        draw(editor, panel, scope);
        scope.set_mouse(math::vec2(-1000.0f, -1000.0f), false);
        frames(editor, panel, scope, 2);
        REQUIRE(editor.context().undo().cursor() == 3);
        for (const ImGuiKey key : {ImGuiKey_UpArrow, ImGuiKey_UpArrow, ImGuiKey_Enter}) {
            ImGui::GetIO().AddKeyEvent(key, true);
            draw(editor, panel, scope);
            ImGui::GetIO().AddKeyEvent(key, false);
            frames(editor, panel, scope, 2);
        }
        CHECK(editor.context().undo().cursor() == 1);
    }

    TEST_CASE("history_panel - frozen by play, its rows stay readable, a click sends nothing and it says so") {
        editor_test::headless_editor editor = {};
        make_three(editor);
        (void) editor.ok("history.undo");
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // The look while editing: two applied entries, the second current, the third undone.
        const std::vector<kit::record_item> editing = entries();
        REQUIRE(editing.size() == 3);
        (void) editor.ok("play.start");
        REQUIRE(editor.context().undo().frozen());
        frames(editor, panel, scope, 2);
        CHECK(label_shown("Frozen while playing"));
        const std::vector<kit::record_item> rows = entries();
        REQUIRE(rows.size() == 3);
        // The v10 images: every row was drawn disabled while frozen, 3.36 to 3.57:1. Each row now keeps its look at
        // rest: an applied entry in text, the current one in accentText on accentSoft, an undone one dimmed as it is
        // while editing (it is undone, not frozen).
        for (usize index = 0; index < rows.size(); ++index) {
            CAPTURE(index);
            CHECK_FALSE(rows[index].has(kit::item_state_flags::DISABLED));
            CHECK(rows[index].text == editing[index].text);
            CHECK(rows[index].fill == editing[index].fill);
        }
        CHECK(rows[0].text == kit::colour_token::BODY_TEXT);
        CHECK(rows[1].text == kit::colour_token::ACCENT_TEXT);
        CHECK(rows[1].fill == kit::colour_token::ACCENT_SOFT);
        CHECK(rows[2].text == kit::colour_token::DIMMED_TEXT);
        const kit::record_item *start = start_row();
        REQUIRE(start != nullptr);
        CHECK_FALSE(start->has(kit::item_state_flags::DISABLED));
        CHECK(start->text == kit::colour_token::BODY_TEXT);
        // Readable in every built-in theme: the applied entries' and the current entry's labels reach 4.5:1 on their
        // fills.
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            uiKit.kit().apply_theme(editor.context().themes().active(), 1.0f);
            frames(editor, panel, scope, 2);
            const kit::token_set &tokens = uiKit.kit().tokens();
            const std::vector<kit::record_item> shown = entries();
            REQUIRE(shown.size() == 3);
            for (usize index = 0; index < 2; ++index) {
                const kit::colour_token fill =
                  shown[index].fill == kit::colour_token::CLEAR ? kit::colour_token::PANEL : shown[index].fill;
                CHECK(theme_contrast_ratio(tokens.colour(shown[index].text), tokens.colour(fill)) >= 4.5);
            }
        }
        {
            // A click (an activation) on an entry or on Start sends nothing: the commands would be refused, so no WARN.
            const testing::log_capture logs;
            choose(editor, panel, scope, rows[0].id);
            choose(editor, panel, scope, rows[2].id);
            REQUIRE(start_row() != nullptr);
            choose(editor, panel, scope, start_row()->id);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        CHECK(editor.context().undo().cursor() == 2);
        CHECK_FALSE(panel.step_to(editor.context(), 0));
        // Resting on a row says why its click does nothing, after ImGui's tooltip delay, under what the entry holds.
        const kit::rect first = entries()[0].bounds;
        scope.set_mouse(math::vec2(first.min.x + 40.0f, first.centre().y), false);
        frames(editor, panel, scope, 40);
        CHECK(label_holds(history_panel::FROZEN_HINT));
        scope.set_mouse(math::vec2(-1000.0f, -1000.0f), false);
        (void) editor.ok("play.stop");
        frames(editor, panel, scope, 2);
        CHECK_FALSE(label_shown("Frozen while playing"));
    }

    TEST_CASE("history_panel - an entry's tooltip counts its commands and gives its size, each as people read it") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("one");
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const undo_entry &entry = *editor.context().undo().entries()[0];
        const auto noun = [](usize count, std::string_view one, std::string_view many) {
            return count == 1 ? one : many;
        };
        const std::string expected = std::format(
          "{} undo {}, {} redo {}, {}",
          entry.undo.size(),
          noun(entry.undo.size(), "command", "commands"),
          entry.redo.size(),
          noun(entry.redo.size(), "command", "commands"),
          core::str::format_bytes(entry.byteSize)
        );
        CHECK(expected.find("(s)") == std::string::npos);
        const kit::rect row = entries()[0].bounds;
        scope.set_mouse(math::vec2(row.min.x + 40.0f, row.centre().y), false);
        frames(editor, panel, scope, 40);
        CHECK(label_shown(expected));
        CHECK_FALSE(label_shown(history_panel::FROZEN_HINT));
        // Start explains its click.
        REQUIRE(start_row() != nullptr);
        const kit::rect start = start_row()->bounds;
        scope.set_mouse(math::vec2(start.min.x + 40.0f, start.centre().y), false);
        frames(editor, panel, scope, 40);
        CHECK(label_shown(history_panel::START_HINT));
    }

    TEST_CASE("regression - phase4b follow-2 frozen by play, a row's tooltip still counts what its entry holds") {
        // While play froze the stack every row's tooltip was the frozen hint alone: an entry's commands and size could
        // not be read during play.
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("one");
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        REQUIRE(editor.context().undo().frozen());
        frames(editor, panel, scope, 2);
        const undo_entry &entry = *editor.context().undo().entries()[0];
        const std::string counts = std::format(
          "{} undo {}, {} redo {}, {}",
          entry.undo.size(),
          entry.undo.size() == 1 ? "command" : "commands",
          entry.redo.size(),
          entry.redo.size() == 1 ? "command" : "commands",
          core::str::format_bytes(entry.byteSize)
        );
        const kit::rect row = entries()[0].bounds;
        scope.set_mouse(math::vec2(row.min.x + 40.0f, row.centre().y), false);
        frames(editor, panel, scope, 40);
        // One tooltip: what the entry holds, then why its click does nothing.
        CHECK(label_shown(counts + "\n" + std::string(history_panel::FROZEN_HINT)));
        // Start has no entry to count: the frozen hint alone.
        REQUIRE(start_row() != nullptr);
        const kit::rect start = start_row()->bounds;
        scope.set_mouse(math::vec2(start.min.x + 40.0f, start.centre().y), false);
        frames(editor, panel, scope, 40);
        CHECK(label_shown(history_panel::FROZEN_HINT));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - phase4b follow-4 at the stack's depth cap an edit still brings the list to its entry") {
        // The list followed the stack when its cursor or size changed: at the cap an edit evicts the oldest entry and
        // pushes one, both stay the same, and a list scrolled away stayed there while its rows shifted under it.
        editor_test::headless_editor editor = {};
        editor.context().undo().set_max_depth(40);
        make_entries(editor, 40);
        REQUIRE(editor.context().undo().size() == 40);
        REQUIRE(editor.context().undo().cursor() == 40);
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        for (int frame = 0; frame < 4; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        REQUIRE(current_row_in_view());
        ImGui::SetScrollY(list_window(), 0.0f);
        for (int frame = 0; frame < 2; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        REQUIRE_FALSE(current_row_in_view());
        // An edit at the cap: the oldest entry goes, the new one comes, the counts stay.
        const u64 revision = editor.context().undo().revision();
        (void) editor.create_entity("late");
        REQUIRE(editor.context().undo().size() == 40);
        REQUIRE(editor.context().undo().cursor() == 40);
        CHECK(editor.context().undo().revision() != revision);
        for (int frame = 0; frame < 3; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        CHECK(current_row_in_view());
        CHECK(entries().back().fill == kit::colour_token::ACCENT_SOFT);
    }

    TEST_CASE("history_panel - it opens at the entry the stack is at, through a first frame that shows nothing") {
        // The v10 images: after Stop the current entry ("Persist from play") lay below the fold, the list at its top.
        // Here it lies in the middle of the list (half the entries undone), so a scroll worked out for a window too
        // short to show it, and kept, would leave it cut at the list's top.
        editor_test::headless_editor editor = {};
        make_entries(editor, 60);
        (void) editor.ok("history.undo", core::json::object({{"count", 30}}));
        REQUIRE(editor.context().undo().cursor() == 30);
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        // A first frame ImGui keeps hidden as the window appears, frames too short for the list (the dock settling),
        // then its size.
        draw_at(editor, panel, scope, 0.0f);
        draw_at(editor, panel, scope, 40.0f);
        draw_at(editor, panel, scope, 40.0f);
        for (int frame = 0; frame < 3; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        CHECK(list_window()->Scroll.y > 0.0f);
        CHECK(current_row_in_view());
        CHECK(start_row() == nullptr);
        // Revealed once: the user's own scroll afterwards stays while the stack stands still.
        ImGui::SetScrollY(list_window(), 0.0f);
        for (int frame = 0; frame < 4; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        CHECK(list_window()->Scroll.y == 0.0f);
        CHECK_FALSE(current_row_in_view());
        CHECK(start_row() != nullptr);
    }

    TEST_CASE("history_panel - the reveal outlasts frames whose list is too short to show the entry") {
        // As a dock node settles, the list can draw a few frames shorter than a row: the entry is drawn there but a
        // scroll worked out for that height would leave it cut at the list's top once the list has its size. The list
        // keeps revealing it for REVEAL_FRAMES frames that draw it.
        editor_test::headless_editor editor = {};
        make_entries(editor, 60);
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        for (int frame = 0; frame < 4; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        // What the panel's chrome takes from the window, so a window of that plus 5 px shows a list 5 px tall.
        const f32 chrome = 300.0f - list_window()->InnerRect.GetHeight();
        // Hidden a frame, the stack moved meanwhile (half the entries undone: the current one mid-list), shown again.
        panel.set_open(false);
        draw_at(editor, panel, scope, 300.0f);
        (void) editor.ok("history.undo", core::json::object({{"count", 30}}));
        panel.set_open(true);
        draw_at(editor, panel, scope, chrome + 5.0f);
        REQUIRE(list_window()->InnerRect.GetHeight() < 22.0f);
        REQUIRE(list_window()->InnerRect.GetHeight() > 0.0f);
        draw_at(editor, panel, scope, chrome + 5.0f);
        for (int frame = 0; frame < 3; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        CHECK(current_row_in_view());
    }

    TEST_CASE("history_panel - the list follows the stack: a new entry, an undo and a panel shown again reveal it") {
        editor_test::headless_editor editor = {};
        make_entries(editor, 60);
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 2000.0f));
        editor_test::ui_kit uiKit;
        for (int frame = 0; frame < 4; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        REQUIRE(current_row_in_view());
        const auto scroll_to_top = [&]() {
            ImGui::SetScrollY(list_window(), 0.0f);
            for (int frame = 0; frame < 2; ++frame) {
                draw_at(editor, panel, scope, 300.0f);
            }
            REQUIRE(list_window()->Scroll.y == 0.0f);
            REQUIRE_FALSE(current_row_in_view());
        };
        // An edit pushes an entry: the list goes to it.
        scroll_to_top();
        (void) editor.create_entity("late");
        for (int frame = 0; frame < 3; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        CHECK(current_row_in_view());
        CHECK(entries().back().fill == kit::colour_token::ACCENT_SOFT);
        // An undo moves the cursor: the list goes to the entry now current.
        scroll_to_top();
        (void) editor.ok("history.undo", core::json::object({{"count", 2}}));
        for (int frame = 0; frame < 3; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        CHECK(current_row_in_view());
        // Hidden (closed, or its tab behind another) and shown again: back at the current entry.
        scroll_to_top();
        panel.set_open(false);
        draw_at(editor, panel, scope, 300.0f);
        panel.set_open(true);
        for (int frame = 0; frame < 3; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        CHECK(current_row_in_view());
        // Back at Start (every entry undone): its row is the current one, revealed at the top.
        (void) editor.ok("history.undo", core::json::object({{"count", 59}}));
        for (int frame = 0; frame < 3; ++frame) {
            draw_at(editor, panel, scope, 300.0f);
        }
        REQUIRE(editor.context().undo().cursor() == 0);
        CHECK(current_row_in_view());
        REQUIRE(start_row() != nullptr);
        CHECK(start_row()->fill == kit::colour_token::ACCENT_SOFT);
    }

    TEST_CASE("history_panel - Clear forgets every entry, and with none it is disabled and an empty state shows") {
        editor_test::headless_editor editor = {};
        make_three(editor);
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(label_shown("3 entries"));
        const kit::record_item *clear = record().find(history_panel::CLEAR_KEY);
        REQUIRE(clear != nullptr);
        CHECK_FALSE(has_flag(clear->state, kit::item_state_flags::DISABLED));
        choose(editor, panel, scope, clear->id);
        CHECK(editor.context().undo().size() == 0);
        CHECK(entries().empty());
        CHECK(record().find(history_panel::EMPTY_KEY) != nullptr);
        CHECK(label_shown("0 entries"));
        clear = record().find(history_panel::CLEAR_KEY);
        REQUIRE(clear != nullptr);
        CHECK(has_flag(clear->state, kit::item_state_flags::DISABLED));
        // An activation of the disabled Clear sends nothing.
        const testing::log_capture logs;
        choose(editor, panel, scope, clear->id);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("history_panel - while play freezes the stack Clear is disabled, says why and sends nothing") {
        editor_test::headless_editor editor = {};
        make_three(editor);
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        REQUIRE(editor.context().undo().frozen());
        frames(editor, panel, scope, 2);
        const kit::record_item *clear = record().find(history_panel::CLEAR_KEY);
        REQUIRE(clear != nullptr);
        CHECK(has_flag(clear->state, kit::item_state_flags::DISABLED));
        {
            // history.clear would be refused in play (WRONG_PLAY_STATE, a WARN): the activation sends nothing.
            const testing::log_capture logs;
            choose(editor, panel, scope, clear->id);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        CHECK(editor.context().undo().size() == 3);
        // Resting on it says why, after ImGui's tooltip delay.
        clear = record().find(history_panel::CLEAR_KEY);
        REQUIRE(clear != nullptr);
        scope.set_mouse(clear->bounds.centre(), false);
        frames(editor, panel, scope, 40);
        CHECK(label_shown(history_panel::CLEAR_FROZEN_HINT));
        scope.set_mouse(math::vec2(-1000.0f, -1000.0f), false);
        // After Stop it is enabled again.
        (void) editor.ok("play.stop");
        frames(editor, panel, scope, 2);
        clear = record().find(history_panel::CLEAR_KEY);
        REQUIRE(clear != nullptr);
        CHECK_FALSE(has_flag(clear->state, kit::item_state_flags::DISABLED));
    }

    TEST_CASE("history_panel - its footer counts the entries and the bytes the stack holds") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("one");
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(label_shown("1 entry"));
        const usize kib = editor.context().undo().byte_size() / 1024;
        CHECK(label_shown(std::to_string(kib) + " KiB"));
    }

    TEST_CASE("history_panel - a step that keeps a large file on disk counts it, in the footer and the tooltip") {
        editor_test::headless_editor editor = {};
        std::string text = R"({"name": "large"})";
        text.resize(11 * MIB, ' ');
        const std::filesystem::path source = editor.project_directory() / "incoming" / "large.cmat";
        std::filesystem::create_directories(source.parent_path());
        {
            std::ofstream file(source, std::ios::binary | std::ios::trunc);
            REQUIRE(file.is_open());
            file << text;
        }
        (void) editor.ok(
          "asset.import", core::json::object({{"source", source.generic_string()}, {"destination", "large.cmat"}})
        );
        (void) editor.ok("asset.delete", core::json::object({{"asset", "large.cmat"}}));
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(label_shown("2 entries"));
        CHECK(label_shown("11 MiB"));
        const kit::rect row = entries()[1].bounds;
        scope.set_mouse(math::vec2(row.min.x + 40.0f, row.centre().y), false);
        frames(editor, panel, scope, 40);
        CHECK(label_shown("1 undo command, 1 redo command, 11.0 MiB"));
    }

    TEST_CASE("history_panel - source_text names the editor, an agent and any other client") {
        std::array<char, 32> buffer = {};
        CHECK(history_panel::source_text(undo_source::EDITOR, 0, buffer) == "Editor");
        CHECK(history_panel::source_text(undo_source::AGENT, 12, buffer) == "Agent 12");
        CHECK(history_panel::source_text(undo_source::CLIENT, 77, buffer) == "Client 77");
        // A buffer too small for the number keeps what fits.
        std::array<char, 4> small = {};
        CHECK(history_panel::source_text(undo_source::CLIENT, 1234, small) == "Clie");
    }

    TEST_CASE("regression - phase4a panels-7 an agent's entry reads Agent once it disconnected, a client's Client") {
        editor_test::headless_editor editor = {};
        protocol_server *original = editor.context().server();
        event_broadcaster events = {};
        protocol_server server(events);
        editor.context().set_server(&server);
        loopback_client own = server.local_loopback().connect();
        std::istringstream input = {};
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        REQUIRE(server.agent_count() == 1);
        REQUIRE(server.client_count() == 2);
        u32 agent = 0;
        u32 loopback = 0;
        for (u32 id = 1; id < 64; ++id) {
            if (const client_state *client = server.client(id); client != nullptr) {
                (client->kind == transport_kind::STDIO ? agent : loopback) = id;
            }
        }
        REQUIRE(agent != 0);
        REQUIRE(loopback != 0);
        // An entry of each, and one of the editor's UI: the stack tells who made each as it is pushed. The stdio
        // client is an agent, as the status bar counts it; the in-process loopback one is a client.
        const auto create = [&](u32 client, std::string_view name) {
            command_request request = {};
            request.name = "entity.create";
            request.args = core::json::object({{"name", name}});
            request.clientId = client;
            REQUIRE(editor.context().dispatcher().execute(request).has_value());
        };
        create(agent, "ByAgent");
        create(loopback, "ByClient");
        create(0, "ByEditor");
        const std::vector<const undo_entry *> stack = editor.context().undo().entries();
        REQUIRE(stack.size() == 3);
        CHECK(stack[0]->source == undo_source::AGENT);
        CHECK(stack[1]->source == undo_source::CLIENT);
        CHECK(stack[2]->source == undo_source::EDITOR);
        // The agent goes: its entry still reads "Agent N", as the play edit log and the transcript remember it.
        own.disconnect();
        server.disconnect(agent);
        server.poll(requests);
        REQUIRE(server.client(agent) == nullptr);
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const std::vector<kit::record_item> rows = entries();
        REQUIRE(rows.size() == 3);
        CHECK(record().text_of(rows[0]).ends_with("Agent " + std::to_string(agent)));
        CHECK(record().text_of(rows[1]).ends_with("Client " + std::to_string(loopback)));
        CHECK(record().text_of(rows[2]).ends_with("Editor"));
        editor.context().set_server(original);
    }

    TEST_CASE("regression - phase4a panels-5 the Start row takes the stack back to no entry applied, in one command") {
        editor_test::headless_editor editor = {};
        make_three(editor);
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const undo_stack &stack = editor.context().undo();
        // Start leads the rows, plain while an entry is applied.
        const kit::record_item *start = start_row();
        REQUIRE(start != nullptr);
        CHECK(start->fill == kit::colour_token::CLEAR);
        CHECK(start->bounds.max.y <= entries()[0].bounds.min.y);
        // Its click undoes all three at once: one command, the entries kept for redo.
        const u64 revision = editor.context().revision();
        choose(editor, panel, scope, start->id);
        CHECK(stack.cursor() == 0);
        CHECK(stack.size() == 3);
        CHECK(editor.context().revision() == revision + 3);
        start = start_row();
        REQUIRE(start != nullptr);
        CHECK(start->fill == kit::colour_token::ACCENT_SOFT);
        for (const kit::record_item &row : entries()) {
            CHECK(row.text == kit::colour_token::DIMMED_TEXT);
        }
        // Current already: a click sends nothing, and rewind() says so.
        {
            const testing::log_capture logs;
            choose(editor, panel, scope, start->id);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        CHECK(stack.cursor() == 0);
        CHECK_FALSE(panel.rewind(editor.context()));
        // An entry's click steps forward again; rewind() from there undoes both.
        choose(editor, panel, scope, entries()[1].id);
        CHECK(stack.cursor() == 2);
        CHECK(panel.rewind(editor.context()));
        CHECK(stack.cursor() == 0);
        // While play freezes the stack Start keeps its look, and neither its click nor rewind() sends anything.
        CHECK(panel.step_to(editor.context(), 2));
        (void) editor.ok("play.start");
        frames(editor, panel, scope, 2);
        start = start_row();
        REQUIRE(start != nullptr);
        CHECK_FALSE(has_flag(start->state, kit::item_state_flags::DISABLED));
        {
            const testing::log_capture logs;
            choose(editor, panel, scope, start->id);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        CHECK_FALSE(panel.rewind(editor.context()));
        CHECK(stack.cursor() == 3);
        (void) editor.ok("play.stop");
        // No entry, no rows at all: the empty state.
        (void) editor.ok("history.clear");
        frames(editor, panel, scope, 2);
        CHECK(start_row() == nullptr);
        CHECK(record().find(history_panel::EMPTY_KEY) != nullptr);
    }

    TEST_CASE("history_panel - the strip and the rows run across the panel from edge to edge") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("one");
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const ImGuiWindow *content = editor_test::find_window_containing("History/##panel_content");
        REQUIRE(content != nullptr);
        REQUIRE(content->ParentWindow != nullptr);
        CHECK(content->Pos.x - content->ParentWindow->InnerRect.Min.x == doctest::Approx(0.0f));
    }

    TEST_CASE("history_panel - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        make_three(editor);
        (void) editor.ok("history.undo");
        history_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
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
        // Frozen while playing too.
        (void) editor.ok("play.start");
        probe.reset();
        frames(editor, panel, scope, 2);
        CHECK(kit_test::canary_vertices() == 0);
        CHECK(probe.stock_items() == 0);
        (void) editor.ok("play.stop");
    }
}
