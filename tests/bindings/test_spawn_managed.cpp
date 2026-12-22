#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "bindings_test_support.h"

#include "conjure/bindings/call_counters.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scripting/script_runtime.h"

#include <charconv>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

// Entity.Spawn (wave 3 GAP-CSHARP 2.3, 8 L2) over the real CLR inside a headless application: the spawned entities
// equal the ones Entity.Create and AddComponent (or Entity.CreateMany, SetComponent and AddComponent) make, in and
// out of a ComponentQuery scope; an empty span never reaches native; every argument error maps to its exception;
// and the bullet pattern allocates nothing on the managed heap. The probes are in
// Conjure.TestScripts/SpawnProbes.cs.

using namespace conjure;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    constexpr std::string_view EQUIVALENCE_PROBE = "Conjure.TestScripts.SpawnEquivalenceProbe";
    constexpr std::string_view ARGUMENT_PROBE = "Conjure.TestScripts.SpawnArgumentProbe";
    constexpr std::string_view ALLOCATION_PROBE = "Conjure.TestScripts.SpawnAllocationProbe";

    /// <summary>
    /// The entities of a comma-separated list of packed ids (as SpawnSamples.Ids writes it).
    /// </summary>
    [[nodiscard]] std::vector<ecs::entity> entities_of(std::string_view text) {
        std::vector<ecs::entity> entities = {};
        while (!text.empty()) {
            const usize comma = text.find(',');
            const std::string_view item = text.substr(0, comma);
            u64 packed = 0;
            const std::from_chars_result parsed = std::from_chars(item.data(), item.data() + item.size(), packed);
            REQUIRE(parsed.ec == std::errc());
            entities.push_back(ecs::entity::from_u64(packed));
            text = comma == std::string_view::npos ? std::string_view() : text.substr(comma + 1);
        }
        return entities;
    }

    /// <summary>
    /// Checks that two entities hold the same components with the same bytes. A scene guid is random per entity
    /// and a sibling index follows creation order, so of those only the parent entity itself is compared.
    /// </summary>
    void check_same_entity(managed_app &fixture, ecs::entity spawned, ecs::entity reference) {
        const ecs::world &world = *fixture.app().context().world;
        const scene::scene_component_ids &ids = fixture.app().context().scenes->active().ids();
        REQUIRE(world.is_alive(spawned));
        REQUIRE(world.is_alive(reference));
        const ecs::component_mask mask = world.mask_of(spawned);
        CHECK(mask == world.mask_of(reference));
        std::vector<ecs::component_id> components = {};
        components.reserve(mask.count());
        mask.for_each_set([&components](ecs::component_id id) { components.push_back(id); });
        for (const ecs::component_id id : components) {
            const ecs::component_info &info = world.registry().info(id);
            CAPTURE(info.name.view());
            if (info.is_tag() || id == ids.guid) {
                continue;
            }
            const void *left = world.get_raw(spawned, id);
            const void *right = world.get_raw(reference, id);
            REQUIRE(left != nullptr);
            REQUIRE(right != nullptr);
            if (id == ids.parent) {
                const scene::parent *spawnedParent = static_cast<const scene::parent *>(left);
                const scene::parent *referenceParent = static_cast<const scene::parent *>(right);
                CHECK(spawnedParent->value == referenceParent->value);
                continue;
            }
            CHECK(std::memcmp(left, right, info.size) == 0);
        }
    }

    /// <summary>
    /// check_same_entity for every pair of two id lists of equal length.
    /// </summary>
    void check_same_entities(managed_app &fixture, std::string_view spawned, std::string_view reference) {
        const std::vector<ecs::entity> left = entities_of(spawned);
        const std::vector<ecs::entity> right = entities_of(reference);
        REQUIRE(left.size() == 4);
        REQUIRE(right.size() == left.size());
        for (usize index = 0; index < left.size(); ++index) {
            CAPTURE(index);
            check_same_entity(fixture, left[index], right[index]);
        }
    }
}

TEST_SUITE("bindings/spawn_managed") {

    TEST_CASE("Entity.Spawn - equals Entity.Create and AddComponent component by component [dotnet]" *
      doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_app fixture = {};
        i64 mode = 0;
        SUBCASE("outside a query scope") {
            mode = 0;
        }
        SUBCASE("inside a ComponentQuery scope") {
            mode = 1;
        }
        CAPTURE(mode);
        const ecs::entity owner = fixture.create("spawner");
        const std::string fields = "{\"Mode\":" + std::to_string(mode) + "}";
        const scripting::script_entry_id probe = fixture.attach(owner, EQUIVALENCE_PROBE, 2, fields);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "BareCount") == 4);
        CHECK(fixture.field_i64(probe, "SceneCount") == 4);
        check_same_entities(
          fixture,
          fixture.field_string(probe, "BareSpawned"),
          fixture.field_string(probe, "BareReference")
        );
        check_same_entities(
          fixture,
          fixture.field_string(probe, "SceneSpawned"),
          fixture.field_string(probe, "SceneReference")
        );
        // The scene entities are children of the probe's entity; the bare ones are outside the hierarchy.
        CHECK(fixture.field_string(probe, "SceneParent") == std::to_string(owner.to_u64()));
        const ecs::world &world = *fixture.app().context().world;
        const ecs::entity child = entities_of(fixture.field_string(probe, "SceneSpawned")).front();
        REQUIRE(world.get<const scene::parent>(child) != nullptr);
        CHECK(world.get<const scene::parent>(child)->value == owner);
        CHECK_FALSE(world.has<scene::parent>(entities_of(fixture.field_string(probe, "BareSpawned")).front()));
        if (mode == 1) {
            CHECK(fixture.field_i64(probe, "AliveInScope") == 0);
            CHECK(fixture.field_i64(probe, "AliveAfterScope") == 1);
            // Transform.Position on a spawned id inside the scope was kept for the scope end: the spawn noted
            // its ids as reserved (ReservedWrites.NoteCreated), as Entity.Create and Entity.CreateMany do.
            CHECK(fixture.field_i64(probe, "BareMoved") == 1);
            CHECK(fixture.field_i64(probe, "SceneMoved") == 1);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("Entity.Spawn - an empty span returns 0 without a native call [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_app fixture = {};
        bindings::reset_call_counters();
        const scripting::script_entry_id probe =
          fixture.attach(fixture.create("empty"), ARGUMENT_PROBE, 2, "{\"OnlyEmpty\":1}");
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Ran") == 1);
        CHECK(fixture.field_i64(probe, "EmptyResult") == 0);
        // Not even the component types are resolved: an unregistered one does not throw.
        CHECK(fixture.field_i64(probe, "EmptyWithValuesResult") == 0);
        CHECK(bindings::call_count(bindings::native_function_id::entity_spawn) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("Entity.Spawn - every argument error throws its exception and writes no id [dotnet]" *
      doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_app fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("arguments"), ARGUMENT_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_string(probe, "TooMany") == "ArgumentOutOfRangeException");
        CHECK(fixture.field_string(probe, "Exactly65536") == "returned 65536");
        CHECK(fixture.field_string(probe, "ShortSpan") == "ArgumentException");
        CHECK(fixture.field_string(probe, "EmptyComponentSpan") == "ArgumentException");
        CHECK(fixture.field_string(probe, "RepeatedType") == "ArgumentException");
        CHECK(fixture.field_string(probe, "ParentWithoutScene") == "ArgumentException");
        CHECK(fixture.field_string(probe, "DeadParent") == "EntityNotAliveException");
        CHECK(fixture.field_string(probe, "Maintained") == "ArgumentException");
        CHECK(fixture.field_string(probe, "CompanionBesideTransform") == "ArgumentException");
        CHECK(fixture.field_string(probe, "Unregistered") == "InvalidOperationException");
        CHECK(fixture.field_string(probe, "UnknownOption") == "ArgumentException");
        CHECK(fixture.field_i64(probe, "RefusedWroteIds") == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("Entity.Spawn - 34 spawns of three components per frame allocate nothing managed [dotnet]" *
      doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_app fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("bullets"), ALLOCATION_PROBE, 0);
        // SpawnAllocationProbe.WarmFrames (5) updates are not measured: 110 steps leave at least 100 that are.
        fixture.step(110);
        CHECK(fixture.field_string(probe, "Errors").empty());
        const i64 frames = fixture.field_i64(probe, "Frames");
        CHECK(frames >= 105);
        CHECK(fixture.field_i64(probe, "MeasuredFrames") >= 100);
        CHECK(fixture.field_i64(probe, "Spawned") == 34 * frames);
        CHECK(fixture.field_i64(probe, "AllocatedBytes") == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
}
