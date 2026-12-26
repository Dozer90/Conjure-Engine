#include "conjure/testing/doctest.h"

#include "editor/ui/panels/import_changes.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"

#include <vector>

using namespace conjure;
using namespace conjure::editor::ui;

namespace {
    constexpr assets::asset_id SONG(1, 1);
    constexpr assets::asset_id IMAGE(1, 2);

    core::json::document setting_value(const core::json::init_value &value) {
        const auto values = core::json::array({value});
        return core::json::document::from_value(values.root()[0]);
    }
}

TEST_SUITE("editor/ui/panels/import_changes") {
    TEST_CASE("import_changes - edits stay with their file and combine into one patch") {
        import_changes changes = {};
        const auto base = core::json::document::object();
        const auto defaults = core::json::object({{"storage", "auto"}, {"forceMono", false}});
        CHECK(changes.pending().empty());
        CHECK(changes.options(SONG).root().is_object());
        CHECK_FALSE(changes.undo(SONG));

        changes.edit(SONG, "storage", setting_value("memory"), base, defaults);
        changes.edit(IMAGE, "wrap", setting_value("mirror"), base, base);
        changes.edit(SONG, "forceMono", setting_value(true), base, defaults);
        const std::vector<assets::asset_id> edited = {SONG, IMAGE};
        CHECK(changes.pending() == edited);
        const auto expected = core::json::object({{"storage", "memory"}, {"forceMono", true}});
        CHECK(changes.options(SONG).root() == expected.root());
        CHECK(changes.options(IMAGE).root()["wrap"].as_string() == "mirror");

        changes.revert(SONG);
        CHECK(changes.pending() == std::vector<assets::asset_id>{IMAGE});
        CHECK_FALSE(changes.undo(SONG));
        CHECK(changes.options(IMAGE).root()["wrap"].as_string() == "mirror");
        changes.clear();
        CHECK(changes.pending().empty());
        CHECK_FALSE(changes.undo(IMAGE));
    }

    TEST_CASE("import_changes - undo walks the waiting edits of this file alone") {
        import_changes changes = {};
        const auto base = core::json::object({{"sampleRate", 0}, {"normalize", false}});
        changes.edit(SONG, "sampleRate", setting_value(22050), base, base);
        changes.edit(SONG, "normalize", setting_value(true), base, base);
        changes.edit(SONG, "sampleRate", setting_value(44100), base, base);
        changes.edit(SONG, "sampleRate", setting_value(44100), base, base);
        changes.edit(IMAGE, "generateMips", setting_value(false), base, base);

        CHECK(changes.undo(SONG));
        CHECK(changes.options(SONG).root()["sampleRate"].as_i64() == 22050);
        CHECK(changes.options(SONG).root()["normalize"].as_bool());
        CHECK(changes.undo(SONG));
        CHECK_FALSE(changes.options(SONG).root().contains("normalize"));
        CHECK(changes.undo(SONG));
        CHECK_FALSE(changes.undo(SONG));
        CHECK(changes.pending() == std::vector<assets::asset_id>{IMAGE});
        CHECK(changes.undo(IMAGE));
        CHECK(changes.pending().empty());
    }

    TEST_CASE("import_changes - Use default removes a member and going back to the base drops the edit") {
        import_changes changes = {};
        const auto defaults = core::json::object({{"normalize", false}, {"streamThresholdSeconds", 5.0}});
        const auto base = core::json::object({{"normalize", true}, {"kind", "music"}});
        const core::json::document reset = {};
        changes.edit(SONG, "normalize", reset, base, defaults);
        changes.edit(SONG, "kind", reset, base, defaults);
        const auto patch = core::json::object({{"normalize", nullptr}, {"kind", nullptr}});
        CHECK(changes.options(SONG).root() == patch.root());
        auto applied = base;
        REQUIRE(applied.merge_patch(changes.options(SONG).root()));
        CHECK(applied.root().size() == 0);

        changes.edit(SONG, "normalize", setting_value(true), base, defaults);
        changes.edit(SONG, "kind", setting_value("music"), base, defaults);
        changes.edit(SONG, "streamThresholdSeconds", setting_value(5), base, defaults);
        CHECK(changes.pending().empty());
        CHECK_FALSE(changes.undo(SONG));
        changes.edit(SONG, "kind", reset, applied, defaults);
        changes.edit(SONG, "normalize", setting_value(false), applied, defaults);
        CHECK(changes.pending().empty());

        // An explicit value can equal today's default. Use default removes that override too.
        changes.edit(SONG, "normalize", reset, defaults, defaults);
        CHECK(changes.options(SONG).root().contains("normalize"));
        changes.rebase(SONG, applied, defaults);
        CHECK(changes.pending().empty());
    }

    TEST_CASE("import_changes - a new base retires resolved edits without reviving them on undo") {
        import_changes changes = {};
        const auto defaults = core::json::object({{"sampleRate", 0}, {"normalize", false}});
        const auto base = core::json::object({{"normalize", true}});
        changes.edit(SONG, "sampleRate", setting_value(11025), base, defaults);
        changes.edit(SONG, "normalize", core::json::document{}, base, defaults);
        changes.edit(SONG, "sampleRate", setting_value(22050), base, defaults);
        changes.edit(SONG, "sampleRate", setting_value(44100), base, defaults);

        SUBCASE("the other editor reached a previous value and removed an override") {
            changes.rebase(SONG, core::json::object({{"sampleRate", 22050}}), defaults);
            CHECK(changes.options(SONG).root().size() == 1);
            CHECK(changes.options(SONG).root()["sampleRate"].as_i64() == 44100);
            CHECK(changes.undo(SONG));
            CHECK_FALSE(changes.undo(SONG));
        }
        SUBCASE("the other editor reached the newest value on one row only") {
            const auto fresh = core::json::object({{"sampleRate", 44100}, {"normalize", true}});
            changes.rebase(SONG, fresh, defaults);
            CHECK(changes.options(SONG).root().size() == 1);
            CHECK(changes.options(SONG).root().contains("normalize"));
            CHECK(changes.undo(SONG));
            CHECK_FALSE(changes.undo(SONG));
        }
        SUBCASE("the other editor reached every waiting value") {
            changes.rebase(SONG, core::json::object({{"sampleRate", 44100}}), defaults);
            CHECK_FALSE(changes.undo(SONG));
        }
        CHECK(changes.pending().empty());
        CHECK(changes.options(SONG).root().size() == 0);
    }
}
