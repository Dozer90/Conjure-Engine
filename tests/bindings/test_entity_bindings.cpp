#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "bindings_test_support.h"

#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/call_counters.h"
#include "conjure/bindings/marshal.h"
#include "conjure/bindings/native_api_entries.h"
#include "conjure/core/hash.h"
#include "conjure/core/string_id.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/engine/application.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_runtime.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// The hierarchy half of entity_* (docs/design/15_bindings.md 10): names, parents and children, enabled state,
// tags, layers, guids, duplication and bulk creation.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    constexpr std::string_view AUTHORED_SCENE_PATH = "scenes/named.scene.json";

    // The script-facing WARN of a Parent component write, and the scene's own raw-edit WARN.
    constexpr std::string_view SCRIPT_PARENT_WARN = "use Transform.SetParent(parent, keepWorld, index)";
    constexpr std::string_view SCENE_PARENT_WARN = "use set_parent";

    /// <summary>
    /// The Parent component's type id, as a script passes it to the component_* entries.
    /// </summary>
    [[nodiscard]] uint32_t parent_type_id(bare_fixture &fixture) {
        return static_cast<uint32_t>(fixture.active().ids().parent.value);
    }

    /// <summary>
    /// The number of WARNs captured so far whose text holds 'text'.
    /// </summary>
    [[nodiscard]] usize warnings_with(const log_capture &logs, std::string_view text) {
        usize count = 0;
        for (const std::string &message : logs.messages(core::log_level::WARN)) {
            if (message.find(text) != std::string::npos) {
                ++count;
            }
        }
        return count;
    }

    /// <summary>
    /// One archive entity of a scene file: a name, a guid and, for a child, the archive index of its parent.
    /// </summary>
    [[nodiscard]] std::string archive_entity(std::string_view name, u64 guidIndex, i32 parentIndex) {
        std::string components = "\"conjure.scene.name\":{\"value\":\"" + std::string(name) + "\"},"
          + "\"conjure.scene.guid\":{\"value\":\"" + test_uuid(guidIndex).to_string() + "\"}";
        if (parentIndex >= 0) {
            components += ",\"conjure.scene.parent\":{\"value\":" + std::to_string(parentIndex)
              + ",\"siblingIndex\":0}";
        }
        return "{\"components\":{" + components + "}}";
    }

    /// <summary>
    /// A scene file with the roots Sun (and its child Moonlet) and two roots both named Twin, as an editor saves
    /// it: the names exist only as authored scene::name components.
    /// </summary>
    [[nodiscard]] std::string authored_scene_text() {
        const std::string roots = "\"" + test_uuid(901).to_string() + "\",\"" + test_uuid(903).to_string()
          + "\",\"" + test_uuid(904).to_string() + "\"";
        const std::string entities = archive_entity("Sun", 901, -1) + "," + archive_entity("Moonlet", 902, 0) + ","
          + archive_entity("Twin", 903, -1) + "," + archive_entity("Twin", 904, -1);
        return "{\"format\":\"conjure.scene\",\"version\":1,\"name\":\"named\",\"settings\":{},\"roots\":["
          + roots + "],\"archive\":{\"entities\":[" + entities + "]}}";
    }

    /// <summary>
    /// entity_find_by_name through the table.
    /// </summary>
    [[nodiscard]] uint64_t find_named(conjure_native_api &api, std::string_view name) {
        const utf8_argument argument = utf8(name);
        return api.entity_find_by_name(argument.data, argument.length);
    }

    /// <summary>
    /// entity_get_name through the table's needed-length protocol.
    /// </summary>
    [[nodiscard]] std::string name_of(conjure_native_api &api, uint64_t entity) {
        return read_string([&](char *buffer, int32_t capacity) {
            return api.entity_get_name(entity, buffer, capacity);
        });
    }
}

TEST_SUITE("bindings/entity_bindings") {

    TEST_CASE("regression - code sweep W5-FEATURE-TEST-G Entity.Find and Name answer a scene's authored names") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        core::vfs::memory_file_system files = {};
        CONJURE_REQUIRE_OK(files.write_text_file(AUTHORED_SCENE_PATH, authored_scene_text()));
        CONJURE_REQUIRE_OK(fixture.scenes.load_file(files, AUTHORED_SCENE_PATH, scene::load_mode::ADDITIVE));
        std::vector<ecs::entity> suns = {};
        fixture.active().find_by_name(core::string_id("Sun"), suns);
        REQUIRE(suns.size() == 1);
        const ecs::entity sun = suns[0];

        SUBCASE("a loaded name is found and read before any script named the entity") {
            CHECK(find_named(api, "Sun") == sun.to_u64());
            CHECK(name_of(api, sun.to_u64()) == "Sun");
            const uint64_t moonlet = find_named(api, "Moonlet");
            REQUIRE(moonlet != 0);
            CHECK(fixture.active().tree().parent_of(marshal::to_entity(moonlet)) == sun);
            CHECK(name_of(api, moonlet) == "Moonlet");
            CHECK(find_named(api, "Nobody") == 0);
            CHECK(find_named(api, "") == 0);
            // The scene is the one source: the runtime's own table holds nothing.
            CHECK(fixture.runtime->entity_name_count() == 0);
        }
        SUBCASE("a rename through scene::set_name is seen at once") {
            CONJURE_REQUIRE_OK(fixture.active().set_name(sun, core::string_id("Star")));
            CHECK(find_named(api, "Star") == sun.to_u64());
            CHECK(find_named(api, "Sun") == 0);
            CHECK(name_of(api, sun.to_u64()) == "Star");
            CONJURE_REQUIRE_OK(fixture.active().set_name(sun, core::string_id::null()));
            CHECK(find_named(api, "Star") == 0);
            CHECK(name_of(api, sun.to_u64()).empty());
        }
        SUBCASE("a destroyed entity is neither found nor named") {
            CONJURE_REQUIRE_OK(fixture.active().destroy_now(sun));
            CHECK(find_named(api, "Sun") == 0);
            CHECK(find_named(api, "Moonlet") == 0);
            CHECK(api.entity_get_name(sun.to_u64(), nullptr, 0) == 0);
        }
        SUBCASE("of two entities with one name the first scene::find_by_name lists is found") {
            std::vector<ecs::entity> twins = {};
            fixture.active().find_by_name(core::string_id("Twin"), twins);
            REQUIRE(twins.size() == 2);
            CHECK(find_named(api, "Twin") == twins[0].to_u64());
            CONJURE_REQUIRE_OK(fixture.active().destroy_now(twins[0]));
            CHECK(find_named(api, "Twin") == twins[1].to_u64());
        }
        SUBCASE("a lookup hashes the queried name without interning it") {
            constexpr std::string_view NEVER_INTERNED = "never_interned_name_4c21";
            CHECK(find_named(api, NEVER_INTERNED) == 0);
            CHECK(core::string_id::from_hash(core::hash::fnv1a64(NEVER_INTERNED)).view().empty());
        }
        SUBCASE("the core entity_create names the entity in the scene, in and out of a query scope") {
            const utf8_argument made = utf8("Made");
            const uint64_t created = api.entity_create(made.data, made.length);
            REQUIRE(created != 0);
            CHECK(fixture.active().name_of(marshal::to_entity(created)) == core::string_id("Made"));
            CHECK(find_named(api, "Made") == created);
            const utf8_argument unnamed = utf8("");
            const uint64_t bare = api.entity_create(unnamed.data, unnamed.length);
            REQUIRE(bare != 0);
            CHECK_FALSE(fixture.world.has<scene::name>(marshal::to_entity(bare)));
            uint64_t reserved = 0;
            const utf8_argument later = utf8("Later");
            fixture.inside_scope([&](conjure_query_scope &) {
                reserved = api.entity_create(later.data, later.length);
                CHECK(find_named(api, "Later") == 0);
            });
            REQUIRE(fixture.world.is_alive(marshal::to_entity(reserved)));
            CHECK(find_named(api, "Later") == reserved);
            CHECK(name_of(api, reserved) == "Later");
            CHECK(fixture.runtime->entity_name_count() == 0);
            // A named entity is a scene root (code sweep F042): at once outside a scope, and after the frame's
            // apply_hierarchy_changes for a name the scope's flush added; an unnamed one stays a raw entity.
            scene::scene &active = fixture.active();
            CHECK(active.root_owner(marshal::to_entity(created)) == scene::SCENE_ID_AUTHORED);
            CHECK_FALSE(active.root_owner(marshal::to_entity(bare)).has_value());
            CHECK_FALSE(active.root_owner(marshal::to_entity(reserved)).has_value());
            active.apply_hierarchy_changes();
            CHECK(active.root_owner(marshal::to_entity(reserved)) == scene::SCENE_ID_AUTHORED);
            CHECK_FALSE(active.root_owner(marshal::to_entity(bare)).has_value());
            CONJURE_CHECK_OK(active.validate());
        }
        SUBCASE("regression - code sweep F042: a raw entity named in and out of a query scope is a listed root") {
            const utf8_argument unnamed = utf8("");
            const uint64_t outside = api.entity_create(unnamed.data, unnamed.length);
            const uint64_t inside = api.entity_create(unnamed.data, unnamed.length);
            REQUIRE(outside != 0);
            REQUIRE(inside != 0);
            scene::scene &active = fixture.active();
            const usize rootsBefore = active.roots().size();
            const utf8_argument first = utf8("NamedOutside");
            CHECK(api.entity_set_name(outside, first.data, first.length) == 0);
            CHECK(active.root_owner(marshal::to_entity(outside)) == scene::SCENE_ID_AUTHORED);
            const utf8_argument second = utf8("NamedInside");
            fixture.inside_scope([&](conjure_query_scope &) {
                // A live entity without a name: the name is recorded in the scope's buffer.
                CHECK(api.entity_set_name(inside, second.data, second.length) == 0);
            });
            CHECK(fixture.world.has<scene::name>(marshal::to_entity(inside)));
            CHECK_FALSE(active.root_owner(marshal::to_entity(inside)).has_value());
            active.apply_hierarchy_changes();
            CHECK(active.root_owner(marshal::to_entity(inside)) == scene::SCENE_ID_AUTHORED);
            REQUIRE(active.roots().size() == rootsBefore + 2);
            CHECK(active.roots().back().entity == marshal::to_entity(inside));
            CHECK(find_named(api, "NamedInside") == inside);
            CONJURE_CHECK_OK(active.validate());
        }
        SUBCASE("once the active context is cleared the runtime's own table answers again") {
            clear_active_context();
            CHECK(fixture.runtime->find_entity_by_name("Sun").is_null());
            fixture.runtime->set_entity_name(sun, "Solo");
            CHECK(fixture.runtime->entity_name_count() == 1);
            CHECK(fixture.runtime->find_entity_by_name("Solo") == sun);
        }
    }

    TEST_CASE("entity - set_name and the core find roundtrip") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const ecs::entity hero = fixture.create("placeholder");
        const utf8_argument name = utf8("hero");
        CHECK(api.entity_set_name(hero.to_u64(), name.data, name.length) == 0);
        CHECK(fixture.active().name_of(hero) == core::string_id("hero"));
        // The core entity_find_by_name / entity_get_name read the scene's name component.
        CHECK(api.entity_find_by_name(name.data, name.length) == hero.to_u64());
        const std::string back = read_string([&](char *buffer, int32_t capacity) {
            return api.entity_get_name(hero.to_u64(), buffer, capacity);
        });
        CHECK(back == "hero");
        CHECK(api.entity_set_name(hero.to_u64(), nullptr, 0) == 0);              // "" clears the name
        CHECK(fixture.active().name_of(hero).is_null());
        CHECK(api.entity_set_name(hero.to_u64(), nullptr, 3) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.entity_set_name(999, name.data, name.length) == to_status(bindings_error::ENTITY_NOT_ALIVE));
    }

    TEST_CASE("entity - parent, root and children follow the count protocol with a small buffer") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const ecs::entity root = fixture.create("root");
        const ecs::entity middle = fixture.create("middle", root);
        std::vector<ecs::entity> leaves = {};
        for (u32 index = 0; index < 5; ++index) {
            leaves.push_back(fixture.create("leaf", middle));
        }
        CHECK(api.entity_get_parent(leaves[0].to_u64()) == middle.to_u64());
        CHECK(api.entity_get_parent(root.to_u64()) == 0);
        CHECK(api.entity_get_root(leaves[3].to_u64()) == root.to_u64());
        CHECK(api.entity_get_root(root.to_u64()) == root.to_u64());
        std::array<uint64_t, 2> small = {};
        CHECK(api.entity_get_children(middle.to_u64(), small.data(), 2) == 5);
        CHECK(small[0] == leaves[0].to_u64());
        CHECK(small[1] == leaves[1].to_u64());
        CHECK(api.entity_get_children(middle.to_u64(), nullptr, 0) == 5);
        std::array<uint64_t, 8> wide = {};
        CHECK(api.entity_get_children(middle.to_u64(), wide.data(), 8) == 5);
        CHECK(wide[4] == leaves[4].to_u64());
        CHECK(wide[5] == 0);
        CHECK(api.entity_get_children(leaves[0].to_u64(), wide.data(), 8) == 0);
        CHECK(api.entity_get_children(middle.to_u64(), wide.data(), -1) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.entity_get_children(999, wide.data(), 8) == to_status(bindings_error::ENTITY_NOT_ALIVE));
        CHECK(api.entity_get_parent(999) == 0);
        CHECK(api.entity_get_root(999) == 0);
        CHECK(last_error_code() == bindings_error::ENTITY_NOT_ALIVE);
    }

    TEST_CASE("entity - enabled toggles the disabled tag") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const ecs::entity parent = fixture.create("parent");
        const ecs::entity child = fixture.create("child", parent);
        CHECK(api.entity_is_enabled(parent.to_u64()) == 1);
        CHECK(api.entity_set_enabled(parent.to_u64(), 0) == 0);
        CHECK(api.entity_is_enabled(parent.to_u64()) == 0);
        CHECK(fixture.world.has<scene::disabled>(parent));
        CHECK(fixture.world.has<scene::inactive>(child));
        CHECK(api.entity_set_enabled(parent.to_u64(), 0) == 0);                 // no-op
        CHECK(api.entity_set_enabled(parent.to_u64(), 1) == 0);
        CHECK(api.entity_is_enabled(parent.to_u64()) == 1);
        CHECK_FALSE(fixture.world.has<scene::inactive>(child));
        CHECK(api.entity_is_enabled(999) == to_status(bindings_error::ENTITY_NOT_ALIVE));
        CHECK(api.entity_set_enabled(999, 1) == to_status(bindings_error::ENTITY_NOT_ALIVE));
    }

    TEST_CASE("entity - tag hash equals fnv1a64 and set_tag adds or rewrites the component") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const ecs::entity enemy = fixture.create("enemy");
        CHECK(api.entity_get_tag(enemy.to_u64()) == 0);
        const utf8_argument tag = utf8("Enemy");
        CHECK(api.entity_set_tag(enemy.to_u64(), tag.data, tag.length) == 0);
        CHECK(api.entity_get_tag(enemy.to_u64()) == core::hash::fnv1a64("Enemy"));
        CHECK(fixture.active().tag_of(enemy) == core::string_id("Enemy"));
        const utf8_argument other = utf8("Boss");
        CHECK(api.entity_set_tag(enemy.to_u64(), other.data, other.length) == 0);    // present: rewritten in place
        CHECK(api.entity_get_tag(enemy.to_u64()) == core::hash::fnv1a64("Boss"));
        CHECK(api.entity_set_tag(enemy.to_u64(), nullptr, 0) == 0);
        CHECK(api.entity_get_tag(enemy.to_u64()) == 0);
        CHECK(api.entity_set_tag(enemy.to_u64(), nullptr, 4) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.entity_set_tag(999, tag.data, tag.length) == to_status(bindings_error::ENTITY_NOT_ALIVE));
        CHECK(api.entity_get_tag(999) == 0);
    }

    TEST_CASE("entity - get_tag_text returns the tag's text through the needed-length protocol") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const ecs::entity enemy = fixture.create("enemy");
        const uint64_t packed = enemy.to_u64();
        const auto readTag = [&api, packed](char *buffer, int32_t capacity) {
            return api.entity_get_tag_text(packed, buffer, capacity);
        };
        SUBCASE("an untagged entity answers the empty text") {
            CHECK(api.entity_get_tag_text(packed, nullptr, 0) == 0);
            CHECK(read_string(readTag).empty());
        }
        SUBCASE("a tagged entity answers its text, also into an exact buffer and as a length query") {
            const utf8_argument tag = utf8("Enemy");
            REQUIRE(api.entity_set_tag(packed, tag.data, tag.length) == 0);
            CHECK(read_string(readTag) == "Enemy");
            std::array<char, 5> exact = {};
            CHECK(api.entity_get_tag_text(packed, exact.data(), 5) == 5);
            CHECK(std::string_view(exact.data(), exact.size()) == "Enemy");
            CHECK(api.entity_get_tag_text(packed, nullptr, 0) == 5);
            CHECK(api.entity_get_tag_text(packed, nullptr, 8) == 5);
        }
        SUBCASE("a buffer that is too small gets the leading bytes and the full length") {
            const utf8_argument tag = utf8("Enemy");
            REQUIRE(api.entity_set_tag(packed, tag.data, tag.length) == 0);
            std::array<char, 4> small = {'-', '-', '-', '-'};
            CHECK(api.entity_get_tag_text(packed, small.data(), 2) == 5);
            CHECK(std::string_view(small.data(), small.size()) == "En--");
        }
        SUBCASE("a text longer than the 256-byte first read comes back whole on the second") {
            const std::string longTag = std::string(300, 'x') + "!";
            const utf8_argument tag = utf8(longTag);
            REQUIRE(api.entity_set_tag(packed, tag.data, tag.length) == 0);
            CHECK(read_string(readTag) == longTag);
        }
        SUBCASE("a removed tag answers the empty text again") {
            const utf8_argument tag = utf8("Enemy");
            REQUIRE(api.entity_set_tag(packed, tag.data, tag.length) == 0);
            REQUIRE(api.entity_set_tag(packed, nullptr, 0) == 0);
            CHECK(api.entity_get_tag_text(packed, nullptr, 0) == 0);
        }
        SUBCASE("a tag hash without interned text is NOT_FOUND, while entity_get_tag still has the hash") {
            // from_hash interns nothing; the text is spelled nowhere else in the engine or its tests.
            const u64 hash = core::hash::fnv1a64("entity_bindings.tag_text.never_interned");
            REQUIRE(core::string_id::from_hash(hash).view().empty());
            REQUIRE(fixture.active().set_tag(enemy, core::string_id::from_hash(hash)).has_value());
            std::array<char, 8> buffer = {};
            CHECK(api.entity_get_tag_text(packed, buffer.data(), 8) == to_status(bindings_error::NOT_FOUND));
            CHECK(last_error_code() == bindings_error::NOT_FOUND);
            CHECK(api.entity_get_tag(packed) == hash);
        }
        SUBCASE("a negative capacity is INVALID_ARGUMENT and a dead entity ENTITY_NOT_ALIVE") {
            std::array<char, 8> buffer = {};
            CHECK(api.entity_get_tag_text(packed, buffer.data(), -1) == to_status(bindings_error::INVALID_ARGUMENT));
            CHECK(api.entity_get_tag_text(999, buffer.data(), 8) == to_status(bindings_error::ENTITY_NOT_ALIVE));
            CHECK(api.entity_get_tag_text(0, nullptr, 0) == to_status(bindings_error::ENTITY_NOT_ALIVE));
        }
    }

    TEST_CASE("entity - layer set, get and find") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const ecs::entity a = fixture.create("a");
        const ecs::entity b = fixture.create("b");
        const ecs::entity c = fixture.create("c");
        CHECK(api.entity_get_layer(a.to_u64()) == 0);
        CHECK(api.entity_set_layer(a.to_u64(), 5) == 0);
        CHECK(api.entity_set_layer(b.to_u64(), 5) == 0);
        CHECK(api.entity_set_layer(c.to_u64(), 7) == 0);
        CHECK(api.entity_set_layer(c.to_u64(), 9) == 0);          // present: rewritten
        CHECK(api.entity_get_layer(a.to_u64()) == 5);
        CHECK(api.entity_get_layer(c.to_u64()) == 9);
        std::array<uint64_t, 4> found = {};
        CHECK(api.entity_find_by_layer(5, found.data(), 4) == 2);
        CHECK(api.entity_find_by_layer(9, found.data(), 4) == 1);
        CHECK(found[0] == c.to_u64());
        CHECK(api.entity_find_by_layer(11, found.data(), 4) == 0);
        CHECK(api.entity_set_layer(a.to_u64(), 32) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.entity_set_layer(a.to_u64(), -1) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.entity_find_by_layer(32, found.data(), 4) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.entity_find_by_layer(5, found.data(), -1) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.entity_get_layer(999) == to_status(bindings_error::ENTITY_NOT_ALIVE));
    }

    TEST_CASE("entity - guid get and find") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const ecs::entity marked = fixture.create("marked");
        conjure_uuid guid = {};
        CHECK(api.entity_get_guid(marked.to_u64(), &guid) == 0);
        CHECK((guid.high != 0 || guid.low != 0));
        CHECK(api.entity_find_by_guid(&guid) == marked.to_u64());
        const conjure_uuid unknown = uuid_of(test_uuid(77));
        CHECK(api.entity_find_by_guid(&unknown) == 0);
        CHECK(api.entity_find_by_guid(nullptr) == 0);
        CHECK(last_error_code() == bindings_error::INVALID_ARGUMENT);
        CHECK(api.entity_get_guid(marked.to_u64(), nullptr) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.entity_get_guid(999, &guid) == to_status(bindings_error::ENTITY_NOT_ALIVE));

        // A raw ECS entity without a guid: the getter is a read and reports COMPONENT_MISSING instead of
        // growing one (C# Entity.Guid then reads AssetId.Null); scene::ensure_guid is the way to mint one.
        const core::result<ecs::entity> raw = fixture.world.create_entity();
        CONJURE_REQUIRE_OK(raw);
        CHECK(api.entity_get_guid(raw.value().to_u64(), &guid) == to_status(bindings_error::COMPONENT_MISSING));
        CHECK(last_error_message() == "entity_get_guid: guid");
        CHECK_FALSE(fixture.world.has<scene::guid>(raw.value()));
        CONJURE_REQUIRE_OK(fixture.active().ensure_guid(raw.value()));
        CHECK(api.entity_get_guid(raw.value().to_u64(), &guid) == 0);
        CHECK(api.entity_find_by_guid(&guid) == raw.value().to_u64());
    }

    TEST_CASE("regression - find_by_tag hashes the queried string without interning it") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        constexpr std::string_view NEVER_INTERNED = "never_interned_tag_7f3a";
        const utf8_argument query = utf8(NEVER_INTERNED);
        std::array<uint64_t, 2> found = {};
        CHECK(api.entity_find_by_tag(query.data, query.length, found.data(), 2) == 0);
        CHECK(core::string_id::from_hash(core::hash::fnv1a64(NEVER_INTERNED)).view().empty());
        // set_tag interns (tools must see the text), and the lookup then finds it by hash alone.
        const ecs::entity tagged = fixture.create("tagged");
        REQUIRE(api.entity_set_tag(tagged.to_u64(), query.data, query.length) == 0);
        CHECK(core::string_id::from_hash(core::hash::fnv1a64(NEVER_INTERNED)).view() == NEVER_INTERNED);
        CHECK(api.entity_find_by_tag(query.data, query.length, found.data(), 2) == 1);
        CHECK(found[0] == tagged.to_u64());
    }

    TEST_CASE("entity - find_by_tag counts without a buffer") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const utf8_argument tag = utf8("Pickup");
        std::vector<ecs::entity> pickups = {};
        for (u32 index = 0; index < 7; ++index) {
            const ecs::entity pickup = fixture.create("pickup");
            REQUIRE(api.entity_set_tag(pickup.to_u64(), tag.data, tag.length) == 0);
            pickups.push_back(pickup);
        }
        const ecs::entity other = fixture.create("other");
        const utf8_argument otherTag = utf8("Other");
        REQUIRE(api.entity_set_tag(other.to_u64(), otherTag.data, otherTag.length) == 0);
        CHECK(api.entity_find_by_tag(tag.data, tag.length, nullptr, 0) == 7);
        std::array<uint64_t, 3> some = {};
        CHECK(api.entity_find_by_tag(tag.data, tag.length, some.data(), 3) == 7);
        CHECK(some[2] != 0);
        const utf8_argument nobody = utf8("Nobody");
        CHECK(api.entity_find_by_tag(nobody.data, nobody.length, some.data(), 3) == 0);
        CHECK(api.entity_find_by_tag(nullptr, 2, some.data(), 3) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(
          api.entity_find_by_tag(tag.data, tag.length, some.data(), -1) == to_status(bindings_error::INVALID_ARGUMENT)
        );
    }

    TEST_CASE("entity - duplicate copies the subtree and deep-copies scripts") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        scripting::script_class_info info = {};
        info.fullName = "Game.Marker";
        info.hash = scripting::script_name_hash(info.fullName);
        fixture.null_host().add_fake_class(info);
        CONJURE_REQUIRE_OK(fixture.runtime->load_game_assembly({}));

        const ecs::entity root = fixture.create("root");
        const ecs::entity child = fixture.create("child", root);
        const core::json::document fields = core::json::document::object();
        REQUIRE(fixture.runtime->add_script(child, info.hash, fields.root()).is_valid());
        fixture.runtime->flush_pending();
        const utf8_argument tag = utf8("Copyable");
        REQUIRE(api.entity_set_tag(root.to_u64(), tag.data, tag.length) == 0);

        const uint64_t copyPacked = api.entity_duplicate(root.to_u64());
        REQUIRE(copyPacked != 0);
        const ecs::entity copy = marshal::to_entity(copyPacked);
        CHECK(copy != root);
        CHECK(fixture.active().tree().parent_of(copy).is_null());
        REQUIRE(fixture.active().tree().children_of(copy).size() == 1);
        const ecs::entity copiedChild = fixture.active().tree().children_of(copy)[0];
        CHECK(api.entity_get_tag(copyPacked) == core::hash::fnv1a64("Copyable"));
        fixture.runtime->flush_pending();
        CHECK(fixture.runtime->scripts_of(copiedChild).size() == 1);
        CHECK(fixture.runtime->scripts_of(copiedChild)[0] != fixture.runtime->scripts_of(child)[0]);
        conjure_uuid original = {};
        conjure_uuid duplicate = {};
        REQUIRE(api.entity_get_guid(root.to_u64(), &original) == 0);
        REQUIRE(api.entity_get_guid(copyPacked, &duplicate) == 0);
        CHECK((original.high != duplicate.high || original.low != duplicate.low));
        CHECK(api.entity_duplicate(999) == 0);
        CHECK(last_error_code() == bindings_error::ENTITY_NOT_ALIVE);
    }

    TEST_CASE("entity - create_many parents every entity") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const ecs::entity parent = fixture.create("parent");
        std::array<uint64_t, 6> created = {};
        CHECK(api.entity_create_many(6, parent.to_u64(), created.data()) == 6);
        for (const uint64_t packed : created) {
            CAPTURE(packed);
            REQUIRE(packed != 0);
            CHECK(api.entity_get_parent(packed) == parent.to_u64());
            CHECK(fixture.world.has<scene::local_transform>(marshal::to_entity(packed)));
        }
        CHECK(fixture.active().tree().children_of(parent).size() == 6);
        std::array<uint64_t, 2> roots = {};
        CHECK(api.entity_create_many(2, 0, roots.data()) == 2);
        CHECK(api.entity_get_parent(roots[0]) == 0);
        CHECK(api.entity_create_many(0, 0, roots.data()) == 0);
        CHECK(api.entity_create_many(-1, 0, roots.data()) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.entity_create_many(2, 0, nullptr) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.entity_create_many(2, 999, roots.data()) == to_status(bindings_error::ENTITY_NOT_ALIVE));
    }

    TEST_CASE("regression - #268 a script's Parent writes are repaired with one C#-worded WARN per frame") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        scene::scene &active = fixture.active();
        const ecs::entity root = fixture.create("root");
        const ecs::entity child = fixture.create("child");
        const uint32_t parentType = parent_type_id(fixture);
        log_capture logs = {};

        const scene::parent link{root, 0};
        CHECK(api.component_add(child.to_u64(), parentType, &link) == 1);
        CHECK(active.pending_repair_count() == 1);
        fixture.step();
        CHECK(active.tree().parent_of(child) == root);
        CHECK(active.tree().depth_of(child) == 1);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(warnings_with(logs, SCRIPT_PARENT_WARN) == 1);
        CHECK(warnings_with(logs, SCENE_PARENT_WARN) == 0);

        // A set and a remove in one frame add one WARN, still in the script's words; the remove is repaired.
        const scene::parent moved{root, 3};
        CHECK(api.component_set(child.to_u64(), parentType, &moved) == 1);
        CHECK(api.component_remove(child.to_u64(), parentType) == 1);
        fixture.step();
        CHECK(active.tree().parent_of(child).is_null());
        CHECK(active.tree().children_of(root).empty());
        CHECK(logs.count(core::log_level::WARN) == 2);
        CHECK(warnings_with(logs, SCRIPT_PARENT_WARN) == 2);
        CHECK(warnings_with(logs, SCENE_PARENT_WARN) == 0);
        CONJURE_CHECK_OK(active.validate());
    }

    TEST_CASE("regression - #283 setting Parent moves the subtree with its local pose even in a query") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        scene::scene &active = fixture.active();
        const uint32_t type = parent_type_id(fixture);
        const ecs::entity old = fixture.create("old");
        const ecs::entity child = fixture.create("child", old);
        const ecs::entity leaf = fixture.create("leaf", child);
        const ecs::entity holder = fixture.create("holder");
        const ecs::entity next = fixture.create("next", holder);
        const ecs::entity sibling = fixture.create("sibling", next);
        scene::local_transform local = {};
        local.position.x = 5.0f;
        CONJURE_REQUIRE_OK(active.set_local_transform(child, local));
        local.position.x = 10.0f;
        CONJURE_REQUIRE_OK(active.set_local_transform(next, local));
        CONJURE_REQUIRE_OK(active.set_enabled(holder, false));
        fixture.step();
        log_capture logs = {};

        const scene::parent last{next, 0};
        CHECK(api.component_set(old.to_u64(), type, &last) == 0);
        CHECK(api.component_set(child.to_u64(), type, nullptr) == 0);
        CHECK(active.pending_repair_count() == 0);
        CHECK(warnings_with(logs, SCRIPT_PARENT_WARN) == 0);
        SUBCASE("two writes in a frame") {
            const scene::parent first{holder, 0};
            CHECK(api.component_set(child.to_u64(), type, &first) == 1);
            CHECK(api.component_set(child.to_u64(), type, &last) == 1);
        }
        SUBCASE("the link can be read at once inside a query") {
            fixture.inside_scope([&](conjure_query_scope &) {
                CHECK(api.component_set(child.to_u64(), type, &last) == 1);
                scene::parent read = {};
                CHECK(api.component_get(child.to_u64(), type, &read) == 1);
                CHECK(read == last);
            });
        }
        CHECK(active.pending_repair_count() == 1);
        CHECK(active.tree().children_of(old).empty());
        CONJURE_REQUIRE_OK(active.destroy_now(old));
        fixture.step();
        REQUIRE(fixture.world.is_alive(child));
        CHECK(active.pending_repair_count() == 0);
        CHECK(active.tree().parent_of(child) == next);
        REQUIRE(active.tree().children_of(next).size() == 2);
        CHECK(active.tree().children_of(next)[0] == child);
        CHECK(active.tree().children_of(next)[1] == sibling);
        CHECK(active.tree().depth_of(child) == 2);
        CHECK(active.tree().depth_of(leaf) == 3);
        CHECK_FALSE(active.is_active(child));
        CHECK_FALSE(active.is_active(leaf));
        const auto childLocal = active.local_transform_of(child);
        const auto childWorld = active.world_transform_of(child);
        REQUIRE(childLocal.has_value());
        REQUIRE(childWorld.has_value());
        CONJURE_CHECK_APPROX(childLocal->position.x, 5.0f);
        CONJURE_CHECK_APPROX(childWorld->position.x, 15.0f);
        CHECK(warnings_with(logs, SCRIPT_PARENT_WARN) == 1);
        CHECK(warnings_with(logs, SCENE_PARENT_WARN) == 0);
        CONJURE_CHECK_OK(active.validate());
    }

    TEST_CASE("regression - #283 setting Parent on two siblings keeps both requested positions") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        scene::scene &active = fixture.active();
        const uint32_t type = parent_type_id(fixture);
        const ecs::entity root = fixture.create("root");
        const ecs::entity first = fixture.create("first", root);
        const ecs::entity second = fixture.create("second", root);
        const ecs::entity third = fixture.create("third", root);
        const scene::parent back{root, scene::APPEND_CHILD};
        const scene::parent middle{root, 1};
        CHECK(api.component_set(first.to_u64(), type, &back) == 1);
        CHECK(api.component_set(second.to_u64(), type, &back) == 1);
        CHECK(api.component_set(second.to_u64(), type, &middle) == 1);
        fixture.step();
        const auto ordered = active.tree().children_of(root);
        REQUIRE(ordered.size() == 3);
        CHECK(ordered[0] == third);
        CHECK(ordered[1] == second);
        CHECK(ordered[2] == first);
        CONJURE_CHECK_OK(active.validate());
    }

    TEST_CASE("regression - #283 a final Parent write can accept the index after a sibling leaves") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        scene::scene &active = fixture.active();
        const uint32_t type = parent_type_id(fixture);
        const ecs::entity root = fixture.create("root");
        const ecs::entity first = fixture.create("first", root);
        const ecs::entity second = fixture.create("second", root);
        const ecs::entity third = fixture.create("third", root);
        const scene::parent back{root, scene::APPEND_CHILD};
        const scene::parent away{fixture.create("other"), 0};
        const scene::parent front{root, 0};
        CHECK(api.component_set(second.to_u64(), type, &back) == 1);
        CHECK(api.component_set(first.to_u64(), type, &away) == 1);
        CHECK(api.component_set(second.to_u64(), type, &front) == 1);
        fixture.step();
        const auto ordered = active.tree().children_of(root);
        REQUIRE(ordered.size() == 2);
        CHECK(ordered[0] == second);
        CHECK(ordered[1] == third);
        CONJURE_CHECK_OK(active.validate());
    }

    TEST_CASE("regression - #283 a later parent operation keeps its requested child or root position") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        scene::scene &active = fixture.active();
        const uint32_t type = parent_type_id(fixture);
        const ecs::entity root = fixture.create("root");
        const ecs::entity child = fixture.create("first", root);
        const ecs::entity second = fixture.create("second", root);
        const ecs::entity third = fixture.create("third", root);
        const ecs::entity other = fixture.create("other");
        const scene::parent back{root, 2};
        const scene::parent front{root, 0};
        bool detached = false;
        SUBCASE("SetParent after a raw reorder") {
            REQUIRE(api.component_set(child.to_u64(), type, &back) == 1);
            REQUIRE(api.transform_set_parent_ex(child.to_u64(), root.to_u64(), 1, 0) == 0);
        }
        SUBCASE("Remove and Add after a raw reorder") {
            REQUIRE(api.component_set(child.to_u64(), type, &back) == 1);
            REQUIRE(api.component_remove(child.to_u64(), type) == 1);
            REQUIRE(api.component_add(child.to_u64(), type, &front) == 1);
        }
        SUBCASE("SetParent to the first root after a raw move") {
            const scene::parent moved{other, 0};
            REQUIRE(api.component_set(child.to_u64(), type, &moved) == 1);
            REQUIRE(api.transform_set_parent_ex(child.to_u64(), 0, 1, 0) == 0);
            detached = true;
        }
        fixture.step();
        CHECK(active.pending_repair_count() == 0);
        CHECK(active.tree().children_of(other).empty());
        const auto children = active.tree().children_of(root);
        if (detached) {
            REQUIRE(active.roots().size() == 3);
            CHECK(active.roots().front().entity == child);
            REQUIRE(children.size() == 2);
        } else {
            REQUIRE(children.size() == 3);
            CHECK(children.front() == child);
        }
        CHECK(children[children.size() - 2] == second);
        CHECK(children.back() == third);
        CONJURE_CHECK_OK(active.validate());
    }

    TEST_CASE("regression - #283 setting an unusable Parent makes a root in the original scene") {
        bare_fixture fixture = {};
        scene::scene &active = fixture.active();
        const ecs::entity old = fixture.create("old");
        const ecs::entity child = fixture.create("child", old);
        const ecs::entity leaf = fixture.create("leaf", child);
        const scene::scene_id owner{5, 2};
        CONJURE_REQUIRE_OK(active.set_root_owner(old, owner));
        scene::parent bad = {};
        SUBCASE("null") {
            bad.value = ecs::NULL_ENTITY;
        }
        SUBCASE("dead") {
            bad.value = fixture.create("dead");
            CONJURE_REQUIRE_OK(active.destroy_now(bad.value));
        }
        SUBCASE("self") {
            bad.value = child;
        }
        SUBCASE("descendant") {
            bad.value = leaf;
        }
        SUBCASE("the last child would be too deep") {
            bad.value = fixture.create("chain");
            for (u32 depth = 1; depth < scene::MAX_HIERARCHY_DEPTH - 1; ++depth) {
                CAPTURE(depth);
                bad.value = fixture.create("link", bad.value);
            }
        }
        log_capture logs = {};
        CHECK(fixture.api().component_set(child.to_u64(), parent_type_id(fixture), &bad) == 1);
        fixture.step();
        CHECK_FALSE(fixture.world.has<scene::parent>(child));
        CHECK(active.root_owner(child) == owner);
        CHECK(active.tree().children_of(old).empty());
        CHECK(active.tree().depth_of(child) == 0);
        CHECK(active.tree().depth_of(leaf) == 1);
        CHECK(warnings_with(logs, "unusable parent") == 1);
        CHECK(warnings_with(logs, SCRIPT_PARENT_WARN) == 1);
        CHECK(warnings_with(logs, SCENE_PARENT_WARN) == 0);
        CONJURE_CHECK_OK(active.validate());
    }

    TEST_CASE("regression - #283 Parent writes name each calling script type once [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        scene::scene &active = fixture.app().context().scenes->active();
        const ecs::entity old = fixture.create("old");
        const ecs::entity next = fixture.create("next");
        const ecs::entity child = fixture.create("child");
        CONJURE_REQUIRE_OK(active.set_parent(child, old));
        constexpr std::string_view WRITER = "Conjure.TestScripts.ParentWriterProbe";
        constexpr std::string_view OTHER = "Conjure.TestScripts.OtherParentWriterProbe";
        log_capture logs = {};
        const auto first = fixture.attach(fixture.create("writer"), WRITER, 0);
        const auto second = fixture.attach(fixture.create("second"), WRITER, 0);
        const auto other = fixture.attach(fixture.create("other"), OTHER, 0);
        fixture.step(3);
        for (const auto probe : std::array{first, second, other}) {
            CAPTURE(probe.setHandle);
            CHECK(fixture.field_string(probe, "Errors").empty());
            CHECK(fixture.field_i64(probe, "Writes") == 3);
        }
        CHECK(warnings_with(logs, WRITER) == 1);
        CHECK(warnings_with(logs, OTHER) == 1);
        CHECK(warnings_with(logs, SCRIPT_PARENT_WARN) == 2);
        CHECK(warnings_with(logs, SCENE_PARENT_WARN) == 0);
        CHECK(active.tree().children_of(old).empty());
        REQUIRE(active.tree().children_of(next).size() == 1);
        CHECK(active.tree().children_of(next)[0] == child);
        CONJURE_CHECK_OK(active.validate());
    }

    TEST_CASE("regression - #268 a native raw Parent edit beside a script's keeps the C++ WARN for itself") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        scene::scene &active = fixture.active();
        const ecs::entity root = fixture.create("root");
        const ecs::entity scripted = fixture.create("scripted");
        const ecs::entity native = fixture.create("native");
        log_capture logs = {};

        const scene::parent link{root, 0};
        CHECK(api.component_add(scripted.to_u64(), parent_type_id(fixture), &link) == 1);
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(native, scene::parent{root, 1}));
        fixture.step();
        CHECK(active.tree().children_of(root).size() == 2);
        CHECK(logs.count(core::log_level::WARN) == 2);
        CHECK(warnings_with(logs, SCRIPT_PARENT_WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "1 raw parent edit(s)"));
        CONJURE_CHECK_OK(active.validate());
    }

    TEST_CASE("regression - #268 a script's Parent add inside a query scope is reported once it flushes") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        scene::scene &active = fixture.active();
        const ecs::entity root = fixture.create("root");
        const ecs::entity child = fixture.create("child");
        const uint32_t parentType = parent_type_id(fixture);
        log_capture logs = {};

        const scene::parent link{root, 0};
        SUBCASE("on a live entity") {
            fixture.inside_scope([&](conjure_query_scope &) {
                CHECK(api.component_add(child.to_u64(), parentType, &link) == 1);
                CHECK_FALSE(fixture.world.has<scene::parent>(child));
            });
            CHECK(fixture.world.has<scene::parent>(child));
            fixture.step();
            CHECK(active.tree().parent_of(child) == root);
        }
        SUBCASE("on an entity created in the same scope") {
            uint64_t made = 0;
            fixture.inside_scope([&](conjure_query_scope &) {
                const utf8_argument unnamed = utf8("");
                made = api.entity_create(unnamed.data, unnamed.length);
                REQUIRE(made != 0);
                CHECK(api.component_add(made, parentType, &link) == 1);
            });
            REQUIRE(fixture.world.is_alive(marshal::to_entity(made)));
            CHECK(fixture.world.has<scene::parent>(marshal::to_entity(made)));
            fixture.step();
            CHECK(active.tree().parent_of(marshal::to_entity(made)) == root);
        }
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(warnings_with(logs, SCRIPT_PARENT_WARN) == 1);
        CHECK(warnings_with(logs, SCENE_PARENT_WARN) == 0);
        CONJURE_CHECK_OK(active.validate());
    }

    TEST_CASE("regression - #268 a refused script Parent write is neither reported nor hides a native edit") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        scene::scene &active = fixture.active();
        const ecs::entity root = fixture.create("root");
        const ecs::entity held = fixture.create("held", root);
        const ecs::entity bare = fixture.create("bare");
        const ecs::entity gone = fixture.create("gone");
        CONJURE_REQUIRE_OK(active.destroy_now(gone));
        const uint32_t parentType = parent_type_id(fixture);
        log_capture logs = {};

        // A dead entity, an entity that already has a parent and a remove with nothing to remove all write nothing.
        const scene::parent link{root, 1};
        CHECK(api.component_add(gone.to_u64(), parentType, &link) == 0);
        CHECK(api.component_add(held.to_u64(), parentType, &link) == 0);
        CHECK(api.component_remove(bare.to_u64(), parentType) == 0);
        fixture.step();
        CHECK(logs.count(core::log_level::WARN) == 0);

        // The repair pass dropped the dead entity's mark: a later native edit keeps the C++ WARN.
        CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(bare, scene::parent{root, 1}));
        fixture.step();
        CHECK(active.tree().parent_of(bare) == root);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(warnings_with(logs, SCRIPT_PARENT_WARN) == 0);
        CHECK(logs.contains(core::log_level::WARN, "1 raw parent edit(s)"));
        CONJURE_CHECK_OK(active.validate());
    }

    TEST_CASE("regression - #268 the component write hooks survive a second wrap and forward other components") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const ecs::entity root = fixture.create("root");
        const ecs::entity child = fixture.create("child");
        const uint32_t parentType = parent_type_id(fixture);
        // Two more wraps: the exact call counts below show each write is counted once and forwarded once (a hook
        // wrapped behind itself would count twice, or recurse in Distribution).
        wrap_with_counters(api);
        wrap_with_counters(api);
#if !CONJURE_DISTRIBUTION
        CHECK(is_counting_installed(api, native_function_id::component_add));
        CHECK(is_counting_installed(api, native_function_id::component_remove));
        CHECK(is_counting_installed(api, native_function_id::component_set));
#endif
        reset_call_counters();
        log_capture logs = {};

        // Another component goes through untouched.
        const uint32_t poseType = static_cast<uint32_t>(fixture.registry.id_of<scene::local_transform>().value);
        scene::local_transform pose = {};
        REQUIRE(api.component_get(child.to_u64(), poseType, &pose) == 1);
        CHECK(api.component_set(child.to_u64(), poseType, &pose) == 1);
        CHECK(logs.count(core::log_level::WARN) == 0);

        const scene::parent link{root, 0};
        CHECK(api.component_add(child.to_u64(), parentType, &link) == 1);
        CHECK(api.component_set(child.to_u64(), parentType, &link) == 1);
        CHECK(api.component_remove(child.to_u64(), parentType) == 1);
        CHECK(api.component_remove(child.to_u64(), parentType) == 0);
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::component_add) == 1);
        CHECK(call_count(native_function_id::component_set) == 2);
        CHECK(call_count(native_function_id::component_remove) == 2);
#endif
        fixture.step();
        CHECK(fixture.active().tree().parent_of(child).is_null());
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(warnings_with(logs, SCRIPT_PARENT_WARN) == 1);
        CONJURE_CHECK_OK(fixture.active().validate());
    }
}
