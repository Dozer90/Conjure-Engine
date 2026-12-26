#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "editor_test_support.h"

#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/json/document.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/asset_properties_panel.h"

#include <array>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    struct properties_view {
        editor_test::headless_editor editor{editor_test::one_worker_options()};
        imgui_frame_scope scope{editor_ui_test::display_size()};
        editor_test::ui_kit uiKit{};
        asset_properties_panel panel{};

        assets::asset_id add(std::string_view name) {
            const auto path = editor.project_directory() / "assets" / name;
            if (name.ends_with(".wav")) {
                (void) editor_test::write_silent_wav(path, 0.1);
            } else {
                (void) editor_test::write_tiny_png(path);
            }
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
            const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto id = database.find_by_path("assets://" + std::string(name));
            REQUIRE(id.has_value());
            return *id;
        }

        void frame() {
            editor_ui_test::draw_kit_panel(editor, panel, scope);
        }

        bool shows(std::string_view text) {
            const kit::frame_record &record = uiKit.kit().record();
            for (const kit::record_item &item : record.items()) {
                if (record.text_of(item) == text) {
                    return true;
                }
            }
            return false;
        }

        void wait_for(std::string_view text) {
            REQUIRE(editor_test::step_until([&] { frame(); }, [&] { return shows(text); }));
        }
    };
}

TEST_SUITE("editor/ui/panels/asset_properties_panel") {
    TEST_CASE("asset_properties_panel - a single click follows only while open and unlocked") {
        properties_view view = {};
        const auto first = view.add("first.png");
        const auto second = view.add("brick.png");
        view.frame();
        CHECK(view.shows("Choose a file in Assets to see its properties"));
        view.panel.set_open(false);
        view.panel.show(first, false);
        CHECK(view.panel.shown().is_null());
        view.panel.set_open(true);
        view.panel.show(first, false);
        view.wait_for("first.png");
        CHECK(view.uiKit.kit().icons().contains("asset_properties.lock"));
        const auto &lock = CONJURE_REQUIRE_NOT_NULL(view.uiKit.kit().record().find("keep_file"));
        editor_ui_test::draw_kit_panel(view.editor, view.panel, view.scope, lock.id);
        REQUIRE(view.panel.locked());
        view.panel.show(second, false);
        CHECK(view.panel.shown() == first);
        view.panel.show(second, true);
        CHECK(view.panel.shown() == second);
        view.panel.show(first, false);
        CHECK(view.panel.shown() == second);
        view.wait_for("2 x 2");
    }

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    TEST_CASE("asset_properties_panel - cooked facts come from the selected file and settings are passive text") {
        properties_view view = {};
        const auto sound = view.add("bell.wav");
        const auto picture = view.add("brick.png");
        view.panel.show(picture, true);
        view.frame();
        view.panel.show(sound, true);
        view.wait_for("8,000 Hz");
        CHECK(view.shows("0:00.1"));
        CHECK(view.shows("As in the file"));
        CHECK(view.shows("Automatic (sound)"));
        CHECK(view.shows("Automatic (in memory)"));
        CHECK_FALSE(view.shows("2 x 2"));
        CHECK(view.shows(sound.to_string()));
        const auto &record = view.uiKit.kit().record();
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::LABEL || item.kind == kit::widget_kind::PROPERTY_ROW) {
                CHECK_FALSE(item.has(kit::item_state_flags::INTERACTIVE));
                CHECK_FALSE(item.has(kit::item_state_flags::FOCUSED));
            }
            CHECK(item.kind != kit::widget_kind::CHECKBOX);
        }
    }

#endif

    TEST_CASE("asset_properties_panel - a failed import explains itself until the next successful import") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.wait_for("2 x 2");
        auto &database = CONJURE_REQUIRE_NOT_NULL(view.editor.context().asset_database());
        view.editor.log().allow_errors();
        CONJURE_REQUIRE_OK(view.editor.context().filesystem().write_text_file("assets://brick.png", "bad image"));
        const auto &jobs = view.editor.context().engine_context().jobs;
        CONJURE_REQUIRE_OK(database.import(std::array{id}, CONJURE_REQUIRE_NOT_NULL(jobs)));
        const std::string failure = database.last_import(id).failure;
        REQUIRE_FALSE(failure.empty());
        view.frame();
        CHECK(view.shows("The last import failed"));
        CHECK(view.shows("last good import"));
        CHECK(view.shows("Your scenes keep the version that worked last."));
        std::string message = {};
        const auto &record = view.uiKit.kit().record();
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::LABEL) {
                message += std::string(record.text_of(item)) + " ";
            }
        }
        CHECK(message.find(failure) != std::string::npos);
        (void) editor_test::write_tiny_png(view.editor.project_directory() / "assets" / "brick.png");
        CONJURE_REQUIRE_OK(database.import(std::array{id}, CONJURE_REQUIRE_NOT_NULL(jobs)));
        view.frame();
        CHECK_FALSE(view.shows("The last import failed"));
        CHECK_FALSE(view.shows(failure));
    }
}
