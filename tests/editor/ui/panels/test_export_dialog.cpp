#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"

#include "conjure/core/executable_path.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/export_dialog.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"

#include <imgui.h>
#include <imgui_internal.h>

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

// export_dialog.h: project.export from the UI with progress, drawn with the widget kit alone.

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
    /// Checks that the progress bar of the last frame is filled as far as 'fraction' says.
    /// </summary>
    void check_bar(f32 fraction) {
        const kit::kit_context &kit = kit::require_kit();
        const ImGuiWindow *window = ImGui::FindWindowByName("Export");
        REQUIRE(window != nullptr);
        const kit::record_item *bar = nullptr;
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::PROGRESS) {
                bar = &item;
            }
        }
        REQUIRE(bar != nullptr);
        const kit::progress_parts parts =
          kit::arrange_progress({.fraction = fraction}, bar->bounds, 0.0, kit.metrics(), kit.tokens());
        const kit::rect filled = kit_test::vertex_bounds(
          kit_test::window_draw_list(window),
          kit.tokens().colour(kit::colour_token::ACCENT)
        );
        // Its anti-aliased edge takes half a pixel off each side.
        CHECK(std::abs(filled.width() - parts.done.width()) <= 1.0f + kit_test::EDGE_ROUNDING);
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

    void tell_step(editor_test::headless_editor &editor, std::string_view step) {
        editor.context().events().emit(
          editor_event::PROGRESS,
          core::json::object({{"operation", "project.export"}, {"fraction", 0.5}, {"message", step}})
        );
    }
}

TEST_SUITE("editor/ui/panels/export_dialog") {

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
        CHECK(dialog.status().find("exported") != std::string::npos);
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        // A window's first frame is measured, not shown: the second shows the body.
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        // The status says what was exported, under the field and the button.
        CHECK(record().text_of(recorded(field_key(export_dialog::DIRECTORY_KEY))) == output.generic_string());
        const kit::record_item *status = find_text(kit::widget_kind::LABEL, dialog.status());
        REQUIRE(status != nullptr);
        CHECK(status->text == kit::colour_token::MUTED);
        CHECK(status->bounds.max.y < recorded(export_dialog::EXPORT_KEY).bounds.min.y);
        CHECK_FALSE(dialog.failed());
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
        dialog.set_directory((editor.project_directory() / "waiting_export").generic_string());
        dialog.start_export(editor.context());
        editor.pump(1);
        dialog.update(editor.context());
        CHECK(dialog.status() == "Importing the assets: 2 / 6");
        editor.pump(1);
        dialog.update(editor.context());
        CHECK(dialog.status() == "Importing the assets: 4 / 6");
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        check_bar(4.0f / 6.0f);
        finish_export(editor, dialog);
        CHECK_FALSE(dialog.failed());
        CHECK(dialog.status().find("exported") != std::string::npos);
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("regression - #101 the export dialog shows the export's warnings under its status") {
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
        const kit::record_item *status = find_text(kit::widget_kind::LABEL, dialog.status());
        REQUIRE(status != nullptr);
        const kit::record_item *warning = nullptr;
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LABEL && item.text == kit::colour_token::WARNING) {
                warning = &item;
                break;
            }
        }
        REQUIRE(warning != nullptr);
        CHECK(record().text_of(*warning).starts_with("no distribution directory given and no player in"));
        CHECK(warning->bounds.min.y > status->bounds.max.y);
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
        CHECK(dialog.status().find("exported") != std::string::npos);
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
        CHECK(dialog.status().starts_with("export failed:"));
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
        CHECK(dialog.status().starts_with("export failed:"));
        constexpr std::string_view FONT =
          "\n'assets://fonts/title.font.json' (used by project.cnjr assets.always_include): its licence is not "
          "declared: set 'licence.type' in the font document";
        CHECK(dialog.status().find(FONT) != std::string::npos);
        // Drawn whole, a line of the answer on a line of its own.
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        std::string drawn = {};
        for (const kit::record_item &item : record().items()) {
            drawn += record().text_of(item);
            drawn += '\n';
        }
        CAPTURE(drawn);
        CHECK(drawn.find("'assets://fonts/title.font.json'") != std::string::npos);
        CHECK(drawn.find("'licence.type'") != std::string::npos);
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

    TEST_CASE("export_dialog - Export is disabled in Safe Mode, and its tooltip says why") {
        editor_test::headless_editor_options options = {};
        SUBCASE("Safe Mode") {
            options.safeMode = true;
        }
        SUBCASE("a trusted project") {}
        editor_test::headless_editor editor(options);
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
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
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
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

        // While it runs, the path and the progress take the place of the form.
        draw_dialog(editor, dialog, scope);
        CHECK(record().find(export_dialog::EXPORT_KEY) == nullptr);
        CHECK(record().find(field_key(export_dialog::DIRECTORY_KEY)) == nullptr);
        const kit::record_item *progress = nullptr;
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::PROGRESS) {
                progress = &item;
            }
        }
        REQUIRE(progress != nullptr);
        CHECK(progress->fill == kit::colour_token::SUNKEN);
        CHECK(progress->line == kit::colour_token::CONTROL_LINE);
        CHECK(progress->bounds.min.y > recorded("facts").bounds.max.y);
        CHECK(record().text_of(recorded("facts")) == typed.generic_string());
        // A second activation of the original button cannot start another export.
        sent->clear();
        ImGui::ActivateItemByID(exportId);
        draw_dialog(editor, dialog, scope);
        CHECK(sent->empty());
        // Answered, it ends: the status says so and the controls come back.
        parked->succeed(core::json::object({{"assetCount", 2}, {"bytes", 64}, {"directory", typed.generic_string()}}));
        finish_export(editor, dialog);
        CHECK_FALSE(dialog.is_running());
        CHECK(dialog.status().find("exported 2 assets") != std::string::npos);
        draw_dialog(editor, dialog, scope);
        // The window grows to the form again a frame after it comes back.
        draw_dialog(editor, dialog, scope);
        CHECK_FALSE(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(find_text(kit::widget_kind::LABEL, dialog.status()) != nullptr);
    }

    TEST_CASE("export_dialog - the bar and the text follow the steps, and say what the export waits for") {
        editor_test::headless_editor editor = {};
        // A stand-in for the export: the case tells the steps itself.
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
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        dialog.set_directory("somewhere");
        dialog.start_export(editor.context());
        const std::array<std::pair<std::string_view, std::string_view>, 7> steps = {{
          {"build_game_module", "Building the game's module"},
          {"cook_assets", "Preparing the assets"},
          {"publish_managed", "Building the scripts"},
          {"export_modules", "Copying the plugins"},
          {"copy_runtime", "Copying the player"},
          {"write_project", "Finishing the export"},
          {"done", "Finishing the export"},
        }};
        f32 fraction = 0.0f;
        for (const auto &[step, text] : steps) {
            CAPTURE(step);
            editor.context().events().emit(
              editor_event::PROGRESS,
              core::json::object({{"operation", "project.export"}, {"fraction", fraction}, {"message", step}})
            );
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
            CHECK(dialog.status() == text);
            check_bar(fraction);
            fraction += 1.0f / 6.0f;
            const kit::record_item *said = find_text(kit::widget_kind::LABEL, text);
            REQUIRE(said != nullptr);
            CHECK(said->text == kit::colour_token::MUTED);
        }
        // What a person has to do stands out from what the export does.
        const std::string_view held = "'game.exe' is in use: close the program that uses it to finish the export";
        editor.context().events().emit(
          editor_event::PROGRESS,
          core::json::object({
            {"operation", "project.export"},
            {"fraction", 0.9},
            {"message", "write_project"},
            {"waitingFor", held},
          })
        );
        draw_dialog(editor, dialog, scope);
        const kit::record_item *asked = find_text(kit::widget_kind::LABEL, held);
        REQUIRE(asked != nullptr);
        CHECK(asked->text == kit::colour_token::WARNING);
        parked->succeed(core::json::object({{"assetCount", 1}, {"bytes", 64}, {"directory", "somewhere"}}));
        finish_export(editor, dialog);
        draw_dialog(editor, dialog, scope);
        const kit::record_item *ended = find_text(kit::widget_kind::LABEL, dialog.status());
        REQUIRE(ended != nullptr);
        CHECK(ended->text == kit::colour_token::MUTED);
    }

    TEST_CASE("export_dialog - the form submits its controls and saves only the startup choice") {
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
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        const auto frames = [&] {
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
        };
        frames();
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
        CHECK(dialog.status() == "exported 1 asset, 1.5 KB to out");
        frames();
        ImGui::ActivateItemByID(recorded(export_dialog::CANCEL_KEY).id);
        frames();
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
        command_registry &registry = editor.context().registry();
        REQUIRE(registry.remove("project.export"));
        const auto parked = std::make_shared<async_reply>();
        const auto review = std::make_shared<std::weak_ptr<engine::export_review>>();
        command_descriptor waiting = {};
        waiting.name = "project.export";
        waiting.summary = "Wait for an answer about the staged player.";
        waiting.argsSchema = R"({"type":"object","additionalProperties":true})";
        waiting.resultSchema = R"({"type":"object"})";
        waiting.flags = command_flags::ASYNC;
        waiting.owner = "test";
        waiting.handler = [parked, review](command_invocation &invocation) -> core::result<command_outcome> {
            *review = invocation.context.export_review_for(invocation.clientId);
            *parked = invocation.reply;
            return command_outcome{};
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(waiting)));
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        dialog.start_export(editor.context());
        const auto decision = review->lock();
        REQUIRE(decision != nullptr);
        CHECK(editor.context().export_review_for(0).expired());
        editor.context().events().emit(
          editor_event::PROGRESS,
          core::json::object({{"operation", "project.export"}, {"fraction", 0.95}, {"message", "check_startup"}})
        );
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        CHECK(dialog.status() == "Checking the game");
        bool keep = false;
        SUBCASE("Discard") {}
        SUBCASE("Keep This Export after timeout") {
            keep = true;
        }
        engine::export_startup_check failed = {};
        failed.status = keep ? "timedOut" : "failed";
        failed.cause = "Startup cause";
        decision->failure = failed;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        CHECK_FALSE(decision->keep.has_value());
        CHECK(find_text(kit::widget_kind::LABEL, failed.cause) != nullptr);
        ImGui::ActivateItemByID(recorded(keep ? "confirm" : "cancel").id);
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        CHECK(decision->keep == keep);
        CHECK(record().find("confirm") == nullptr);
        REQUIRE(parked->is_valid());
        parked->succeed(core::json::object({{"assetCount", 1}, {"bytes", 10}, {"directory", "out"}}));
        finish_export(editor, dialog);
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
            parked->reply.succeed(core::json::object({
              {"assetCount", 1}, {"bytes", 64}, {"warnings", core::json::array({"Look at this."})}
            }));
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
        CHECK(find_text(kit::widget_kind::LABEL, shown) != nullptr);
        CHECK(dialog.failed() == failed);

        // Once shown it goes with the window.
        dialog.set_open(false);
        dialog.update(editor.context());
        CHECK_FALSE(dialog.failed());
        CHECK(dialog.status().empty());
    }

    TEST_CASE("export_dialog - an export that fails after the startup check says what failed") {
        // The window blamed the game's start, also for a game that had started.
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        const auto parked = park_exports(editor);
        export_dialog dialog = {};
        dialog.set_open(true);
        dialog.start_export(editor.context());
        tell_step(editor, "write_project");
        tell_step(editor, "check_startup");
        dialog.update(editor.context());
        std::string_view step = "write_project";
        std::string_view cause = "Moving the export into place: the disk is full.";
        SUBCASE("the game started, but its files could not be moved") {}
        SUBCASE("the game started and left a file in its own folder") {
            step = "check_startup";
            cause = "The game added a file to its own folder during startup: game.log.";
        }
        SUBCASE("the person kept an export that failed its check") {
            step = "check_startup";
            cause = "The game added a file to its own folder during startup: crash.log.";
            const auto review = parked->review.lock();
            REQUIRE(review != nullptr);
            engine::export_startup_check check = {};
            check.status = "failed";
            check.cause = "The game exited with code 3.";
            review->failure = check;
            dialog.update(editor.context());
            CHECK_FALSE(review->keep.has_value());
            review->keep = true;
        }
        REQUIRE(parked->reply.is_valid());
        parked->reply.fail(
          protocol_error_code::INTERNAL,
          std::format("export step '{}' failed: {}", step, cause)
        );
        finish_export(editor, dialog);
        REQUIRE_FALSE(dialog.is_running());
        CHECK(dialog.failed());
        CHECK(dialog.status() == cause);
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
        editor.context().set_export_status({.step = "copy_runtime"});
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
        SUBCASE("its files could not be moved") {}
        SUBCASE("the game had left a file in its own folder") {
            blamed = CHECKED;
            passed = MOVED;
            tell_step(editor, "check_startup");
        }
        running.reset();
        frames();
        CHECK_FALSE(dialog.is_running());
        CHECK(dialog.failed());
        // The log of the failed step is open, and no other one.
        CHECK(find_text(kit::widget_kind::LABEL, blamed) != nullptr);
        CHECK(find_text(kit::widget_kind::LABEL, passed) == nullptr);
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
        export_dialog dialog = {};
        dialog.set_open(true);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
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
        CHECK(cancels.bounds.max.x == recorded("facts").bounds.max.x);
        ImGui::ActivateItemByID(cancels.id);
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        CHECK(find_text(kit::widget_kind::DIALOG, "Cancel Export?") != nullptr);
        CHECK(find_text(kit::widget_kind::LABEL, "You will need to start a new export later.") != nullptr);
        REQUIRE(editor.context().export_cancel_flag() != nullptr);
        CHECK_FALSE(*editor.context().export_cancel_flag());
        ImGui::ActivateItemByID(recorded("confirm").id);
        draw_dialog(editor, dialog, scope);
        finish_export(editor, dialog);
        CHECK_FALSE(dialog.is_running());
        CHECK_FALSE(dialog.failed());
        CHECK(dialog.status() == "Export cancelled. The folder is as it was before.");
        CHECK_FALSE(std::filesystem::exists(output));
        draw_dialog(editor, dialog, scope);
        const kit::record_item *said = find_text(kit::widget_kind::LABEL, dialog.status());
        REQUIRE(said != nullptr);
        CHECK(said->text == kit::colour_token::MUTED);
        CHECK(record().find(export_dialog::CANCEL_KEY) != nullptr);
        CHECK_FALSE(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
        // At once again.
        dialog.start_export(editor.context());
        finish_export(editor, dialog);
        CHECK(dialog.status().starts_with("exported"));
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
        draw_dialog(editor, dialog, scope);
        CHECK(dialog.is_running());
        CHECK_FALSE(dialog.failed());
        CHECK(dialog.status() == "Building the game's module");
        editor.pump(1);
        draw_dialog(editor, dialog, scope);
        CHECK(dialog.status() == "Preparing the assets");
        check_bar(1.0f / 6.0f);
        CHECK(record().find(export_dialog::EXPORT_KEY) == nullptr);
        CHECK(record().find(field_key(export_dialog::DIRECTORY_KEY)) == nullptr);
        const kit::record_item cancels = recorded(export_dialog::CANCEL_KEY);
        CHECK_FALSE(cancels.has(kit::item_state_flags::DISABLED));
        if (stops) {
            ImGui::ActivateItemByID(cancels.id);
            draw_dialog(editor, dialog, scope);
            draw_dialog(editor, dialog, scope);
            CHECK(find_text(kit::widget_kind::DIALOG, "Cancel Export?") != nullptr);
            ImGui::ActivateItemByID(recorded("confirm").id);
            draw_dialog(editor, dialog, scope);
        }
        finish_export(editor, dialog);
        if (stops) {
            CHECK(dialog.status() == "The export did not finish. The folder is as it was before.");
            CHECK_FALSE(std::filesystem::exists(output));
        } else {
            CHECK(dialog.status() == "The export is finished.");
            CHECK(std::filesystem::is_regular_file(output / "project.json"));
        }
        CHECK_FALSE(dialog.is_running());
        CHECK_FALSE(dialog.failed());
        draw_dialog(editor, dialog, scope);
        CHECK(record().find(export_dialog::CANCEL_KEY) != nullptr);
        CHECK_FALSE(recorded(export_dialog::EXPORT_KEY).has(kit::item_state_flags::DISABLED));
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
            CHECK(dialog.status() == "Preparing the assets");
            check_bar(1.0f / 6.0f);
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
            check_bar(5.0f / 6.0f);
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
        // The status read "exported 1 asset(s), 64 byte(s) to ...".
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
        CHECK(exported(1, 1) == "exported 1 asset, 1 byte to out");
        CHECK(exported(2, 64) == "exported 2 assets, 64 bytes to out");
        CHECK(exported(0, 0) == "exported 0 assets, 0 bytes to out");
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
        CHECK(record().text_of(question) == "Replace the Exported Game?");
        const auto *path = find_text(kit::widget_kind::CONTAINER, output.generic_string());
        REQUIRE(path != nullptr);
        CHECK(path->fill == kit::colour_token::SUNKEN);
        CHECK(path->text == kit::colour_token::STRONG);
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
        CHECK(dialog.status().starts_with("exported"));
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
        CHECK(find_text(kit::widget_kind::LABEL, "Building the game's module") != nullptr);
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
        SUBCASE("the panel") {}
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
        CHECK(dialog.status().find("exported") != std::string::npos);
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
        CHECK(dialog.status().starts_with("export failed: INVALID_ARGS"));
        draw_dialog(editor, dialog, scope);
        draw_dialog(editor, dialog, scope);
        const kit::record_item *status = find_text(kit::widget_kind::LABEL, dialog.status());
        REQUIRE(status != nullptr);
        CHECK(status->text == kit::colour_token::ERR);
        CHECK(status->role == kit::type_role::BODY);

        // The next export starts as a hint again, whatever the last one said.
        dialog.start_export(editor.context());
        CHECK_FALSE(dialog.failed());
        draw_dialog(editor, dialog, scope);
        finish_export(editor, dialog);
        CHECK(dialog.failed());
    }
}
