#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/commands/command_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_pack.h"
#include "conjure/core/executable_path.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/export_dialog.h"
#include "conjure/editor/ui/prompt.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// export_dialog.h: project.export from the UI, drawn with the widget kit alone: the form, and the steps of an export
// that runs or has ended, each with its output.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    /// <summary>
    /// The editor of the cases that export for real. Its project disables scripting: a project that enables it
    /// gets its managed code published (follow-up FU-PDB), which needs the dotnet the fixture leaves out, and these
    /// cases test the dialog, not the export.
    /// </summary>
    [[nodiscard]] editor_test::headless_editor_options exporting_editor() {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("scripting": {"enabled": false})";
        return options;
    }

    /// <summary>
    /// One frame of the dialog in a kit frame of the test's ui_kit, as the workspace draws it.
    /// </summary>
    void draw_dialog(editor_test::headless_editor &editor, export_dialog &dialog, imgui_frame_scope &scope) {
        dialog.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            dialog.draw(editor.context());
        }
        scope.end_frame();
    }

    /// <summary>
    /// Several frames of the dialog: a window whose content has changed shows the new one in the second.
    /// </summary>
    void draw_frames(
      editor_test::headless_editor &editor,
      export_dialog &dialog,
      imgui_frame_scope &scope,
      u32 count = 2
    ) {
        for (u32 frame = 0; frame < count; ++frame) {
            draw_dialog(editor, dialog, scope);
        }
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    [[nodiscard]] const kit::record_item &recorded(std::string_view key) {
        const kit::record_item *item = record().find(key);
        REQUIRE(item != nullptr);
        return *item;
    }

    /// <summary>
    /// The last frame's first record item of a kind with this text; nullptr when none.
    /// </summary>
    [[nodiscard]] const kit::record_item *find_text(kit::widget_kind kind, std::string_view text) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kind && record().text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    [[nodiscard]] std::string field_key(std::string_view key) {
        return "##" + std::string(key);
    }

    /// <summary>
    /// Presses the item with this id, and draws until what it does shows.
    /// </summary>
    void press_item(editor_test::headless_editor &editor, export_dialog &dialog, imgui_frame_scope &scope, u32 id) {
        REQUIRE(id != 0);
        ImGui::ActivateItemByID(id);
        // The form is measured for two frames when it comes back.
        draw_frames(editor, dialog, scope, 4);
    }

    void press_button(
      editor_test::headless_editor &editor,
      export_dialog &dialog,
      imgui_frame_scope &scope,
      std::string_view key
    ) {
        press_item(editor, dialog, scope, recorded(key).id);
    }

    constexpr std::string_view VULKAN_TARGET = CONJURE_PLATFORM_WINDOWS ? "Windows (Vulkan)" : "Linux (Vulkan)";

    // A private player to read choices from. None of these cases puts a player beside the test executable,
    // so a real project.export still uses this build's usual no-player path.
    [[nodiscard]] auto packaged_player(const testing::temp_directory &directory, bool both = false) {
        for (const auto &entry : editor::support::player_entries()) {
            CONJURE_REQUIRE_OK(directory.write_text("player/" + entry, "x"));
        }
        CONJURE_REQUIRE_OK(directory.write_text("player/shaders/a.spv", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("player/shaders/a.dxil", "x"));
        const auto row = core::json::object({
          {"name", "a"}, {"entry", "main"}, {"stage", "pixel"}, {"spirv", "a.spv"}, {"dxil", both ? "a.dxil" : ""}
        });
        const auto index = core::json::object({{"version", 1}, {"shaders", core::json::array({row})}});
        CONJURE_REQUIRE_OK(directory.write_text("player/shaders/index.json", index.to_string()));
        return [player = directory.file("player")](const editor_context &) {
            return editor::support::player_backends(player);
        };
    }

    void choose_vulkan(editor_test::headless_editor &editor, export_dialog &dialog, imgui_frame_scope &scope) {
        press_button(editor, dialog, scope, export_dialog::BACKEND_KEY);
        const auto *row = find_text(kit::widget_kind::LIST_ROW, VULKAN_TARGET);
        REQUIRE(row != nullptr);
        press_item(editor, dialog, scope, row->id);
        REQUIRE(record().text_of(recorded(export_dialog::BACKEND_KEY)) == VULKAN_TARGET);
    }

    void press_escape(editor_test::headless_editor &editor, export_dialog &dialog, imgui_frame_scope &scope) {
        kit_test::key(ImGuiKey_Escape, true);
        draw_dialog(editor, dialog, scope);
        kit_test::key(ImGuiKey_Escape, false);
        draw_frames(editor, dialog, scope);
    }

    [[nodiscard]] std::string heading() {
        return std::string(record().text_of(recorded("export_heading")));
    }

    [[nodiscard]] kit::rect window_bounds() {
        const ImGuiWindow &window = CONJURE_REQUIRE_NOT_NULL(ImGui::FindWindowByName("Export"));
        return kit::rect::at({window.Pos.x, window.Pos.y}, {window.Size.x, window.Size.y});
    }

    /// <summary>
    /// An entry of a step's output.
    /// </summary>
    struct drawn_entry {
        std::string text = "";
        kit::colour_token colour = kit::colour_token::CLEAR;
        kit::rect bounds = {};
    };

    /// <summary>
    /// A step of an export as the last frame drew it.
    /// </summary>
    struct drawn_step {
        std::string title = "";
        kit::colour_token colour = kit::colour_token::CLEAR;    // of the title
        step_state state = step_state::WAITING;
        std::string number = "";                                // in its mark; none once it has ended
        kit::rect mark = {};
        u32 toggle = 0;                                         // the id of its "Output"; 0 without one
        bool open = false;
        kit::rect output = {};
        u32 view = 0;                                           // the id of the child window that scrolls its output
        std::vector<drawn_entry> log = {};                      // the entries of its output that are in view
    };

    /// <summary>
    /// What the mark of a step that doesn't run says: a number, a green tick, or a red cross.
    /// </summary>
    [[nodiscard]] step_state state_of_mark(const kit::record_item &mark) {
        if (!record().text_of(mark).empty()) {
            return step_state::WAITING;
        }
        const kit::token_set &tokens = kit::require_kit().tokens();
        const ImGuiWindow *window = ImGui::FindWindowByName("Export");
        const auto shows = [&](kit::colour_token colour) {
            return !editor_test::drawn_in(window, tokens.colour(colour), mark.bounds).empty();
        };
        const bool ticked = shows(kit::colour_token::ONLINE);
        CHECK(ticked != shows(kit::colour_token::ERR));
        return ticked ? step_state::DONE : step_state::FAILED;
    }

    [[nodiscard]] std::vector<drawn_step> drawn_steps() {
        const kit::frame_record &last = record();
        std::vector<drawn_step> steps = {};
        bool listed = false;
        bool marked = false;
        for (const kit::record_item &item : last.items()) {
            const std::string_view key = last.key_of(item);
            const std::string_view text = last.text_of(item);
            if (key == export_dialog::LOG_FILE_KEY) {
                break;      // what follows are the buttons and the questions in front of the window
            }
            if (!listed || key == "steps") {
                listed = listed || key == "steps";
                continue;
            }
            if (key == "line") {
                steps.emplace_back();
                marked = false;
                continue;
            }
            if (steps.empty()) {
                continue;
            }
            drawn_step &step = steps.back();
            if (key == "running" || (key == "text" && !marked)) {
                marked = true;
                step.mark = item.bounds;
                step.number = text;
                step.state = key == "running" ? step_state::RUNNING : state_of_mark(item);
            } else if (key == "log") {
                step.toggle = item.id;
            } else if (key == "content") {
                step.open = true;
                step.output = item.bounds;
            } else if (key == "lines") {
                step.view = item.id;
            } else if (key == "text" && item.role == kit::type_role::LOG) {
                step.log.push_back({std::string(text), item.text, item.bounds});
            } else if (key == "text") {
                step.title = text;
                step.colour = item.text;
            }
        }
        return steps;
    }

    /// <summary>
    /// The marks of the steps as one word: '.' waits, '>' runs, '+' has worked, and 'x' has failed or was stopped.
    /// </summary>
    [[nodiscard]] std::string marks_of(const std::vector<drawn_step> &steps) {
        constexpr std::string_view MARKS = ".>+x";
        std::string marks = {};
        for (const drawn_step &step : steps) {
            marks += MARKS[static_cast<usize>(step.state)];
        }
        return marks;
    }

    [[nodiscard]] std::string titles_of(const std::vector<drawn_step> &steps) {
        std::string titles = {};
        for (const drawn_step &step : steps) {
            titles += titles.empty() ? "" : ", ";
            titles += step.title;
        }
        return titles;
    }

    [[nodiscard]] const drawn_step &step_called(const std::vector<drawn_step> &steps, std::string_view name) {
        const drawn_step *found = nullptr;
        for (const drawn_step &step : steps) {
            if (step.title == name) {
                found = &step;
            }
        }
        CAPTURE(name);
        return CONJURE_REQUIRE_NOT_NULL(found);
    }

    /// <summary>
    /// The title of the step whose output shows; empty when none does. Two never do.
    /// </summary>
    [[nodiscard]] std::string open_step(const std::vector<drawn_step> &steps) {
        std::string name = {};
        for (const drawn_step &step : steps) {
            if (step.open) {
                CHECK(name.empty());
                name = step.title;
            }
        }
        return name;
    }

    /// <summary>
    /// True when a person can open or close an output.
    /// </summary>
    [[nodiscard]] bool has_toggle(const std::vector<drawn_step> &steps) {
        return std::ranges::any_of(steps, [](const drawn_step &step) { return step.toggle != 0; });
    }

    /// <summary>
    /// The child window that scrolls the open output of 'step'.
    /// </summary>
    [[nodiscard]] const ImGuiWindow &output_window(const drawn_step &step) {
        REQUIRE(step.view != 0);
        const ImGuiWindow *found = nullptr;
        for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->ChildId == step.view && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                found = window;
            }
        }
        return CONJURE_REQUIRE_NOT_NULL(found);
    }

    /// <summary>
    /// The texts of an output's entries in this colour.
    /// </summary>
    [[nodiscard]] std::vector<std::string> entries_in(const drawn_step &step, kit::colour_token colour) {
        std::vector<std::string> texts = {};
        for (const drawn_entry &entry : step.log) {
            if (entry.colour == colour) {
                texts.push_back(entry.text);
            }
        }
        return texts;
    }

    /// <summary>
    /// Presses "Output" of the step with this title.
    /// </summary>
    void toggle_output(
      editor_test::headless_editor &editor,
      export_dialog &dialog,
      imgui_frame_scope &scope,
      std::string_view name
    ) {
        press_item(editor, dialog, scope, step_called(drawn_steps(), name).toggle);
    }

    /// <summary>
    /// Checks that the ring of a running step goes 'share' of the way round, clockwise from the top: its bright end
    /// lies there.
    /// </summary>
    void check_ring(const drawn_step &step, f32 share) {
        REQUIRE(step.state == step_state::RUNNING);
        const kit::rect tip = editor_test::drawn_in(
          ImGui::FindWindowByName("Export"),
          kit::require_kit().tokens().colour(kit::colour_token::ACCENT),
          step.mark.inset(-1.0f)
        );
        REQUIRE_FALSE(tip.empty());
        const f32 angle = math::TWO_PI * share;
        const f32 radius = step.mark.width() * 0.41f;
        const math::vec2 expected = step.mark.centre() + math::vec2(std::sin(angle), -std::cos(angle)) * radius;
        CAPTURE(share);
        CHECK(std::abs(tip.centre().x - expected.x) <= 2.0f);
        CHECK(std::abs(tip.centre().y - expected.y) <= 2.0f);
    }

    /// <summary>
    /// Runs the dialog's export to its end, pumping the editor and updating the dialog.
    /// </summary>
    void finish_export(editor_test::headless_editor &editor, export_dialog &dialog) {
        for (u32 frame = 0; frame < 2000 && dialog.is_running(); ++frame) {
            editor.pump(1);
            dialog.update(editor.context());
        }
    }

    /// <summary>
    /// What a stand-in for project.export got: the case answers it.
    /// </summary>
    struct parked_export {
        async_reply reply = {};
        std::weak_ptr<engine::export_review> review = {};
        core::json::document args = {};
    };

    [[nodiscard]] std::shared_ptr<parked_export> park_exports(editor_test::headless_editor &editor) {
        command_registry &registry = editor.context().registry();
        REQUIRE(registry.remove("project.export"));
        const auto parked = std::make_shared<parked_export>();
        command_descriptor waiting = {};
        waiting.name = "project.export";
        waiting.summary = "A stand-in that the case answers.";
        waiting.argsSchema = R"({"type":"object","additionalProperties":true})";
        waiting.resultSchema = R"({"type":"object"})";
        waiting.flags = command_flags::ASYNC;
        waiting.owner = "test";
        waiting.handler = [parked](command_invocation &invocation) -> core::result<command_outcome> {
            parked->reply = invocation.reply;
            parked->review = invocation.context.export_review_for(invocation.clientId);
            parked->args = core::json::document::from_value(invocation.args);
            return command_outcome{};
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(waiting)));
        return parked;
    }

    /// <summary>
    /// Tells of an export's next step as its task does: first the status of the export, then the event. A
    /// 'waitingFor' is what a person has to do before the export goes on.
    /// </summary>
    void tell_step(
      editor_test::headless_editor &editor,
      std::string_view step,
      std::string_view waitingFor = {}
    ) {
        editor_context &context = editor.context();
        export_status status = context.last_export_status();
        status.step = step;
        status.waitingFor = waitingFor;
        context.set_export_status(std::move(status));
        core::json::document data = core::json::object({
          {"operation", "project.export"}, {"fraction", 0.5}, {"message", step}
        });
        if (!waitingFor.empty()) {
            data.set("waitingFor", waitingFor);
        }
        context.events().emit(editor_event::PROGRESS, std::move(data));
    }

    /// <summary>
    /// A line of the Console, where a step finds what the export and its tools say.
    /// </summary>
    void tell_line(editor_test::headless_editor &editor, core::log_level level, std::string_view line) {
        editor.context().console().push(level, "engine", line);
    }

    /// <summary>
    /// The warnings an export that works ends with, which its task puts into the status before it answers.
    /// </summary>
    void set_warnings(editor_test::headless_editor &editor, std::vector<export_warning> warnings) {
        export_status status = editor.context().last_export_status();
        status.warnings = std::move(warnings);
        editor.context().set_export_status(std::move(status));
    }

    /// <summary>
    /// The parked export works: draws how that looks.
    /// </summary>
    void succeed(
      parked_export &parked,
      editor_test::headless_editor &editor,
      export_dialog &dialog,
      imgui_frame_scope &scope
    ) {
        REQUIRE(parked.reply.is_valid());
        parked.reply.succeed(core::json::object({{"assetCount", 1}, {"bytes", 64}, {"directory", "somewhere"}}));
        finish_export(editor, dialog);
        REQUIRE_FALSE(dialog.is_running());
        draw_frames(editor, dialog, scope);
    }

    /// <summary>
    /// The parked export fails with this message: draws how that looks.
    /// </summary>
    void fail(
      parked_export &parked,
      std::string_view message,
      editor_test::headless_editor &editor,
      export_dialog &dialog,
      imgui_frame_scope &scope
    ) {
        REQUIRE(parked.reply.is_valid());
        parked.reply.fail(protocol_error_code::INTERNAL, std::string(message));
        finish_export(editor, dialog);
        REQUIRE_FALSE(dialog.is_running());
        draw_frames(editor, dialog, scope);
    }

    /// <summary>
    /// The window over a stand-in for the export, whose steps and lines a case tells itself. It shows the form.
    /// </summary>
    struct shown_export {
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        std::shared_ptr<parked_export> parked = park_exports(editor);
        export_dialog dialog = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;

        shown_export() {
            dialog.set_open(true);
            draw(3);
        }

        explicit shown_export(const testing::temp_directory &package) :
            dialog(packaged_player(package)) {
            dialog.set_open(true);
            draw(3);
            choose_vulkan(editor, dialog, scope);
        }

        void draw(u32 count = 2) {
            draw_frames(editor, dialog, scope, count);
        }

        void start() {
            dialog.start_export(editor.context());
            draw();
        }

        void tell(std::string_view step) {
            tell_step(editor, step);
            draw();
        }

        void say(std::string_view line) {
            tell_line(editor, core::log_level::INFO, line);
            draw();
        }

        void press(std::string_view key) {
            press_button(editor, dialog, scope, key);
        }

        void toggle(std::string_view step) {
            toggle_output(editor, dialog, scope, step);
        }

        void works() {
            succeed(*parked, editor, dialog, scope);
        }

        void fails(std::string_view message) {
            fail(*parked, message, editor, dialog, scope);
        }

        /// <summary>
        /// Rests the pointer on the item with this key for longer than ImGui waits with a tooltip.
        /// </summary>
        void hover(std::string_view key) {
            scope.set_mouse(recorded(key).bounds.centre(), false);
            draw(60);
        }

        /// <summary>
        /// Rolls the wheel over the open output until its first line is in view.
        /// </summary>
        void roll_to_top() {
            const std::vector<drawn_step> steps = drawn_steps();
            const drawn_step &step = step_called(steps, open_step(steps));
            const ImGuiWindow &view = output_window(step);
            scope.set_mouse(step.output.centre(), false);
            draw();
            for (u32 notch = 0; notch < 100 && view.Scroll.y > 0.0f; ++notch) {
                ImGui::GetIO().AddMouseWheelEvent(0.0f, 1.0f);
                draw();
            }
            REQUIRE(view.Scroll.y == 0.0f);
        }
    };
}

TEST_SUITE("editor/ui/panels/export_dialog") {
    TEST_CASE("export_dialog - a failed startup preference save explains what still applies") {
        editor_test::headless_editor editor(exporting_editor());
        const testing::temp_directory directory = {};
        REQUIRE(std::filesystem::create_directories(directory.file(USER_SETTINGS_FILE_NAME)));
        editor.context().set_user_config_directory(directory.path());
        editor.context().set_keeps_column_widths(true);
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        ImGui::ActivateItemByID(recorded(export_dialog::STARTUP_KEY).id);
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        CHECK(editor.log().contains(core::log_level::WARN, "Couldn't save Check Game Startup. "));
        CHECK(editor.log().contains(core::log_level::WARN, "This choice lasts for this session."));
    }


    TEST_CASE("export_dialog - constructs closed and idle") {
        export_dialog dialog = {};
        CHECK(dialog.title() == "Export");
        CHECK_FALSE(dialog.is_open());
        CHECK_FALSE(dialog.is_running());
        CHECK(dialog.status().empty());
    }

    TEST_CASE("export_dialog - #454 only framework-dependent scripts show the player runtime requirement") {
        // Export reads the game's settings, even if this editor session has no script host.
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        bool expected = false;
        SUBCASE("enabled with the default export mode") {
            options.extraProjectJson = R"("scripting": {"enabled": true})";
            expected = true;
        }
        SUBCASE("enabled but optional scripts still need the runtime to run") {
            options.extraProjectJson =
              R"("scripting": {"enabled": true, "required": false, "export_mode": "framework-dependent"})";
            expected = true;
        }
        SUBCASE("scripts disabled in the project") {
            options.extraProjectJson = R"("scripting": {"enabled": false, "export_mode": "framework-dependent"})";
        }
        SUBCASE("the game ships its own runtime") {
            options.extraProjectJson = R"("scripting": {"enabled": true, "export_mode": "self-contained"})";
        }
        SUBCASE("no project") {
            options.withProject = false;
            options.withScene = false;
        }

        editor_test::headless_editor editor(options);
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);

        usize notices = 0;
        for (const auto &item : record().items()) {
            if (item.kind == kit::widget_kind::LABEL &&
              record().text_of(item).find(".NET") != std::string_view::npos) {
                ++notices;
                CHECK(record().text_of(item) == "Players need the .NET 10 Runtime for scripts.");
                CHECK(item.text == kit::colour_token::MUTED);
                CHECK(item.bounds.min.y >= recorded(field_key(export_dialog::DIRECTORY_KEY)).bounds.max.y);
                CHECK(item.bounds.max.y <= recorded(export_dialog::EXPORT_KEY).bounds.min.y);
            }
        }
        CHECK(notices == (expected ? 1u : 0u));
        CHECK_FALSE(dialog.is_running());
    }

    TEST_CASE("export_dialog - start_export runs project.export and reports the result") {
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.create_entity("exported");
        (void) editor.ok("scene.save");
        export_dialog dialog = {};
        const std::filesystem::path output = editor.project_directory() / "ui_export";
        dialog.set_directory(output.generic_string());
        dialog.start_export(editor.context());
        for (u32 frame = 0; frame < 2000 && dialog.is_running(); ++frame) {
            editor.pump(1);
            dialog.update(editor.context());
        }
        CHECK_FALSE(dialog.is_running());
        CHECK_FALSE(dialog.failed());
        CHECK(dialog.status().starts_with("Exported "));
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        // A window's first frame is measured, not shown: the second shows the body.
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        // The steps that had something to do, each with its tick. Without a player there was no game to check.
        CHECK(heading() == "Export Finished");
        const std::vector<drawn_step> steps = drawn_steps();
        CHECK(titles_of(steps) == "Prepare Assets, Copy the Player, Export Files");
        CHECK(marks_of(steps) == "+++");
        // The status says what was exported, under the steps and above the buttons.
        const kit::record_item *status = find_text(kit::widget_kind::LABEL, dialog.status());
        REQUIRE(status != nullptr);
        CHECK(status->text == kit::colour_token::MUTED);
        REQUIRE_FALSE(steps.empty());
        CHECK(status->bounds.min.y >= steps.back().mark.max.y);
        CHECK(status->bounds.max.y <= recorded(export_dialog::CLOSE_KEY).bounds.min.y);
        // Closed and opened again it shows the form, which still has the folder.
        press_button(editor, dialog, scope, export_dialog::CLOSE_KEY);
        CHECK_FALSE(dialog.is_open());
        dialog.set_open(true);
        draw_frames(editor, dialog, scope, 3);
        CHECK(heading() == "Export Your Game");
        CHECK(record().text_of(recorded(field_key(export_dialog::DIRECTORY_KEY))) == output.generic_string());
    }

    TEST_CASE("export_dialog - counts the imports that the export waits for") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor_options options = exporting_editor();
        options.engineArguments = editor_test::one_worker_options().engineArguments;
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.save");
        editor.context().imports().set_clock(&busy);
        editor_test::put_off_pictures(editor, 6);
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frames(editor, dialog, scope);
        dialog.set_directory((editor.project_directory() / "waiting_export").generic_string());
        dialog.start_export(editor.context());
        // They belong to the step that prepares the assets, whose ring shows how many are done.
        for (const f32 done : {2.0f, 4.0f}) {
            CAPTURE(done);
            editor.pump(1);
            draw_frames(editor, dialog, scope);
            const std::vector<drawn_step> steps = drawn_steps();
            CHECK(marks_of(steps) == ">...");
            check_ring(step_called(steps, "Prepare Assets"), done / 6.0f);
        }
        finish_export(editor, dialog);
        CHECK_FALSE(dialog.failed());
        CHECK(dialog.status().starts_with("Exported "));
        editor.context().imports().set_clock(nullptr);
    }

    static void interrupted_game(const std::filesystem::path &output) {
        const auto work = output / ".conjure_export";
        editor_test::write_file_with_folders(work / "previous/project.json", R"({"cooked":true,"name":"First"})");
        editor_test::write_file_with_folders(work / "previous/cooked/content.cpak", "earlier");
        editor_test::write_file_with_folders(work / "new/project.json", R"({"cooked": true})");
        editor_test::write_file_with_folders(work / "new/cooked/content.cpak", "new");
        editor_test::write_file_with_folders(
          work / "state.json",
          R"({"schema":1,"phase":"moving","aside":["cooked","project.json"],"emptied":[],"folders":["cooked"],
          "files":[{"path":"cooked/content.cpak","size":3,"write_time":1},{"path":"project.json","size":16,
          "write_time":1}]})"
        );
    }

    TEST_CASE("project.export - a client receives the recovery warning only after a completed export") {
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.ok("scene.save");
        const auto root = editor.project_directory();
        const auto output = root / "agent_game";
        interrupted_game(output);
        const auto args = core::json::object({
          {"directory", output.generic_string()}, {"copyRuntime", false}, {"overwrite", true}
        });
        SUBCASE("a note and a cancelled run") {
            editor_test::write_file_with_folders(
              root / ".conjure/export.json", core::json::object({{"directory", output.generic_string()}}).to_string()
            );
            editor_test::parked_client client(editor);
            REQUIRE_FALSE(client.dispatch("project.export", args).has_value());
            CHECK(editor.ok("project.cancel_export").root()["cancelling"].as_bool());
            CHECK(client.wait().errorCode == protocol_error_code::CANCELLED);
        }
        SUBCASE("the output is repaired before begin refuses Replace") {
            auto refused = args;
            refused.set("overwrite", false);
            CHECK_FALSE(editor.send("project.export", refused).ok);
        }
        REQUIRE(editor_test::read_text_file(output / "cooked/content.cpak") == "earlier");
        for (const usize expected : {usize{1}, usize{0}}) {
            const auto result = editor.ok("project.export", args);
            usize count = 0;
            for (const auto warning : result.root()["warnings"]) {
                if (warning.as_string().find("the earlier export was put back") != std::string_view::npos) {
                    CHECK(warning.as_string().find("agent_game") != std::string_view::npos);
                    ++count;
                }
            }
            CHECK(count == expected);
        }
    }

    TEST_CASE("export_dialog - the game put back before Replace is named once in this export's warnings") {
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.ok("scene.save");
        const auto output = editor.project_directory() / "interrupted_game";
        interrupted_game(output);
        SUBCASE("the project note finds it first") {
            editor_test::write_file_with_folders(
              editor.project_directory() / ".conjure/export.json",
              core::json::object({{"directory", output.generic_string()}}).to_string()
            );
        }
        SUBCASE("the project opened after the interruption") {
            const auto root = editor.project_directory();
            const auto other = root / "other";
            editor_test::write_project(other, "Other");
            editor.trust_project(other);
            (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}}));
            editor.pump(1);
            editor_test::write_file_with_folders(
              root / ".conjure/export.json", core::json::object({{"directory", output.generic_string()}}).to_string()
            );
            editor.trust_project(root);
            (void) editor.ok("project.open", core::json::object({{"path", root.generic_string()}}));
            editor.pump(1);
            REQUIRE(editor_test::read_text_file(output / "cooked/content.cpak") == "earlier");
            REQUIRE_FALSE(std::filesystem::exists(root / ".conjure/export.json"));
        }
        SUBCASE("cancel the first Replace question") {
            export_dialog first = {};
            first.set_open(true);
            first.set_directory(output.generic_string());
            imgui_frame_scope firstScope{};
            editor_test::ui_kit firstKit;
            first.start_export(editor.context());
            finish_export(editor, first);
            draw_frames(editor, first, firstScope, 3);
            REQUIRE(first.asks_to_replace());
            ImGui::ActivateItemByID(recorded("cancel").id);
            draw_frames(editor, first, firstScope, 3);
            CHECK_FALSE(first.asks_to_replace());
            REQUIRE(editor_test::read_text_file(output / "cooked/content.cpak") == "earlier");
        }
        SUBCASE("only the destination records the interrupted move") {}

        export_dialog dialog = {};
        dialog.set_open(true);
        dialog.set_directory(output.generic_string());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        const auto replace = [&](bool recovered) {
            dialog.start_export(editor.context());
            finish_export(editor, dialog);
            for (int i = 0; i < 3; ++i) {
                draw_dialog(editor, dialog, scope);
            }
            REQUIRE(dialog.asks_to_replace());
            if (recovered) {
                CHECK(editor_test::read_text_file(output / "cooked/content.cpak") == "earlier");
            }
            ImGui::ActivateItemByID(recorded("confirm").id);
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
            finish_export(editor, dialog);
            REQUIRE_FALSE(dialog.asks_to_replace());
            REQUIRE_FALSE(dialog.failed());
            // The dialog moves repeated lines to the end. Also count the warnings before it combines them.
            const auto &warnings = editor.context().last_export_status().warnings;
            const auto reported = std::ranges::count_if(warnings, [](const export_warning &warning) {
                return warning.text.find("the earlier export was put back") != std::string::npos;
            });
            CHECK(reported == (recovered ? 1 : 0));
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
            usize count = 0;
            for (const auto &step : drawn_steps()) {
                for (const auto &line : step.log) {
                    if (line.text.find("the earlier export was put back") != std::string::npos) {
                        CHECK(line.colour == kit::colour_token::WARNING);
                        CHECK(line.text.find("interrupted_game") != std::string::npos);
                        ++count;
                    }
                }
            }
            CHECK(count == (recovered ? 1 : 0));
        };
        replace(true);
        replace(false);
    }

    TEST_CASE("regression - #101 the export dialog shows the export's warnings in the output of their step") {
        // An export that copied no runtime showed only "exported N assets", so nothing said why the game folder
        // could not start. A build tree has no player/ beside the editor: the export copies no runtime and warns.
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.ok("scene.save");
        export_dialog dialog = {};
        dialog.set_directory((editor.project_directory() / "warned_export").generic_string());
        dialog.start_export(editor.context());
        finish_export(editor, dialog);
        REQUIRE_FALSE(dialog.is_running());
        REQUIRE_FALSE(dialog.failed());
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        // It works all the same, and nobody has to look for the warning.
        const std::vector<drawn_step> steps = drawn_steps();
        CHECK(marks_of(steps) == "+++");
        CHECK(open_step(steps) == "Copy the Player");
        usize warnings = 0;
        for (const drawn_entry &entry : step_called(steps, "Copy the Player").log) {
            if (entry.colour == kit::colour_token::WARNING) {
                ++warnings;
                CHECK(entry.text.starts_with("\nThis editor came without a player, "));
            }
        }
        CHECK(warnings == 1);
    }

    TEST_CASE("regression - an export dialog destroyed before its update releases its event client and response sink") {
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.create_entity("exported");
        (void) editor.ok("scene.save");
        const usize clientsBefore = editor.context().events().client_count();
        {
            export_dialog abandoned = {};
            abandoned.set_directory((editor.project_directory() / "abandoned_export").generic_string());
            abandoned.start_export(editor.context());
            CHECK(abandoned.is_running());
            CHECK(editor.context().events().client_count() == clientsBefore + 1);
        }
        CHECK(editor.context().events().client_count() == clientsBefore);
        // The abandoned export finishes; its reply has nowhere to go and is dropped.
        for (u32 frame = 0; frame < 2000 && editor.context().export_cancel_flag() != nullptr; ++frame) {
            editor.pump(1);
        }
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "abandoned_export" / "project.json"));
        export_dialog dialog = {};
        const std::filesystem::path output = editor.project_directory() / "second_export";
        dialog.set_directory(output.generic_string());
        dialog.start_export(editor.context());
        for (u32 frame = 0; frame < 2000 && dialog.is_running(); ++frame) {
            editor.pump(1);
            dialog.update(editor.context());
        }
        CHECK_FALSE(dialog.is_running());
        CHECK(dialog.status().starts_with("Exported "));
        CHECK(editor.context().events().client_count() == clientsBefore);
    }

    TEST_CASE("regression - code sweep FU-NOSCRIPTING the export dialog of an editor run with --no-scripting reports "
      "that a project that enables scripting cannot be exported") {
        // The export used to succeed without the game's managed code; the dialog now shows the refusal.
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.save");
        export_dialog dialog = {};
        const std::filesystem::path output = editor.project_directory() / "refused_export";
        dialog.set_directory(output.generic_string());
        dialog.start_export(editor.context());
        for (u32 frame = 0; frame < 2000 && dialog.is_running(); ++frame) {
            editor.pump(1);
            dialog.update(editor.context());
        }
        REQUIRE_FALSE(dialog.is_running());
        CAPTURE(dialog.status());
        CHECK(dialog.failed());
        // The reason itself, as a sentence.
        CHECK(dialog.status().starts_with("Project 'editor_test' enables scripting"));
        CHECK(dialog.status().ends_with('.'));
        CHECK(dialog.status().find("--no-scripting") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(output));
    }

    TEST_CASE("export_dialog - an export that a font refuses shows the font, what uses it and the fix") {
        editor_test::headless_editor_options options = exporting_editor();
        options.extraProjectJson += R"(, "assets": {"always_include": ["assets://fonts/title.font.json"]})";
        options.beforeStart = [](const std::filesystem::path &project) {
            const std::filesystem::path fonts = project / "assets" / "fonts";
            std::error_code error = {};
            std::filesystem::create_directories(fonts, error);
            REQUIRE_FALSE(error);
            std::filesystem::copy_file(
              core::executable_directory() / "engine" / "fonts" / "inter" / "Inter-Regular.ttf",
              fonts / "title.ttf",
              error
            );
            REQUIRE_FALSE(error);
            // It declares no licence.
            std::ofstream document(fonts / "title.font.json", std::ios::binary);
            document << R"({"format": "conjure.font", "version": 1, "faces": {"regular": "title.ttf"}, )"
                     << R"("render": {"mode": "DYNAMIC"}})";
            REQUIRE(document.good());
        };
        editor_test::headless_editor editor(options);
        editor.log().allow_errors();        // the cook logs what it refuses
        (void) editor.ok("scene.save");
        export_dialog dialog = {};
        dialog.set_open(true);
        const std::filesystem::path output = editor.project_directory() / "refused_font";
        dialog.set_directory(output.generic_string());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        dialog.start_export(editor.context());
        finish_export(editor, dialog);
        REQUIRE_FALSE(dialog.is_running());
        CHECK(dialog.failed());
        CAPTURE(dialog.status());
        CHECK(dialog.status().starts_with("1 asset cannot be cooked, so nothing was written\n"));
        constexpr std::string_view FONT =
          "\n'assets://fonts/title.font.json' (used by project.cnjr assets.always_include): its licence is not "
          "declared: set 'licence.type' in the font document";
        CHECK(dialog.status().find(FONT) != std::string::npos);
        // Drawn whole, a line of the answer on a line of its own, where the assets were prepared.
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        CHECK(heading() == "Export Failed");
        const std::vector<drawn_step> steps = drawn_steps();
        CHECK(marks_of(steps) == "x...");
        CHECK(open_step(steps) == "Prepare Assets");
        const drawn_step &failed = step_called(steps, "Prepare Assets");
        REQUIRE_FALSE(failed.log.empty());
        CAPTURE(failed.log.back().text);
        CHECK(failed.log.back().text.ends_with("\n" + dialog.status()));
        CHECK(failed.log.back().colour == kit::colour_token::ERR);
        CHECK_FALSE(std::filesystem::exists(output / "project.json"));
    }

    TEST_CASE("export_dialog - without a project it only shows a hint") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        options.withScene = false;
        editor_test::headless_editor editor(options);
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        CHECK(find_text(kit::widget_kind::LABEL, "Open a project to export it.") != nullptr);
        CHECK(record().find(export_dialog::EXPORT_KEY) == nullptr);
        CHECK(record().find(field_key(export_dialog::DIRECTORY_KEY)) == nullptr);
        dialog.start_export(editor.context());
        CHECK_FALSE(dialog.is_running());
    }

    TEST_CASE("export_dialog - Platform Target waits for a choice and a folder even with one player option") {
        const testing::temp_directory package = {};
        editor_test::headless_editor editor = {};
        auto &projectChoice = editor.context().project()->description().rendering.backend;
        projectChoice = engine::rhi_backend_choice::D3D12;
        const auto parked = park_exports(editor);
        export_dialog dialog(packaged_player(package));
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frames(editor, dialog, scope, 3);
        REQUIRE(find_text(kit::widget_kind::LABEL, "Platform Target") != nullptr);
        CHECK(record().text_of(recorded(export_dialog::BACKEND_KEY)) == "Choose...");
        const auto needs = [&](std::string_view reason) {
            const auto &button = recorded(export_dialog::EXPORT_KEY);
            CHECK(button.has(kit::item_state_flags::DISABLED));
            scope.set_mouse(button.bounds.centre(), false);
            draw_frames(editor, dialog, scope, 60);
            CHECK(find_text(kit::widget_kind::LABEL, reason) != nullptr);
            scope.set_mouse({}, false);
            draw_frames(editor, dialog, scope);
        };
        needs("Choose a platform target.");
        dialog.set_directory("  \"  \"  ");
        draw_frames(editor, dialog, scope);
        needs("Choose an export folder and a platform target.");
        press_button(editor, dialog, scope, export_dialog::BACKEND_KEY);
        CHECK(record().count(kit::widget_kind::LIST_ROW) == 1);
        const auto *only = find_text(kit::widget_kind::LIST_ROW, VULKAN_TARGET);
        REQUIRE(only != nullptr);
        press_item(editor, dialog, scope, only->id);
        needs("Choose an export folder.");
        CHECK_FALSE(parked->reply.is_valid());
        dialog.set_directory("builds");
        draw_frames(editor, dialog, scope);
        CHECK_FALSE(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
        press_button(editor, dialog, scope, export_dialog::EXPORT_KEY);
        REQUIRE(parked->reply.is_valid());
        CHECK(parked->args.root()["graphicsBackend"].as_string() == "vulkan");
        CHECK(projectChoice == engine::rhi_backend_choice::D3D12);
        succeed(*parked, editor, dialog, scope);
    }

    TEST_CASE("export_dialog - the player determines the list and the form does not rescan each frame") {
        const testing::temp_directory package = {};
        editor_test::headless_editor editor = {};
        const auto installed = packaged_player(package, true);
        const auto parked = park_exports(editor);
        usize reads = 0;
        export_dialog dialog([&](const editor_context &context) {
            ++reads;
            return installed(context);
        });
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frames(editor, dialog, scope, 20);
        CHECK(reads == 1);
        press_button(editor, dialog, scope, export_dialog::BACKEND_KEY);
        CHECK(record().count(kit::widget_kind::LIST_ROW) == (CONJURE_PLATFORM_WINDOWS ? 2u : 1u));
        CHECK(find_text(kit::widget_kind::LIST_ROW, VULKAN_TARGET) != nullptr);
        const auto *direct = find_text(kit::widget_kind::LIST_ROW, "Windows (Direct3D 12)");
        CHECK((direct != nullptr) == (CONJURE_PLATFORM_WINDOWS == 1));
        const auto *chosen = direct != nullptr ? direct : find_text(kit::widget_kind::LIST_ROW, VULKAN_TARGET);
        REQUIRE(chosen != nullptr);
        press_item(editor, dialog, scope, chosen->id);
        press_button(editor, dialog, scope, export_dialog::EXPORT_KEY);
        REQUIRE(parked->reply.is_valid());
        CHECK(parked->args.root()["graphicsBackend"].as_string() == (CONJURE_PLATFORM_WINDOWS ? "d3d12" : "vulkan"));
        succeed(*parked, editor, dialog, scope);
    }

    TEST_CASE("export_dialog - a missing player disables submission and explains the remedy") {
        const testing::temp_directory package = {};
        editor_test::headless_editor editor = {};
        export_dialog dialog(packaged_player(package));
        REQUIRE(std::filesystem::remove(package.file("player/shaders/index.json")));
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frames(editor, dialog, scope, 3);
        CHECK(recorded(export_dialog::BACKEND_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(find_text(kit::widget_kind::LABEL, "The player is missing or incomplete. Reinstall Conjure.") != nullptr);
    }

    TEST_CASE("export_dialog - losing a target before Export or Replace never sends a fallback") {
        const testing::temp_directory package = {};
        shown_export shown(package);
        bool replacing = false;
        SUBCASE("the form is open") {}
        SUBCASE("the Replace question is open") {
            shown.start();
            REQUIRE(shown.parked->reply.is_valid());
            shown.parked->reply.fail(
              protocol_error_code::IO_ERROR, "Export already exists.", core::json::object({{"exportedGame", "game"}})
            );
            finish_export(shown.editor, shown.dialog);
            shown.draw(4);
            REQUIRE(shown.dialog.asks_to_replace());
            replacing = true;
        }
        REQUIRE(std::filesystem::remove(package.file("player/shaders/a.spv")));
        shown.press(replacing ? "confirm" : export_dialog::EXPORT_KEY);
        CHECK_FALSE(shown.dialog.is_running());
        CHECK_FALSE(shown.parked->reply.is_valid());
        CHECK_FALSE(shown.dialog.asks_to_replace());
        CHECK(record().text_of(recorded(export_dialog::BACKEND_KEY)) == "Choose...");
        CHECK(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
    }

    TEST_CASE("export_dialog - only the successful selection returns for this project on this host") {
        const testing::temp_directory config = {};
        const testing::temp_directory package = {};
        const auto installed = packaged_player(package);
        {
            editor_test::headless_editor editor = {};
            auto &context = editor.context();
            context.set_user_config_directory(config.path());
            context.set_keeps_column_widths(true);
            const auto parked = park_exports(editor);
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            {
                export_dialog dialog(installed);
                dialog.set_open(true);
                draw_frames(editor, dialog, scope, 3);
                choose_vulkan(editor, dialog, scope);
                press_button(editor, dialog, scope, export_dialog::EXPORT_KEY);
                REQUIRE(parked->reply.is_valid());
                CHECK(load_user_settings(config.path()).settings.exportTargets.empty());
                // An unrelated choice from another editor must survive the save.
                CONJURE_REQUIRE_OK(update_user_settings(config.path(), [](editor_user_settings &settings) {
                    settings.checkGameStartup = false;
                }));
                parked->reply.succeed(core::json::object({{"runtimePath", "out/game"}}));
                finish_export(editor, dialog);
                REQUIRE_FALSE(dialog.failed());
            }
            const auto saved = load_user_settings(config.path()).settings;
            CHECK_FALSE(saved.checkGameStartup);
            REQUIRE(saved.exportTargets.size() == 1);
            const auto &entry = *saved.exportTargets.begin();
            constexpr std::string_view HOST =
              CONJURE_PLATFORM_WINDOWS ? "windows:" : CONJURE_PLATFORM_LINUX ? "linux:" : "macos:";
            CHECK(entry.first.starts_with(HOST));
            CHECK(entry.second == "vulkan");
            context.set_user_settings(saved);
            export_dialog again(installed);
            again.set_open(true);
            draw_frames(editor, again, scope, 3);
            CHECK(record().text_of(recorded(export_dialog::BACKEND_KEY)) == VULKAN_TARGET);
            CHECK_FALSE(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
        }
        // Another project in the same user account starts unchosen.
        editor_test::headless_editor other = {};
        other.context().set_user_settings(load_user_settings(config.path()).settings);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        export_dialog fresh(installed);
        fresh.set_open(true);
        draw_frames(other, fresh, scope, 3);
        CHECK(record().text_of(recorded(export_dialog::BACKEND_KEY)) == "Choose...");
        CHECK(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
    }

    TEST_CASE("export_dialog - abandoned or unsuccessful choices never become defaults") {
        const testing::temp_directory package = {};
        shown_export shown(package);
        auto &context = shown.editor.context();
        context.set_keeps_column_widths(true);
        CHECK(context.user_settings().exportTargets.empty());
        SUBCASE("close the form") {
            shown.press(export_dialog::CANCEL_KEY);
        }
        SUBCASE("the export fails") {
            shown.start();
            shown.fails("export step 'cook_assets' failed: The disk is full.");
        }
        SUBCASE("the export is stopped") {
            shown.start();
            shown.parked->reply.fail(protocol_error_code::CANCELLED, "Export cancelled.");
            finish_export(shown.editor, shown.dialog);
            shown.draw(3);
        }
        SUBCASE("no player was copied") {
            shown.start();
            shown.parked->reply.succeed(core::json::object({{"runtimePath", nullptr}}));
            finish_export(shown.editor, shown.dialog);
            shown.draw(3);
        }
        CHECK_FALSE(shown.dialog.is_running());
        CHECK(context.user_settings().exportTargets.empty());
        CHECK(load_user_settings(context.user_config_directory()).settings.exportTargets.empty());
    }

    TEST_CASE("export_dialog - losing a saved platform forgets it even when the player returns") {
        const testing::temp_directory package = {};
        const auto installed = packaged_player(package, true);
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        context.set_keeps_column_widths(true);
        const auto parked = park_exports(editor);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        {
            export_dialog dialog(installed);
            dialog.set_open(true);
            draw_frames(editor, dialog, scope, 3);
            choose_vulkan(editor, dialog, scope);
            dialog.start_export(context);
            succeed(*parked, editor, dialog, scope);
        }
        const auto &config = context.user_config_directory();
        REQUIRE(load_user_settings(config).settings.exportTargets.size() == 1);
        REQUIRE(std::filesystem::remove(package.file("player/shaders/a.spv")));
        {
            export_dialog changed(installed);
            changed.set_open(true);
            draw_frames(editor, changed, scope, 3);
            CHECK(record().text_of(recorded(export_dialog::BACKEND_KEY)) == "Choose...");
            CHECK(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
            constexpr std::string_view WHY = CONJURE_PLATFORM_WINDOWS ?
              "The player has changed. Choose a new platform target." :
              "The player is missing or incomplete. Reinstall Conjure.";
            CHECK(find_text(kit::widget_kind::LABEL, WHY) != nullptr);
            CHECK(context.user_settings().exportTargets.empty());
        }
        CONJURE_REQUIRE_OK(package.write_text("player/shaders/a.spv", "x"));
        const auto saved = load_user_settings(config).settings;
        CHECK(saved.exportTargets.empty());
        context.set_user_settings(saved);
        export_dialog restored(installed);
        restored.set_open(true);
        draw_frames(editor, restored, scope, 3);
        CHECK_FALSE(recorded(export_dialog::BACKEND_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(record().text_of(recorded(export_dialog::BACKEND_KEY)) == "Choose...");
    }

    TEST_CASE("export_dialog - forgetting an unavailable target leaves a newer choice on disk alone") {
        const testing::temp_directory package = {};
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto &config = context.user_config_directory();
        context.set_keeps_column_widths(true);
        const auto installed = packaged_player(package);
        const auto parked = park_exports(editor);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        {
            export_dialog original(installed);
            original.set_open(true);
            draw_frames(editor, original, scope, 3);
            choose_vulkan(editor, original, scope);
            original.start_export(context);
            succeed(*parked, editor, original, scope);
        }
        REQUIRE(context.user_settings().exportTargets.size() == 1);
        // Another instance of the editor has already exported with the replacement player.
        const auto key = context.user_settings().exportTargets.begin()->first;
        CONJURE_REQUIRE_OK(update_user_settings(config, [&](editor_user_settings &settings) {
            settings.exportTargets[key] = "d3d12";
        }));
        REQUIRE(std::filesystem::remove(package.file("player/shaders/a.spv")));
        export_dialog again(installed);
        again.set_open(true);
        draw_frames(editor, again, scope, 3);
        CHECK(context.user_settings().exportTargets.empty());
        const auto saved = load_user_settings(config).settings;
        REQUIRE(saved.exportTargets.contains(key));
        CHECK(saved.exportTargets.at(key) == "d3d12");
    }

    TEST_CASE("export_dialog - a failed Platform Target save keeps the successful export and warns") {
        const testing::temp_directory package = {};
        const testing::temp_directory config = {};
        REQUIRE(std::filesystem::create_directories(config.file(USER_SETTINGS_FILE_NAME)));
        shown_export shown(package);
        auto &context = shown.editor.context();
        context.set_user_config_directory(config.path());
        context.set_keeps_column_widths(true);
        shown.start();
        shown.works();
        CHECK_FALSE(shown.dialog.failed());
        CHECK(context.user_settings().exportTargets.size() == 1);
        CHECK(shown.editor.log().contains(core::log_level::WARN, "Couldn't save Platform Target. "));
        CHECK(std::filesystem::is_directory(config.file(USER_SETTINGS_FILE_NAME)));
    }

    TEST_CASE("export_dialog - Export is disabled in Safe Mode, and its tooltip says why") {
        editor_test::headless_editor_options options = {};
        SUBCASE("Safe Mode") {
            options.safeMode = true;
        }
        SUBCASE("a trusted project") {}
        editor_test::headless_editor editor(options);
        const testing::temp_directory package = {};
        export_dialog dialog(packaged_player(package));
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        choose_vulkan(editor, dialog, scope);
        constexpr std::string_view REASON =
          "The game can't be exported in Safe Mode: the project's scripts and modules are off.";
        CHECK(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED) == options.safeMode);
        CHECK(find_text(kit::widget_kind::LABEL, REASON) == nullptr);
        // Resting on it says why, after ImGui's tooltip delay.
        scope.set_mouse(recorded(export_dialog::EXPORT_KEY).bounds.centre(), false);
        for (u32 frame = 0; frame < 40; ++frame) {
            draw_dialog(editor, dialog, scope);
        }
        CHECK((find_text(kit::widget_kind::LABEL, REASON) != nullptr) == options.safeMode);
        // Cancel, beside it, works in both.
        CHECK_FALSE(recorded(export_dialog::CANCEL_KEY).has(kit::item_state_flags::DISABLED));
    }

    TEST_CASE("export_dialog - draws no body without a kit context, and nothing outside a frame") {
        editor_test::headless_editor editor = {};
        export_dialog dialog = {};
        dialog.set_open(true);
        dialog.draw(editor.context());
        imgui_frame_scope scope{};
        scope.begin_frame();
        dialog.draw(editor.context());
        const ImGuiWindow *window = ImGui::FindWindowByName("Export");
        REQUIRE(window != nullptr);
        // The shell began the window; the body, which needs the kit, submitted nothing into it.
        CHECK(window->DC.CursorMaxPos.y == doctest::Approx(window->DC.CursorStartPos.y));
        scope.end_frame();
        CHECK_FALSE(dialog.is_running());
    }

    TEST_CASE("export_dialog - the directory field and Export start the export of the typed folder") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("exported");
        (void) editor.ok("scene.save");
        // An asynchronous stand-in that answers when the test says so: the export stays running in between.
        const std::shared_ptr<async_reply> parked = std::make_shared<async_reply>();
        const std::shared_ptr<std::string> sent = std::make_shared<std::string>();
        command_registry &registry = editor.context().registry();
        REQUIRE(registry.remove("project.export"));
        command_descriptor waiting = {};
        waiting.name = "project.export";
        waiting.summary = "A stand-in that records its arguments and answers later.";
        waiting.argsSchema = R"({"type":"object","additionalProperties":true})";
        waiting.resultSchema = R"({"type":"object"})";
        waiting.flags = command_flags::ASYNC;
        waiting.owner = "test";
        waiting.handler = [parked, sent](command_invocation &invocation) -> core::result<command_outcome> {
            *sent = std::string(invocation.args["directory"].as_string(""));
            *parked = invocation.reply;
            return command_outcome{};
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(waiting)));
        const testing::temp_directory package = {};
        export_dialog dialog(packaged_player(package));
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        choose_vulkan(editor, dialog, scope);
        // The field starts at the project's relative export folder, in MONO beside its label.
        const std::filesystem::path suggested = "exported/";
        const kit::record_item &field = recorded(field_key(export_dialog::DIRECTORY_KEY));
        CHECK(field.kind == kit::widget_kind::TEXT_FIELD);
        CHECK(field.role == kit::type_role::MONO);
        CHECK(record().text_of(field) == suggested.generic_string());
        CHECK(find_text(kit::widget_kind::LABEL, "Folder") != nullptr);
        CHECK(recorded(export_dialog::EXPORT_KEY).kind == kit::widget_kind::BUTTON);
        CHECK(recorded(export_dialog::EXPORT_KEY).fill == kit::colour_token::ACCENT_FILL);

        // Typed, then Export: the export goes to the folder typed.
        const std::filesystem::path typed = editor.project_directory() / "typed_export";
        ImGui::ActivateItemByID(field.id);
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        kit_test::type_text(typed.generic_string().c_str());
        draw_dialog(editor, dialog, scope);
        kit_test::key(ImGuiKey_Enter, true);
        draw_dialog(editor, dialog, scope);
        kit_test::key(ImGuiKey_Enter, false);
        draw_dialog(editor, dialog, scope);
        CHECK(record().text_of(recorded(field_key(export_dialog::DIRECTORY_KEY))) == typed.generic_string());
        const u32 exportId = recorded(export_dialog::EXPORT_KEY).id;
        ImGui::ActivateItemByID(exportId);
        draw_dialog(editor, dialog, scope);
        REQUIRE(dialog.is_running());
        CHECK(*sent == typed.generic_string());
        REQUIRE(parked->is_valid());

        // While it runs, the steps take the place of the form.
        draw_dialog(editor, dialog, scope);
        CHECK(record().find(export_dialog::EXPORT_KEY) == nullptr);
        CHECK(record().find(field_key(export_dialog::DIRECTORY_KEY)) == nullptr);
        CHECK(heading() == "Exporting...");
        CHECK(marks_of(drawn_steps()) == ".....");
        CHECK(record().find("running") == nullptr);
        tell_step(editor, "cook_assets");
        draw_frames(editor, dialog, scope);
        CHECK(marks_of(drawn_steps()) == ">....");
        const kit::record_item &ring = recorded("running");
        CHECK(ring.fill == kit::colour_token::SUNKEN);
        CHECK(ring.line == kit::colour_token::ACCENT);
        CHECK(ring.text == kit::colour_token::STRONG);
        CHECK(record().text_of(ring) == "1");
        // A second activation of the original button cannot start another export.
        sent->clear();
        ImGui::ActivateItemByID(exportId);
        draw_dialog(editor, dialog, scope);
        CHECK(sent->empty());
        // Answered, it ends: the status says so, and nothing exports again from there.
        parked->succeed(core::json::object({{"assetCount", 2}, {"bytes", 64}, {"directory", typed.generic_string()}}));
        finish_export(editor, dialog);
        CHECK_FALSE(dialog.is_running());
        CHECK(dialog.status() == "Exported 2 assets, 64 bytes.");
        draw_frames(editor, dialog, scope);
        CHECK(heading() == "Export Finished");
        CHECK(find_text(kit::widget_kind::LABEL, dialog.status()) != nullptr);
        CHECK(record().find(export_dialog::EXPORT_KEY) == nullptr);
        // The controls come back when the window is opened again.
        press_button(editor, dialog, scope, export_dialog::CLOSE_KEY);
        CHECK_FALSE(dialog.is_open());
        dialog.set_open(true);
        draw_frames(editor, dialog, scope, 3);
        CHECK_FALSE(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(record().text_of(recorded(field_key(export_dialog::DIRECTORY_KEY))) == typed.generic_string());
    }

    TEST_CASE("export_dialog - the rows follow the steps, and a note says what the export waits for") {
        editor_test::headless_editor editor = {};
        // A stand-in for the export: the case tells the steps itself.
        const auto parked = park_exports(editor);
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        dialog.set_directory("somewhere");
        dialog.start_export(editor.context());
        draw_frames(editor, dialog, scope);
        CHECK(marks_of(drawn_steps()) == ".....");
        // The game has no C++ add-on, so that step has no row, but the export names it too. What finishes the files
        // comes once more after the check of the game, whose row stands last.
        const std::array<std::pair<std::string_view, std::string_view>, 10> steps = {{
          {"build_game_module", ">...."},
          {"import", ">...."},
          {"cook_assets", ">...."},
          {"publish_managed", "+>..."},
          {"export_modules", "++>.."},
          {"copy_runtime", "++>.."},
          {"write_project", "+++>."},
          {"check_startup", "++++>"},
          {"write_project", "+++>+"},
          {"done", "+++++"},
        }};
        // What a person has to do stands out from what the export does.
        const std::string_view held = "'game.exe' is in use: close the program that uses it to finish the export";
        for (const auto &[name, marks] : steps) {
            CAPTURE(name);
            tell_step(editor, name);
            draw_frames(editor, dialog, scope);
            const std::vector<drawn_step> shown = drawn_steps();
            CHECK(titles_of(shown) == "Prepare Assets, Build Scripts, Copy the Player, Export Files, Final Checks");
            CHECK(marks_of(shown) == marks);
            usize number = 0;
            for (const drawn_step &step : shown) {
                CAPTURE(step.title);
                ++number;
                const bool runs = step.state == step_state::RUNNING;
                const bool waits = step.state == step_state::WAITING;
                CHECK(step.number == (runs || waits ? std::to_string(number) : std::string()));
                CHECK(step.colour == (runs ? kit::colour_token::STRONG
                                           : waits ? kit::colour_token::MUTED : kit::colour_token::BODY_TEXT));
            }
            CHECK(heading() == "Exporting...");
            CHECK(record().find("note") == nullptr);
            if (name == "write_project") {
                tell_step(editor, name, held);
                draw_frames(editor, dialog, scope);
                const kit::record_item *asked = find_text(kit::widget_kind::LABEL, held);
                REQUIRE(asked != nullptr);
                CHECK(asked->text == kit::colour_token::WARNING);
                CHECK(marks_of(drawn_steps()) == marks);
            }
        }
        succeed(*parked, editor, dialog, scope);
        CHECK(marks_of(drawn_steps()) == "+++++");
        const kit::record_item *ended = find_text(kit::widget_kind::LABEL, dialog.status());
        REQUIRE(ended != nullptr);
        CHECK(ended->text == kit::colour_token::MUTED);
    }

    TEST_CASE("export_dialog - the form submits its controls and saves the startup choice") {
        editor_test::headless_editor editor(exporting_editor());
        editor.context().set_keeps_column_widths(true);
        editor.context().project()->description().rendering.backend = engine::rhi_backend_choice::VULKAN;
        const auto sent = std::make_shared<core::json::document>();
        command_registry &registry = editor.context().registry();
        REQUIRE(registry.remove("project.export"));
        command_descriptor recording = {};
        recording.name = "project.export";
        recording.summary = "Record the form choices.";
        recording.argsSchema = R"({"type":"object","additionalProperties":true})";
        recording.resultSchema = R"({"type":"object"})";
        recording.owner = "test";
        recording.handler = [sent](command_invocation &invocation) -> core::result<command_outcome> {
            *sent = core::json::document::from_value(invocation.args);
            command_outcome result = {};
            result.result = core::json::object({{"assetCount", 1}, {"bytes", 1536}, {"directory", "out"}});
            return result;
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(recording)));
        const testing::temp_directory package = {};
        export_dialog dialog(packaged_player(package));
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        const auto frames = [&] {
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
        };
        frames();
        choose_vulkan(editor, dialog, scope);
        REQUIRE(find_text(kit::widget_kind::DIALOG, "Export Your Game") != nullptr);
        const auto &cancel = recorded(export_dialog::CANCEL_KEY);
        const auto start = recorded(export_dialog::EXPORT_KEY);
        CHECK(start.bounds.max.x < cancel.bounds.min.x);
        CHECK(start.bounds.max.y == cancel.bounds.max.y);
        ImGui::ActivateItemByID(recorded(field_key(export_dialog::NAME_KEY)).id);
        frames();
        kit_test::type_text("Evening Sky");
        frames();
        kit_test::key(ImGuiKey_Enter, true);
        draw_dialog(editor, dialog, scope);
        kit_test::key(ImGuiKey_Enter, false);
        frames();
        ImGui::ActivateItemByID(recorded(export_dialog::TIMECODE_KEY).id);
        frames();
        ImGui::ActivateItemByID(recorded(export_dialog::STARTUP_KEY).id);
        frames();
        CHECK_FALSE(load_user_settings(editor.user_config_directory()).settings.checkGameStartup);
        ImGui::ActivateItemByID(start.id);
        frames();
        CHECK(sent->root()["directory"].as_string() == "exported/");
        CHECK(sent->root()["name"].as_string() == "Evening Sky");
        CHECK(sent->root()["graphicsBackend"].as_string() == "vulkan");
        CHECK(sent->root()["appendTimecode"].as_bool(false));
        CHECK_FALSE(sent->root()["checkStartup"].as_bool(true));
        finish_export(editor, dialog);
        CHECK(dialog.status() == "Exported 1 asset, 1.5 KB.");
        frames();
        press_button(editor, dialog, scope, export_dialog::CLOSE_KEY);
        CHECK_FALSE(dialog.is_open());
        // The form keeps what was chosen for the next export, and Cancel closes it.
        dialog.set_open(true);
        draw_frames(editor, dialog, scope, 3);
        CHECK(record().text_of(recorded(field_key(export_dialog::NAME_KEY))) == "Evening Sky");
        press_button(editor, dialog, scope, export_dialog::CANCEL_KEY);
        CHECK_FALSE(dialog.is_open());
    }

    TEST_CASE("export_dialog - Escape asks for this run only and never cancels the next one") {
        editor_test::headless_editor editor(exporting_editor());
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        auto running = std::make_shared<bool>(false);
        editor.context().set_export_cancel_flag(running, true);
        const auto frames = [&] {
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
        };
        frames();
        kit_test::key(ImGuiKey_Escape, true);
        draw_dialog(editor, dialog, scope);
        kit_test::key(ImGuiKey_Escape, false);
        frames();
        CHECK(find_text(kit::widget_kind::LABEL, "Your previously exported game remains unchanged.") != nullptr);
        CHECK_FALSE(*running);
        SUBCASE("Keep Going leaves the export alone") {
            ImGui::ActivateItemByID(recorded("cancel").id);
            frames();
            CHECK_FALSE(*running);
        }
        SUBCASE("the run ends while the question is open") {
            const auto confirm = recorded("confirm").id;
            running = std::make_shared<bool>(false);
            editor.context().set_export_cancel_flag(running);
            ImGui::ActivateItemByID(confirm);
            frames();
            CHECK_FALSE(*running);
        }
        CHECK(record().find("confirm") == nullptr);
        CHECK(dialog.is_running());
    }

    TEST_CASE("export_dialog - a failed local startup check asks once about the very same run") {
        editor_test::headless_editor editor(exporting_editor());
        const auto parked = park_exports(editor);
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        dialog.start_export(editor.context());
        const auto decision = parked->review.lock();
        REQUIRE(decision != nullptr);
        CHECK(editor.context().export_review_for(0).expired());
        tell_step(editor, "check_startup");
        draw_frames(editor, dialog, scope);
        CHECK(marks_of(drawn_steps()) == "+++>");
        bool keep = false;
        bool escapes = false;
        std::shared_ptr<bool> replacing = {};
        std::string_view question = "The game stopped with an error when it started. Keep this export?";
        SUBCASE("Discard") {}
        SUBCASE("Escape discards") {
            escapes = true;
        }
        SUBCASE("Keep This Export after timeout") {
            keep = true;
            question = "The game didn't start in time. Keep this export?";
        }
        SUBCASE("Keep one that replaces another") {
            keep = true;
            replacing = std::make_shared<bool>(false);
            editor.context().set_export_cancel_flag(replacing, true);
            question = "The game didn't start in time. Keep this export? It replaces the earlier one.";
        }
        engine::export_startup_check failed = {};
        failed.status = keep ? "timedOut" : "failed";
        failed.cause = "Startup cause";
        decision->failure = failed;
        draw_frames(editor, dialog, scope);
        CHECK_FALSE(decision->keep.has_value());

        // The output of the check says why, open for good, and the question stands under the steps.
        const auto check_failure = [](const std::vector<drawn_step> &steps) {
            CHECK(marks_of(steps) == "+++x");
            CHECK(open_step(steps) == "Final Checks");
            CHECK_FALSE(has_toggle(steps));
            const drawn_step &checked = step_called(steps, "Final Checks");
            REQUIRE(checked.log.size() == 1);
            CAPTURE(checked.log[0].text);
            CHECK(checked.log[0].text.starts_with("Final Checks failed after "));
            CHECK(checked.log[0].text.ends_with(" s\nStartup cause."));
            CHECK(checked.log[0].colour == kit::colour_token::ERR);
        };
        check_failure(drawn_steps());
        CHECK(heading() == "Exporting...");
        const kit::record_item *asked = find_text(kit::widget_kind::LABEL, question);
        REQUIRE(asked != nullptr);
        CHECK(asked->text == kit::colour_token::BODY_TEXT);
        CHECK(record().text_of(recorded(export_dialog::KEEP_KEY)) == "Keep");
        CHECK(record().text_of(recorded(export_dialog::DISCARD_KEY)) == "Discard");
        CHECK(record().find(export_dialog::CANCEL_KEY) == nullptr);
        // It wants one of the two answers, so no cross leads around it.
        CHECK(record().find("prompt_close") == nullptr);
        // Only a kept export that takes the place of an earlier one loses something.
        CHECK((recorded(export_dialog::KEEP_KEY).text == kit::colour_token::ERR) == (replacing != nullptr));
        CHECK((recorded(export_dialog::KEEP_KEY).fill == kit::colour_token::ACCENT_FILL) == (replacing == nullptr));

        // What the Console gets meanwhile does not land below the reason.
        tell_line(editor, core::log_level::ERR, "A line that comes too late");
        draw_frames(editor, dialog, scope);
        check_failure(drawn_steps());

        if (escapes) {
            press_escape(editor, dialog, scope);
        } else {
            press_button(editor, dialog, scope, keep ? export_dialog::KEEP_KEY : export_dialog::DISCARD_KEY);
        }
        CHECK(decision->keep == keep);
        CHECK(record().find(export_dialog::KEEP_KEY) == nullptr);
        CHECK(record().find(export_dialog::DISCARD_KEY) == nullptr);
        CHECK(find_text(kit::widget_kind::LABEL, question) == nullptr);
        CHECK(dialog.is_running());
        replacing.reset();
        REQUIRE(parked->reply.is_valid());
        if (keep) {
            // The files go to their place after the check. Its cross stays.
            tell_step(editor, "write_project");
            draw_frames(editor, dialog, scope);
            CHECK(marks_of(drawn_steps()) == "++>x");
            tell_step(editor, "done");
            succeed(*parked, editor, dialog, scope);
            CHECK(heading() == "Export Finished");
            CHECK(marks_of(drawn_steps()) == "+++x");
            CHECK_FALSE(dialog.failed());
            CHECK(record().find(export_dialog::BACK_KEY) == nullptr);
        } else {
            parked->reply.fail(protocol_error_code::CANCELLED, "The staged export was discarded.");
            finish_export(editor, dialog);
            draw_frames(editor, dialog, scope);
            CHECK(heading() == "Export Stopped");
            check_failure(drawn_steps());
            CHECK_FALSE(dialog.failed());
            CHECK(dialog.status() == "Export cancelled. The folder is as it was before.");
            CHECK(record().find(export_dialog::BACK_KEY) != nullptr);
        }
        CHECK(record().find(export_dialog::CLOSE_KEY) != nullptr);
        CHECK_FALSE(dialog.is_running());
    }

    TEST_CASE("export_dialog - how an export ended is kept until a window closed meanwhile has shown it") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        const auto parked = park_exports(editor);
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        const auto frames = [&] {
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
        };
        dialog.start_export(editor.context());
        tell_step(editor, "cook_assets");
        frames();
        dialog.set_open(false);
        dialog.update(editor.context());
        REQUIRE(dialog.is_running());
        REQUIRE(parked->reply.is_valid());
        bool failed = true;
        std::string_view shown = {};
        SUBCASE("it failed") {
            shown = "The disk is full.";
            parked->reply.fail(protocol_error_code::IO_ERROR, "export step 'cook_assets' failed: The disk is full.");
        }
        SUBCASE("it worked, with a warning") {
            failed = false;
            shown = "Look at this.";
            set_warnings(editor, {{.step = "cook_assets", .text = "Look at this."}});
            parked->reply.succeed(core::json::object({{"assetCount", 1}, {"bytes", 64}}));
        }
        SUBCASE("the game failed its startup check, and nobody could be asked") {
            shown = "Startup cause.";
            const auto review = parked->review.lock();
            REQUIRE(review != nullptr);
            tell_step(editor, "check_startup");
            engine::export_startup_check check = {};
            check.status = "failed";
            check.cause = shown;
            review->failure = check;
            dialog.update(editor.context());
            CHECK(review->keep == false);
            parked->reply.fail(protocol_error_code::CANCELLED, "The staged export was discarded.");
        }
        finish_export(editor, dialog);
        REQUIRE_FALSE(dialog.is_running());
        dialog.update(editor.context());
        dialog.update(editor.context());
        CHECK(dialog.failed() == failed);
        dialog.set_open(true);
        frames();
        CHECK(heading() == (failed ? "Export Failed" : "Export Finished"));
        // The step it is about has it in its output, which is open.
        const std::vector<drawn_step> steps = drawn_steps();
        const drawn_step &told = step_called(steps, open_step(steps));
        REQUIRE_FALSE(told.log.empty());
        CAPTURE(told.log.back().text);
        CHECK(told.log.back().text.ends_with(std::format("\n{}", shown)));
        CHECK(dialog.failed() == failed);

        // Once shown it goes with the window.
        dialog.set_open(false);
        dialog.update(editor.context());
        CHECK_FALSE(dialog.failed());
        CHECK(dialog.status().empty());
        dialog.set_open(true);
        draw_frames(editor, dialog, scope, 3);
        CHECK(heading() == "Export Your Game");
    }

    TEST_CASE("export_dialog - an export that fails after the startup check says what failed") {
        // The window blamed the game's start, also for a game that had started.
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        const auto parked = park_exports(editor);
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        dialog.start_export(editor.context());
        tell_step(editor, "write_project");
        tell_step(editor, "check_startup");
        dialog.update(editor.context());
        std::string_view step = "write_project";
        std::string_view cause = "Moving the export into place: the disk is full.";
        std::string_view marks = "+++x+";
        std::string_view title = "Export Files";
        const auto keep_failed_check = [&] {
            const auto review = parked->review.lock();
            REQUIRE(review != nullptr);
            engine::export_startup_check check = {};
            check.status = "failed";
            check.cause = "The game exited with code 3.";
            review->failure = check;
            dialog.update(editor.context());
            CHECK_FALSE(review->keep.has_value());
            review->keep = true;
        };
        usize reasons = 1;
        SUBCASE("the game started, but its files could not be moved") {}
        SUBCASE("the game started and left a file in its own folder") {
            step = "check_startup";
            cause = "The game added a file to its own folder during startup: game.log.";
            marks = "++++x";
            title = "Final Checks";
        }
        SUBCASE("the person kept an export that failed its check") {
            step = "check_startup";
            cause = "The game added a file to its own folder during startup: crash.log.";
            marks = "++++x";
            title = "Final Checks";
            reasons = 2;
            keep_failed_check();
        }
        SUBCASE("the files of a kept export could not be moved") {
            marks = "+++xx";
            keep_failed_check();
        }
        fail(*parked, std::format("export step '{}' failed: {}", step, cause), editor, dialog, scope);
        CHECK(dialog.failed());
        CHECK(dialog.status() == cause);
        const std::vector<drawn_step> steps = drawn_steps();
        CHECK(marks_of(steps) == marks);
        CHECK(open_step(steps) == title);
        const drawn_step &blamed = step_called(steps, title);
        REQUIRE(blamed.log.size() == reasons);
        CHECK(blamed.log.back().text.ends_with(std::format("\n{}", cause)));
        if (reasons == 2) {
            CHECK(blamed.log.front().text.ends_with("\nThe game exited with code 3."));
        }
    }

    TEST_CASE("export_dialog - a client's export that stops after the check blames the step it was told last") {
        // The window gets no error of an export that a client started, so it goes by the steps.
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        std::shared_ptr<bool> running = std::make_shared<bool>(false);
        editor.context().set_export_status({.step = "copy_runtime", .checksStartup = true});
        editor.context().set_export_cancel_flag(running);
        const auto frames = [&] {
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
        };
        const auto tell = [&](std::string_view step, std::string_view line) {
            tell_step(editor, step);
            editor.context().console().push(core::log_level::ERR, "engine", line);
            frames();
        };
        constexpr std::string_view CHECKED = "A line of the check";
        constexpr std::string_view MOVED = "A line of the move";
        frames();
        tell("write_project", "A line of the write");
        tell("check_startup", CHECKED);
        tell("write_project", MOVED);
        std::string_view blamed = MOVED;
        std::string_view passed = CHECKED;
        std::string_view marks = "+++x+";
        SUBCASE("its files could not be moved") {}
        SUBCASE("the game had left a file in its own folder") {
            blamed = CHECKED;
            passed = MOVED;
            marks = "++++x";
            tell_step(editor, "check_startup");
        }
        running.reset();
        frames();
        CHECK_FALSE(dialog.is_running());
        CHECK(dialog.failed());
        // The log of the failed step is open, and no other one.
        CHECK(find_text(kit::widget_kind::LABEL, blamed) != nullptr);
        CHECK(find_text(kit::widget_kind::LABEL, passed) == nullptr);
        // No step is left running, and only one has a cross.
        CHECK(marks_of(drawn_steps()) == marks);
        CHECK(heading() == "Export Failed");
    }

    TEST_CASE("export_dialog - a step's log has the last line however many came in one frame") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        const auto parked = park_exports(editor);
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        dialog.start_export(editor.context());
        tell_step(editor, "cook_assets");
        // Lines that only name a step are not in the log, so the last one is the only one.
        for (u32 line = 0; line < 1500; ++line) {
            editor.context().console().push(core::log_level::INFO, "engine", "export: cook_assets (2/6)");
        }
        const std::string_view last = "The very last line";
        editor.context().console().push(core::log_level::ERR, "engine", last);
        REQUIRE(parked->reply.is_valid());
        parked->reply.fail(protocol_error_code::INTERNAL, "export step 'cook_assets' failed: 'tool' exited with 1");
        finish_export(editor, dialog);
        REQUIRE(dialog.failed());
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        CHECK(find_text(kit::widget_kind::LABEL, last) != nullptr);
    }

    TEST_CASE("export_dialog - a pasted folder goes out without its blanks and quotes") {
        // "Copy as path" puts quotes around it, and the export took the quoted path for a relative one.
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        const auto parked = park_exports(editor);
        export_dialog dialog = {};
        SUBCASE("a path") {
            dialog.set_directory("  \"games/My Game\" ");
            dialog.start_export(editor.context());
            REQUIRE(dialog.is_running());
            CHECK(parked->args.root()["directory"].as_string("") == "games/My Game");
            parked->reply.succeed(core::json::object({{"assetCount", 1}, {"bytes", 64}}));
            finish_export(editor, dialog);
        }
        SUBCASE("nothing between the quotes") {
            dialog.set_directory(" \"\" ");
            dialog.start_export(editor.context());
            CHECK_FALSE(dialog.is_running());
            CHECK_FALSE(parked->reply.is_valid());
        }
    }

    TEST_CASE("export_dialog - Cancel stops the running export, which is no failure") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.ok("scene.save");
        const testing::temp_directory package = {};
        export_dialog dialog(packaged_player(package));
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        choose_vulkan(editor, dialog, scope);
        CHECK(record().find(export_dialog::CANCEL_KEY) != nullptr);
        const std::filesystem::path output = editor.project_directory() / "cancelled_export";
        dialog.set_directory(output.generic_string());
        ImGui::ActivateItemByID(recorded(export_dialog::EXPORT_KEY).id);
        draw_dialog(editor, dialog, scope);
        REQUIRE(dialog.is_running());
        draw_dialog(editor, dialog, scope);
        CHECK(record().find(export_dialog::EXPORT_KEY) == nullptr);
        const kit::record_item cancels = recorded(export_dialog::CANCEL_KEY);
        CHECK_FALSE(cancels.has(kit::item_state_flags::DISABLED));
        CHECK(cancels.bounds.max.x == recorded("steps").bounds.max.x);
        ImGui::ActivateItemByID(cancels.id);
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        CHECK(find_text(kit::widget_kind::DIALOG, "Cancel Export") != nullptr);
        CHECK(find_text(kit::widget_kind::LABEL, "You will need to start a new export later.") != nullptr);
        CHECK(record().text_of(recorded("confirm")) == "Cancel Export");
        CHECK(record().text_of(recorded("cancel")) == "Keep Going");
        REQUIRE(editor.context().export_cancel_flag() != nullptr);
        CHECK_FALSE(*editor.context().export_cancel_flag());
        ImGui::ActivateItemByID(recorded("confirm").id);
        draw_dialog(editor, dialog, scope);
        finish_export(editor, dialog);
        CHECK_FALSE(dialog.is_running());
        CHECK_FALSE(dialog.failed());
        CHECK(dialog.status() == "Export cancelled. The folder is as it was before.");
        CHECK_FALSE(std::filesystem::exists(output));
        draw_frames(editor, dialog, scope);
        // The title says how it ended, and the output of the step it had reached why.
        CHECK(heading() == "Export Stopped");
        const std::vector<drawn_step> steps = drawn_steps();
        CHECK(marks_of(steps) == "x...");
        CHECK(open_step(steps) == "Prepare Assets");
        CHECK_FALSE(has_toggle(steps));
        const drawn_step &reached = step_called(steps, "Prepare Assets");
        REQUIRE_FALSE(reached.log.empty());
        CAPTURE(reached.log.back().text);
        CHECK(reached.log.back().text.starts_with("Prepare Assets stopped after "));
        CHECK(reached.log.back().text.ends_with(" s\nExport cancelled. The folder is as it was before."));
        CHECK(record().find(export_dialog::CANCEL_KEY) == nullptr);
        CHECK(record().find(export_dialog::CLOSE_KEY) != nullptr);
        // Back leads to the form as it was filled in, and at once to the next export.
        press_button(editor, dialog, scope, export_dialog::BACK_KEY);
        CHECK(dialog.is_open());
        CHECK(heading() == "Export Your Game");
        CHECK(dialog.status().empty());
        CHECK(record().text_of(recorded(field_key(export_dialog::DIRECTORY_KEY))) == output.generic_string());
        CHECK_FALSE(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
        press_button(editor, dialog, scope, export_dialog::EXPORT_KEY);
        finish_export(editor, dialog);
        CHECK(dialog.status().starts_with("Exported "));
    }

    TEST_CASE("export_dialog - an export that a client started is shown as the dialog's own, and can be cancelled") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.ok("scene.save");
        const usize clientsBefore = editor.context().events().client_count();
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        const std::filesystem::path output = editor.project_directory() / "agent_export";
        std::optional<editor_test::parked_client> agent(std::in_place, editor);
        REQUIRE_FALSE(agent->dispatch(
          "project.export",
          core::json::object({{"directory", output.generic_string()}, {"copyRuntime", false}})
        ).has_value());
        bool leaves = false;
        bool stops = false;
        bool presses = false;
        SUBCASE("it finishes") {}
        SUBCASE("it finishes although the client has left") {
            leaves = true;
        }
        SUBCASE("Cancel stops it") {
            stops = true;
        }
        SUBCASE("a press before the dialog has seen it is refused in plain words") {
            presses = true;
        }
        if (presses) {
            dialog.start_export(editor.context());
            dialog.update(editor.context());
            CHECK(dialog.status() == "Another export is running. Wait for it, or cancel it.");
            CHECK(dialog.failed());
        }
        if (leaves) {
            editor.context().dispatcher().cancel_client(agent->client_id());
            agent.reset();
        }
        draw_frames(editor, dialog, scope);
        CHECK(dialog.is_running());
        CHECK_FALSE(dialog.failed());
        CHECK(dialog.status().empty());
        CHECK(heading() == "Exporting...");
        CHECK(titles_of(drawn_steps()) == "Prepare Assets, Copy the Player, Export Files");
        CHECK(marks_of(drawn_steps()) == ">..");
        // A refused press is answered beside what the running export does.
        const kit::record_item *refused = record().find("note");
        CHECK((refused != nullptr) == presses);
        if (refused != nullptr) {
            CHECK(record().text_of(*refused) == "Another export is running. Wait for it, or cancel it.");
            CHECK(refused->text == kit::colour_token::ERR);
        }
        editor.pump(1);
        draw_dialog(editor, dialog, scope);
        CHECK(marks_of(drawn_steps()) == ">..");
        CHECK(record().find(export_dialog::EXPORT_KEY) == nullptr);
        CHECK(record().find(field_key(export_dialog::DIRECTORY_KEY)) == nullptr);
        const kit::record_item cancels = recorded(export_dialog::CANCEL_KEY);
        CHECK_FALSE(cancels.has(kit::item_state_flags::DISABLED));
        if (stops) {
            ImGui::ActivateItemByID(cancels.id);
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
            CHECK(find_text(kit::widget_kind::DIALOG, "Cancel Export") != nullptr);
            ImGui::ActivateItemByID(recorded("confirm").id);
            draw_dialog(editor, dialog, scope);
        }
        finish_export(editor, dialog);
        CHECK_FALSE(dialog.is_running());
        CHECK_FALSE(dialog.failed());
        draw_frames(editor, dialog, scope);
        const std::vector<drawn_step> steps = drawn_steps();
        if (stops) {
            const std::string_view unfinished = "The export did not finish. The folder is as it was before.";
            CHECK(dialog.status() == unfinished);
            CHECK_FALSE(std::filesystem::exists(output));
            CHECK(heading() == "Export Stopped");
            CHECK(marks_of(steps) == "x..");
            CHECK(open_step(steps) == "Prepare Assets");
            const drawn_step &reached = step_called(steps, "Prepare Assets");
            REQUIRE_FALSE(reached.log.empty());
            CHECK(reached.log.back().text.starts_with("Prepare Assets stopped after "));
            CHECK(reached.log.back().text.ends_with(std::format("\n{}", unfinished)));
        } else {
            CHECK(dialog.status() == "The export is finished.");
            CHECK(std::filesystem::is_regular_file(output / "project.json"));
            CHECK(heading() == "Export Finished");
            CHECK(marks_of(steps) == "+++");
        }
        // Closed and opened again the window is ready for an export of its own.
        CHECK(record().find(export_dialog::CANCEL_KEY) == nullptr);
        press_button(editor, dialog, scope, export_dialog::CLOSE_KEY);
        CHECK_FALSE(dialog.is_open());
        dialog.set_open(true);
        draw_frames(editor, dialog, scope, 3);
        CHECK(record().text_of(recorded(export_dialog::BACKEND_KEY)) == "Choose...");
        CHECK(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
        agent.reset();
        CHECK(editor.context().events().client_count() == clientsBefore);
    }

    TEST_CASE("export_dialog - an export that began before the dialog looked is shown at the step it has reached") {
        // The dialog began to listen after the first events and said "Building the game's module" at 0 % until the
        // next one, through the whole cook, and never named the file an export already waited for.
        testing::log_capture logs = {};
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.ok("scene.save");
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        SUBCASE("a client's request runs, and does the first step, in one frame") {
            const std::filesystem::path output = editor.project_directory() / "agent_export";
            editor_test::loopback_session session(editor);
            protocol_request request = {};
            request.id = make_id(1);
            request.command = "project.export";
            request.args = core::json::object({{"directory", output.generic_string()}, {"copyRuntime", false}});
            session.client().send_raw(serialise(request) + "\n");
            editor.pump(1);
            REQUIRE(editor.context().export_cancel_flag() != nullptr);
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
            CHECK(marks_of(drawn_steps()) == ">..");
            finish_export(editor, dialog);
            CHECK(dialog.status() == "The export is finished.");
        }
        SUBCASE("it waits for a person") {
            // What a running export's task holds, and what it has said.
            std::shared_ptr<bool> running = std::make_shared<bool>(false);
            const std::string_view held = "'game.exe' is in use: close the program that uses it to finish the export";
            editor.context().set_export_status(
              {.step = "write_project", .waitingFor = std::string(held), .fraction = 5.0f / 6.0f}
            );
            editor.context().set_export_cancel_flag(running);
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
            const kit::record_item *asked = find_text(kit::widget_kind::LABEL, held);
            REQUIRE(asked != nullptr);
            CHECK(asked->text == kit::colour_token::WARNING);
            CHECK(marks_of(drawn_steps()) == "++>");
            running.reset();
            draw_dialog(editor, dialog, scope);
            CHECK_FALSE(dialog.is_running());
        }
    }

    TEST_CASE("export_dialog - \"...\" opens at a relative folder under the project root, where the export writes") {
        editor_test::headless_editor editor = {};
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        u32 asks = 0;
        std::string asked = {};
        uiKit.kit().set_picker({.pick = [&](const kit::path_request &request) {
            ++asks;
            asked = std::string(request.folder);
            return std::optional<std::string>();
        }});
        const auto pick = [&] {
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
            ImGui::ActivateItemByID(recorded("pick").id);
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
        };
        const auto folderOf = [](const std::string &text) {
            return std::filesystem::path(std::u8string(text.begin(), text.end()));
        };
        // Typed relative: the export would write under the project root, so the dialog opens there too.
        dialog.set_directory("builds/linux");
        pick();
        CHECK(asks == 1);
        CHECK(folderOf(asked) == editor.project_directory() / "builds" / "linux");
        // An absolute folder opens as it is; a cancel keeps the typed text.
        const std::filesystem::path absolute = editor.project_directory() / "elsewhere";
        const std::u8string absoluteText = absolute.generic_u8string();
        dialog.set_directory(std::string(absoluteText.begin(), absoluteText.end()));
        pick();
        CHECK(asks == 2);
        CHECK(folderOf(asked) == absolute);
        CHECK(record().text_of(recorded(field_key(export_dialog::DIRECTORY_KEY))) ==
              std::string(absoluteText.begin(), absoluteText.end()));
    }

    TEST_CASE("regression - phase4b follow-6 the status counts an export as people read it, never with (s)") {
        // The status read "exported 1 asset(s), 64 byte(s) to ...". The form names the folder, so the status doesn't.
        editor_test::headless_editor editor = {};
        const std::shared_ptr<async_reply> parked = std::make_shared<async_reply>();
        command_registry &registry = editor.context().registry();
        REQUIRE(registry.remove("project.export"));
        command_descriptor waiting = {};
        waiting.name = "project.export";
        waiting.summary = "A stand-in that answers later.";
        waiting.argsSchema = R"({"type":"object","additionalProperties":true})";
        waiting.resultSchema = R"({"type":"object"})";
        waiting.flags = command_flags::ASYNC;
        waiting.owner = "test";
        waiting.handler = [parked](command_invocation &invocation) -> core::result<command_outcome> {
            *parked = invocation.reply;
            return command_outcome{};
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(waiting)));
        const auto exported = [&](u64 assets, u64 bytes) {
            export_dialog dialog = {};
            dialog.set_open(true);
            dialog.set_directory("out");
            dialog.start_export(editor.context());
            REQUIRE(dialog.is_running());
            REQUIRE(parked->is_valid());
            parked->succeed(core::json::object({{"assetCount", assets}, {"bytes", bytes}, {"directory", "out"}}));
            finish_export(editor, dialog);
            REQUIRE_FALSE(dialog.is_running());
            return std::string(dialog.status());
        };
        CHECK(exported(1, 1) == "Exported 1 asset, 1 byte.");
        CHECK(exported(2, 64) == "Exported 2 assets, 64 bytes.");
        CHECK(exported(0, 0) == "Exported 0 assets, 0 bytes.");
    }

    TEST_CASE("export_dialog - a folder that holds an exported game is replaced only after its question") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.ok("scene.save");
        export_dialog dialog = {};
        dialog.set_open(true);
        const std::filesystem::path output = editor.project_directory() / "asked_export";
        const std::filesystem::path mark = output / "cooked" / "mark.bin";
        dialog.set_directory(output.generic_string());
        dialog.start_export(editor.context());
        finish_export(editor, dialog);
        REQUIRE_FALSE(dialog.failed());
        REQUIRE_FALSE(dialog.asks_to_replace());
        std::ofstream(mark) << "of the first export";
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        // Only a text drawn with a font shows the colour of its parts.
        const testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        const auto frames = [&](u32 count) {
            for (u32 frame = 0; frame < count; ++frame) {
                draw_dialog(editor, dialog, scope);
            }
        };
        const auto press = [&](ImGuiKey pressed) {
            kit_test::key(pressed, true);
            draw_dialog(editor, dialog, scope);
            kit_test::key(pressed, false);
            frames(2);
        };
        const auto ask = [&] {
            dialog.start_export(editor.context());
            finish_export(editor, dialog);
            frames(3);
            REQUIRE(dialog.asks_to_replace());
        };

        ask();
        // The question stands alone: the refusal, which tells an agent what to pass, is not shown.
        CHECK(dialog.status().empty());
        CHECK_FALSE(dialog.failed());
        const kit::record_item &question = recorded(export_dialog::REPLACE_DIALOG_KEY);
        CHECK(question.kind == kit::widget_kind::DIALOG);
        CHECK(record().text_of(question) == "Replace Export");
        // The folder stands out from the words around it, written as this system writes paths.
        std::filesystem::path shown = output;
        const auto *folder = find_text(
          kit::widget_kind::LABEL,
          std::format("There is already a game in {}.", shown.make_preferred().string())
        );
        REQUIRE(folder != nullptr);
        CHECK(folder->text == kit::colour_token::BODY_TEXT);
        const auto &popups = ImGui::GetCurrentContext()->OpenPopupStack;
        REQUIRE(popups.Size == 1);
        CHECK_FALSE(editor_test::drawn_in(
          popups.back().Window,
          uiKit.kit().tokens().colour(kit::colour_token::STRONG),
          folder->bounds
        ).empty());
        const auto *line = find_text(kit::widget_kind::LABEL, "The old one stays if the export fails.");
        REQUIRE(line != nullptr);
        CHECK(line->text == kit::colour_token::BODY_TEXT);
        CHECK(recorded("confirm").text == kit::colour_token::ERR);
        CHECK(find_text(kit::widget_kind::BUTTON, "Replace") != nullptr);
        CHECK(find_text(kit::widget_kind::BUTTON, "Cancel") != nullptr);

        // Enter answers nothing; Escape and Cancel leave the game as it is.
        press(ImGuiKey_Enter);
        CHECK(dialog.asks_to_replace());
        press(ImGuiKey_Escape);
        CHECK_FALSE(dialog.asks_to_replace());
        CHECK(record().find(export_dialog::REPLACE_DIALOG_KEY) == nullptr);
        CHECK_FALSE(dialog.is_running());
        CHECK(std::filesystem::is_regular_file(mark));
        ask();
        ImGui::ActivateItemByID(recorded("cancel").id);
        frames(3);
        CHECK_FALSE(dialog.asks_to_replace());
        CHECK(record().find(export_dialog::REPLACE_DIALOG_KEY) == nullptr);
        CHECK_FALSE(dialog.is_running());
        CHECK(std::filesystem::is_regular_file(mark));

        // With the editor's keyboard navigation, and the focus shown as after a key: the Enter that pressed Export,
        // pressed twice, cancels.
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        ask();
        ImGui::SetNavCursorVisible(true);
        press(ImGuiKey_Enter);
        frames(3);
        CHECK_FALSE(dialog.asks_to_replace());
        CHECK_FALSE(dialog.is_running());
        CHECK(std::filesystem::is_regular_file(mark));

        // Replace exports again into the same folder, and the question goes.
        ask();
        ImGui::ActivateItemByID(recorded("confirm").id);
        frames(2);
        finish_export(editor, dialog);
        frames(2);
        CHECK_FALSE(dialog.asks_to_replace());
        CHECK(record().find(export_dialog::REPLACE_DIALOG_KEY) == nullptr);
        CHECK_FALSE(dialog.failed());
        CHECK(dialog.status().starts_with("Exported "));
        CHECK_FALSE(std::filesystem::exists(mark));
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
    }

    TEST_CASE("export_dialog - Replace says that another export is running when one has begun under the question") {
        // The question closed without a word, and nothing was exported.
        testing::log_capture logs = {};
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.ok("scene.save");
        export_dialog dialog = {};
        dialog.set_open(true);
        const std::filesystem::path output = editor.project_directory() / "asked_export";
        const std::filesystem::path mark = output / "cooked" / "mark.bin";
        dialog.set_directory(output.generic_string());
        dialog.start_export(editor.context());
        finish_export(editor, dialog);
        REQUIRE_FALSE(dialog.failed());
        std::ofstream(mark) << "of the first export";
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        const auto frames = [&](u32 count) {
            for (u32 frame = 0; frame < count; ++frame) {
                draw_dialog(editor, dialog, scope);
            }
        };
        dialog.start_export(editor.context());
        finish_export(editor, dialog);
        frames(3);
        REQUIRE(dialog.asks_to_replace());

        const std::filesystem::path other = editor.project_directory() / "agent_export";
        editor_test::parked_client agent(editor);
        REQUIRE_FALSE(agent.dispatch(
          "project.export",
          core::json::object({{"directory", other.generic_string()}, {"copyRuntime", false}})
        ).has_value());
        frames(1);
        REQUIRE(dialog.asks_to_replace());
        ImGui::ActivateItemByID(recorded("confirm").id);
        frames(3);
        CHECK_FALSE(dialog.asks_to_replace());
        const std::string_view text = "Another export is running. Wait for it, or cancel it.";
        const kit::record_item *said = find_text(kit::widget_kind::LABEL, text);
        REQUIRE(said != nullptr);
        CHECK(said->text == kit::colour_token::ERR);
        // Beside what the running one does, until it ends.
        CHECK(dialog.is_running());
        CHECK(marks_of(drawn_steps()) == ">..");
        finish_export(editor, dialog);
        frames(2);
        CHECK(find_text(kit::widget_kind::LABEL, text) == nullptr);
        CHECK(dialog.status() == "The export is finished.");
        CHECK(std::filesystem::is_regular_file(mark));
        CHECK(std::filesystem::is_regular_file(other / "project.json"));
    }

    TEST_CASE("export_dialog - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.ok("scene.save");
        export_dialog dialog = {};
        dialog.set_open(true);
        dialog.set_directory((editor.project_directory() / "swept").generic_string());
        std::shared_ptr<parked_export> parked = {};
        std::string_view opens = {};
        SUBCASE("the panel") {}
        SUBCASE("the steps, with an output that scrolls") {
            parked = park_exports(editor);
            dialog.start_export(editor.context());
            tell_step(editor, "cook_assets");
            for (u32 line = 0; line < 40; ++line) {
                tell_line(editor, core::log_level::INFO, std::format("Line {} of the assets", line));
            }
            tell_line(editor, core::log_level::WARN, "engine.cpp:3:10: warning: too long");
            opens = "Prepare Assets";
        }
        SUBCASE("the steps of an export that failed") {
            parked = park_exports(editor);
            dialog.start_export(editor.context());
            tell_step(editor, "write_project");
            parked->reply.fail(protocol_error_code::INTERNAL, "export step 'write_project' failed: The disk is full.");
            finish_export(editor, dialog);
        }
        SUBCASE("the question whether an exported game may be replaced") {
            const std::filesystem::path game = editor.project_directory() / "swept" / "project.json";
            std::error_code error = {};
            REQUIRE(std::filesystem::create_directories(game.parent_path(), error));
            std::ofstream(game) << R"({"cooked": true})";
            dialog.start_export(editor.context());
            finish_export(editor, dialog);
            REQUIRE(dialog.asks_to_replace());
        }
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        if (!opens.empty()) {
            draw_dialog(editor, dialog, scope);
            toggle_output(editor, dialog, scope, opens);
            REQUIRE(open_step(drawn_steps()) == opens);
        }
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            for (const f32 scale : {1.0f, 1.5f}) {
                CAPTURE(name);
                CAPTURE(scale);
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                draw_dialog(editor, dialog, scope);
                probe.reset();
                draw_dialog(editor, dialog, scope);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.kit_items() > 0);
                CHECK(uiKit.kit().canary_warnings() == 0);
            }
        }
    }

    TEST_CASE("regression - code sweep F650 the export dialog sends project.export without a configuration") {
        editor_test::headless_editor editor = {};
        // A stand-in records what the dialog sends: the request itself is what the decision is about, and the
        // case above already runs a real export.
        const std::shared_ptr<std::string> sent = std::make_shared<std::string>();
        command_registry &registry = editor.context().registry();
        REQUIRE(registry.remove("project.export"));
        command_descriptor recording = {};
        recording.name = "project.export";
        recording.summary = "A stand-in that records its arguments and exports nothing.";
        recording.argsSchema = R"({"type":"object","additionalProperties":true})";
        recording.resultSchema = R"({"type":"object"})";
        recording.owner = "test";
        recording.handler = [sent](command_invocation &invocation) -> core::result<command_outcome> {
            *sent = core::json::document::from_value(invocation.args).to_string();
            command_outcome outcome = {};
            outcome.result = core::json::object({{"assetCount", 0}, {"bytes", 0}, {"directory", "recorded"}});
            return outcome;
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(recording)));

        export_dialog dialog = {};
        const std::filesystem::path output = editor.project_directory() / "dialog_export";
        dialog.set_directory(output.generic_string());
        dialog.start_export(editor.context());
        for (u32 frame = 0; frame < 2000 && dialog.is_running(); ++frame) {
            editor.pump(1);
            dialog.update(editor.context());
        }
        REQUIRE_FALSE(dialog.is_running());
        CHECK(dialog.status().starts_with("Exported "));
        const core::result<core::json::document> args = core::json::document::parse(*sent);
        CONJURE_REQUIRE_OK(args);
        // Export controls include the startup check (#449). There is still no configuration choice.
        CHECK(args.value().root()["directory"].as_string() == output.generic_string());
        CHECK_FALSE(args.value().root().contains("config"));
        CHECK(args.value().root()["checkStartup"].is_bool());
        CHECK(args.value().root()["checkStartup"].as_bool(false));
        CHECK(args.value().root()["name"].as_string("missing").empty());
        CHECK_FALSE(args.value().root()["appendTimecode"].as_bool(true));
        const auto backend = editor.context().project()->description().rendering.backend;
        CHECK(args.value().root()["graphicsBackend"].as_string() == engine::to_string(backend));
        CHECK(args.value().root().size() == 5);
    }

    TEST_CASE("export_dialog - a failed export says so as a problem, in the error colour, until the next one starts") {
        editor_test::headless_editor editor = {};
        // A stand-in that refuses the export, as project.export does for a folder inside the project's assets.
        command_registry &registry = editor.context().registry();
        REQUIRE(registry.remove("project.export"));
        command_descriptor refusing = {};
        refusing.name = "project.export";
        refusing.summary = "A stand-in that refuses every export.";
        refusing.argsSchema = R"({"type":"object","additionalProperties":true})";
        refusing.resultSchema = R"({"type":"object"})";
        refusing.owner = "test";
        refusing.handler = [](command_invocation &) -> core::result<command_outcome> {
            return core::make_error(protocol_error_code::INVALID_ARGS, "the folder lies inside the project's assets");
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(refusing)));
        export_dialog dialog = {};
        dialog.set_open(true);
        dialog.set_directory((editor.project_directory() / "assets" / "out").generic_string());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        const testing::log_capture logs;
        dialog.start_export(editor.context());
        finish_export(editor, dialog);
        REQUIRE_FALSE(dialog.is_running());
        CHECK(dialog.failed());
        CHECK(dialog.status() == "The folder lies inside the project's assets.");
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        // It got nowhere, so the first step has the reason and no time, and none above it has a tick.
        CHECK(heading() == "Export Failed");
        const std::vector<drawn_step> steps = drawn_steps();
        CHECK(marks_of(steps) == "x....");
        CHECK(open_step(steps) == "Prepare Assets");
        const drawn_step &first = step_called(steps, "Prepare Assets");
        REQUIRE(first.log.size() == 1);
        CHECK(first.log[0].text == "Prepare Assets failed\nThe folder lies inside the project's assets.");
        CHECK(first.log[0].colour == kit::colour_token::ERR);

        // The next export starts without it, whatever the last one said.
        dialog.start_export(editor.context());
        CHECK_FALSE(dialog.failed());
        CHECK(dialog.status().empty());
        draw_dialog(editor, dialog, scope);
        finish_export(editor, dialog);
        CHECK(dialog.failed());
    }

    TEST_CASE("export_dialog - its window keeps one size and place from the first frame of an export to the last") {
        shown_export shown;
        shown.dialog.start_export(shown.editor.context());
        shown.draw(1);
        const kit::rect window = window_bounds();
        const f32 buttons = recorded(export_dialog::LOG_FILE_KEY).bounds.min.y;
        const auto check_same = [&] {
            CHECK(window_bounds() == window);
            CHECK(recorded(export_dialog::LOG_FILE_KEY).bounds.min.y == buttons);
        };
        CHECK(marks_of(drawn_steps()) == ".....");
        shown.tell("cook_assets");
        shown.say("The first line of the assets");
        check_same();
        shown.toggle("Prepare Assets");
        REQUIRE(open_step(drawn_steps()) == "Prepare Assets");
        check_same();
        for (u32 line = 0; line < 40; ++line) {
            tell_line(shown.editor, core::log_level::INFO, std::format("Line {} of the assets", line));
        }
        shown.draw();
        check_same();
        shown.tell("publish_managed");
        REQUIRE(open_step(drawn_steps()).empty());
        check_same();
        SUBCASE("it fails, and an output opens") {
            shown.fails("export step 'publish_managed' failed: The disk is full.");
            REQUIRE(open_step(drawn_steps()) == "Build Scripts");
        }
        SUBCASE("somebody stops it") {
            shown.parked->reply.fail(protocol_error_code::CANCELLED, "project.export was cancelled");
            finish_export(shown.editor, shown.dialog);
            shown.draw();
            REQUIRE(heading() == "Export Stopped");
        }
        SUBCASE("it works, and the row of a check that never came goes") {
            shown.tell("write_project");
            shown.tell("done");
            shown.works();
            REQUIRE(titles_of(drawn_steps()) == "Prepare Assets, Build Scripts, Copy the Player, Export Files");
        }
        check_same();
    }

    TEST_CASE("export_dialog - a client's export has its rows and its size from the first frame") {
        // The row for the check of the game came only with the check, and the window grew.
        shown_export shown;
        bool checks = false;
        std::string titles = "Prepare Assets, Build Scripts, Copy the Player, Export Files";
        SUBCASE("without the check of the game") {}
        SUBCASE("with the check of the game") {
            checks = true;
            titles += ", Final Checks";
        }
        const std::shared_ptr<bool> running = std::make_shared<bool>(false);
        shown.editor.context().set_export_status({.step = "cook_assets", .checksStartup = checks});
        shown.editor.context().set_export_cancel_flag(running);
        shown.draw(1);
        const kit::rect window = window_bounds();
        CHECK(titles_of(drawn_steps()) == titles);
        CHECK(marks_of(drawn_steps()) == (checks ? ">...." : ">..."));
        shown.tell("write_project");
        if (checks) {
            shown.tell("check_startup");
        }
        CHECK(titles_of(drawn_steps()) == titles);
        CHECK(marks_of(drawn_steps()) == (checks ? "++++>" : "+++>"));
        CHECK(window_bounds() == window);
    }

    TEST_CASE("export_dialog - only one output is open, and a step that ends closes its own") {
        shown_export shown;
        shown.start();
        shown.tell("cook_assets");
        // There is nothing to show yet.
        CHECK_FALSE(has_toggle(drawn_steps()));
        shown.say("a line of the assets");
        CHECK(step_called(drawn_steps(), "Prepare Assets").toggle != 0);
        CHECK(step_called(drawn_steps(), "Build Scripts").toggle == 0);
        CHECK(open_step(drawn_steps()).empty());
        shown.toggle("Prepare Assets");
        {
            const std::vector<drawn_step> steps = drawn_steps();
            CHECK(open_step(steps) == "Prepare Assets");
            const drawn_step &cooking = step_called(steps, "Prepare Assets");
            REQUIRE(cooking.log.size() == 1);
            CHECK(cooking.log[0].text == "A line of the assets");
            CHECK(cooking.log[0].colour == kit::colour_token::MUTED);
            // Between its own row and the next one.
            CHECK(cooking.output.min.y >= cooking.mark.max.y);
            CHECK(cooking.output.max.y <= step_called(steps, "Build Scripts").mark.min.y);
        }
        shown.toggle("Prepare Assets");
        CHECK(open_step(drawn_steps()).empty());
        shown.toggle("Prepare Assets");
        REQUIRE(open_step(drawn_steps()) == "Prepare Assets");
        shown.tell("publish_managed");
        CHECK(marks_of(drawn_steps()) == "+>...");
        CHECK(open_step(drawn_steps()).empty());

        shown.say("A line of the scripts");
        shown.toggle("Build Scripts");
        CHECK(open_step(drawn_steps()) == "Build Scripts");
        shown.toggle("Prepare Assets");
        CHECK(open_step(drawn_steps()) == "Prepare Assets");
        // Another step that ends leaves alone what a person reads.
        shown.tell("copy_runtime");
        CHECK(marks_of(drawn_steps()) == "++>..");
        CHECK(open_step(drawn_steps()) == "Prepare Assets");
    }

    TEST_CASE("export_dialog - the output of a failed step is open at its end, stays open, and still scrolls") {
        shown_export shown;
        shown.start();
        shown.tell("cook_assets");
        const std::string_view first = "Line 0 of the assets";
        for (u32 line = 0; line < 40; ++line) {
            tell_line(shown.editor, core::log_level::INFO, std::format("Line {} of the assets", line));
        }
        shown.draw();
        const auto top_line = [] {
            const std::vector<drawn_step> steps = drawn_steps();
            const std::vector<drawn_entry> &log = step_called(steps, "Prepare Assets").log;
            return log.empty() ? std::string() : log.front().text;
        };
        shown.toggle("Prepare Assets");
        CHECK(top_line() != first);
        shown.roll_to_top();
        CHECK(top_line() == first);
        // What a person scrolled to stays while lines come.
        shown.say("One more line of the assets");
        CHECK(top_line() == first);

        shown.fails("export step 'cook_assets' failed: The disk is full.");
        CHECK(heading() == "Export Failed");
        const std::vector<drawn_step> steps = drawn_steps();
        CHECK(marks_of(steps) == "x....");
        CHECK(open_step(steps) == "Prepare Assets");
        CHECK_FALSE(has_toggle(steps));
        const drawn_step &failed = step_called(steps, "Prepare Assets");
        REQUIRE_FALSE(failed.log.empty());
        CHECK(failed.log.front().text != first);
        const drawn_entry &reason = failed.log.back();
        CAPTURE(reason.text);
        CHECK(reason.text.starts_with("Prepare Assets failed after "));
        CHECK(reason.text.ends_with(" s\nThe disk is full."));
        CHECK(reason.colour == kit::colour_token::ERR);
        CHECK(reason.bounds.max.y <= failed.output.max.y);
        // The note would say it a second time.
        CHECK(record().find("note") == nullptr);
        shown.roll_to_top();
        CHECK(open_step(drawn_steps()) == "Prepare Assets");
        CHECK(top_line() == first);
    }

    TEST_CASE("export_dialog - the C++ add-on has the first row, and only when the export builds it") {
        shown_export shown;
        const std::filesystem::path root = shown.editor.project_directory();
        editor_test::write_file_with_folders(
          root / "module.json",
          R"({"schema": 1, "name": "native_game", "version": "1.0.0", "engine": "*", "binary": "native_game"})"
        );
        editor_test::write_file_with_folders(root / "CMakeLists.txt", "project(native_game)\n");
        const std::shared_ptr<bool> running = std::make_shared<bool>(false);
        editor_context &context = shown.editor.context();
        SUBCASE("an export of the window builds it, and then waits for the imports") {
            shown.start();
            CHECK(titles_of(drawn_steps()) ==
              "Build C++ Add-On, Prepare Assets, Build Scripts, Copy the Player, Export Files, Final Checks");
            shown.tell("build_game_module");
            CHECK(marks_of(drawn_steps()) == ">.....");
            shown.tell(IMPORT_EXPORT_STEP);
            CHECK(marks_of(drawn_steps()) == "+>....");
            shown.tell("cook_assets");
            CHECK(marks_of(drawn_steps()) == "+>....");
        }
        SUBCASE("a client's export builds it") {
            context.set_export_status({.step = "build_game_module", .buildsModule = true});
            context.set_export_cancel_flag(running);
            shown.draw();
            CHECK(titles_of(drawn_steps()) ==
              "Build C++ Add-On, Prepare Assets, Build Scripts, Copy the Player, Export Files");
            CHECK(marks_of(drawn_steps()) == ">....");
        }
        SUBCASE("a client's export takes the last build") {
            // It names the step all the same.
            context.set_export_status({.step = "build_game_module"});
            context.set_export_cancel_flag(running);
            shown.draw();
            CHECK(titles_of(drawn_steps()) == "Prepare Assets, Build Scripts, Copy the Player, Export Files");
            CHECK(marks_of(drawn_steps()) == ">...");
        }
    }

    TEST_CASE("export_dialog - a compiler's message names its file from the project on, and its words stand below") {
        shown_export shown;
        shown.start();
        shown.tell("publish_managed");
        const std::u8string folder = shown.editor.project_directory().generic_u8string();
        const std::string root(folder.begin(), folder.end());
        struct message {
            std::string line = "";
            std::string text = "";
            kit::colour_token colour = kit::colour_token::ERR;
        };
        const std::array<message, 4> messages = {{
          {
            std::format("{0}/assets/scripts/Player.cs(12,4): error CS1002: ; expected [{0}/Scripts.csproj]", root),
            "assets/scripts/Player.cs(12,4): error CS1002:\n   ; expected"
          },
          {
            std::format("{0}/assets/Enemy.cs(3,9): warning CS0168: The name is never used [{0}/Scripts.csproj]", root),
            "assets/Enemy.cs(3,9): warning CS0168:\n   The name is never used",
            kit::colour_token::WARNING
          },
          {
            "addon\\door.cpp(40): fatal error C1083: Cannot open include file: 'key.h'",
            "addon/door.cpp(40): fatal error C1083:\n   Cannot open include file: 'key.h'"
          },
          {"addon/door.cpp:3:10: error: expected ';'", "addon/door.cpp:3:10: error:\n   expected ';'"},
        }};
        for (const message &said : messages) {
            tell_line(shown.editor, core::log_level::INFO, said.line);
        }
        // Words that only sound like one stay in one line. A build repeats its messages at the end.
        const std::string_view plain = "The reader stopped: error while it looked for the key";
        tell_line(shown.editor, core::log_level::INFO, plain);
        for (const message &said : messages) {
            tell_line(shown.editor, core::log_level::INFO, said.line);
        }
        shown.draw();
        shown.toggle("Build Scripts");
        const std::vector<drawn_step> steps = drawn_steps();
        const drawn_step &building = step_called(steps, "Build Scripts");
        REQUIRE(building.log.size() == messages.size() + 1);
        const drawn_entry &last = building.log.back();
        CHECK(last.text == plain);
        CHECK(last.colour == kit::colour_token::MUTED);
        for (usize i = 0; i < messages.size(); ++i) {
            CAPTURE(messages[i].line);
            CHECK(building.log[i].text == messages[i].text);
            CHECK(building.log[i].colour == messages[i].colour);
            CHECK(building.log[i].bounds.height() == doctest::Approx(last.bounds.height() * 2.0f));
        }
        // Each one counts once.
        shown.fails("export step 'publish_managed' failed: 'dotnet' exited with 1: Player.cs(12,4): error CS1002");
        CHECK(shown.dialog.status() == "Export stopped: 3 errors, 1 warning.");
    }

    TEST_CASE("export_dialog - a failed export says what a person can do about it, not a tool's last words") {
        shown_export shown;
        constexpr std::string_view FIRST_ERROR = "Player.cs(12,4): error CS1002: ; expected";
        constexpr std::string_view SECOND_ERROR = "Enemy.cs(3,9): error CS0103: The name 'x' does not exist";
        constexpr std::string_view FIRST_WARNING = "Enemy.cs(4,1): warning CS0168: The name 'y' is never used";
        constexpr std::string_view SECOND_WARNING = "Enemy.cs(5,1): warning CS0169: The name 'z' is never used";
        constexpr std::string_view TOOL = "'dotnet' exited with 1: Player.cs(12,4): error CS1002: ; expected";
        struct ending {
            std::vector<std::string_view> lines = {};
            std::string_view cause = {};
            std::string_view text = {};
        };
        const std::array<ending, 6> endings = {{
          {{FIRST_ERROR}, TOOL, "Export stopped: 1 error."},
          {{FIRST_ERROR, SECOND_ERROR, FIRST_WARNING}, TOOL, "Export stopped: 2 errors, 1 warning."},
          {{FIRST_ERROR, FIRST_WARNING, SECOND_WARNING}, TOOL, "Export stopped: 1 error, 2 warnings."},
          {{FIRST_WARNING}, TOOL, "'dotnet' exited with 1."},
          {
            {},
            "no usable .NET SDK: none is installed",
            "Building scripts needs the .NET 10 SDK. Install it from Microsoft, then export again."
          },
          {{}, "the scripts folder is in use", "The scripts folder is in use."},
        }};
        for (const auto &[lines, cause, shownText] : endings) {
            CAPTURE(shownText);
            shown.start();
            shown.tell("publish_managed");
            for (const std::string_view line : lines) {
                tell_line(shown.editor, core::log_level::INFO, line);
            }
            shown.fails(std::format("export step 'publish_managed' failed: {}", cause));
            CHECK(shown.dialog.status() == shownText);
            const std::vector<drawn_step> steps = drawn_steps();
            CHECK(marks_of(steps) == "+x...");
            const drawn_step &failed = step_called(steps, "Build Scripts");
            REQUIRE_FALSE(failed.log.empty());
            CAPTURE(failed.log.back().text);
            CHECK(failed.log.back().text.starts_with("Build Scripts failed after "));
            CHECK(failed.log.back().text.ends_with(std::format(" s\n{}", shownText)));
            shown.press(export_dialog::BACK_KEY);
        }
    }

    TEST_CASE("export_dialog - an error stays in an output however long it gets") {
        shown_export shown;
        shown.start();
        shown.tell("publish_managed");
        tell_line(shown.editor, core::log_level::INFO, "Player.cs(12,4): error CS1002: ; expected");
        for (u32 line = 0; line < 300; ++line) {
            tell_line(shown.editor, core::log_level::INFO, std::format("Line {} of the build", line));
        }
        shown.fails("export step 'publish_managed' failed: 'dotnet' exited with 1: Line 299 of the build");
        CHECK(shown.dialog.status() == "Export stopped: 1 error.");
        {
            const std::vector<drawn_step> steps = drawn_steps();
            const drawn_step &failed = step_called(steps, "Build Scripts");
            REQUIRE(failed.log.size() >= 2);
            CHECK(failed.log[failed.log.size() - 2].text == "Line 299 of the build");
        }
        shown.roll_to_top();
        const std::vector<drawn_step> steps = drawn_steps();
        const drawn_step &failed = step_called(steps, "Build Scripts");
        REQUIRE(failed.log.size() >= 2);
        CHECK(failed.log[0].text == "Player.cs(12,4): error CS1002:\n   ; expected");
        // The oldest of the others have gone: the log file has them.
        CHECK(failed.log[1].text != "Line 0 of the build");
    }

    TEST_CASE("export_dialog - a line the Console does not get lands in the step that ran when it came") {
        shown_export shown;
        shown.start();
        const editor_context &context = shown.editor.context();
        const u64 number = context.last_export_status().number;
        // All of it between two frames.
        tell_step(shown.editor, "cook_assets");
        context.tell_export_line(number, core::log_level::INFO, "a line of the assets");
        context.tell_export_line(number + 1, core::log_level::INFO, "a line of another export");
        tell_step(shown.editor, "publish_managed");
        context.tell_export_line(number, core::log_level::INFO, "a line of the scripts");
        shown.draw();
        using lines = std::vector<std::string>;
        shown.toggle("Prepare Assets");
        CHECK(entries_in(step_called(drawn_steps(), "Prepare Assets"), kit::colour_token::MUTED) ==
          lines{"A line of the assets"});
        shown.toggle("Build Scripts");
        CHECK(entries_in(step_called(drawn_steps(), "Build Scripts"), kit::colour_token::MUTED) ==
          lines{"A line of the scripts"});
    }

    TEST_CASE("export_dialog - a note takes two lines, and a longer one shows whole in its tooltip") {
        shown_export shown;
        shown.start();
        std::string note = "'game.exe' is in use: close the program that uses it to finish the export";
        bool cut = false;
        SUBCASE("two lines hold it") {}
        SUBCASE("two lines do not hold it") {
            cut = true;
            note += ", and wait until every other program has let go of the files of the game as well";
        }
        tell_step(shown.editor, "write_project", note);
        shown.draw();
        const auto count_notes = [&] {
            return std::ranges::count_if(record().items(), [&](const kit::record_item &item) {
                return item.kind == kit::widget_kind::LABEL && record().text_of(item) == note;
            });
        };
        CHECK(count_notes() == 1);
        // Below the last step, above the buttons, whatever it says.
        const kit::rect place = recorded("note").bounds;
        const std::vector<drawn_step> steps = drawn_steps();
        REQUIRE_FALSE(steps.empty());
        CHECK(place.min.y >= steps.back().mark.max.y);
        CHECK(place.max.y <= recorded(export_dialog::CANCEL_KEY).bounds.min.y);
        shown.hover("note");
        CHECK(count_notes() == (cut ? 2 : 1));
        CHECK(recorded("note").bounds == place);
    }

    TEST_CASE("export_dialog - a refusal marks the step it names, and Back leads to the form as it was") {
        const testing::temp_directory package = {};
        shown_export shown(package);
        u32 opened = 0;
        shown.editor.context().set_file_opener([&opened](const std::filesystem::path &, bool) {
            ++opened;
            return core::result<void>::success();
        });
        shown.dialog.set_directory("games/Evening Sky");
        shown.start();
        shown.fails("export step 'publish_managed' failed: the scripts folder cannot be read");
        CHECK(heading() == "Export Failed");
        const std::vector<drawn_step> steps = drawn_steps();
        // No step ran, so those above it have no tick.
        CHECK(marks_of(steps) == ".x...");
        CHECK(open_step(steps) == "Build Scripts");
        CHECK_FALSE(has_toggle(steps));
        const drawn_step &refused = step_called(steps, "Build Scripts");
        REQUIRE(refused.log.size() == 1);
        CHECK(refused.log[0].text == "Build Scripts failed\nThe scripts folder cannot be read.");
        // Nor is there a log file to go to.
        const std::string_view reason = "The export did not start, so it has no log file.";
        CHECK(recorded(export_dialog::LOG_FILE_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(find_text(kit::widget_kind::LABEL, reason) == nullptr);
        shown.hover(export_dialog::LOG_FILE_KEY);
        CHECK(find_text(kit::widget_kind::LABEL, reason) != nullptr);
        shown.press(export_dialog::LOG_FILE_KEY);
        CHECK(opened == 0);

        shown.press(export_dialog::BACK_KEY);
        CHECK(shown.dialog.is_open());
        CHECK(heading() == "Export Your Game");
        CHECK_FALSE(shown.dialog.failed());
        CHECK(shown.dialog.status().empty());
        CHECK(record().text_of(recorded(field_key(export_dialog::DIRECTORY_KEY))) == "games/Evening Sky");
        CHECK(record().text_of(recorded(export_dialog::BACKEND_KEY)) == VULKAN_TARGET);
        CHECK_FALSE(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(record().find(export_dialog::BACK_KEY) == nullptr);
        CHECK(record().find(export_dialog::LOG_FILE_KEY) == nullptr);
    }

    TEST_CASE("export_dialog - a warning of the export stands in the output of its step, which is open at the end") {
        shown_export shown;
        editor_context &context = shown.editor.context();
        std::vector<export_warning> warnings = {{.step = "cook_assets", .text = "a picture is very large"}};
        std::vector<std::string> expected = {"\nA picture is very large."};
        std::string_view opens = "Prepare Assets";
        std::string_view marks = "+++++";
        bool follows = false;
        bool logged = false;
        bool keeps = false;
        SUBCASE("of one step") {}
        SUBCASE("of a step that logged it as it came up") {
            logged = true;
        }
        SUBCASE("of a client's export") {
            follows = true;
        }
        SUBCASE("of several steps") {
            warnings = {
              {.step = "copy_runtime", .text = "a file is missing"},
              {.step = "cook_assets", .text = "a picture is very large"},
              {.step = "copy_runtime", .text = "a folder is empty"}
            };
            expected = {"\nA file is missing.", "\nA folder is empty."};
            opens = "Copy the Player";
        }
        SUBCASE("of no step") {
            warnings[0].step.clear();
            opens = "Final Checks";
        }
        SUBCASE("of no step, when a person kept a game that failed its check") {
            warnings[0].step.clear();
            opens = "Export Files";
            marks = "++++x";
            keeps = true;
        }
        SUBCASE("of the check that failed, which has said so itself") {
            warnings[0].step = "check_startup";
            expected = {};
            opens = "Final Checks";
            marks = "++++x";
            keeps = true;
        }
        std::shared_ptr<bool> running = std::make_shared<bool>(false);
        if (follows) {
            context.set_export_status({.step = "cook_assets", .checksStartup = true});
            context.set_export_cancel_flag(running);
            shown.draw();
        } else {
            shown.start();
            shown.tell("cook_assets");
        }
        if (logged) {
            tell_line(shown.editor, core::log_level::WARN, "export: a picture is very large");
            shown.say("A line that came after it");
        }
        shown.tell("copy_runtime");
        shown.tell("write_project");
        shown.tell("check_startup");
        if (keeps) {
            const auto review = shown.parked->review.lock();
            REQUIRE(review != nullptr);
            engine::export_startup_check check = {};
            check.status = "failed";
            check.cause = "Startup cause.";
            review->failure = check;
            shown.draw();
            shown.press(export_dialog::KEEP_KEY);
            REQUIRE(open_step(drawn_steps()).empty());
        }
        shown.tell("done");
        set_warnings(shown.editor, warnings);
        if (follows) {
            running.reset();
            shown.draw();
        } else {
            shown.works();
        }
        CHECK(heading() == "Export Finished");
        CHECK_FALSE(shown.dialog.failed());
        const std::vector<drawn_step> steps = drawn_steps();
        CHECK(marks_of(steps) == marks);
        CHECK(open_step(steps) == opens);
        const drawn_step &warned = step_called(steps, opens);
        CHECK(entries_in(warned, kit::colour_token::WARNING) == expected);
        REQUIRE_FALSE(warned.log.empty());
        // At the end, where it is in view.
        CHECK((warned.log.back().colour == kit::colour_token::WARNING) == !expected.empty());
        if (warnings.size() > 1) {
            shown.toggle("Prepare Assets");
            CHECK(open_step(drawn_steps()) == "Prepare Assets");
            CHECK(entries_in(step_called(drawn_steps(), "Prepare Assets"), kit::colour_token::WARNING) ==
              std::vector<std::string>{"\nA picture is very large."});
        }
    }

    TEST_CASE("export_dialog - Include Files on a scene warning adds the chosen scenes for the next export") {
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.ok("scene.save");
        const auto root = editor.project_directory();
        const auto scene = editor_test::read_text_file(editor_test::test_scene_file(editor));
        editor_test::write_file_with_folders(root / "assets/scenes/Coast/Bridge.scene.json", scene);
        editor_test::write_file_with_folders(root / "assets/scenes/Coast/Cave.scene.json", scene);
        editor_test::write_file_with_folders(root / "assets/scenes/Coast/music.bytes", "other");
        editor_test::write_file_with_folders(root / "assets/Gate.cs",
          R"(class Gate { void Go(string name) { Scene.Load("assets://scenes/" + name); } })"
        );
        (void) editor.ok("project.set_settings", core::json::object({
          {"settings", core::json::object({{"startup_scene", "scenes/test.scene.json"}})}
        }));
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frames(editor, dialog, scope);
        dialog.set_directory((root / "first").generic_string());
        dialog.start_export(editor.context());
        finish_export(editor, dialog);
        draw_frames(editor, dialog, scope);
        REQUIRE(heading() == "Export Finished");
        if (open_step(drawn_steps()) != "Prepare Assets") {
            toggle_output(editor, dialog, scope, "Prepare Assets");
        }
        const auto warnings = entries_in(step_called(drawn_steps(), "Prepare Assets"), kit::colour_token::WARNING);
        CHECK(std::ranges::any_of(warnings, [](const std::string &text) {
            return text.find("Gate.cs, line 1, builds a scene path from 'assets://scenes/'. "
                             "Choose the files it can load.") != std::string::npos;
        }));
        REQUIRE(record().text_of(recorded("log_action")) == "Include Files...");
        const auto before = editor.context().undo().size();
        press_button(editor, dialog, scope, "log_action");
        const auto *folder = find_text(kit::widget_kind::CHECKBOX, "assets://scenes/Coast/");
        REQUIRE(folder != nullptr);
        CHECK_FALSE(find_text(kit::widget_kind::CHECKBOX, "assets://scenes/Coast/music.bytes"));
        press_item(editor, dialog, scope, folder->id);
        REQUIRE(find_text(kit::widget_kind::LABEL, "2 scenes selected") != nullptr);
        press_button(editor, dialog, scope, "confirm");
        const std::vector<std::string> expected = {
          "assets://scenes/Coast/Bridge.scene.json", "assets://scenes/Coast/Cave.scene.json"
        };
        CHECK(editor.context().project()->description().alwaysInclude == expected);
        CHECK(editor.context().undo().size() == before + 1);
        CHECK(find_text(kit::widget_kind::LABEL, "2 scenes added to Always Export.") != nullptr);
        CHECK(find_text(kit::widget_kind::LABEL, "Export again to include them in your game.") != nullptr);
        const auto check_pack = [&](std::string_view folderName, bool included) {
            core::vfs::native_file_system files(root / folderName / "cooked", true);
            assets::pack_reader pack = {};
            CONJURE_REQUIRE_OK(pack.open(files, "content.cpak"));
            for (const auto &path : expected) {
                CHECK((pack.find_by_name(path) != nullptr) == included);
            }
            CHECK(pack.find_by_name("assets://scenes/Coast/music.bytes") == nullptr);
        };
        check_pack("first", false);
        (void) editor.ok("project.export", core::json::object({
          {"directory", (root / "next").generic_string()}, {"copyRuntime", false}, {"publishManaged", false},
        }));
        check_pack("next", true);
        (void) editor.ok("history.undo");
        CHECK(editor.context().project()->description().alwaysInclude.empty());
    }

    TEST_CASE("export_dialog - only actionable warnings offer Include Files and Cancel leaves the list alone") {
        shown_export shown;
        shown.start();
        shown.tell("cook_assets");
        shown.tell("done");
        set_warnings(shown.editor, {
          {.step = "cook_assets", .text = "A normal warning that happens to say Always Export."},
          {.step = "cook_assets", .text = "Unknown script default.", .files = engine::export_file_hint{}}
        });
        shown.works();
        const auto &last = record();
        CHECK(std::ranges::count_if(last.items(), [&](const auto &item) {
            return last.key_of(item) == "log_action";
        }) == 1);
        const auto before = shown.editor.context().undo().size();
        shown.press("log_action");
        CHECK(record().find("##search_files") != nullptr);
        shown.press("cancel");
        CHECK(record().find("##search_files") == nullptr);
        CHECK(heading() == "Export Finished");
        CHECK(shown.editor.context().project()->description().alwaysInclude.empty());
        CHECK(shown.editor.context().undo().size() == before);
    }

    TEST_CASE("export_dialog - a long warning is broken between words, and a short one takes one line") {
        shown_export shown;
        shown.start();
        shown.tell("cook_assets");
        shown.say("A line of the assets");
        shown.tell("done");
        set_warnings(shown.editor, {
          {.step = "cook_assets", .text = "a picture is very large"},
          {
            .step = "cook_assets",
            .text = "the picture of the door is larger than any screen can show, so it only makes the game larger and "
                    "slower to load"
          }
        });
        shown.works();
        const std::vector<drawn_step> steps = drawn_steps();
        const drawn_step &cooked = step_called(steps, "Prepare Assets");
        REQUIRE(cooked.log.size() == 3);
        const f32 line = cooked.log[0].bounds.height();
        CHECK(cooked.log[1].bounds.height() == doctest::Approx(line));
        CHECK(cooked.log[2].bounds.height() > line * 1.5f);
        // None of it lies beyond the edge.
        CHECK(cooked.log[2].bounds.max.x <= cooked.output.max.x);
        CHECK(output_window(cooked).ScrollMax.x == 0.0f);
    }

    TEST_CASE("export_dialog - Go to Log File stands at the bottom left and shows the export's file in its folder") {
        shown_export shown;
        editor_context &context = shown.editor.context();
        const std::filesystem::path file = shown.editor.project_directory() / ".conjure" / "logs" / "export.log";
        std::vector<std::filesystem::path> asked = {};
        bool inFolder = false;
        bool opens = true;
        context.set_file_opener([&](const std::filesystem::path &path, bool showInFolder) -> core::result<void> {
            asked.push_back(path);
            inFolder = showInFolder;
            if (!opens) {
                return core::make_error(protocol_error_code::IO_ERROR, "No program could be started.");
            }
            return core::result<void>::success();
        });
        std::string problem = {};
        SUBCASE("while the export runs, and after it") {}
        SUBCASE("the system cannot show it") {
            opens = false;
        }
        SUBCASE("it could not be written") {
            problem = "The disk is full.";
        }
        context.set_export_status({.logFile = file, .logProblem = problem});
        shown.start();
        shown.tell("cook_assets");
        const kit::record_item button = recorded(export_dialog::LOG_FILE_KEY);
        CHECK(record().text_of(button) == "Go to Log File");
        CHECK(button.bounds.min.x == recorded("steps").bounds.min.x);
        CHECK(button.bounds.min.y == recorded(export_dialog::CANCEL_KEY).bounds.min.y);
        CHECK(button.bounds.max.x < recorded(export_dialog::CANCEL_KEY).bounds.min.x);
        CHECK(button.has(kit::item_state_flags::DISABLED) == !problem.empty());
        shown.press(export_dialog::LOG_FILE_KEY);
        if (!problem.empty()) {
            CHECK(asked.empty());
            shown.hover(export_dialog::LOG_FILE_KEY);
            const std::string_view reason = "The log file could not be written: The disk is full.";
            CHECK(find_text(kit::widget_kind::LABEL, reason) != nullptr);
            return;
        }
        REQUIRE(asked.size() == 1);
        CHECK(asked[0] == file);
        CHECK(inFolder);
        CHECK(shown.dialog.is_running());
        CHECK(shown.logs.contains(core::log_level::WARN, "Could not show the export's log file: ") == !opens);
        shown.works();
        CHECK(recorded(export_dialog::LOG_FILE_KEY).bounds == button.bounds);
        shown.press(export_dialog::LOG_FILE_KEY);
        CHECK(asked.size() == 2);
        // It is not what Escape presses.
        press_escape(shown.editor, shown.dialog, shown.scope);
        CHECK(asked.size() == 2);
        CHECK_FALSE(shown.dialog.is_open());
    }

    TEST_CASE("export_dialog - a client's export that is refused leaves the shown export's log file alone") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor(exporting_editor());
        (void) editor.ok("scene.save");
        std::vector<std::filesystem::path> asked = {};
        editor.context().set_file_opener([&asked](const std::filesystem::path &path, bool) {
            asked.push_back(path);
            return core::result<void>::success();
        });
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frames(editor, dialog, scope);
        dialog.set_directory((editor.project_directory() / "shown_export").generic_string());
        dialog.start_export(editor.context());
        finish_export(editor, dialog);
        draw_frames(editor, dialog, scope);
        REQUIRE(heading() == "Export Finished");
        press_button(editor, dialog, scope, export_dialog::LOG_FILE_KEY);
        REQUIRE(asked.size() == 1);
        REQUIRE(std::filesystem::is_regular_file(asked[0]));
        const std::string before = editor_test::read_text_file(asked[0]);
        CHECK(before.find("Export finished: ") != std::string::npos);

        const std::filesystem::path refused = editor.project_directory() / "assets" / "out";
        (void) editor.fail("project.export", core::json::object({{"directory", refused.generic_string()}}));
        draw_frames(editor, dialog, scope);
        CHECK(heading() == "Export Finished");
        CHECK_FALSE(recorded(export_dialog::LOG_FILE_KEY).has(kit::item_state_flags::DISABLED));
        press_button(editor, dialog, scope, export_dialog::LOG_FILE_KEY);
        REQUIRE(asked.size() == 2);
        CHECK(asked[1] == asked[0]);
        CHECK(editor_test::read_text_file(asked[0]) == before);
    }

    TEST_CASE("export_dialog - an export keeps its log file and warnings when the next one has come and gone") {
        shown_export shown;
        editor_context &context = shown.editor.context();
        std::vector<std::filesystem::path> asked = {};
        context.set_file_opener([&asked](const std::filesystem::path &path, bool) {
            asked.push_back(path);
            return core::result<void>::success();
        });
        std::shared_ptr<bool> running = std::make_shared<bool>(false);
        context.set_export_status({.step = "cook_assets", .logFile = "first.log", .number = 1});
        bool follows = false;
        SUBCASE("its own export") {
            shown.start();
            shown.tell("cook_assets");
        }
        SUBCASE("a client's export") {
            follows = true;
            context.set_export_cancel_flag(running);
            shown.draw();
        }
        tell_step(shown.editor, "write_project");
        tell_step(shown.editor, "done");
        set_warnings(shown.editor, {{.step = "cook_assets", .text = "a picture is very large"}});
        if (!follows) {
            shown.parked->reply.succeed(core::json::object({{"assetCount", 1}, {"bytes", 64}}));
        }
        running.reset();
        context.set_export_status({.step = "cook_assets", .stopped = true, .logFile = "second.log", .number = 2});
        // Only now the window gets the answer to its own export.
        finish_export(shown.editor, shown.dialog);
        shown.draw();
        CHECK_FALSE(shown.dialog.is_running());
        CHECK(heading() == "Export Finished");
        const std::vector<drawn_step> steps = drawn_steps();
        CHECK(marks_of(steps) == "++++");
        CHECK(open_step(steps) == "Prepare Assets");
        CHECK(entries_in(step_called(steps, "Prepare Assets"), kit::colour_token::WARNING) ==
          std::vector<std::string>{"\nA picture is very large."});
        shown.press(export_dialog::LOG_FILE_KEY);
        REQUIRE(asked.size() == 1);
        CHECK(asked[0] == "first.log");
    }

    TEST_CASE("export_dialog - in a low window the output gives up height, and the buttons stay in view") {
        shown_export shown;
        shown.start();
        shown.tell("cook_assets");
        for (u32 line = 0; line < 40; ++line) {
            tell_line(shown.editor, core::log_level::INFO, std::format("Line {} of the assets", line));
        }
        shown.draw();
        shown.toggle("Prepare Assets");
        const auto output = [] {
            const std::vector<drawn_step> steps = drawn_steps();
            return step_called(steps, "Prepare Assets").output;
        };
        const f32 usual = output().height();
        constexpr f32 LOW = 360.0f;
        shown.scope.set_display_size(math::vec2(1280.0f, LOW));
        shown.draw(3);
        const kit::rect low = output();
        CHECK(low.height() < usual);
        // Three lines and more are still there to read.
        const std::vector<drawn_step> steps = drawn_steps();
        const auto whole = std::ranges::count_if(
          step_called(steps, "Prepare Assets").log,
          [&](const drawn_entry &entry) {
              return entry.bounds.min.y >= low.min.y && entry.bounds.max.y <= low.max.y;
          }
        );
        CHECK(whole >= 3);
        const kit::rect window = window_bounds();
        CHECK(window.min.y >= 0.0f);
        CHECK(window.max.y <= LOW);
        CHECK(CONJURE_REQUIRE_NOT_NULL(ImGui::FindWindowByName("Export")).ScrollMax.y == 0.0f);
        for (const std::string_view key : {export_dialog::LOG_FILE_KEY, export_dialog::CANCEL_KEY}) {
            CAPTURE(key);
            CHECK(recorded(key).bounds.max.y <= window.max.y);
        }
    }

    TEST_CASE("export_dialog - Escape or the cross closes the window of an ended export, and the form comes next") {
        bool works = false;
        bool cross = false;
        SUBCASE("it worked, and Escape") {
            works = true;
        }
        SUBCASE("it worked, and the cross") {
            works = true;
            cross = true;
        }
        SUBCASE("it failed, and Escape") {}
        SUBCASE("it failed, and the cross") {
            cross = true;
        }
        const testing::temp_directory package = {};
        shown_export shown(package);
        shown.start();
        shown.tell("cook_assets");
        if (works) {
            shown.tell("done");
            shown.works();
        } else {
            shown.fails("export step 'cook_assets' failed: The disk is full.");
        }
        CHECK(record().find(export_dialog::CLOSE_KEY) != nullptr);
        if (cross) {
            shown.press("prompt_close");
        } else {
            press_escape(shown.editor, shown.dialog, shown.scope);
        }
        CHECK_FALSE(shown.dialog.is_open());
        CHECK_FALSE(shown.dialog.failed());
        shown.dialog.set_open(true);
        shown.draw(3);
        CHECK(heading() == "Export Your Game");
        CHECK(record().text_of(recorded(export_dialog::BACKEND_KEY)) == VULKAN_TARGET);
        CHECK_FALSE(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
        shown.press("prompt_close");
        CHECK_FALSE(shown.dialog.is_open());
    }
}
