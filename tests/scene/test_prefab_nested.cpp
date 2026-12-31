#include "conjure/testing/doctest.h"
#include "scene_test_fixture.h"

#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab_nested.h"

#include <algorithm>
#include <vector>

using namespace conjure;
using scene::prefab_path;
using scene::prefab_reference;
using scene::prefab_reference_kind;

// The shared types of connected prefabs. The functions the header declares get their tests with their definitions.

TEST_SUITE("scene/prefab_nested") {

    TEST_CASE("instance_member_guid - pinned copies keep the member guids saved by the editor") {
        const core::uuid root(0x0123456789ABCDEFull, 0xFEDCBA9876543210ull);
        const core::uuid link(0x8877665544332211ull, 0x123456789ABCDEF0ull);
        CHECK(scene::instance_member_guid(root, link, 0).to_string() == "3ceff511-738f-8a31-93e5-f84ecde3c91d");
        CHECK(scene::instance_member_guid(root, link, 23).to_string() == "e82967ad-fb47-8ac6-841a-04388ce260b7");
    }

    TEST_CASE("free_member_guid - the first available candidate follows all occupied ones") {
        scene_test::scene_fixture fixture = {};
        auto &target = fixture.active();
        const core::uuid root(1, 2);
        const core::uuid link(3, 4);
        const auto first = scene::instance_member_guid(root, link, 7);
        const auto second = scene::instance_member_guid(first, link, 7);
        CHECK(scene::free_member_guid(target, root, link, 7) == first);
        CONJURE_REQUIRE_OK(target.set_guid(fixture.create("First"), first));
        CHECK(scene::free_member_guid(target, root, link, 7) == second);
        CONJURE_REQUIRE_OK(target.set_guid(fixture.create("Second"), second));
        CHECK(scene::free_member_guid(target, root, link, 7) == scene::instance_member_guid(second, link, 7));
    }

    TEST_CASE("derived_member_guid - each step follows the supplied first name from its owner") {
        const core::uuid owner(0x0123456789ABCDEFull, 0xFEDCBA9876543210ull);
        const core::uuid wheel(0x8877665544332211ull, 0x123456789ABCDEF0ull);
        const core::uuid rim(1, 5);
        CHECK(scene::derived_member_guid(owner, {}) == owner);
        CHECK(scene::derived_member_guid(owner, {{wheel}}) == scene::instance_member_guid(owner, wheel, 0));
        const auto guid = scene::derived_member_guid(owner, {{wheel, rim}});
        CHECK(guid.to_string() == "a3e7a31e-055b-8fdd-bdf6-db4577e719b5");
    }

    TEST_CASE("prefab_nested - the limits are the ones files are written with") {
        CHECK(scene::NESTED_FORMAT_VERSION == scene::SCENE_FORMAT_VERSION + 1);
        CHECK(scene::MAX_PREFAB_PATH_LENGTH == scene::MAX_HIERARCHY_DEPTH);
        CHECK(scene::MAX_PREFAB_PARTS == 250000u);
        CHECK(scene::FIRST_REFERENCE_NUMBER == 1048576u);
        CHECK(scene::REFERENCE_NUMBER_END == 2147483648u);
        // A prefab's parts all fit below the first number, so a place of an older file never meets a number.
        CHECK(scene::MAX_PREFAB_PARTS < scene::FIRST_REFERENCE_NUMBER);
        CHECK(scene::ORDER_STEP == 1024u);
        CHECK(scene::OLD_NAME_SEPARATOR == '/');
    }

    TEST_CASE("prefab_path - a path starts with itself, with a shorter start and with none") {
        const core::uuid wheel(1, 10);
        const core::uuid rim(2, 20);
        const core::uuid nut(3, 30);
        const prefab_path none = {};
        const prefab_path deep = {{wheel, rim, nut}};
        const prefab_path start = {{wheel, rim}};
        const prefab_path other = {{wheel, nut}};

        CHECK(none.empty());
        CHECK(none.size() == 0u);
        CHECK_FALSE(deep.empty());
        CHECK(deep.size() == 3u);

        CHECK(deep.starts_with(deep));
        CHECK(deep.starts_with(start));
        CHECK(deep.starts_with(none));
        CHECK(none.starts_with(none));
        CHECK_FALSE(deep.starts_with(other));
        CHECK_FALSE(start.starts_with(deep));
        CHECK_FALSE(none.starts_with(start));
    }

    TEST_CASE("prefab_path - paths sort id by id, a start before what it starts") {
        const core::uuid first(1, 0);
        const core::uuid second(2, 0);
        const prefab_path a = {{first}};
        const prefab_path ab = {{first, second}};
        const prefab_path b = {{second}};
        const prefab_path ba = {{second, first}};

        std::vector<prefab_path> sorted = {ba, b, ab, a};
        std::sort(sorted.begin(), sorted.end());
        CHECK(sorted == std::vector<prefab_path>{a, ab, b, ba});
        CHECK(a == prefab_path{{first}});
        CHECK(a != ab);
        CHECK(a < ab);
        CHECK(ab < b);
    }

    TEST_CASE("prefab_reference - empty, a part and something outside are three different references") {
        const core::uuid rim(2, 20);
        const prefab_reference empty = {};
        prefab_reference part = {};
        part.kind = prefab_reference_kind::PART;
        part.part = prefab_path{{rim}};
        prefab_reference outside = {};
        outside.kind = prefab_reference_kind::OUTSIDE;
        outside.outside = ecs::entity{7, 1};

        CHECK(empty.kind == prefab_reference_kind::NONE);
        CHECK(empty == prefab_reference{});
        CHECK(part != empty);
        CHECK(outside != empty);
        CHECK(part != outside);

        prefab_reference samePart = part;
        CHECK(samePart == part);
        samePart.part.ids.push_back(rim);
        CHECK(samePart != part);

        prefab_reference otherOutside = outside;
        otherOutside.outside = ecs::entity{8, 1};
        CHECK(otherOutside != outside);
    }
}
