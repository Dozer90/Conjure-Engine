#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/doctest.h"

#include "conjure/core/error.h"
#include "conjure/ui/store.h"

#include <array>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::ui;

namespace {

    constexpr member_index STORE_TEST_SCORE = 0;     // INT, SHARED, default 5
    constexpr member_index STORE_TEST_HEALTH = 1;    // FLOAT, INPUT, default 1
    constexpr member_index STORE_TEST_VOLUME = 2;    // FLOAT, OUTPUT, default 0.5
    constexpr member_index STORE_TEST_TITLE = 3;     // STRING, SHARED, default "Ready"
    constexpr member_index STORE_TEST_TINT = 4;      // COLOUR, SHARED
    constexpr member_index STORE_TEST_ICON = 5;      // ASSET, SHARED
    constexpr member_index STORE_TEST_VISIBLE = 6;   // BOOL, SHARED, default true

    const instance_handle STORE_TEST_OWNER = {.index = (1u << INSTANCE_SLOT_BITS) | 3u, .generation = 2};

    std::array<member_layout, 7> store_test_layout() {
        return {
          member_layout{.defaultValue = value_view::of_int(5)},
          member_layout{.defaultValue = value_view::of_float(1.0f), .direction = member_direction::INPUT},
          member_layout{.defaultValue = value_view::of_float(0.5f), .direction = member_direction::OUTPUT},
          member_layout{.defaultValue = value_view::of_string("Ready"), .capacity = 64},
          member_layout{.defaultValue = value_view::of_colour(math::vec4(1.0f))},
          member_layout{.defaultValue = value_view::of_asset({})},
          member_layout{.defaultValue = value_view::of_bool(true)},
        };
    }

    /// <summary>
    /// Records every published change and settled conflict; reserves room up front so recording allocates nothing.
    /// </summary>
    class store_test_sink final : public change_sink {
        public:
            std::vector<published_change> changes = {};
            std::vector<write_conflict> conflicts = {};

        public:
            store_test_sink() {
                changes.reserve(64);
                conflicts.reserve(64);
            }

        public:
            void on_published(const published_change &change) override {
                changes.push_back(change);
            }

            void on_conflict(const write_conflict &conflict) override {
                conflicts.push_back(conflict);
            }
    };

    struct store_fixture {
        std::array<member_layout, 7> layout = store_test_layout();
        presentation_store store{layout};
        store_test_sink sink = {};
        u64 frame = 1;

        u32 publish() {
            const u32 changed = store.publish(frame, STORE_TEST_OWNER, sink);
            ++frame;
            return changed;
        }

        core::result<void> backend(member_index member, const value_view &value) {
            return store.stage(member, value, change_origin::BACKEND, {});
        }

        core::result<void> user(member_index member, const value_view &value) {
            return store.stage(member, value, change_origin::USER, {});
        }

        core::result<void> frontend(
          member_index member,
          const value_view &value,
          const change_cause &cause = {},
          u32 writerTag = 0
        ) {
            return store.write_frontend(frame, member, value, cause, writerTag);
        }
    };

    /// <summary>
    /// A sink that breaks the rule: it stages into, then publishes, the store it is told about.
    /// </summary>
    class store_test_reentrant_sink final : public change_sink {
        public:
            presentation_store *store = nullptr;
            core::result<void> staged = core::result<void>::success();
            u32 republished = 1;

        public:
            void on_published(const published_change &change) override {
                staged = store->stage(change.member, value_view::of_int(99), change_origin::BACKEND, {});
                republished = store->publish(0, change.instance, *this);
            }
    };
}

TEST_SUITE("ui/store") {

    TEST_CASE("presentation_store - every member starts at its default, published and previous") {
        store_fixture fixture = {};
        CHECK(fixture.store.member_count() == 7);
        CHECK(fixture.store.read_published(STORE_TEST_SCORE).as_int() == 5);
        CHECK(fixture.store.read_previous(STORE_TEST_SCORE).as_int() == 5);
        CHECK(fixture.store.read_backend(STORE_TEST_TITLE).as_string() == "Ready");
        CHECK(fixture.store.read_previous(STORE_TEST_TITLE).as_string() == "Ready");
        CHECK(fixture.store.read_published(STORE_TEST_VISIBLE).as_bool());
        CHECK(fixture.store.flags(STORE_TEST_SCORE) == member_flags::NONE);
        CHECK(fixture.store.last_origin(STORE_TEST_SCORE) == change_origin::DEFAULT);
        CHECK(fixture.store.kind_of(STORE_TEST_TINT) == value_kind::COLOUR);
        CHECK(fixture.store.direction_of(STORE_TEST_HEALTH) == member_direction::INPUT);
        CHECK_FALSE(fixture.store.has_pending());
    }

    TEST_CASE("presentation_store - a staged write is read back at once and published at step 3") {
        store_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(10)));
        CHECK(fixture.store.read_backend(STORE_TEST_SCORE).as_int() == 10);
        CHECK(fixture.store.read_published(STORE_TEST_SCORE).as_int() == 5);
        CHECK(fixture.store.flags(STORE_TEST_SCORE) == member_flags::PENDING);
        CHECK(fixture.store.has_pending());

        CHECK(fixture.publish() == 1);
        CHECK(fixture.store.read_published(STORE_TEST_SCORE).as_int() == 10);
        CHECK(fixture.store.read_previous(STORE_TEST_SCORE).as_int() == 5);
        CHECK(fixture.store.flags(STORE_TEST_SCORE) == member_flags::CHANGED);
        CHECK(fixture.store.last_origin(STORE_TEST_SCORE) == change_origin::BACKEND);
        CHECK(fixture.store.last_change_frame(STORE_TEST_SCORE) == 1);
        CHECK_FALSE(fixture.store.has_pending());
        REQUIRE(fixture.sink.changes.size() == 1);
        CHECK(fixture.sink.changes[0].instance == STORE_TEST_OWNER);
        CHECK(fixture.sink.changes[0].member == STORE_TEST_SCORE);
        CHECK(fixture.sink.changes[0].origin == change_origin::BACKEND);
    }

    TEST_CASE("presentation_store - CHANGED lasts until the next publication") {
        store_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(10)));
        CHECK(fixture.publish() == 1);
        CHECK(fixture.publish() == 0);
        CHECK(fixture.store.flags(STORE_TEST_SCORE) == member_flags::NONE);
        CHECK(fixture.sink.changes.size() == 1);
    }

    TEST_CASE("presentation_store - writes that end where they started publish nothing (A-B-A)") {
        store_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(9)));
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(5)));
        CHECK(fixture.publish() == 0);
        CHECK(fixture.sink.changes.empty());
        CHECK(fixture.store.flags(STORE_TEST_SCORE) == member_flags::NONE);
        CHECK(fixture.store.last_origin(STORE_TEST_SCORE) == change_origin::DEFAULT);
    }

    TEST_CASE("presentation_store - several writes in a frame publish the last value once") {
        store_fixture fixture = {};
        for (i32 value = 6; value <= 9; ++value) {
            CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(value)));
        }
        CHECK(fixture.publish() == 1);
        CHECK(fixture.store.read_published(STORE_TEST_SCORE).as_int() == 9);
        CHECK(fixture.store.read_previous(STORE_TEST_SCORE).as_int() == 5);
    }

    TEST_CASE("presentation_store - a user edit from 5 to 7 clamped back to 5 by the backend publishes nothing") {
        store_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.user(STORE_TEST_SCORE, value_view::of_int(7)));
        CHECK(fixture.store.read_backend(STORE_TEST_SCORE).as_int() == 7);
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(5)));
        CHECK(fixture.store.flags(STORE_TEST_SCORE) == (member_flags::PENDING | member_flags::CONFLICT));
        CHECK(fixture.publish() == 0);
        CHECK(fixture.sink.changes.empty());
        CHECK(fixture.store.read_published(STORE_TEST_SCORE).as_int() == 5);
        CHECK(fixture.store.flags(STORE_TEST_SCORE) == member_flags::NONE);
        REQUIRE(fixture.sink.conflicts.size() == 1);
        CHECK(fixture.sink.conflicts[0].member == STORE_TEST_SCORE);
        CHECK(fixture.sink.conflicts[0].winnerOrigin == change_origin::BACKEND);
        CHECK_FALSE(fixture.sink.conflicts[0].published);
    }

    TEST_CASE("presentation_store - a settled conflict names both writers, published or not") {
        store_fixture fixture = {};
        const change_cause edit = {.placeInstance = 3, .placeNode = 12, .method = change_method::DIRECT};
        const change_cause correction = {.method = change_method::SCRIPT};
        CONJURE_REQUIRE_OK(fixture.store.stage(STORE_TEST_SCORE, value_view::of_int(7), change_origin::USER, edit, 4));
        CONJURE_REQUIRE_OK(fixture.store.stage(STORE_TEST_SCORE, value_view::of_int(6), change_origin::BACKEND,
          correction, 9));
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_TITLE, value_view::of_string("No conflict")));
        CHECK(fixture.publish() == 2);
        REQUIRE(fixture.sink.conflicts.size() == 1);
        const write_conflict &conflict = fixture.sink.conflicts[0];
        CHECK(conflict.instance == STORE_TEST_OWNER);
        CHECK(conflict.member == STORE_TEST_SCORE);
        CHECK(conflict.winnerOrigin == change_origin::BACKEND);
        CHECK(conflict.winnerCause == correction);
        CHECK(conflict.winnerTag == 9);
        CHECK(conflict.userCause == edit);
        CHECK(conflict.userTag == 4);
        CHECK(conflict.published);
        REQUIRE(fixture.sink.changes.size() == 2);
        CHECK(fixture.sink.changes[0].writerTag == 9);
        CHECK(fixture.sink.changes[0].cause == correction);
    }

    TEST_CASE("presentation_store - an equal publication keeps the published value's cause and writer") {
        store_fixture fixture = {};
        const change_cause edit = {.placeInstance = 3, .placeNode = 12, .method = change_method::DIRECT};
        CONJURE_REQUIRE_OK(fixture.store.stage(STORE_TEST_SCORE, value_view::of_int(7), change_origin::USER, edit, 4));
        CHECK(fixture.publish() == 1);

        // A-B-A: another writer stages the published value again.
        CONJURE_REQUIRE_OK(fixture.store.stage(STORE_TEST_SCORE, value_view::of_int(7), change_origin::BACKEND, {}, 9));
        CHECK(fixture.store.last_cause(STORE_TEST_SCORE) == change_cause{});
        CHECK(fixture.store.last_writer(STORE_TEST_SCORE) == 9);
        CHECK(fixture.publish() == 0);
        CHECK(fixture.store.last_origin(STORE_TEST_SCORE) == change_origin::USER);
        CHECK(fixture.store.last_cause(STORE_TEST_SCORE) == edit);
        CHECK(fixture.store.last_writer(STORE_TEST_SCORE) == 4);

        // The clamp-back row: a user edit the backend returns to the published value.
        const change_cause second = {.placeInstance = 3, .placeNode = 13, .method = change_method::DIRECT};
        CONJURE_REQUIRE_OK(fixture.store.stage(STORE_TEST_SCORE, value_view::of_int(8), change_origin::USER, second,
          5));
        CONJURE_REQUIRE_OK(fixture.store.stage(STORE_TEST_SCORE, value_view::of_int(7), change_origin::BACKEND, {}, 9));
        CHECK(fixture.publish() == 0);
        CHECK(fixture.store.last_origin(STORE_TEST_SCORE) == change_origin::USER);
        CHECK(fixture.store.last_cause(STORE_TEST_SCORE) == edit);
        CHECK(fixture.store.last_writer(STORE_TEST_SCORE) == 4);
    }

    TEST_CASE("presentation_store - a frontend write over a staged value keeps the cause of what it published") {
        store_fixture fixture = {};
        const change_cause staged = {.method = change_method::SCRIPT};
        const change_cause frontend = {.placeInstance = 3, .placeNode = 2, .method = change_method::INDIRECT};
        CONJURE_REQUIRE_OK(fixture.store.stage(STORE_TEST_SCORE, value_view::of_int(9), change_origin::BACKEND,
          staged, 9));
        CONJURE_REQUIRE_OK(fixture.frontend(STORE_TEST_SCORE, value_view::of_int(9), frontend, 2));
        CHECK(fixture.store.last_cause(STORE_TEST_SCORE) == staged);
        CHECK(fixture.publish() == 0);
        CHECK(fixture.store.last_origin(STORE_TEST_SCORE) == change_origin::FRONTEND);
        CHECK(fixture.store.last_cause(STORE_TEST_SCORE) == frontend);
        CHECK(fixture.store.last_writer(STORE_TEST_SCORE) == 2);
    }

    TEST_CASE("presentation_store - an accepted user edit publishes once, as a direct change") {
        store_fixture fixture = {};
        const change_cause cause = {.placeInstance = 3, .placeNode = 12, .method = change_method::DIRECT};
        CONJURE_REQUIRE_OK(fixture.store.stage(STORE_TEST_SCORE, value_view::of_int(7), change_origin::USER, cause));
        CHECK(fixture.publish() == 1);
        REQUIRE(fixture.sink.changes.size() == 1);
        CHECK(fixture.sink.changes[0].origin == change_origin::USER);
        CHECK(method_of(fixture.sink.changes[0].origin) == change_method::DIRECT);
        CHECK(fixture.sink.changes[0].cause == cause);
        CHECK(fixture.store.last_cause(STORE_TEST_SCORE) == cause);
        CHECK(fixture.store.read_published(STORE_TEST_SCORE).as_int() == 7);
    }

    TEST_CASE("presentation_store - a backend correction that differs wins and publishes once") {
        store_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.user(STORE_TEST_SCORE, value_view::of_int(7)));
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(6)));
        CHECK(fixture.publish() == 1);
        REQUIRE(fixture.sink.changes.size() == 1);
        CHECK(fixture.sink.changes[0].origin == change_origin::BACKEND);
        CHECK(fixture.store.read_published(STORE_TEST_SCORE).as_int() == 6);
    }

    TEST_CASE("presentation_store - FLOAT NaN and -0 rewrites publish nothing") {
        store_fixture fixture = {};
        const f32 quiet = std::numeric_limits<f32>::quiet_NaN();
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_HEALTH, value_view::of_float(quiet)));
        CHECK(fixture.publish() == 1);
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_HEALTH, value_view::of_float(-quiet)));
        CHECK(fixture.publish() == 0);

        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_HEALTH, value_view::of_float(0.0f)));
        CHECK(fixture.publish() == 1);
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_HEALTH, value_view::of_float(-0.0f)));
        CHECK(fixture.publish() == 0);
    }

    TEST_CASE("presentation_store - STRING compares bytes and keeps published, previous and pending apart") {
        store_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_TITLE, value_view::of_string("One")));
        CHECK(fixture.publish() == 1);
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_TITLE, value_view::of_string("Two")));
        CHECK(fixture.store.read_backend(STORE_TEST_TITLE).as_string() == "Two");
        CHECK(fixture.store.read_published(STORE_TEST_TITLE).as_string() == "One");
        CHECK(fixture.store.read_previous(STORE_TEST_TITLE).as_string() == "Ready");
        CHECK(fixture.publish() == 1);
        CHECK(fixture.store.read_published(STORE_TEST_TITLE).as_string() == "Two");
        CHECK(fixture.store.read_previous(STORE_TEST_TITLE).as_string() == "One");

        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_TITLE, value_view::of_string("Three")));
        CHECK(fixture.publish() == 1);
        CHECK(fixture.store.read_published(STORE_TEST_TITLE).as_string() == "Three");
        CHECK(fixture.store.read_previous(STORE_TEST_TITLE).as_string() == "Two");

        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_TITLE, value_view::of_string(std::string("Three"))));
        CHECK(fixture.publish() == 0);
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_TITLE, value_view::of_string("three")));
        CHECK(fixture.publish() == 1);
    }

    TEST_CASE("presentation_store - a value read back from the store can be written again") {
        store_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_TITLE, value_view::of_string("Kept")));
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_TITLE, fixture.store.read_backend(STORE_TEST_TITLE)));
        CHECK(fixture.store.read_backend(STORE_TEST_TITLE).as_string() == "Kept");
        CHECK(fixture.publish() == 1);
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_TITLE, fixture.store.read_previous(STORE_TEST_TITLE)));
        CHECK(fixture.store.read_backend(STORE_TEST_TITLE).as_string() == "Ready");
        CHECK(fixture.publish() == 1);
        CHECK(fixture.store.read_published(STORE_TEST_TITLE).as_string() == "Ready");
    }

    TEST_CASE("presentation_store - STRING takes 64 KiB and refuses one byte more") {
        store_fixture fixture = {};
        const std::string atCap(MAX_STRING_BYTES, 'x');
        CONJURE_CHECK_OK(fixture.backend(STORE_TEST_TITLE, value_view::of_string(atCap)));
        CHECK(fixture.store.read_backend(STORE_TEST_TITLE).as_string().size() == MAX_STRING_BYTES);

        const std::string overCap(MAX_STRING_BYTES + 1u, 'y');
        const core::result<void> refused = fixture.backend(STORE_TEST_TITLE, value_view::of_string(overCap));
        CHECK(testing::has_error(refused, core::error_code::INVALID_ARGUMENT));
        CHECK(fixture.store.read_backend(STORE_TEST_TITLE).as_string() == atCap);
        CHECK(fixture.publish() == 1);
        CHECK(fixture.store.read_published(STORE_TEST_TITLE).as_string().size() == MAX_STRING_BYTES);
    }

    TEST_CASE("presentation_store - directions refuse the writers they exclude") {
        store_fixture fixture = {};
        CONJURE_CHECK_ERROR(fixture.backend(STORE_TEST_VOLUME, value_view::of_float(0.2f)), ui_error::READ_ONLY);
        CONJURE_CHECK_ERROR(fixture.user(STORE_TEST_HEALTH, value_view::of_float(0.2f)), ui_error::READ_ONLY);
        CONJURE_CHECK_ERROR(fixture.frontend(STORE_TEST_HEALTH, value_view::of_float(0.2f)),
          ui_error::READ_ONLY);
        CHECK_FALSE(fixture.store.has_pending());

        CONJURE_CHECK_OK(fixture.backend(STORE_TEST_HEALTH, value_view::of_float(0.2f)));
        CONJURE_CHECK_OK(fixture.user(STORE_TEST_VOLUME, value_view::of_float(0.8f)));
        CONJURE_CHECK_OK(fixture.store.stage(STORE_TEST_VOLUME, value_view::of_float(0.9f), change_origin::EDITOR, {}));
        CONJURE_CHECK_OK(fixture.store.stage(STORE_TEST_HEALTH, value_view::of_float(0.3f), change_origin::AGENT, {}));
        CHECK(fixture.publish() == 2);
    }

    TEST_CASE("presentation_store - FRONTEND and DEFAULT writes are never staged") {
        store_fixture fixture = {};
        CONJURE_CHECK_ERROR(fixture.store.stage(STORE_TEST_SCORE, value_view::of_int(1), change_origin::FRONTEND, {}),
          core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(fixture.store.stage(STORE_TEST_SCORE, value_view::of_int(1), change_origin::DEFAULT, {}),
          core::error_code::INVALID_ARGUMENT);
        CHECK_FALSE(fixture.store.has_pending());
    }

    TEST_CASE("presentation_store - a value of another kind or an unknown member is refused") {
        store_fixture fixture = {};
        CONJURE_CHECK_ERROR(fixture.backend(STORE_TEST_SCORE, value_view::of_float(1.0f)), ui_error::KIND_MISMATCH);
        CONJURE_CHECK_ERROR(fixture.backend(STORE_TEST_TITLE, value_view::of_int(1)), ui_error::KIND_MISMATCH);
        CONJURE_CHECK_ERROR(fixture.backend(7, value_view::of_int(1)), ui_error::UNKNOWN_MEMBER);
        CONJURE_CHECK_ERROR(fixture.backend(NO_MEMBER, value_view::of_int(1)), ui_error::UNKNOWN_MEMBER);
        CHECK_FALSE(fixture.store.has_pending());
    }

    TEST_CASE("presentation_store - a frontend write is published at once and marked CHANGED") {
        store_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.frontend(STORE_TEST_VOLUME, value_view::of_float(0.75f)));
        CHECK(fixture.store.read_published(STORE_TEST_VOLUME).as_float() == 0.75f);
        CHECK(fixture.store.read_backend(STORE_TEST_VOLUME).as_float() == 0.75f);
        CHECK(fixture.store.read_previous(STORE_TEST_VOLUME).as_float() == 0.5f);
        CHECK(fixture.store.flags(STORE_TEST_VOLUME) == member_flags::CHANGED);
        CHECK(fixture.store.last_origin(STORE_TEST_VOLUME) == change_origin::FRONTEND);
        CHECK_FALSE(fixture.store.has_pending());
        CHECK(fixture.sink.changes.empty());

        CONJURE_REQUIRE_OK(fixture.frontend(STORE_TEST_TITLE, value_view::of_string("Edited")));
        CHECK(fixture.store.read_published(STORE_TEST_TITLE).as_string() == "Edited");
        CHECK(fixture.store.read_previous(STORE_TEST_TITLE).as_string() == "Ready");
    }

    TEST_CASE("presentation_store - a frontend write records the frame it was written in") {
        store_fixture fixture = {};
        fixture.frame = 3;
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(10)));
        CHECK(fixture.publish() == 1);
        CHECK(fixture.store.last_change_frame(STORE_TEST_SCORE) == 3);
        CONJURE_REQUIRE_OK(fixture.store.write_frontend(9, STORE_TEST_SCORE, value_view::of_int(11), {}));
        CHECK(fixture.store.last_change_frame(STORE_TEST_SCORE) == 9);
        CHECK(fixture.store.last_origin(STORE_TEST_SCORE) == change_origin::FRONTEND);
    }

    TEST_CASE("presentation_store - a sink that stages or publishes inside publish asserts and is refused") {
        store_fixture fixture = {};
        store_test_reentrant_sink sink = {};
        sink.store = &fixture.store;
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(10)));
        u32 changed = 0;
        {
            // Both calls assert, then refuse; only the asserts depend on the build.
#if CONJURE_ASSERTS_ENABLED
            testing::expect_assert asserts = {};
#endif
            changed = fixture.store.publish(1, STORE_TEST_OWNER, sink);
#if CONJURE_ASSERTS_ENABLED
            CHECK(asserts.count() == 2);
#endif
        }
        CHECK(changed == 1);
        CONJURE_CHECK_ERROR(sink.staged, core::error_code::INVALID_STATE);
        CHECK(sink.republished == 0);
        CHECK_FALSE(fixture.store.has_pending());
        CHECK(fixture.store.read_published(STORE_TEST_SCORE).as_int() == 10);
        CONJURE_CHECK_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(12)));
        CHECK(fixture.publish() == 1);
    }

    TEST_CASE("presentation_store - a frontend write of the published value changes nothing") {
        store_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.frontend(STORE_TEST_VOLUME, value_view::of_float(0.5f)));
        CHECK(fixture.store.flags(STORE_TEST_VOLUME) == member_flags::NONE);
        CHECK(fixture.store.last_origin(STORE_TEST_VOLUME) == change_origin::DEFAULT);
    }

    TEST_CASE("presentation_store - changes publish in member order with each kind") {
        store_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_VISIBLE, value_view::of_bool(false)));
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_ICON, value_view::of_asset(assets::asset_id(1, 1))));
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_TINT, value_view::of_colour(math::vec4(0.5f))));
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(1)));
        CHECK(fixture.publish() == 4);
        REQUIRE(fixture.sink.changes.size() == 4);
        CHECK(fixture.sink.changes[0].member == STORE_TEST_SCORE);
        CHECK(fixture.sink.changes[1].member == STORE_TEST_TINT);
        CHECK(fixture.sink.changes[2].member == STORE_TEST_ICON);
        CHECK(fixture.sink.changes[3].member == STORE_TEST_VISIBLE);
        CHECK_FALSE(fixture.store.read_published(STORE_TEST_VISIBLE).as_bool());
        CHECK(fixture.store.read_published(STORE_TEST_ICON).as_asset() == assets::asset_id(1, 1));
        CHECK(fixture.store.read_published(STORE_TEST_TINT).as_colour() == math::vec4(0.5f));
    }

    TEST_CASE("presentation_store - every kind is staged, published and notified once") {
        const auto record = std::make_shared<const record_type>(record_type{
          .fields = {{.kind = value_kind::STRING}, {.kind = value_kind::INT}}
        });
        const auto item = [](std::string_view name, i32 count) {
            std::string fields = {};
            append_field(fields, value_view::of_string(name));
            append_field(fields, value_view::of_int(count));
            return fields;
        };
        const auto text = [](std::string_view key) {
            std::string fields = {};
            append_field(fields, value_view::of_string(key));
            return fields;
        };
        const auto rows = [&item](i32 count) {
            list_writer writer = {};
            for (i32 row = 0; row < count; ++row) {
                writer.add_row(item("row", row));
            }
            return std::string(writer.finish().bytes());
        };
        const std::string sword = item("sword", 1);
        const std::string bow = item("a longer name than any small string buffer holds", 2);
        const std::string first = text("hud.first");
        const std::string second = text("hud.second");
        const std::string three = rows(3);
        const std::string none = rows(0);

        // Each member's default, and the value written over it.
        const std::vector<std::pair<value_view, value_view>> values = {
          {value_view::of_bool(false), value_view::of_bool(true)},
          {value_view::of_int(1), value_view::of_int(2)},
          {value_view::of_float(1.0f), value_view::of_float(2.0f)},
          {value_view::of_enum(1), value_view::of_enum(2)},
          {value_view::of_colour(math::vec4(0.0f)), value_view::of_colour(math::vec4(1.0f))},
          {value_view::of_string("a"), value_view::of_string("b")},
          {value_view::of_bytes(value_kind::LOCALISED_TEXT, first),
           value_view::of_bytes(value_kind::LOCALISED_TEXT, second)},
          {value_view::of_asset({}), value_view::of_asset(assets::asset_id(1, 2))},
          {value_view::of_id(1), value_view::of_id(2)},
          {value_view::of_datetime(1), value_view::of_datetime(2)},
          {value_view::of_anchor({}), value_view::of_anchor({.entity = 3, .offset = math::vec3(1.0f)})},
          {value_view::of_bytes(value_kind::RECORD, sword), value_view::of_bytes(value_kind::RECORD, bow)},
          {value_view::of_bytes(value_kind::LIST, three), value_view::of_bytes(value_kind::LIST, none)},
          {value_view::of_duration(1), value_view::of_duration(2)},
        };
        std::vector<member_layout> layout = {};
        for (const std::pair<value_view, value_view> &value : values) {
            REQUIRE(value.first.kind() == value.second.kind());
            layout.push_back(member_layout{.defaultValue = value.first, .enumValues = 3, .record = record});
        }
        presentation_store store(layout);
        store_test_sink sink = {};
        for (usize index = 0; index < values.size(); ++index) {
            const member_index member = static_cast<member_index>(index);
            const value_view &initial = values[index].first;
            const value_view &written = values[index].second;
            CAPTURE(value_kind_name(initial.kind()));
            CHECK(store.kind_of(member) == static_cast<value_kind>(index));
            CHECK(values_equal(store.read_published(member), initial));
            CONJURE_REQUIRE_OK(store.stage(member, initial, change_origin::BACKEND, {}));
            CONJURE_REQUIRE_OK(store.stage(member, written, change_origin::BACKEND, {}));
            CHECK(values_equal(store.read_backend(member), written));
            CHECK(values_equal(store.read_published(member), initial));
        }
        CHECK(store.publish(1, STORE_TEST_OWNER, sink) == values.size());
        REQUIRE(sink.changes.size() == values.size());
        for (usize index = 0; index < values.size(); ++index) {
            const member_index member = static_cast<member_index>(index);
            const value_view &initial = values[index].first;
            const value_view &written = values[index].second;
            CAPTURE(value_kind_name(initial.kind()));
            CHECK(sink.changes[index].member == member);
            CHECK(values_equal(store.read_published(member), written));
            CHECK(values_equal(store.read_previous(member), initial));
            CONJURE_REQUIRE_OK(store.stage(member, written, change_origin::BACKEND, {}));
        }
        CHECK(store.publish(2, STORE_TEST_OWNER, sink) == 0);
        for (usize index = 0; index < values.size(); ++index) {
            const member_index member = static_cast<member_index>(index);
            CONJURE_REQUIRE_OK(store.write_frontend(3, member, values[index].first, {}));
            CHECK(values_equal(store.read_published(member), values[index].first));
            CHECK(values_equal(store.read_previous(member), values[index].second));
        }
    }

    TEST_CASE("presentation_store - a value that does not fit its member's type is refused and changes nothing") {
        const auto record = std::make_shared<const record_type>(record_type{.fields = {{.kind = value_kind::INT}}});
        std::string whole = {};
        append_field(whole, value_view::of_int(1));
        std::string wrong = {};
        append_field(wrong, value_view::of_float(1.0f));
        const std::array<member_layout, 4> layout = {
          member_layout{.defaultValue = value_view::of_enum(1), .enumValues = 2},
          member_layout{.defaultValue = value_view::of_bytes(value_kind::RECORD, whole), .record = record},
          member_layout{.defaultValue = value_view::zero_of(value_kind::LIST), .record = record},
          member_layout{.defaultValue = value_view::of_datetime(0)},
        };
        presentation_store store(layout);
        const auto stage = [&store](member_index member, const value_view &value) {
            return store.stage(member, value, change_origin::BACKEND, {});
        };
        CONJURE_CHECK_ERROR(stage(0, value_view::of_enum(2)), core::error_code::INVALID_ARGUMENT);
        const core::result<void> refused = stage(1, value_view::of_bytes(value_kind::RECORD, wrong));
        CONJURE_CHECK_ERROR(refused, core::error_code::INVALID_ARGUMENT);
        CHECK(refused.get_error().message().find("member 1: field 0 of a record is INT, not FLOAT") !=
              std::string::npos);
        CONJURE_CHECK_ERROR(
          stage(3, value_view::of_datetime(std::numeric_limits<i64>::max())),
          core::error_code::INVALID_ARGUMENT
        );
        list_writer writer = {};
        for (u32 row = 0; row <= MAX_LIST_ROWS; ++row) {
            writer.add_row(whole);
        }
        CONJURE_CHECK_ERROR(stage(2, writer.finish()), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(store.write_frontend(1, 2, writer.finish(), {}), core::error_code::INVALID_ARGUMENT);
        CHECK_FALSE(store.has_pending());
        CHECK(list_view(store.read_published(2).bytes()).size() == 0);
    }

    TEST_CASE("presentation_store - a steady frame of staging and publishing allocates nothing") {
        // The warm-up text is short enough for every standard library's small-string buffer, so no STRING buffer
        // holds a heap block before the gated loop: the loop's texts, longer than any small-string buffer and under
        // the member's 64-byte capacity, pass through all three rotating buffers and allocate unless the store
        // reserved the declared capacity in each.
        store_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_TITLE, value_view::of_string("b")));
        CONJURE_REQUIRE_OK(fixture.backend(STORE_TEST_SCORE, value_view::of_int(1)));
        CHECK(fixture.publish() == 2);
        fixture.sink.changes.clear();
        std::array<char, 64> text = {};
        CONJURE_CHECK_NO_ALLOCATIONS({
            for (usize frame = 0; frame < 8; ++frame) {
                text.fill(static_cast<char>('c' + frame));
                const std::string_view staged(text.data(), 40 + frame * 2);
                (void)fixture.backend(STORE_TEST_TITLE, value_view::of_string(staged));
                (void)fixture.backend(STORE_TEST_SCORE, value_view::of_int(static_cast<i32>(frame) + 2));
                (void)fixture.publish();
            }
        });
        CHECK(fixture.sink.changes.size() == 16);
        CHECK(fixture.store.read_published(STORE_TEST_TITLE).as_string() == std::string(54, 'j'));
    }

    TEST_CASE("presentation_store - a list written every frame within its capacity allocates nothing") {
        const auto record = std::make_shared<const record_type>(record_type{.fields = {{.kind = value_kind::INT}}});
        const std::array<member_layout, 1> layout = {
          member_layout{.defaultValue = value_view::zero_of(value_kind::LIST), .capacity = 256, .record = record}
        };
        presentation_store store(layout);
        store_test_sink sink = {};
        list_writer writer = {};
        std::string row = {};
        const auto write = [&](i32 frame) {
            writer.clear();
            for (i32 index = 0; index < 20; ++index) {
                row.clear();
                append_field(row, value_view::of_int(frame + index));
                writer.add_row(row);
            }
            CHECK(store.stage(0, writer.finish(), change_origin::BACKEND, {}).has_value());
            CHECK(store.publish(static_cast<u64>(frame), STORE_TEST_OWNER, sink) == 1);
        };
        write(1);       // the writer's own room; the store's three buffers are reserved
        CONJURE_CHECK_NO_ALLOCATIONS({
            write(2);
            write(3);
            write(4);
        });
        CHECK(list_view(store.read_published(0).bytes()).size() == 20);
    }
}
