#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/clock.h"
#include "conjure/core/json/document.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/play_controller.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// background_imports.h (code sweep F732): what the start of a windowed editor puts off is imported between its frames,
// and what needs it at once waits, with a dialog only when it takes long. The cases put imports off themselves, as a
// windowed start does, in a headless editor with one worker, whose batches are of two sources.

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::string_view WAIT_TITLE = "Importing assets before Play";

    [[nodiscard]] assets::asset_id id_of(editor_test::headless_editor &editor, std::string_view name) {
        const std::optional<assets::asset_id> id =
          editor.context().asset_database()->find_by_path(std::format("assets://{}", name));
        REQUIRE(id.has_value());
        return *id;
    }

    [[nodiscard]] bool waits(editor_test::headless_editor &editor, std::string_view name) {
        return editor.context().asset_database()->is_import_deferred(id_of(editor, name));
    }

    /// <summary>
    /// The fractions of the progress events about the imports, in the order they came.
    /// </summary>
    [[nodiscard]] std::vector<f32> told_fractions(const editor_test::headless_editor &editor) {
        std::vector<f32> fractions = {};
        for (const protocol_event &event : editor.events()) {
            if (event.name == "progress" && event.data.root()["operation"].as_string("") == "assets.import") {
                fractions.push_back(event.data.root()["fraction"].as_f32(-1.0f));
            }
        }
        return fractions;
    }
}

TEST_SUITE("editor/background_imports") {
    TEST_CASE("background_imports - a frame imports one batch at least, and tells the clients how far it is") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        background_imports &imports = editor.context().imports();
        CHECK_FALSE(imports.running());
        editor_test::put_off_pictures(editor, 4);
        editor.clear_events();
        CHECK(imports.running());
        CHECK(imports.progress().total == 4);
        SUBCASE("no time is left after the first batch") {
            imports.set_clock(&busy);
            editor.pump(1);
            CHECK(imports.progress().remaining == 2);
            CHECK(told_fractions(editor) == std::vector<f32>{0.5f});
            editor.pump(1);
            CHECK(told_fractions(editor) == std::vector<f32>{0.5f, 1.0f});
            imports.set_clock(nullptr);
        }
        SUBCASE("time is left for all of them") {
            const core::manual_clock still = {};
            imports.set_clock(&still);
            editor.pump(1);
            CHECK(told_fractions(editor) == std::vector<f32>{1.0f});
            imports.set_clock(nullptr);
        }
        CHECK_FALSE(imports.running());
        CHECK(imports.progress().remaining == 0);
        // Nothing more is said once the list is done.
        editor.clear_events();
        editor.pump(3);
        CHECK(told_fractions(editor).empty());
    }

    TEST_CASE("background_imports - a frame works a few milliseconds, and longer while an action waits") {
        // About 20 ms go by between two looks at the clock.
        const editor_test::busy_clock clock(0.021);
        editor_test::headless_editor editor(editor_test::one_worker_options());
        background_imports &imports = editor.context().imports();
        editor_test::put_off_pictures(editor, 16);
        imports.set_clock(&clock);
        SUBCASE("without one: a batch has used the time up") {
            editor.pump(1);
            CHECK(imports.progress().remaining == 14);
        }
        SUBCASE("with one: as many batches as fit in its time") {
            REQUIRE(imports.wait_for(std::string(WAIT_TITLE), {}, []() {}));
            editor.pump(1);
            CHECK(imports.progress().remaining == 6);
        }
        imports.set_clock(nullptr);
    }

    TEST_CASE("background_imports - a source that fails leaves the list, and the others follow") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        editor.log().allow_errors();
        std::ofstream(editor.project_directory() / "assets" / "broken.png") << "no picture";
        editor_test::put_off_pictures(editor, 3);
        REQUIRE(editor.context().imports().progress().total == 4);
        CHECK(editor_test::pump_until(editor, [&editor]() {
            return !editor.context().imports().running();
        }));
        CHECK_FALSE(editor.context().asset_database()->type_of(id_of(editor, "broken.png")).has_value());
        CHECK(editor.context().asset_database()->type_of(id_of(editor, "picture_2.png")).has_value());
    }

    TEST_CASE("background_imports - what an action needs is imported first, and without a dialog while it is little") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        background_imports &imports = editor.context().imports();
        editor_test::put_off_pictures(editor, 7);
        imports.set_clock(&busy);
        const assets::asset_id needed = id_of(editor, "picture_6.png");
        CHECK(imports.needs_imports(needed));
        u32 carriedOut = 0;
        REQUIRE(imports.wait_for(std::string(WAIT_TITLE), needed, [&]() {
            ++carriedOut;
            CHECK_FALSE(imports.has_waiting_action());
            CHECK_FALSE(waits(editor, "picture_6.png"));
        }));
        CHECK(imports.has_waiting_action());
        // One at a time: the second is refused and changes nothing.
        CHECK_FALSE(imports.wait_for("Another", {}, [&]() { carriedOut += 100; }));
        CHECK(carriedOut == 0);
        editor.pump(1);
        CHECK(carriedOut == 1);
        CHECK_FALSE(imports.shown_wait().has_value());
        CHECK(imports.progress().remaining == 6);
        editor.pump(5);
        CHECK(carriedOut == 1);
        CHECK_FALSE(imports.running());
        imports.set_clock(nullptr);
    }

    TEST_CASE("background_imports - an action that needs many shows how far they are, and Cancel drops it") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        background_imports &imports = editor.context().imports();
        editor_test::put_off_pictures(editor, 8);
        imports.set_clock(&busy);
        bool isCarriedOut = false;
        REQUIRE(imports.wait_for(std::string(WAIT_TITLE), {}, [&]() { isCarriedOut = true; }));
        editor.pump(1);
        const std::optional<import_wait_status> shown = imports.shown_wait();
        REQUIRE(shown.has_value());
        CHECK(shown->title == WAIT_TITLE);
        CHECK(shown->done == 2);
        CHECK(shown->total == 8);
        SUBCASE("it is carried out once they are there") {
            editor.pump(2);
            CHECK_FALSE(isCarriedOut);
            CHECK(imports.shown_wait().has_value());
            editor.pump(1);
            CHECK(isCarriedOut);
        }
        SUBCASE("cancelled, it does not happen, and the imports go on") {
            imports.cancel_wait();
            CHECK_FALSE(imports.shown_wait().has_value());
            CHECK(imports.running());
            editor.pump(4);
            CHECK_FALSE(isCarriedOut);
        }
        SUBCASE("an engine that goes away takes it along") {
            imports.attach(nullptr, nullptr);
            editor.pump(4);
            CHECK_FALSE(isCarriedOut);
            CHECK(editor.context().asset_database()->deferred_imports().remaining == 6);
        }
        imports.set_clock(nullptr);
    }

    TEST_CASE("background_imports - a large source is named on screen before it holds the window up") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        background_imports &imports = editor.context().imports();
        editor_test::write_large_png(editor.project_directory() / "assets" / "maps" / "city.png");
        editor_test::put_off_pictures(editor, 0);
        REQUIRE(imports.progress().total == 1);
        imports.set_clock(&busy);
        const auto check_named_then_imported = [&]() {
            for (u32 frame = 0; frame < background_imports::NAMED_TICKS; ++frame) {
                editor.pump(1);
                CHECK(imports.large_source() == "city.png (16 MB)");
                CHECK(imports.running());
            }
            editor.pump(1);
            CHECK(imports.large_source().empty());
            CHECK_FALSE(imports.running());
        };
        SUBCASE("in its turn") {
            check_named_then_imported();
        }
        SUBCASE("needed now, with a dialog for it alone") {
            bool isCarriedOut = false;
            REQUIRE(imports.wait_for(std::string(WAIT_TITLE), id_of(editor, "maps/city.png"), [&]() {
                isCarriedOut = true;
            }));
            editor.pump(1);
            REQUIRE(imports.shown_wait().has_value());
            CHECK(imports.shown_wait()->total == 1);
            CHECK(imports.large_source() == "city.png (16 MB)");
            CHECK_FALSE(isCarriedOut);
            editor.pump(background_imports::NAMED_TICKS);
            CHECK(isCarriedOut);
        }
        imports.set_clock(nullptr);
    }

    TEST_CASE("play.start - is BUSY while imports are put off, since a script may load any asset") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        editor.context().imports().set_clock(&busy);
        editor_test::put_off_pictures(editor, 4);
        CHECK(editor.fail("play.start") == protocol_error_code::BUSY);
        CHECK(editor.context().play().is_editing());
        editor.pump(2);
        (void) editor.ok("play.start");
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("asset.delete - of an asset that waits for its import takes it off the list, and undo brings it back") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        background_imports &imports = editor.context().imports();
        editor_test::put_off_pictures(editor, 4);
        imports.set_clock(&busy);
        const assets::asset_id deleted = id_of(editor, "picture_3.png");
        (void) editor.ok("asset.delete", core::json::object({{"asset", deleted.to_string()}}));
        CHECK_FALSE(editor.context().asset_database()->is_import_deferred(deleted));
        (void) editor.ok("history.undo");
        CHECK(editor_test::pump_until(editor, [&]() {
            return !imports.running();
        }));
        CHECK(editor.context().asset_database()->type_of(deleted).has_value());
        imports.set_clock(nullptr);
    }
}
