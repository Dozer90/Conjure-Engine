#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/hierarchy_cache.h"

#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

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

    /// <summary>
    /// The flags of the entity's row; FAILs when no row shows it.
    /// </summary>
    [[nodiscard]] hierarchy_row_flags flags_in(
      editor_test::headless_editor &editor,
      const hierarchy_cache &cache,
      const std::string &guid
    ) {
        const std::optional<usize> index = cache.find_row(entity_of(editor, guid));
        REQUIRE(index.has_value());
        return cache.rows()[*index].flags;
    }

    /// <summary>
    /// entity.set_transform of one member of an entity's local transform, as an agent or the Inspector sends it.
    /// </summary>
    void move(editor_test::headless_editor &editor, const std::string &guid, std::string_view member, f32 value) {
        core::json::document args = core::json::object({{"entity", guid}});
        if (member == "rotation") {
            const f32 half = value * 0.5f;
            args.set(member, core::json::array({0.0f, std::sin(half), 0.0f, std::cos(half)}));
        } else {
            args.set(member, core::json::array({value, value, value}));
        }
        (void) editor.ok("entity.set_transform", std::move(args));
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

    TEST_CASE("hierarchy_cache - the filter ignores case beyond A-Z: e acute finds capital E acute, not a plain E") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("\xC3\x89" "cran titre");
        (void) editor.create_entity("Ecran");
        hierarchy_cache cache = {};
        selection_set selection = {};
        cache.set_filter("\xC3\xA9" "cran");
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        REQUIRE(cache.rows().size() == 1);
        CHECK(cache.rows()[0].nameId.view() == "\xC3\x89" "cran titre");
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

    TEST_CASE("regression - refresh_labels picks up an entity made a prefab instance after Create's one rebuild") {
        editor_test::headless_editor editor = {};
        const std::string tree = editor.create_entity("Tree");
        hierarchy_cache cache = {};
        selection_set selection = {};
        (void) cache.refresh_if_dirty(editor.scene(), selection);
        REQUIRE(cache.rows().size() == 1);
        CHECK_FALSE(has_flag(cache.rows()[0].flags, hierarchy_row_flags::PREFAB_INSTANCE));
        const u32 rebuilds = cache.rebuild_count();
        (void) editor.ok("prefab.create", core::json::object({{"entity", tree}, {"path", "prefabs/tree"}}));
        // Create brings the scene to its text, which tells the Hierarchy to look again: one rebuild.
        CHECK(cache.refresh_if_dirty(editor.scene(), selection));
        REQUIRE(cache.rows().size() == 1);
        cache.refresh_labels(editor.scene(), selection, 0, cache.rows().size());
        CHECK(has_flag(cache.rows()[0].flags, hierarchy_row_flags::PREFAB_INSTANCE));
        (void) editor.ok("prefab.unpack", core::json::object({{"entity", tree}}));
        cache.refresh_labels(editor.scene(), selection, 0, cache.rows().size());
        CHECK_FALSE(has_flag(cache.rows()[0].flags, hierarchy_row_flags::PREFAB_INSTANCE));
        CHECK(cache.rebuild_count() == rebuilds + 1);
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

    TEST_CASE("hierarchy_cache - UNPINNED_CHANGE: set for an unpinned edit, cleared when a FIELD, COMPONENT or ENTITY "
      "pin covers it, kept when part is pinned, covered by an ancestor's children pin") {
        // editor UX round 2, item 15: the dot shows only while a logged change of the entity is kept by no pin.
        editor_test::headless_editor editor = {};
        const std::string field = editor.create_entity("Field");
        const std::string part = editor.create_entity("Part");
        const std::string component = editor.create_entity("Component");
        const std::string whole = editor.create_entity("Whole");
        const std::string family = editor.create_entity("Family");
        const std::string kid = editor.create_entity("Kid", family);
        const std::string grandkid = editor.create_entity("Grandkid", kid);
        const std::string renamed = editor.create_entity("Renamed");
        const play_controller &play = editor.context().play();
        hierarchy_cache cache = {};
        selection_set selection = {};
        cache.reveal(editor.scene(), entity_of(editor, grandkid));
        const auto unpinned = [&](const std::string &guid) {
            (void) cache.refresh_if_dirty(editor.scene(), selection, &play);
            const hierarchy_row_flags flags = flags_in(editor, cache, guid);
            // The dot is a touched row's.
            if (has_flag(flags, hierarchy_row_flags::UNPINNED_CHANGE)) {
                CHECK(has_flag(flags, hierarchy_row_flags::TOUCHED));
            }
            return has_flag(flags, hierarchy_row_flags::UNPINNED_CHANGE);
        };
        (void) editor.ok("play.start");
        for (const std::string &guid : {field, part, component, whole, kid, grandkid}) {
            move(editor, guid, "position", 2.0f);
        }
        (void) editor.ok("entity.rename", core::json::object({{"entity", renamed}, {"name", "Other"}}));
        for (const std::string &guid : {field, part, component, whole, family, kid, grandkid, renamed}) {
            CAPTURE(guid);
            CHECK(unpinned(guid) == (guid != family));
        }

        // FIELD: the pin of the member moved keeps it; a pin of another member does not.
        (void) editor.ok("play.persist", core::json::object({{"entity", field}, {"path", "transform.scale"}}));
        CHECK(unpinned(field));
        (void) editor.ok("play.persist", core::json::object({{"entity", field}, {"path", "transform.position"}}));
        CHECK_FALSE(unpinned(field));
        // A FIELD pin below the place moved (one element of the position) does not keep all of it.
        (void) editor.ok("play.persist", core::json::object({{"entity", part}, {"path", "transform.position.x"}}));
        CHECK(unpinned(part));
        // Kept when part is pinned: a second change outside the pin keeps the dot.
        (void) editor.ok("play.persist", core::json::object({{"entity", part}, {"path", "transform.position"}}));
        CHECK_FALSE(unpinned(part));
        move(editor, part, "scale", 3.0f);
        CHECK(unpinned(part));
        // COMPONENT: every place of the component, the whole one too.
        (void) editor.ok("play.persist", core::json::object({{"entity", component}, {"component", "transform"}}));
        CHECK_FALSE(unpinned(component));
        // A rename's place is the name component: a transform pin does not keep it, an ENTITY pin does.
        (void) editor.ok("play.persist", core::json::object({{"entity", renamed}, {"component", "transform"}}));
        CHECK(unpinned(renamed));
        (void) editor.ok("play.persist", core::json::object({{"entity", renamed}}));
        CHECK_FALSE(unpinned(renamed));
        // ENTITY: every place.
        (void) editor.ok("play.persist", core::json::object({{"entity", whole}}));
        CHECK_FALSE(unpinned(whole));
        // An ancestor's children pin keeps its whole subtree, at any depth; one without children keeps only itself.
        (void) editor.ok("play.persist", core::json::object({{"entity", family}}));
        CHECK(unpinned(kid));
        CHECK(unpinned(grandkid));
        (void) editor.ok("play.persist", core::json::object({{"entity", family}, {"children", true}}));
        CHECK_FALSE(unpinned(kid));
        CHECK_FALSE(unpinned(grandkid));
        CHECK(has_flag(flags_in(editor, cache, kid), hierarchy_row_flags::TOUCHED));
        CHECK_FALSE(has_flag(flags_in(editor, cache, kid), hierarchy_row_flags::PINNED));
        // Unpinned again: the dot comes back.
        (void) editor.ok("play.unpersist", core::json::object({{"entity", field}, {"path", "transform.position"}}));
        CHECK(unpinned(field));

        // Without the play controller, and after the stop, no row carries it.
        CHECK(cache.refresh_if_dirty(editor.scene(), selection));
        CHECK_FALSE(has_flag(flags_in(editor, cache, part), hierarchy_row_flags::UNPINNED_CHANGE));
        (void) editor.ok("play.stop");
        for (const std::string &guid : {field, part, renamed}) {
            CHECK_FALSE(unpinned(guid));
        }
    }

    TEST_CASE("hierarchy_cache - a Play component.set_many marks both edited rows and no others") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        const std::string still = editor.create_entity("Still");
        const core::json::document sets = core::json::array({
          core::json::object({{"entity", first}, {"path", "transform.position.x"}, {"value", 2}}),
          core::json::object({{"entity", second}, {"path", "transform.position.y"}, {"value", 3}}),
          core::json::object({{"entity", first}, {"path", "transform.position.z"}, {"value", 4}}),
        });
        const core::json::document args = core::json::object({{"sets", sets}});
        (void) editor.ok("play.start");
        const play_controller &play = editor.context().play();
        const u64 version = play.marker_version();
        hierarchy_cache cache = {};
        selection_set selection = {};
        REQUIRE(cache.refresh_if_dirty(editor.scene(), selection, &play));
        SUBCASE("direct") {
            (void) editor.ok("component.set_many", args);
        }
        SUBCASE("inside an editor batch") {
            const core::json::document edit = core::json::object({{"cmd", "component.set_many"}, {"args", args}});
            (void) editor.ok("editor.batch", core::json::object({{"commands", core::json::array({edit})}}));
        }
        CHECK(play.marker_version() > version);
        CHECK(play.touched_entities().size() == 2);
        CHECK(cache.refresh_if_dirty(editor.scene(), selection, &play));
        for (const std::string &guid : {first, second}) {
            CHECK(play.touched_in_play(core::uuid::parse(guid).value()));
            CHECK(has_flag(flags_in(editor, cache, guid), hierarchy_row_flags::TOUCHED));
        }
        CHECK_FALSE(has_flag(flags_in(editor, cache, still), hierarchy_row_flags::TOUCHED));
        (void) editor.ok("entity.destroy_many", core::json::object({{"entities", core::json::array({still})}}));
        CHECK_FALSE(play.touched_in_play(core::uuid::parse(still).value()));
        (void) editor.ok("play.stop");
        CHECK(play.touched_entities().empty());
    }

    TEST_CASE("hierarchy_cache - a new unpinned place on an already-touched entity brings the dot back, and a "
      "repeated edit of the same place does not rebuild") {
        // editor UX round 2, item 15: the cache rebuilds when the log gains a place, not on every frame of a drag.
        editor_test::headless_editor editor = {};
        const std::string cell = editor.create_entity("Cell");
        const play_controller &play = editor.context().play();
        hierarchy_cache cache = {};
        selection_set selection = {};
        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", cell}, {"path", "transform.position"}}));
        move(editor, cell, "position", 1.0f);
        CHECK(cache.refresh_if_dirty(editor.scene(), selection, &play));
        CHECK(has_flag(flags_in(editor, cache, cell), hierarchy_row_flags::TOUCHED));
        CHECK_FALSE(has_flag(flags_in(editor, cache, cell), hierarchy_row_flags::UNPINNED_CHANGE));
        // A drag sends the same place every frame: no rebuild.
        const u32 rebuilds = cache.rebuild_count();
        for (int frame = 0; frame < 5; ++frame) {
            move(editor, cell, "position", 2.0f + static_cast<f32>(frame));
            CHECK_FALSE(cache.refresh_if_dirty(editor.scene(), selection, &play));
        }
        // The gizmo's translate drag sends component.set_many of transform.position: the same place, no rebuild.
        for (int frame = 0; frame < 3; ++frame) {
            const core::json::document sets = core::json::array({core::json::object({
              {"entity", cell},
              {"path", "transform.position"},
              {"value", core::json::array({7.0f + static_cast<f32>(frame), 0.0f, 0.0f})},
            })});
            (void) editor.ok("component.set_many", core::json::object({{"sets", sets}}));
            CHECK_FALSE(cache.refresh_if_dirty(editor.scene(), selection, &play));
        }
        CHECK(cache.rebuild_count() == rebuilds);
        // The entity is touched already (marker_version stays): a new place alone brings the dot back.
        const u64 markers = play.marker_version();
        move(editor, cell, "rotation", 0.5f);
        CHECK(play.marker_version() == markers);
        CHECK(cache.refresh_if_dirty(editor.scene(), selection, &play));
        CHECK(has_flag(flags_in(editor, cache, cell), hierarchy_row_flags::UNPINNED_CHANGE));
        move(editor, cell, "rotation", 0.75f);
        CHECK_FALSE(cache.refresh_if_dirty(editor.scene(), selection, &play));

        // The next session's first place is never taken for the last session's state.
        (void) editor.ok("play.stop");
        (void) cache.refresh_if_dirty(editor.scene(), selection, &play);
        (void) editor.ok("play.start");
        (void) cache.refresh_if_dirty(editor.scene(), selection, &play);
        CHECK_FALSE(has_flag(flags_in(editor, cache, cell), hierarchy_row_flags::TOUCHED));
        move(editor, cell, "scale", 2.0f);
        CHECK(cache.refresh_if_dirty(editor.scene(), selection, &play));
        CHECK(has_flag(flags_in(editor, cache, cell), hierarchy_row_flags::UNPINNED_CHANGE));
        (void) editor.ok("play.stop");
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
