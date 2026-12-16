#include "conjure/testing/doctest.h"

#include "conjure/ui/context.h"
#include "conjure/ui/instance.h"

#include <array>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::ui;

namespace {

    constexpr member_index INSTANCE_TEST_SCORE = 0;
    constexpr member_index INSTANCE_TEST_NAME = 1;
    constexpr u64 INSTANCE_TEST_CONTRACT = 0x1234'5678'9ABC'DEF0ull;
    const assets::asset_id INSTANCE_TEST_DOCUMENT(0x11, 0x22);

    const std::array<member_layout, 2> INSTANCE_TEST_MEMBERS = {
      member_layout{.defaultValue = value_view::of_int(0)},
      member_layout{.defaultValue = value_view::of_string("Player")},
    };

    instance_desc instance_test_desc() {
        return {.document = INSTANCE_TEST_DOCUMENT, .contractHash = INSTANCE_TEST_CONTRACT,
                .members = INSTANCE_TEST_MEMBERS};
    }

    class instance_test_sink final : public change_sink {
        public:
            std::vector<published_change> changes = {};

        public:
            void on_published(const published_change &change) override {
                changes.push_back(change);
            }
    };
}

TEST_SUITE("ui/instance") {

    TEST_CASE("ui_instance - keeps its document, contract hash, context and member defaults") {
        const ui_instance instance(GAME_CONTEXT, instance_test_desc());
        CHECK(instance.document() == INSTANCE_TEST_DOCUMENT);
        CHECK(instance.contract_hash() == INSTANCE_TEST_CONTRACT);
        CHECK(instance.context() == GAME_CONTEXT);
        CHECK(instance.store().member_count() == 2);
        CHECK(instance.store().read_published(INSTANCE_TEST_NAME).as_string() == "Player");
    }

    TEST_CASE("ui_instance - matches only its own contract hash") {
        const ui_instance instance(GAME_CONTEXT, instance_test_desc());
        CHECK(instance.matches(INSTANCE_TEST_CONTRACT));
        CHECK_FALSE(instance.matches(INSTANCE_TEST_CONTRACT + 1));
    }

    TEST_CASE("ui_instance - a moved instance keeps its values") {
        ui_instance first(GAME_CONTEXT, instance_test_desc());
        CONJURE_REQUIRE_OK(first.store().stage(INSTANCE_TEST_NAME, value_view::of_string("Moved"),
          change_origin::BACKEND, {}));
        const ui_instance second(std::move(first));
        CHECK(second.store().read_backend(INSTANCE_TEST_NAME).as_string() == "Moved");
        CHECK(second.document() == INSTANCE_TEST_DOCUMENT);
    }

    TEST_CASE("ui_instance - two STARTUP registrations of one document keep independent values") {
        // Acceptance 4's unit half: two registrations of the same document are two instances; a write to one never
        // reaches the other, and each publication names its own instance (subscriptions filter on it).
        ui_context context(GAME_CONTEXT, {});
        const core::result<instance_handle> firstCreated = context.create_instance(instance_test_desc());
        const core::result<instance_handle> secondCreated = context.create_instance(instance_test_desc());
        REQUIRE(firstCreated.has_value());
        REQUIRE(secondCreated.has_value());
        const instance_handle playerOne = firstCreated.value();
        const instance_handle playerTwo = secondCreated.value();
        CONJURE_REQUIRE_OK(context.register_instance("PlayerOneHud", playerOne));
        CONJURE_REQUIRE_OK(context.register_instance("PlayerTwoHud", playerTwo));
        CHECK(context.find_registered("PlayerOneHud") != context.find_registered("PlayerTwoHud"));

        CONJURE_REQUIRE_OK(context.stage(playerOne, INSTANCE_TEST_SCORE, value_view::of_int(10),
          change_origin::BACKEND, {}));
        CONJURE_REQUIRE_OK(context.stage(playerTwo, INSTANCE_TEST_NAME, value_view::of_string("Two"),
          change_origin::BACKEND, {}));
        instance_test_sink sink = {};
        CHECK(context.publish(1, sink) == 2);

        const ui_instance &one = CONJURE_REQUIRE_NOT_NULL(context.find(playerOne));
        const ui_instance &two = CONJURE_REQUIRE_NOT_NULL(context.find(playerTwo));
        CHECK(one.store().read_published(INSTANCE_TEST_SCORE).as_int() == 10);
        CHECK(one.store().read_published(INSTANCE_TEST_NAME).as_string() == "Player");
        CHECK(two.store().read_published(INSTANCE_TEST_SCORE).as_int() == 0);
        CHECK(two.store().read_published(INSTANCE_TEST_NAME).as_string() == "Two");
        REQUIRE(sink.changes.size() == 2);
        CHECK(sink.changes[0].instance == playerOne);
        CHECK(sink.changes[0].member == INSTANCE_TEST_SCORE);
        CHECK(sink.changes[1].instance == playerTwo);
        CHECK(sink.changes[1].member == INSTANCE_TEST_NAME);
    }
}
