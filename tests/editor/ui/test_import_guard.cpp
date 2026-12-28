#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "editor_test_support.h"

#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/asset_properties_panel.h"
#include "conjure/editor/ui/panels/project_settings_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/application.h"

#include <memory>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    struct import_guard_view {
        editor_test::headless_editor editor{editor_test::one_worker_options()};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit{};
        editor_workspace workspace{};

        void frame() {
            workspace.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(editor.context());
                workspace.draw(editor.context());
            }
            scope.end_frame();
        }

        asset_properties_panel &stage() {
            (void) editor_test::write_tiny_png(editor.project_directory() / "assets/brick.png");
            (void) editor.ok("asset.import", core::json::object({{"source", "brick.png"}}));
            (void) editor.ok("scene.save");
            const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto id = database.find_by_path("assets://brick.png");
            REQUIRE(id.has_value());
            workspace.create_default_panels(editor.context());
            frame();
            frame();
            constexpr std::string_view NAME = asset_properties_panel::REGISTRY_NAME;
            REQUIRE(workspace.show_panel(NAME));
            auto &panel = CONJURE_REQUIRE_NOT_NULL(dynamic_cast<asset_properties_panel *>(workspace.find_panel(NAME)));
            panel.show(*id, true);
            REQUIRE(panel.stage(editor.context(), "generateMips", core::json::init_value(false).to_document()));
            return panel;
        }

        project_settings_panel &stage_layer() {
            scope.set_display_size(math::vec2(1600.0f, 1200.0f));
            // Properties comes up first, as when a person opens one panel after the other: of two that begin in the
            // same frame, the later one takes the front.
            frame();
            frame();
            REQUIRE(workspace.show_panel("project_settings"));
            auto *settings = dynamic_cast<project_settings_panel *>(workspace.find_panel("project_settings"));
            REQUIRE(settings != nullptr);
            settings->show_page(project_settings_panel::LAYERS_PAGE);
            for (int count = 0; count < 5; ++count) {
                frame();
            }
            // Every list has Add. Click the one under Object Layers.
            const auto &record = uiKit.kit().record();
            bool inLayers = false;
            math::vec2 centre = {};
            bool found = false;
            for (const auto &item : record.items()) {
                if (item.kind == kit::widget_kind::SECTION) {
                    inLayers = record.key_of(item) == "layers";
                }
                if (inLayers && item.kind == kit::widget_kind::BUTTON && record.key_of(item) == "add") {
                    REQUIRE(item.has(kit::item_state_flags::VISIBLE));
                    centre = item.bounds.centre();
                    found = true;
                    break;
                }
            }
            REQUIRE(found);
            scope.set_mouse(centre, false);
            frame();
            scope.set_mouse(centre, true);
            frame();
            scope.set_mouse(centre, false);
            frame();
            frame();
            REQUIRE(settings->list_question(editor.context()) == "Apply changes to Object Layers?");
            return *settings;
        }

        // The title of the question that is up, or nothing.
        std::string asked() {
            const auto &record = uiKit.kit().record();
            for (const auto &item : record.items()) {
                if (item.kind == kit::widget_kind::DIALOG) {
                    return std::string(record.text_of(item));
                }
            }
            return {};
        }

        std::string button(std::string_view key) {
            const auto &record = uiKit.kit().record();
            const auto *found = record.find(key);
            return found == nullptr ? std::string{} : std::string(record.text_of(*found));
        }

        // A key goes down and up again.
        void tap(ImGuiKey key) {
            ImGui::GetIO().AddKeyEvent(key, true);
            frame();
            ImGui::GetIO().AddKeyEvent(key, false);
            frame();
        }

        bool shows(std::string_view text) {
            const auto &record = uiKit.kit().record();
            for (const auto &item : record.items()) {
                if (record.text_of(item) == text) {
                    return true;
                }
            }
            return false;
        }

        void press(std::string_view key) {
            const auto centre = CONJURE_REQUIRE_NOT_NULL(uiKit.kit().record().find(key)).bounds.centre();
            scope.set_mouse(centre, false);
            frame();
            frame();
            scope.set_mouse(centre, true);
            frame();
            scope.set_mouse(centre, false);
            frame();
        }

        void answer(std::string_view key) {
            REQUIRE(workspace.import_question_pending());
            frame();
            frame();
            REQUIRE(asked() == "Unsaved Settings");
            REQUIRE(shows("Apply the import settings for assets://brick.png?"));
            REQUIRE(button("confirm") == "Apply");
            REQUIRE(button("alternative") == "Discard");
            REQUIRE(button("cancel") == "Cancel");
            press(key);
        }

        void undo() {
            editor_ui_test::undo_shortcut([this] { frame(); });
        }
    };
}

TEST_SUITE("editor/ui/import_guard") {
    TEST_CASE("editor_workspace - commands leaving the project name waiting files and require explicit discard") {
        import_guard_view view = {};
        auto &panel = view.stage();
        auto &context = view.editor.context();
        (void) editor_test::write_tiny_png(view.editor.project_directory() / "assets/slate.png");
        (void) view.editor.ok("asset.import", core::json::object({{"source", "slate.png"}}));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto slate = database.find_by_path("assets://slate.png");
        REQUIRE(slate.has_value());
        panel.show(*slate, true);
        REQUIRE(panel.stage(context, "filter", core::json::init_value("point").to_document()));
        panel.set_open(false);
        const auto refused = [&](std::string_view command, const core::json::document &args) {
            const auto reply = view.editor.send(command, args);
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(reply.errorMessage.find("brick.png") != std::string::npos);
            CHECK(reply.errorMessage.find("slate.png") != std::string::npos);
            CHECK(reply.errorMessage.find("discard") != std::string::npos);
            CHECK_FALSE(view.editor.application().has_pending_project_open());
            CHECK_FALSE(view.editor.application().is_quit_requested());
            CHECK_FALSE(panel.close_question(context).empty());
        };
        SUBCASE("saveChanges only covers the scene") {
            refused("editor.quit", core::json::document::object());
            (void) view.editor.create_entity("Unsaved");
            refused("editor.quit", core::json::object({{"saveChanges", true}}));
            CHECK(context.scene_dirty());
            (void) view.editor.ok("editor.quit", core::json::object({{"discard", true}}));
            CHECK(view.editor.application().is_quit_requested());
        }
        SUBCASE("trusted project switch") {
            const auto other = view.editor.project_directory() / "other";
            editor_test::write_project(other, "Other");
            view.editor.trust_project(other);
            auto args = core::json::object({{"path", other.generic_string()}});
            refused("project.open", args);
            args.set("discard", true);
            (void) view.editor.ok("project.open", args);
            CHECK(view.editor.application().has_pending_project_open());
        }
        SUBCASE("a scene command stays in this project") {
            (void) view.editor.ok("scene.new", core::json::object({{"name", "fresh"}}));
            CHECK_FALSE(panel.close_question(context).empty());
        }
        SUBCASE("matching outside settings no longer block a command") {
            const auto brickOptions = core::json::object({{"generateMips", false}});
            const auto slateOptions = core::json::object({{"filter", "point"}});
            (void) view.editor.ok("asset.import", core::json::object({
              {"source", "brick.png"}, {"options", brickOptions}
            }));
            (void) view.editor.ok("asset.import", core::json::object({
              {"source", "slate.png"}, {"options", slateOptions}
            }));
            (void) view.editor.ok("editor.quit");
            CHECK(view.editor.application().is_quit_requested());
        }
    }

    TEST_CASE("editor_workspace - a deleted file stops asking on close until Undo restores it") {
        import_guard_view view = {};
        auto &panel = view.stage();
        auto &context = view.editor.context();
        (void) view.editor.ok("asset.delete", core::json::object({{"asset", "brick.png"}}));
        CHECK(panel.close_question(context).empty());
        CHECK(panel.apply_progress(context).empty());
        CHECK_FALSE(view.workspace.request_close(context));
        (void) view.editor.ok("history.undo");
        CHECK(panel.close_question(context) == "Import settings of brick.png are not applied");
    }

    TEST_CASE("editor_workspace - Apply on quit skips a deleted file staged before a live one") {
        import_guard_view view = {};
        auto &panel = view.stage();
        auto &context = view.editor.context();
        (void) editor_test::write_tiny_png(view.editor.project_directory() / "assets/slate.png");
        (void) view.editor.ok("asset.import", core::json::object({{"source", "slate.png"}}));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto live = database.find_by_path("assets://slate.png");
        REQUIRE(live.has_value());
        panel.show(*live, true);
        REQUIRE(panel.stage(context, "filter", core::json::init_value("point").to_document()));
        SUBCASE("removed in the editor") {
            (void) view.editor.ok("asset.delete", core::json::object({{"asset", "brick.png"}}));
        }
        SUBCASE("missing outside the editor") {
            CONJURE_REQUIRE_OK(context.filesystem().remove("assets://brick.png"));
            CONJURE_REQUIRE_OK(CONJURE_REQUIRE_NOT_NULL(context.asset_database()).scan());
        }
        REQUIRE(panel.close_question(context) == "Import settings of slate.png are not applied");
        REQUIRE(panel.apply_progress(context) == "Importing slate.png...");
        view.workspace.request_quit(context);
        view.frame();
        view.frame();
        REQUIRE(view.shows("Apply the import settings for assets://slate.png?"));
        view.press("confirm");
        view.frame();
        REQUIRE(view.shows("Importing slate.png..."));
        view.frame();
        CHECK(view.editor.application().is_quit_requested());
        const auto meta = database.read_meta(*live);
        CONJURE_REQUIRE_OK(meta);
        CHECK(meta.value().settings.root()["filter"].as_string() == "point");
    }

    TEST_CASE("editor_workspace - closing the window with Properties hidden asks about waiting imports once") {
        import_guard_view view = {};
        auto &panel = view.stage();
        auto &context = view.editor.context();
        panel.set_open(false);
        REQUIRE(view.workspace.request_close(context));
        CHECK_FALSE(view.workspace.unsaved_prompt_pending());
        CHECK(view.workspace.request_close(context));
        view.answer("cancel");
        CHECK_FALSE(view.workspace.import_question_pending());
        CHECK_FALSE(view.editor.application().is_quit_requested());
        CHECK_FALSE(panel.close_question(context).empty());

        REQUIRE(view.workspace.request_close(context));
        view.answer("alternative");
        CHECK(view.editor.application().is_quit_requested());
        CHECK(panel.close_question(context).empty());
    }

    TEST_CASE("editor_workspace - Escape keeps waiting import settings and Enter applies them before the quit") {
        import_guard_view view = {};
        auto &panel = view.stage();
        auto &context = view.editor.context();
        const auto meta = view.editor.project_directory() / "assets/brick.png.meta";
        const auto original = editor_test::read_text_file(meta);
        view.workspace.request_quit(context);
        view.frame();
        view.frame();
        REQUIRE(view.asked() == "Unsaved Settings");
        bool applies = false;
        SUBCASE("Escape") {
            view.tap(ImGuiKey_Escape);
        }
        SUBCASE("Enter") {
            applies = true;
            view.tap(ImGuiKey_Enter);
            view.frame();
        }
        CHECK_FALSE(view.workspace.import_question_pending());
        CHECK(view.asked().empty());
        CHECK(view.editor.application().is_quit_requested() == applies);
        CHECK(panel.close_question(context).empty() == applies);
        CHECK((editor_test::read_text_file(meta) != original) == applies);
    }

    TEST_CASE("editor_workspace - quit names the draft and both pending imports in one question") {
        import_guard_view view = {};
        auto &properties = view.stage();
        auto &context = view.editor.context();
        const auto root = view.editor.project_directory();
        (void) editor_test::write_tiny_png(root / "assets/slate.png");
        (void) view.editor.ok("asset.import", core::json::object({{"source", "slate.png"}}));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto slate = database.find_by_path("assets://slate.png");
        REQUIRE(slate.has_value());
        properties.show(*slate, true);
        REQUIRE(properties.stage(context, "filter", core::json::init_value("point").to_document()));
        const auto project = root / "project.cnjr";
        const auto original = editor_test::read_text_file(project);
        const auto brickMeta = root / "assets/brick.png.meta";
        const auto slateMeta = root / "assets/slate.png.meta";
        const auto first = editor_test::read_text_file(brickMeta);
        const auto second = editor_test::read_text_file(slateMeta);
        auto &settings = view.stage_layer();
        properties.set_open(false);
        settings.set_open(false);

        view.workspace.request_quit(context);
        REQUIRE(view.workspace.import_question_pending());
        view.frame();
        view.frame();
        CHECK(view.asked() == "Unsaved Settings");
        CHECK(view.shows("Apply changes to Object Layers?"));
        CHECK(view.shows("Import Settings"));
        CHECK(view.shows("assets://brick.png, assets://slate.png"));
        CHECK(view.shows("Apply"));
        CHECK(view.shows("Discard"));
        CHECK(view.shows("Cancel"));
        CHECK_FALSE(view.editor.application().is_quit_requested());
        CHECK(editor_test::read_text_file(project) == original);
        CHECK(editor_test::read_text_file(brickMeta) == first);
        CHECK(editor_test::read_text_file(slateMeta) == second);

        bool saved = false;
        bool cancelled = false;
        SUBCASE("Cancel keeps both drafts") {
            view.press("cancel");
            cancelled = true;
        }
        SUBCASE("Discard leaves all three files alone") {
            view.press("alternative");
        }
        SUBCASE("Apply saves both before quitting") {
            view.press("confirm");
            view.frame();
            REQUIRE(view.asked() == "Applying Settings");
            CHECK(view.shows("Importing brick.png, slate.png..."));
            CHECK(view.uiKit.kit().record().count(kit::widget_kind::PROGRESS) == 1);
            // Nothing can stop the import any more.
            CHECK(view.button("cancel").empty());
            CHECK_FALSE(view.editor.application().is_quit_requested());
            view.frame();
            saved = true;
        }
        CHECK_FALSE(view.workspace.import_question_pending());
        CHECK(view.editor.application().is_quit_requested() == !cancelled);
        CHECK(settings.list_question(context).empty() == !cancelled);
        CHECK(properties.close_question(context).empty() == !cancelled);
        CHECK((editor_test::read_text_file(project) != original) == saved);
        CHECK((editor_test::read_text_file(brickMeta) != first) == saved);
        CHECK((editor_test::read_text_file(slateMeta) != second) == saved);
    }

    TEST_CASE("editor_workspace - Undo in Project Settings keeps the pending import and scene history") {
        import_guard_view view = {};
        auto &properties = view.stage();
        auto &context = view.editor.context();
        (void) view.editor.create_entity("Retain this");
        auto &settings = view.stage_layer();
        REQUIRE(settings.lists_focused());
        REQUIRE(context.undo().can_undo());
        const auto cursor = context.undo().cursor();
        view.undo();
        CHECK(settings.list_question(context).empty());
        CHECK_FALSE(properties.close_question(context).empty());
        CHECK(context.undo().cursor() == cursor);
        CHECK_FALSE(context.undo().can_redo());
    }

    TEST_CASE("editor_workspace - opening another project asks about imports but changing scenes keeps them") {
        import_guard_view view = {};
        auto &panel = view.stage();
        auto &context = view.editor.context();
        const auto other = view.editor.project_directory() / "other";
        editor_test::write_project(other, "Other");
        SUBCASE("already trusted") {
            view.editor.trust_project(other);
            CONJURE_REQUIRE_OK(view.workspace.request_open_project(context, other.generic_string()));
        }
        SUBCASE("Trust and open asks about imports after trust") {
            context.set_trust_prompt_enabled(true);
            CONJURE_REQUIRE_OK(view.workspace.request_open_project(context, other.generic_string()));
            view.frame();
            view.frame();
            REQUIRE(view.asked() == "Trust This Project");
            REQUIRE(view.button("alternative") == "Trust and Open");
            view.press("alternative");
            CHECK_FALSE(context.trust_prompt().has_value());
        }
        view.answer("cancel");
        CHECK_FALSE(view.editor.application().has_pending_project_open());
        view.workspace.request_new_scene(context);
        CHECK_FALSE(view.workspace.import_question_pending());
        CHECK(context.scene_path().empty());
        CHECK_FALSE(panel.close_question(context).empty());
    }

    TEST_CASE("editor_workspace - a client trust request waits for the whole import close question") {
        import_guard_view view = {};
        auto &panel = view.stage();
        auto &context = view.editor.context();
        const auto other = view.editor.project_directory() / "downloaded";
        editor_test::write_project(other, "Downloaded");
        context.set_trust_prompt_enabled(true);
        const auto raiseTrust = [&] {
            const auto args = core::json::object({{"path", other.generic_string()}});
            REQUIRE(view.editor.fail("project.open", args) == protocol_error_code::PROJECT_NOT_TRUSTED);
            REQUIRE(context.trust_prompt().has_value());
        };
        constexpr std::string_view TRUST = "Trust This Project";
        SUBCASE("during the import question") {
            view.workspace.request_quit(context);
            view.frame();
            view.frame();
            raiseTrust();
            view.frame();
            view.frame();
            REQUIRE_FALSE(view.shows(TRUST));
            view.answer("cancel");
        }
        SUBCASE("during Apply before an import that fails") {
            view.editor.log().allow_errors();
            CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://brick.png", "broken image"));
            view.workspace.request_quit(context);
            view.answer("confirm");
            raiseTrust();
            view.frame();
            REQUIRE(view.shows(panel.apply_progress(context)));
            REQUIRE_FALSE(view.shows(TRUST));
            view.frame();
            CHECK_FALSE(view.workspace.import_question_pending());
        }
        SUBCASE("after Discard while the scene question or Save scene as holds the quit") {
            (void) view.editor.ok("scene.new", core::json::object({{"name", "fresh"}}));
            (void) view.editor.create_entity("Keep this");
            view.workspace.request_quit(context);
            view.answer("alternative");
            REQUIRE(view.workspace.unsaved_prompt_pending());
            view.frame();
            view.frame();
            SUBCASE("scene question") {}
            SUBCASE("Save scene as") {
                view.press("confirm");
                REQUIRE(view.workspace.save_as_pending());
                view.frame();
                view.frame();
            }
            raiseTrust();
            view.frame();
            view.frame();
            REQUIRE_FALSE(view.shows(TRUST));
            REQUIRE(view.workspace.unsaved_prompt_pending());
            view.press("cancel");
            CHECK(context.scene_dirty());
        }
        view.frame();
        view.frame();
        REQUIRE(view.shows(TRUST));
        view.press("cancel");
        CHECK_FALSE(context.trust_prompt().has_value());
        CHECK_FALSE(view.editor.application().has_pending_project_open());
        CHECK_FALSE(view.editor.application().is_quit_requested());
        CHECK_FALSE(panel.close_question(context).empty());
    }

    TEST_CASE("editor_workspace - cancelling the scene question keeps the export and the waiting import") {
        import_guard_view view = {};
        auto &panel = view.stage();
        auto &context = view.editor.context();
        (void) view.editor.create_entity("Unsaved");
        const auto running = std::make_shared<bool>(false);
        context.set_export_cancel_flag(running);
        view.workspace.request_quit(context);
        REQUIRE(view.workspace.export_question_pending());
        CONJURE_REQUIRE_OK(view.workspace.resolve_export_question(context, true));
        view.answer("alternative");
        REQUIRE(view.workspace.unsaved_prompt_pending());
        CONJURE_REQUIRE_OK(view.workspace.resolve_unsaved_prompt(context, unsaved_choice::CANCEL));
        CHECK_FALSE(view.editor.application().is_quit_requested());
        CHECK_FALSE(*running);
        CHECK(context.scene_dirty());
        CHECK_FALSE(panel.close_question(context).empty());
    }

    TEST_CASE("editor_workspace - Apply names the file before import and quits only on success") {
        import_guard_view view = {};
        auto &panel = view.stage();
        auto &context = view.editor.context();
        const auto meta = view.editor.project_directory() / "assets/brick.png.meta";
        const auto original = editor_test::read_text_file(meta);
        const std::string progress = panel.apply_progress(context);
        REQUIRE(progress.find("brick.png") != std::string::npos);
        bool broken = false;
        SUBCASE("the file imports") {}
        SUBCASE("the file fails") {
            broken = true;
            view.editor.log().allow_errors();
            CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://brick.png", "broken image"));
        }
        view.workspace.request_quit(context);
        view.answer("confirm");
        view.frame();
        REQUIRE(view.shows(progress));
        CHECK_FALSE(view.editor.application().is_quit_requested());
        CHECK(editor_test::read_text_file(meta) == original);
        view.frame();
        CHECK_FALSE(view.workspace.import_question_pending());
        CHECK(view.editor.application().is_quit_requested() == !broken);
        CHECK(panel.close_question(context).empty() == !broken);
        CHECK((editor_test::read_text_file(meta) == original) == broken);
    }

    TEST_CASE("editor_workspace - Ctrl+Z in Properties takes back its waiting change before scene undo") {
        import_guard_view view = {};
        auto &panel = view.stage();
        auto &context = view.editor.context();
        (void) view.editor.create_entity("Still here");
        REQUIRE(view.workspace.show_panel(asset_properties_panel::REGISTRY_NAME));
        for (int frame = 0; frame < 5; ++frame) {
            view.frame();
        }
        REQUIRE_FALSE(panel.close_question(context).empty());
        REQUIRE(context.undo().can_undo());
        view.undo();
        CHECK(panel.close_question(context).empty());
        CHECK_FALSE(context.undo().can_redo());
        view.undo();
        CHECK(context.undo().can_redo());
    }
}
