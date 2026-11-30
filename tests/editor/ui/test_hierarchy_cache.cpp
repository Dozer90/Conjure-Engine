#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/hierarchy_cache.h"

#include <array>
#include <optional>
#include <string>

// hierarchy_cache.h (docs/design/04_editor.md D11, 2.5; docs/design/04b_editor_widget_kit.md 3.16.10): the flat
// pre-order rows with their parent rows, child counts, flags and play-mode markers, refreshed for the visible rows
// only.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    ecs::entity entity_of(editor_test::headless_editor &editor, const std::string &guid) {
        return editor.scene().find_guid(*core::uuid::parse(guid));
    }
}

TEST_SUITE("editor/ui/hierarchy_cache") {

    TEST_CASE("hierarchy_cache - rebuilds only when the structure version, expansion or filter changes") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        (void) editor.create_entity("Child", root);
        hierarchy_cache cache = {};
        selection_set selection = {};
        CHECK(cache.refresh_if_dirty(editor.scene(), selection));
        CHECK(cache.rebuild_count() == 1);
        CHECK(cache.structure_version() == editor.scene().structure_version());
        // Collapsed roots show one row.
        REQUIRE(cache.rows().size() == 1);
        CHECK(has_flag(cache.rows()[0].flags, hierarchy_row_flags::HAS_CHILDREN));
        CHECK_FALSE(has_flag(cache.rows()[0].flags, hierarchy_row_flags::EXPANDED));
        CHECK_FALSE(cache.refresh_if_dirty(editor.scene(), selection));
        CHECK(cache.rebuild_count() == 1);
        (void) editor.create_entity("Sibling");
        CHECK(cache.refresh_if_dirty(editor.scene(), selection));
        CHECK(cache.rebuild_count() == 2);
        CHECK(cache.rows().size() == 2);
        cache.set_expanded(editor.scene(), entity_of(editor, root), true);
        CHECK(cache.is_expanded(editor.scene(), entity_of(editor, root)));
        CHECK(cache.refresh_if_dirty(editor.scene(), selection));
        REQUIRE(cache.rows().size() == 3);
        CHECK(cache.rows()[1].depth == 1);
        CHECK(cache.rows()[1].nameId.view() == "Child");
        cache.set_expanded(editor.scene(), entity_of(editor, root), true);
        CHECK_FALSE(cache.refresh_if_dirty(editor.scene(), selection));
        cache.invalidate();
        CHECK(cache.refresh_if_dirty(editor.scene(), selection));
    }

    TEST_CASE("hierarchy_cache - the filter keeps the ancestors of matching entities and expands them") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string branch = editor.create_entity("Branch", root);
        (void) editor.create_entity("needle", branch);
        (void) editor.create_entity("Other", root);
        (void) editor.create_entity("Unrelated");
        hierarchy_cache cache = {};
        selection_set selection = {};
        cache.set_filter("NEEDLE");
        CHECK(cache.filter() == "NEEDLE");
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        REQUIRE(cache.rows().size() == 3);
        CHECK(cache.rows()[0].nameId.view() == "Root");
        CHECK(cache.rows()[1].nameId.view() == "Branch");
        CHECK(cache.rows()[2].nameId.view() == "needle");
        CHECK(cache.rows()[2].depth == 2);
        CHECK(has_flag(cache.rows()[0].flags, hierarchy_row_flags::EXPANDED));
        cache.set_filter("  ");
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        CHECK(cache.rows().size() == 2);
        cache.set_filter("zzz");
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        CHECK(cache.rows().empty());
    }

    TEST_CASE("hierarchy_cache - 10,000 entities produce a flat row list with the selection and state flags") {
        editor_test::headless_editor editor = {};
        const core::json::document created = editor.ok("entity.create_many", core::json::object({{"count", 10000}}));
        const std::string first = std::string(created.root()["guids"][0].as_string());
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", first}, {"enabled", false}}));
        selection_set selection = {};
        const std::array<core::uuid, 1> guids = {*core::uuid::parse(first)};
        selection.set(guids);
        selection.rebuild(editor.scene());
        hierarchy_cache cache = {};
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        REQUIRE(cache.rows().size() == 10000);
        CHECK(cache.rows()[0].depth == 0);
        CHECK(cache.rows()[9999].depth == 0);
        CHECK(has_flag(cache.rows()[0].flags, hierarchy_row_flags::SELECTED));
        CHECK(has_flag(cache.rows()[0].flags, hierarchy_row_flags::DISABLED));
        CHECK_FALSE(has_flag(cache.rows()[1].flags, hierarchy_row_flags::SELECTED));
        CHECK_FALSE(has_flag(cache.rows()[0].flags, hierarchy_row_flags::HAS_CHILDREN));
        CHECK(cache.rebuild_count() == 1);
    }

    TEST_CASE("hierarchy_cache - reveal expands every ancestor and prefab instances are flagged") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string mid = editor.create_entity("Mid", root);
        const std::string leaf = editor.create_entity("Leaf", mid);
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/tree"}}));
        hierarchy_cache cache = {};
        selection_set selection = {};
        cache.reveal(editor.scene(), entity_of(editor, leaf));
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        REQUIRE(cache.rows().size() == 3);
        CHECK(has_flag(cache.rows()[0].flags, hierarchy_row_flags::PREFAB_INSTANCE));
        CHECK(cache.rows()[2].nameId.view() == "Leaf");
        cache.set_expanded(editor.scene(), ecs::NULL_ENTITY, true);
        CHECK_FALSE(cache.is_expanded(editor.scene(), ecs::NULL_ENTITY));
    }

    TEST_CASE("hierarchy_cache - refresh_labels picks up a rename and a disable without a rebuild") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        (void) editor.create_entity("Second");
        hierarchy_cache cache = {};
        selection_set selection = {};
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        REQUIRE(cache.rows().size() == 2);
        const u32 rebuilds = cache.rebuild_count();
        (void) editor.ok("entity.rename", core::json::object({{"entity", first}, {"name", "Renamed"}}));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", first}, {"enabled", false}}));
        // Neither edit is structural: the cache keeps its rows until the labels are refreshed.
        CHECK_FALSE(cache.refresh_if_dirty(editor.scene(), selection));
        CHECK(cache.rows()[0].nameId.view() == "First");
        cache.refresh_labels(editor.scene(), selection, 0, 1);
        CHECK(cache.rows()[0].nameId.view() == "Renamed");
        CHECK(has_flag(cache.rows()[0].flags, hierarchy_row_flags::DISABLED));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", first}, {"enabled", true}}));
        // An end past the row count is clamped.
        cache.refresh_labels(editor.scene(), selection, 0, 100);
        CHECK_FALSE(has_flag(cache.rows()[0].flags, hierarchy_row_flags::DISABLED));
        CHECK(cache.rows()[1].nameId.view() == "Second");
        CHECK(cache.rebuild_count() == rebuilds);
    }

    TEST_CASE("regression - expansion follows the guid and never leaks onto an entity that reuses the index") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        (void) editor.create_entity("Child", parent);
        hierarchy_cache cache = {};
        selection_set selection = {};
        const ecs::entity parentEntity = entity_of(editor, parent);
        const u32 parentIndex = parentEntity.index;
        cache.set_expanded(editor.scene(), parentEntity, true);
        REQUIRE(cache.is_expanded(editor.scene(), parentEntity));
        (void) editor.ok("entity.destroy", core::json::object({{"entity", parent}}));
        // Create until the ECS hands the parent's index out again, then give the newcomer a child.
        std::string reused = "";
        for (int attempt = 0; attempt < 64 && reused.empty(); ++attempt) {
            const std::string created = editor.create_entity("Newcomer");
            if (entity_of(editor, created).index == parentIndex) {
                reused = created;
            }
        }
        REQUIRE_FALSE(reused.empty());
        (void) editor.create_entity("NewChild", reused);
        CHECK_FALSE(cache.is_expanded(editor.scene(), entity_of(editor, reused)));
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        bool found = false;
        for (const hierarchy_row &row : cache.rows()) {
            if (row.entity == entity_of(editor, reused)) {
                found = true;
                CHECK(has_flag(row.flags, hierarchy_row_flags::HAS_CHILDREN));
                CHECK_FALSE(has_flag(row.flags, hierarchy_row_flags::EXPANDED));
            }
        }
        CHECK(found);
    }

    TEST_CASE("regression - refresh_labels picks up an entity made a prefab instance without a rebuild") {
        editor_test::headless_editor editor = {};
        const std::string tree = editor.create_entity("Tree");
        hierarchy_cache cache = {};
        selection_set selection = {};
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        REQUIRE(cache.rows().size() == 1);
        CHECK_FALSE(has_flag(cache.rows()[0].flags, hierarchy_row_flags::PREFAB_INSTANCE));
        const u32 rebuilds = cache.rebuild_count();
        (void) editor.ok("prefab.create", core::json::object({{"entity", tree}, {"path", "prefabs/tree"}}));
        CHECK_FALSE(cache.refresh_if_dirty(editor.scene(), selection));
        cache.refresh_labels(editor.scene(), selection, 0, cache.rows().size());
        CHECK(has_flag(cache.rows()[0].flags, hierarchy_row_flags::PREFAB_INSTANCE));
        (void) editor.ok("prefab.unpack", core::json::object({{"entity", tree}}));
        cache.refresh_labels(editor.scene(), selection, 0, cache.rows().size());
        CHECK_FALSE(has_flag(cache.rows()[0].flags, hierarchy_row_flags::PREFAB_INSTANCE));
        CHECK(cache.rebuild_count() == rebuilds);
    }

    TEST_CASE("hierarchy_cache - expansion survives a play and stop snapshot restore") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        (void) editor.create_entity("Child", parent);
        hierarchy_cache cache = {};
        selection_set selection = {};
        cache.set_expanded(editor.scene(), entity_of(editor, parent), true);
        (void) editor.ok("play.start");
        (void) editor.ok("play.stop");
        CHECK(cache.is_expanded(editor.scene(), entity_of(editor, parent)));
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        REQUIRE(cache.rows().size() == 2);
        CHECK(cache.rows()[0].nameId.view() == "Parent");
        CHECK(has_flag(cache.rows()[0].flags, hierarchy_row_flags::EXPANDED));
        CHECK(cache.rows()[1].nameId.view() == "Child");
    }

    TEST_CASE("hierarchy_cache - rows of a play session carry PINNED and TOUCHED and rebuild when the markers move") {
        editor_test::headless_editor editor = {};
        const std::string pinned = editor.create_entity("Pinned");
        const std::string touched = editor.create_entity("Touched");
        const std::string still = editor.create_entity("Still");
        const play_controller &play = editor.context().play();
        hierarchy_cache cache = {};
        selection_set selection = {};
        const auto flags_of = [&](const std::string &guid) {
            const ecs::entity entity = entity_of(editor, guid);
            for (const hierarchy_row &row : cache.rows()) {
                if (row.entity == entity) {
                    return row.flags;
                }
            }
            FAIL("no row for the entity");
            return hierarchy_row_flags::NONE;
        };
        const auto marked = [&](const std::string &guid, hierarchy_row_flags flag) {
            return has_flag(flags_of(guid), flag);
        };
        CHECK(cache.refresh_if_dirty(editor.scene(), selection, &play));
        CHECK_FALSE(cache.refresh_if_dirty(editor.scene(), selection, &play));
        CHECK_FALSE(marked(pinned, hierarchy_row_flags::PINNED));

        (void) editor.ok("play.start");
        CHECK(cache.refresh_if_dirty(editor.scene(), selection, &play));
        (void) editor.ok("play.persist", core::json::object({{"entity", pinned}}));
        const u32 rebuilds = cache.rebuild_count();
        CHECK(cache.refresh_if_dirty(editor.scene(), selection, &play));
        CHECK(cache.rebuild_count() == rebuilds + 1);
        CHECK(marked(pinned, hierarchy_row_flags::PINNED));
        CHECK_FALSE(marked(pinned, hierarchy_row_flags::TOUCHED));
        // An edit during play marks the entity it changed, through the markers' version alone.
        const u64 structure = editor.scene().structure_version();
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", touched}, {"position", core::json::array({1.0f, 0.0f, 0.0f})}})
        );
        CHECK(editor.scene().structure_version() == structure);
        CHECK(cache.refresh_if_dirty(editor.scene(), selection, &play));
        CHECK(marked(touched, hierarchy_row_flags::TOUCHED));
        CHECK_FALSE(marked(touched, hierarchy_row_flags::PINNED));
        CHECK_FALSE(marked(still, hierarchy_row_flags::PINNED));
        CHECK_FALSE(marked(still, hierarchy_row_flags::TOUCHED));
        CHECK_FALSE(cache.refresh_if_dirty(editor.scene(), selection, &play));
        // Without the play controller a rebuild carries no marker.
        CHECK(cache.refresh_if_dirty(editor.scene(), selection));
        CHECK_FALSE(marked(pinned, hierarchy_row_flags::PINNED));
        CHECK_FALSE(marked(touched, hierarchy_row_flags::TOUCHED));
        CHECK(cache.refresh_if_dirty(editor.scene(), selection, &play));
        CHECK(marked(pinned, hierarchy_row_flags::PINNED));

        // A destroyed entity has no row to mark; the stop clears every marker.
        (void) editor.ok("play.stop");
        CHECK(cache.refresh_if_dirty(editor.scene(), selection, &play));
        CHECK_FALSE(marked(pinned, hierarchy_row_flags::PINNED));
        CHECK_FALSE(marked(touched, hierarchy_row_flags::TOUCHED));
        static_assert(sizeof(hierarchy_row) <= 32);
    }

    TEST_CASE("hierarchy_cache - each row names its parent's row and counts its entity's children, shown or not") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string branch = editor.create_entity("Branch", root);
        (void) editor.create_entity("Leaf", branch);
        (void) editor.create_entity("Other", branch);
        const std::string second = editor.create_entity("Second", root);
        (void) editor.create_entity("Loose");
        hierarchy_cache cache = {};
        selection_set selection = {};
        cache.set_expanded(editor.scene(), entity_of(editor, root), true);
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        // Root, Branch (collapsed: its two children counted, not shown), Second, Loose.
        REQUIRE(cache.rows().size() == 4);
        CHECK(cache.rows()[0].parent == NO_HIERARCHY_PARENT);
        CHECK(cache.rows()[0].children == 2);
        CHECK(cache.rows()[1].nameId.view() == "Branch");
        CHECK(cache.rows()[1].parent == 0);
        CHECK(cache.rows()[1].children == 2);
        CHECK(cache.rows()[2].nameId.view() == "Second");
        CHECK(cache.rows()[2].parent == 0);
        CHECK(cache.rows()[2].children == 0);
        CHECK(cache.rows()[3].parent == NO_HIERARCHY_PARENT);
        // Expanded, the grandchildren name Branch's row, which their pre-order puts before them.
        cache.set_expanded(editor.scene(), entity_of(editor, branch), true);
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        REQUIRE(cache.rows().size() == 6);
        CHECK(cache.rows()[2].nameId.view() == "Leaf");
        CHECK(cache.rows()[2].parent == 1);
        CHECK(cache.rows()[3].parent == 1);
        CHECK(cache.rows()[4].parent == 0);
        // Filtered, a row's parent is still the row above it that holds it.
        cache.set_filter("leaf");
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        REQUIRE(cache.rows().size() == 3);
        CHECK(cache.rows()[2].parent == 1);
        CHECK(cache.rows()[1].parent == 0);
        // find_row finds a shown entity's row, and none for one the filter hides or the null entity.
        CHECK(cache.find_row(entity_of(editor, root)) == std::optional<usize>(0));
        CHECK(cache.find_row(entity_of(editor, branch)) == std::optional<usize>(1));
        CHECK_FALSE(cache.find_row(entity_of(editor, second)).has_value());
        CHECK_FALSE(cache.find_row(ecs::NULL_ENTITY).has_value());
    }

    TEST_CASE("hierarchy_cache - refresh_labels reads the selection of the rows it refreshes, and only those") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        hierarchy_cache cache = {};
        selection_set selection = {};
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        const u32 rebuilds = cache.rebuild_count();
        const std::array<core::uuid, 1> picked = {*core::uuid::parse(second)};
        selection.set(picked);
        selection.rebuild(editor.scene());
        // A selection change is no structural change: no rebuild, and a row outside the range keeps its flag.
        CHECK_FALSE(cache.refresh_if_dirty(editor.scene(), selection));
        cache.refresh_labels(editor.scene(), selection, 0, 1);
        CHECK_FALSE(has_flag(cache.rows()[1].flags, hierarchy_row_flags::SELECTED));
        cache.refresh_labels(editor.scene(), selection, 1, 2);
        CHECK(has_flag(cache.rows()[1].flags, hierarchy_row_flags::SELECTED));
        selection.clear();
        cache.refresh_labels(editor.scene(), selection, 0, 2);
        CHECK_FALSE(has_flag(cache.rows()[1].flags, hierarchy_row_flags::SELECTED));
        CHECK_FALSE(has_flag(cache.rows()[0].flags, hierarchy_row_flags::SELECTED));
        CHECK(cache.rebuild_count() == rebuilds);
        (void) first;
    }

    TEST_CASE("hierarchy_cache - a pinned row counts its value and component pins and knows an entity pin's keep") {
        editor_test::headless_editor editor = {};
        const std::string whole = editor.create_entity("Whole");
        const std::string family = editor.create_entity("Family");
        (void) editor.create_entity("Kid", family);
        const std::string values = editor.create_entity("Values");
        const std::string mixed = editor.create_entity("Mixed");
        const play_controller &play = editor.context().play();
        hierarchy_cache cache = {};
        selection_set selection = {};
        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", whole}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", family}, {"children", true}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", values}, {"path", "transform.position"}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", values}, {"path", "transform.scale"}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", mixed}, {"path", "transform.position"}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", mixed}}));
        (void) cache.refresh_if_dirty(editor.scene(), selection, &play);
        const auto row_of = [&](const std::string &guid) {
            const std::optional<usize> index = cache.find_row(entity_of(editor, guid));
            REQUIRE(index.has_value());
            return cache.rows()[*index];
        };
        const hierarchy_row wholeRow = row_of(whole);
        CHECK(has_flag(wholeRow.flags, hierarchy_row_flags::PINNED));
        CHECK(has_flag(wholeRow.flags, hierarchy_row_flags::PINNED_WHOLE));
        CHECK_FALSE(has_flag(wholeRow.flags, hierarchy_row_flags::PINNED_WITH_CHILDREN));
        CHECK(wholeRow.pins == 0);
        const hierarchy_row familyRow = row_of(family);
        CHECK(has_flag(familyRow.flags, hierarchy_row_flags::PINNED_WITH_CHILDREN));
        CHECK(familyRow.children == 1);
        const hierarchy_row valuesRow = row_of(values);
        CHECK(has_flag(valuesRow.flags, hierarchy_row_flags::PINNED));
        CHECK_FALSE(has_flag(valuesRow.flags, hierarchy_row_flags::PINNED_WHOLE));
        CHECK(valuesRow.pins == 2);
        // An entity pin after a field pin on one entity replaces it (persist_list: a wider pin covers the narrower):
        // kept whole, no value pins left to count.
        const hierarchy_row mixedRow = row_of(mixed);
        CHECK(has_flag(mixedRow.flags, hierarchy_row_flags::PINNED_WHOLE));
        CHECK(mixedRow.pins == 0);
        (void) editor.ok("play.stop");
        (void) cache.refresh_if_dirty(editor.scene(), selection, &play);
        CHECK(row_of(values).pins == 0);
        CHECK_FALSE(has_flag(row_of(whole).flags, hierarchy_row_flags::PINNED_WHOLE));
    }

    TEST_CASE("hierarchy_cache - the same filter again changes nothing and allocates nothing") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Needle");
        hierarchy_cache cache = {};
        selection_set selection = {};
        cache.set_filter("needle");
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        const u32 rebuilds = cache.rebuild_count();
        // What the panel does every frame: the field's text handed over again, spaces and all.
        CONJURE_CHECK_NO_ALLOCATIONS([&] {
            cache.set_filter(" needle ");
            cache.set_filter("needle");
        }());
        CHECK_FALSE(cache.refresh_if_dirty(editor.scene(), selection));
        CHECK(cache.rebuild_count() == rebuilds);
    }

    TEST_CASE("hierarchy_cache - a frame's refresh of the visible rows costs the same at any entity count") {
        // The budget of 04b 3.16.10 (the hierarchy under 0.15 ms at any entity count): a steady frame does no work
        // that grows with the rows outside the view, and allocates nothing.
        for (const u32 count : {100u, 10000u}) {
            CAPTURE(count);
            editor_test::headless_editor editor = {};
            (void) editor.ok("entity.create_many", core::json::object({{"count", count}}));
            hierarchy_cache cache = {};
            selection_set selection = {};
            (void) cache.refresh_if_dirty(editor.scene(), selection);
            REQUIRE(cache.rows().size() == count);
            bool rebuilt = true;
            const u64 asked = selection.lookups();
            CONJURE_CHECK_NO_ALLOCATIONS([&] {
                rebuilt = cache.refresh_if_dirty(editor.scene(), selection);
                cache.refresh_labels(editor.scene(), selection, 40, 70);
            }());
            CHECK_FALSE(rebuilt);
            // The selection is asked about the 30 rows refreshed, never about every row.
            CHECK(selection.lookups() - asked == 30);
        }
    }
}
