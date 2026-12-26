#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/json/document.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/asset_properties_panel.h"
#include "conjure/editor/undo_stack.h"

#include <algorithm>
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

        void activate(std::string_view key) {
            const auto &item = CONJURE_REQUIRE_NOT_NULL(uiKit.kit().record().find(key));
            editor_ui_test::draw_kit_panel(editor, panel, scope, item.id);
        }

        void change(std::string_view key, const core::json::init_value &value) {
            REQUIRE(panel.stage(editor.context(), key, value.to_document()));
        }

        std::string meta() {
            return editor_test::read_text_file(editor.project_directory() / "assets/brick.png.meta");
        }

        void wait_for(std::string_view text) {
            frame();
            REQUIRE(editor_test::step_until([&] { frame(); }, [&] { return shows(text); }));
        }

        void check_notice(std::string_view part, kit::colour_token colour) {
            const auto &record = uiKit.kit().record();
            const auto head = CONJURE_REQUIRE_NOT_NULL(record.find("asset_head")).bounds;
            const auto pad = uiKit.kit().tokens().px(kit::metric::PAD_CONTROL);
            const auto line = std::ranges::find_if(record.items(), [&](const kit::record_item &item) {
                return item.kind == kit::widget_kind::LABEL &&
                  record.text_of(item).find(part) != std::string_view::npos;
            });
            REQUIRE(line != record.items().end());
            CHECK(line->text == colour);
            CHECK(line->bounds.min.x == doctest::Approx(head.min.x + pad));
            CHECK(line->bounds.max.x <= head.max.x - pad);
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
    TEST_CASE("asset_properties_panel - Automatic waits for a matching import before naming storage or greying rows") {
        properties_view view = {};
        const auto id = view.add("bell.wav");
        bool forced = false;
        SUBCASE("the last import explicitly streamed a short clip") {
            forced = true;
        }
        SUBCASE("a waiting Stream over changes what Automatic would choose") {}
        const auto options = forced ? core::json::object({{"storage", "streamed"}}) :
          core::json::object({{"streamThresholdSeconds", 0.0}});
        (void) view.editor.ok("asset.import", core::json::object({{"source", "bell.wav"}, {"options", options}}));
        view.panel.show(id, true);
        view.wait_for("8,000 Hz");
        REQUIRE(view.shows("Automatic (music)"));
        REQUIRE(view.shows(forced ? "Streamed" : "Automatic (streamed)"));
        if (forced) {
            view.change("storage", "auto");
        } else {
            view.change("streamThresholdSeconds", 600.0);
        }
        view.frame();
        CHECK(view.shows("Automatic"));
        CHECK_FALSE(view.shows("Automatic (streamed)"));
        CHECK_FALSE(view.shows("Automatic (music)"));
        const auto &record = view.uiKit.kit().record();
        for (const auto key : {"forceMono_value", "sampleRate_value", "normalize_value"}) {
            const auto &control = CONJURE_REQUIRE_NOT_NULL(record.find(key));
            CHECK_FALSE(control.has(kit::item_state_flags::DISABLED));
        }
        view.activate("revert_import");
        view.frame();
        CHECK(view.shows("Automatic (music)"));
        CHECK(view.shows(forced ? "Streamed" : "Automatic (streamed)"));
    }

    TEST_CASE("asset_properties_panel - a greyed row still lets a person reset a waiting change") {
        properties_view view = {};
        const auto id = view.add("bell.wav");
        const auto options = core::json::object({{"streamThresholdSeconds", nullptr}});
        (void) view.editor.ok("asset.import", core::json::object({{"source", "bell.wav"}, {"options", options}}));
        view.panel.show(id, true);
        view.wait_for("8,000 Hz");
        view.change("streamThresholdSeconds", 120.0);
        view.change("storage", "streamed");
        view.frame();
        REQUIRE(view.shows("2 changes"));
        const auto &record = view.uiKit.kit().record();
        const auto &row = CONJURE_REQUIRE_NOT_NULL(record.find("streamThresholdSeconds"));
        REQUIRE(row.has(kit::item_state_flags::DISABLED));
        const auto point = math::vec2(row.bounds.min.x + 30.0f, row.bounds.centre().y);
        editor_ui_test::right_click_row(point, [&view] { view.frame(); });
        for (const auto key : {"copy", "default"}) {
            const auto &item = CONJURE_REQUIRE_NOT_NULL(record.find(key));
            CHECK_FALSE(item.has(kit::item_state_flags::DISABLED));
        }
        view.activate("default");
        view.wait_for("1 change");
        CHECK(view.shows("Streamed"));
    }

    TEST_CASE("asset_properties_panel - wrapped import warnings leave space at the panel edges") {
        properties_view view = {};
        const auto id = view.add("bell.wav");
        const auto options = core::json::object({{"storage", "streamed"}, {"forceMono", true}});
        (void) view.editor.ok("asset.import", core::json::object({{"source", "bell.wav"}, {"options", options}}));
        view.panel.show(id, true);
        view.wait_for("8,000 Hz");
        view.check_notice("forceMono", kit::colour_token::WARNING);
    }

    TEST_CASE("asset_properties_panel - Stream over keeps its finite edit when given infinity") {
        properties_view view = {};
        view.panel.show(view.add("clip.wav"), true);
        view.wait_for("8,000 Hz");
        const auto enter = [&view](const char *text) {
            const auto &record = view.uiKit.kit().record();
            const auto item = std::ranges::find(
              record.items(), kit::widget_kind::NUMBER_FIELD, &kit::record_item::kind
            );
            REQUIRE(item != record.items().end());
            const auto point = item->bounds.centre();
            for (const bool down : {false, false, true, false}) {
                view.scope.set_mouse(point, down);
                view.frame();
            }
            kit_test::type_text(text);
            view.frame();
            kit_test::key(ImGuiKey_Enter, true);
            view.frame();
            kit_test::key(ImGuiKey_Enter, false);
            view.frame();
        };
        enter("3.5");
        CHECK(view.shows("1 change"));
        enter("inf");
        REQUIRE(view.shows("1 change"));
        REQUIRE(view.panel.apply_all(view.editor.context()));
        const auto file = view.editor.project_directory() / "assets/clip.wav.meta";
        const auto meta = assets::parse_asset_meta(editor_test::read_text_file(file));
        CONJURE_REQUIRE_OK(meta);
        CHECK(meta.value().settings.root()["streamThresholdSeconds"].as_f64() == doctest::Approx(3.5));
    }

    TEST_CASE("asset_properties_panel - cooked facts and automatic sound settings follow the selected file") {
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
        const auto disabled = [&view](kit::widget_kind kind) {
            const auto &record = view.uiKit.kit().record();
            return std::ranges::count_if(record.items(), [kind](const kit::record_item &item) {
                return item.kind == kind && item.has(kit::item_state_flags::DISABLED);
            });
        };
        CHECK(disabled(kit::widget_kind::CHECKBOX) == 0);
        CHECK(disabled(kit::widget_kind::NUMBER_FIELD) == 0);
        view.change("storage", "streamed");
        view.frame();
        CHECK(disabled(kit::widget_kind::CHECKBOX) == 2);
        CHECK(disabled(kit::widget_kind::PROPERTY_ROW) == 4);
        CHECK(disabled(kit::widget_kind::DROPDOWN) == 1);
        CHECK(disabled(kit::widget_kind::NUMBER_FIELD) == 1);
        view.change("storage", "pcm");
        view.frame();
        CHECK(disabled(kit::widget_kind::CHECKBOX) == 0);
        CHECK(disabled(kit::widget_kind::DROPDOWN) == 0);
        CHECK(disabled(kit::widget_kind::NUMBER_FIELD) == 1);
    }

#endif

    TEST_CASE("asset_properties_panel - a deferred import leaves space at the panel edges") {
        properties_view view = {};
        editor_test::put_off_pictures(view.editor, 1);
        const auto &database = CONJURE_REQUIRE_NOT_NULL(view.editor.context().asset_database());
        const auto id = database.find_by_path("assets://picture_0.png");
        REQUIRE(id.has_value());
        view.panel.show(*id, true);
        view.wait_for("Waiting to import");
        view.check_notice("Waiting to import", kit::colour_token::MUTED);
    }

    TEST_CASE("asset_properties_panel - the fold and label width key is shared but value controls belong to a file") {
        properties_view view = {};
        const auto first = view.add("brick.png");
        const auto other = view.add("slate.png");
        view.panel.show(first, true);
        view.wait_for("2 x 2");
        const auto &record = view.uiKit.kit().record();
        const auto fold = CONJURE_REQUIRE_NOT_NULL(record.find("settings")).id;
        const auto control = CONJURE_REQUIRE_NOT_NULL(record.find("generateMips_value")).id;
        view.panel.show(other, true);
        view.wait_for("2 x 2");
        const auto nextFold = CONJURE_REQUIRE_NOT_NULL(record.find("settings")).id;
        const auto nextControl = CONJURE_REQUIRE_NOT_NULL(record.find("generateMips_value")).id;
        CHECK(nextFold == fold);
        CHECK(nextControl != control);
    }

    TEST_CASE("asset_properties_panel - the change bar and tooltip explain the waiting edit") {
        properties_view view = {};
        view.panel.show(view.add("brick.png"), true);
        view.wait_for("2 x 2");
        std::string_view key = "generateMips";
        std::string_view hint = "Not applied yet. It was on.";
        SUBCASE("a switch") {
            view.change(key, false);
        }
        SUBCASE("a switch that was off") {
            view.change(key, false);
            REQUIRE(view.panel.apply_all(view.editor.context()));
            view.wait_for("2 x 2");
            view.change(key, true);
            hint = "Not applied yet. It was off.";
        }
        SUBCASE("a choice") {
            key = "colourSpace";
            hint = "Not applied yet. It was sRGB.";
            view.change(key, "linear");
        }
        view.frame();
        const auto &record = view.uiKit.kit().record();
        const auto &bar = CONJURE_REQUIRE_NOT_NULL(record.find("bar_line"));
        CHECK(bar.fill == kit::colour_token::HEAD);
        CHECK(bar.line == kit::colour_token::LINE2);
        const auto &apply = CONJURE_REQUIRE_NOT_NULL(record.find("apply_import"));
        CHECK(bar.bounds.height() > apply.bounds.height());
        CHECK(std::ranges::any_of(record.items(), [&](const auto &item) {
            return record.text_of(item) == "1 change" && item.text == kit::colour_token::BODY_TEXT;
        }));
        const auto row = CONJURE_REQUIRE_NOT_NULL(record.find(key)).bounds;
        view.scope.set_mouse(math::vec2(row.min.x + 30.0f, row.centre().y), false);
        for (int frame = 0; frame < 40; ++frame) {
            view.frame();
        }
        CHECK(std::ranges::any_of(record.items(), [&](const auto &item) {
            return item.kind == kit::widget_kind::LABEL && record.text_of(item).ends_with(hint);
        }));
    }

    TEST_CASE("asset_properties_panel - Apply imports two waiting rows once and undo restores the sidecar") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.wait_for("2 x 2");
        REQUIRE_FALSE(view.shows("Apply"));
        const auto before = view.meta();
        auto &context = view.editor.context();
        (void) view.editor.ok("history.clear");
        view.editor.clear_events();
        view.activate("generateMips_value");
        view.frame();
        CHECK(view.shows("1 change"));
        view.change("filter", "point");
        view.frame();
        CHECK(view.shows("2 changes"));
        const auto &record = view.uiKit.kit().record();
        CHECK(std::ranges::count_if(record.items(), [](const auto &item) {
            return item.kind == kit::widget_kind::DOT && item.fill == kit::colour_token::ACCENT;
        }) == 2);
        CHECK(view.meta() == before);
        CHECK(context.undo().size() == 0);
        CHECK_FALSE(view.editor.saw_event("asset.imported"));
        view.activate("apply_import");
        CHECK(view.panel.undo_focused(context));
        view.frame();
        REQUIRE(view.shows("Importing brick.png..."));
        CHECK(view.meta() == before);
        view.frame();
        auto meta = assets::parse_asset_meta(view.meta());
        CONJURE_REQUIRE_OK(meta);
        CHECK_FALSE(meta.value().settings.root()["generateMips"].as_bool(true));
        CHECK(meta.value().settings.root()["filter"].as_string() == "point");
        CHECK(view.panel.close_question(context).empty());
        CHECK(std::ranges::count_if(view.editor.events(), [](const auto &event) {
            return event.name == "asset.imported";
        }) == 1);
        REQUIRE(context.undo().size() == 1);
        CHECK(context.undo().entries().back()->label == "Change import settings of 'brick.png'");
        (void) view.editor.ok("history.undo");
        CHECK(view.meta() == before);
    }

    TEST_CASE("asset_properties_panel - Use default removes the member only when applied") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        const auto patch = core::json::object({{"generateMips", false}});
        (void) view.editor.ok("asset.import", core::json::object({{"source", "brick.png"}, {"options", patch}}));
        const auto before = view.meta();
        view.panel.show(id, true);
        view.wait_for("2 x 2");
        const auto &record = view.uiKit.kit().record();
        const auto at = CONJURE_REQUIRE_NOT_NULL(record.find("generateMips_value")).bounds.centre();
        editor_ui_test::right_click_row(at, [&view] { view.frame(); });
        CHECK(view.shows("Copy setting name"));
        REQUIRE(view.shows("Use default"));
        view.activate("default");
        view.wait_for("1 change");
        CHECK(view.meta() == before);
        REQUIRE(view.panel.apply_all(view.editor.context()));
        const auto meta = assets::parse_asset_meta(view.meta());
        CONJURE_REQUIRE_OK(meta);
        CHECK_FALSE(meta.value().settings.root().contains("generateMips"));
        (void) view.editor.ok("history.undo");
        CHECK(view.meta() == before);
    }

    TEST_CASE("asset_properties_panel - a deletion between Apply and progress needs a fresh click after Undo") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.change("generateMips", false);
        view.wait_for("1 change");
        auto &context = view.editor.context();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto deleteFile = [&] {
            (void) view.editor.ok("asset.delete", core::json::object({{"asset", "brick.png"}}));
            REQUIRE_FALSE(database.contains(id));
        };
        std::string restored = {};
        const auto restore = [&] {
            (void) view.editor.ok("history.undo");
            REQUIRE(database.find_by_path("assets://brick.png") == id);
            // Undo reimports the restored file. Only a second import would come from the old Apply.
            restored = view.meta();
            view.editor.clear_events();
        };
        // The workspace can dispatch menu commands between the panel update and draw.
        const auto draw = [&] {
            view.scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                view.panel.draw(context);
            }
            view.scope.end_frame();
        };
        view.activate("apply_import");
        SUBCASE("absent at update and restored before draw") {
            deleteFile();
            view.panel.update(context);
            restore();
            draw();
            CHECK_FALSE(view.shows("Importing brick.png..."));
            CHECK(view.shows("1 change"));
        }
        SUBCASE("deleted after update and restored after draw") {
            view.panel.update(context);
            deleteFile();
            draw();
            CHECK(view.shows("Choose a file in Assets to see its properties"));
            CHECK(view.uiKit.kit().record().find("bar_line") == nullptr);
            restore();
        }
        for (int frame = 0; frame < 2; ++frame) {
            view.frame();
            CHECK_FALSE(view.shows("Importing brick.png..."));
            CHECK_FALSE(view.editor.saw_event("asset.imported"));
            CHECK(view.meta() == restored);
            CHECK(view.shows("1 change"));
        }
        REQUIRE(view.panel.close_question(context) == "Import settings of brick.png are not applied");
        view.activate("apply_import");
        view.frame();
        REQUIRE(view.shows("Importing brick.png..."));
        view.frame();
        CHECK(view.editor.saw_event("asset.imported"));
        const auto meta = assets::parse_asset_meta(view.meta());
        CONJURE_REQUIRE_OK(meta);
        CHECK_FALSE(meta.value().settings.root()["generateMips"].as_bool(true));
        CHECK(view.panel.close_question(context).empty());
    }

    TEST_CASE("asset_properties_panel - a vanished source cancels the queued Apply and keeps its edit") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.change("generateMips", false);
        view.wait_for("1 change");
        auto &context = view.editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto before = view.meta();
        view.activate("apply_import");
        SUBCASE("gone before the progress frame") {}
        SUBCASE("gone after announcing the import") {
            view.frame();
            REQUIRE(view.shows("Importing brick.png..."));
        }
        CONJURE_REQUIRE_OK(context.filesystem().remove("assets://brick.png"));
        CONJURE_REQUIRE_OK(database.mark_source_missing(id));
        view.editor.clear_events();
        view.frame();
        CHECK_FALSE(view.shows("Importing brick.png..."));
        CHECK_FALSE(view.shows("1 change"));
        CHECK_FALSE(view.shows("The last import failed"));
        CHECK_FALSE(view.panel.undo_focused(context, true));
        (void) editor_test::write_tiny_png(view.editor.project_directory() / "assets/brick.png");
        CONJURE_REQUIRE_OK(database.mark_source_present(id));
        view.frame();
        view.frame();
        CHECK_FALSE(view.editor.saw_event("asset.imported"));
        CHECK(view.meta() == before);
        CHECK(view.shows("1 change"));
        CHECK(view.panel.close_question(context) == "Import settings of brick.png are not applied");
    }

    TEST_CASE("asset_properties_panel - hiding before the progress frame leaves the change for a fresh Apply") {
        properties_view view = {};
        view.panel.show(view.add("brick.png"), true);
        view.change("generateMips", false);
        view.wait_for("1 change");
        const auto before = view.meta();
        view.activate("apply_import");
        view.panel.set_open(false);
        view.frame();
        view.panel.set_open(true);
        view.frame();
        view.frame();
        CHECK(view.meta() == before);
        CHECK(view.shows("1 change"));
        view.change("generateMips", true);
        CHECK(view.panel.close_question(view.editor.context()).empty());
    }

    TEST_CASE("asset_properties_panel - only Revert or matching outside changes clear a file's waiting rows") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        const auto second = view.add("slate.png");
        auto &context = view.editor.context();
        view.panel.show(id, true);
        view.change("wrap", "mirror");
        view.change("generateMips", false);
        view.panel.show(second, true);
        view.change("filter", "point");
        CHECK(view.panel.close_question(context) == "Import settings of brick.png and 1 more file are not applied");
        view.panel.show(id, true);
        view.wait_for("2 changes");
        const auto options = core::json::object({{"wrap", "mirror"}, {"filter", "point"}});
        (void) view.editor.ok("asset.import", core::json::object({{"source", "brick.png"}, {"options", options}}));
        view.wait_for("1 change");
        CHECK(view.shows("Point"));
        const auto before = view.meta();
        view.activate("revert_import");
        view.frame();
        CHECK_FALSE(view.shows("Revert"));
        CHECK(view.meta() == before);
        CHECK(view.panel.close_question(context) == "Import settings of slate.png are not applied");
        view.panel.show(second, true);
        view.wait_for("1 change");
        view.change("filter", "linear");
        CHECK(view.panel.close_question(context).empty());
    }

    TEST_CASE("asset_properties_panel - a failed Apply keeps the current file's pending changes and exact bytes") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.change("filter", "point");
        auto &context = view.editor.context();
        const auto before = view.meta();
        view.editor.log().allow_errors();
        CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://brick.png", "bad image"));
        CHECK_FALSE(view.panel.apply_all(context));
        CHECK(view.meta() == before);
        CHECK_FALSE(view.panel.close_question(context).empty());
        view.wait_for("The last import failed");
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto error = database.last_import(id).failure;
        REQUIRE_FALSE(error.empty());
        const auto &record = view.uiKit.kit().record();
        std::string words = {};
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::LABEL) {
                words += std::string(record.text_of(item)) + " ";
            }
        }
        CHECK(words.find(error) != std::string::npos);
        CHECK(view.shows("1 change"));
        (void) editor_test::write_tiny_png(view.editor.project_directory() / "assets/brick.png");
        SUBCASE("the next import succeeds outside the panel") {
            (void) view.editor.ok("asset.reimport", core::json::object({{"asset", id.to_string()}}));
            view.frame();
            CHECK_FALSE(view.shows("The last import failed"));
            CHECK_FALSE(view.panel.close_question(context).empty());
        }
        SUBCASE("the next import is Apply") {}
        REQUIRE(view.panel.apply_all(context));
        view.wait_for("Point");
        CHECK_FALSE(view.shows("The last import failed"));
        CHECK(view.panel.close_question(context).empty());
    }

    TEST_CASE("asset_properties_panel - Play leaves changes waiting and an Apply survives Stop as one entry") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.change("generateMips", false);
        auto &context = view.editor.context();
        const auto before = view.meta();
        (void) view.editor.ok("history.clear");
        (void) view.editor.ok("play.start");
        CHECK(view.meta() == before);
        REQUIRE_FALSE(view.panel.close_question(context).empty());
        REQUIRE(view.panel.apply_all(context));
        const auto applied = view.meta();
        CHECK(applied != before);
        CHECK(context.undo().size() == 0);
        CHECK(view.editor.ok("play.stop").root()["fileChanges"].as_u64() == 1);
        CHECK(view.meta() == applied);
        REQUIRE(context.undo().size() == 1);
        (void) view.editor.ok("history.undo");
        CHECK(view.meta() == before);
    }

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
