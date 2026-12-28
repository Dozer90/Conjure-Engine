#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "bindings_test_support.h"
#include "ui_test_support.h"

#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/call_counters.h"
#include "conjure/bindings/native_api_entries.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/math.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/engine/engine_context.h"
#include "conjure/platform/event.h"
#include "conjure/scripting/native_api.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_runtime.h"
#include "conjure/ui/value.h"

#include <array>
#include <cstdint>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// ui_* (docs/design/19_ui_system.md 8.2, 8.4, 8.6, 8.8) over the HUD fixture of tests/ui/data in a GAME context:
// every value kind round-trips and a read sees this frame's write; a wrong contract hash, a dead instance, a member
// of another kind and a write to an OUTPUT member fail with their statuses and write nothing; the string entries
// keep the caller's buffer and the 64 KiB cap; subscriptions carry the managed slot and generation; ShowScreen
// presents at the next publication; a null output or value and a call off the main thread change nothing; and
// without a UI runtime every entry is the NOT_SUPPORTED stub.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    // The HUD fixture's member indices: properties in id order, then its event.
    constexpr int32_t UI_BINDINGS_HEALTH = 0;
    constexpr int32_t UI_BINDINGS_PLAYER_NAME = 2;
    constexpr int32_t UI_BINDINGS_SHOW_HINT = 3;
    constexpr int32_t UI_BINDINGS_TINT = 4;
    constexpr int32_t UI_BINDINGS_PORTRAIT = 5;
    constexpr int32_t UI_BINDINGS_SPEED = 6;
    constexpr int32_t UI_BINDINGS_PAUSE_CLICKED = 7;

    [[nodiscard]] bool ui_bindings_equal(const conjure_vec4 &left, const conjure_vec4 &right) noexcept {
        return left.x == right.x && left.y == right.y && left.z == right.z && left.w == right.w;
    }

    /// <summary>
    /// A UI runtime holding the HUD fixture, registered as "Hud" in the GAME context, behind a bare fixture whose
    /// table was filled with the runtime in its context. The UI members come first so the fixture, which clears the
    /// active context, is destroyed before the runtime it names.
    /// </summary>
    class ui_bindings_rig {
        public:
            ui::testing::ui_import_fixture documents = {};
            ui::ui_document hud;
            ui::ui_runtime runtime;
            bare_fixture fixture;
            ui::instance_handle instance = {};
            u64 contract = 0;
            u64 frameIndex = 0;

        public:
            ui_bindings_rig() :
                hud(documents.hud()),
                runtime(ui::runtime_desc{}),
                fixture(bare_fixture_options{.fill = false}) {
                fixture.context.ui = &runtime;
                fixture.fill();
                const core::result<ui::instance_handle> created = runtime.create_instance(ui::GAME_CONTEXT, hud);
                REQUIRE(created.has_value());
                instance = created.value();
                CONJURE_REQUIRE_OK(runtime.register_instance(ui::GAME_CONTEXT, "Hud", instance));
                contract = hud.contract_hash();
            }

        public:
            [[nodiscard]] conjure_native_api &api() noexcept {
                return fixture.api();
            }

            [[nodiscard]] u64 handle() const noexcept {
                return instance.to_u64();
            }

            /// <summary>
            /// Step 2's take, then step 3; returns the records taken.
            /// </summary>
            [[nodiscard]] std::vector<ui::event_delivery> frame() {
                std::vector<ui::event_delivery> records = {};
                std::vector<std::byte> payload = {};
                runtime.take_events(records, payload);
                runtime.publish(++frameIndex);
                return records;
            }

            [[nodiscard]] std::string get_string(int32_t member) {
                std::array<char, 64> buffer = {};
                const int32_t needed = api().ui_get_string(
                  handle(),
                  contract,
                  member,
                  buffer.data(),
                  static_cast<int32_t>(buffer.size())
                );
                REQUIRE(needed >= 0);
                REQUIRE(needed <= static_cast<int32_t>(buffer.size()));
                return std::string(buffer.data(), static_cast<usize>(needed));
            }
    };
}

TEST_SUITE("bindings/ui_bindings") {

    TEST_CASE("ui_* - every value kind round-trips and a read sees this frame's write") {
        ui_bindings_rig rig = {};
        conjure_native_api &api = rig.api();

        int32_t health = 0;
        REQUIRE(api.ui_get_i32(rig.handle(), rig.contract, UI_BINDINGS_HEALTH, &health) == 0);
        CHECK(health == 100);
        REQUIRE(api.ui_set_i32(rig.handle(), rig.contract, UI_BINDINGS_HEALTH, 42) == 0);
        REQUIRE(api.ui_get_i32(rig.handle(), rig.contract, UI_BINDINGS_HEALTH, &health) == 0);
        CHECK(health == 42);

        float speed = 0.0f;
        REQUIRE(api.ui_set_f32(rig.handle(), rig.contract, UI_BINDINGS_SPEED, 2.25f) == 0);
        REQUIRE(api.ui_get_f32(rig.handle(), rig.contract, UI_BINDINGS_SPEED, &speed) == 0);
        CHECK(speed == 2.25f);

        CHECK(api.ui_get_bool(rig.handle(), rig.contract, UI_BINDINGS_SHOW_HINT) == 0);
        REQUIRE(api.ui_set_bool(rig.handle(), rig.contract, UI_BINDINGS_SHOW_HINT, 7) == 0);
        CHECK(api.ui_get_bool(rig.handle(), rig.contract, UI_BINDINGS_SHOW_HINT) == 1);

        CHECK(rig.get_string(UI_BINDINGS_PLAYER_NAME) == "Player");
        const std::string_view name = "Ada \xC3\xA9";
        REQUIRE(
          api.ui_set_string(
            rig.handle(),
            rig.contract,
            UI_BINDINGS_PLAYER_NAME,
            name.data(),
            static_cast<int32_t>(name.size())
          )
          == 0
        );
        CHECK(rig.get_string(UI_BINDINGS_PLAYER_NAME) == name);
        // A null pointer with length 0 is the empty string.
        REQUIRE(api.ui_set_string(rig.handle(), rig.contract, UI_BINDINGS_PLAYER_NAME, nullptr, 0) == 0);
        CHECK(rig.get_string(UI_BINDINGS_PLAYER_NAME).empty());

        conjure_uuid portrait = {};
        REQUIRE(api.ui_get_asset(rig.handle(), rig.contract, UI_BINDINGS_PORTRAIT, &portrait) == 0);
        CHECK(portrait.high == ui::testing::PORTRAIT_ID.high());
        CHECK(portrait.low == ui::testing::PORTRAIT_ID.low());
        const conjure_uuid replaced = {.high = 0x55, .low = 0x66};
        REQUIRE(api.ui_set_asset(rig.handle(), rig.contract, UI_BINDINGS_PORTRAIT, &replaced) == 0);
        REQUIRE(api.ui_get_asset(rig.handle(), rig.contract, UI_BINDINGS_PORTRAIT, &portrait) == 0);
        CHECK(portrait.high == 0x55);
        CHECK(portrait.low == 0x66);

        conjure_vec4 tint = {};
        REQUIRE(api.ui_get_colour(rig.handle(), rig.contract, UI_BINDINGS_TINT, &tint) == 0);
        CHECK(ui_bindings_equal(tint, conjure_vec4{1.0f, 1.0f, 1.0f, 1.0f}));

        // The writes publish at step 3 and read the same afterwards.
        CHECK(rig.frame().empty());
        REQUIRE(api.ui_get_i32(rig.handle(), rig.contract, UI_BINDINGS_HEALTH, &health) == 0);
        CHECK(health == 42);
    }

    TEST_CASE("ui_set_colour - an INPUT colour round-trips and an OUTPUT one is READ_ONLY and keeps its value") {
        ui_bindings_rig rig = {};
        conjure_native_api &api = rig.api();
        const conjure_vec4 red = {1.0f, 0.0f, 0.0f, 0.5f};
        CHECK(
          api.ui_set_colour(rig.handle(), rig.contract, UI_BINDINGS_TINT, &red)
          == to_status(bindings_error::READ_ONLY)
        );
        CHECK(last_error_code() == bindings_error::READ_ONLY);
        conjure_vec4 tint = {};
        REQUIRE(api.ui_get_colour(rig.handle(), rig.contract, UI_BINDINGS_TINT, &tint) == 0);
        CHECK(ui_bindings_equal(tint, conjure_vec4{1.0f, 1.0f, 1.0f, 1.0f}));

        // The same document with Tint written by Game code.
        std::string text = ui::testing::read_fixture("gameplay_hud.ui.json");
        const std::string_view output = R"("name": "Tint", "kind": "COLOUR", "direction": "out")";
        const usize at = text.find(output);
        REQUIRE(at != std::string::npos);
        text.replace(at, output.size(), R"("name": "Tint", "kind": "COLOUR", "direction": "in")");
        const assets::imported_asset cooked = rig.documents.cook("input_tint.ui.json", text);
        const core::result<ui::ui_document> inputTint = rig.documents.load<ui::ui_document>(cooked.payload);
        REQUIRE(inputTint.has_value());
        const core::result<ui::instance_handle> created =
          rig.runtime.create_instance(ui::GAME_CONTEXT, inputTint.value());
        REQUIRE(created.has_value());
        const u64 other = created.value().to_u64();
        const u64 otherContract = inputTint.value().contract_hash();
        REQUIRE(api.ui_set_colour(other, otherContract, UI_BINDINGS_TINT, &red) == 0);
        REQUIRE(api.ui_get_colour(other, otherContract, UI_BINDINGS_TINT, &tint) == 0);
        CHECK(ui_bindings_equal(tint, red));
        CHECK(
          api.ui_set_colour(other, otherContract, UI_BINDINGS_TINT, nullptr)
          == to_status(bindings_error::INVALID_ARGUMENT)
        );
    }

    TEST_CASE("ui_* - a wrong value kind is KIND_MISMATCH and writes nothing") {
        ui_bindings_rig rig = {};
        conjure_native_api &api = rig.api();
        // A set of another kind leaves the member as it was.
        CHECK(
          api.ui_set_f32(rig.handle(), rig.contract, UI_BINDINGS_HEALTH, 3.0f)
          == to_status(bindings_error::KIND_MISMATCH)
        );
        CHECK(last_error_code() == bindings_error::KIND_MISMATCH);
        int32_t health = 0;
        REQUIRE(api.ui_get_i32(rig.handle(), rig.contract, UI_BINDINGS_HEALTH, &health) == 0);
        CHECK(health == 100);
        CHECK(
          api.ui_set_bool(rig.handle(), rig.contract, UI_BINDINGS_PLAYER_NAME, 1)
          == to_status(bindings_error::KIND_MISMATCH)
        );
        CHECK(rig.get_string(UI_BINDINGS_PLAYER_NAME) == "Player");

        // A get of another kind leaves the caller's output as it was.
        float speed = -7.0f;
        CHECK(
          api.ui_get_f32(rig.handle(), rig.contract, UI_BINDINGS_HEALTH, &speed)
          == to_status(bindings_error::KIND_MISMATCH)
        );
        CHECK(speed == -7.0f);
        CHECK(last_error_message() == "ui_get_f32: member 0 is INT, not FLOAT");
        int32_t untouched = -7;
        CHECK(
          api.ui_get_i32(rig.handle(), rig.contract, UI_BINDINGS_SPEED, &untouched)
          == to_status(bindings_error::KIND_MISMATCH)
        );
        CHECK(untouched == -7);
        conjure_uuid asset = {.high = 9, .low = 9};
        CHECK(
          api.ui_get_asset(rig.handle(), rig.contract, UI_BINDINGS_TINT, &asset)
          == to_status(bindings_error::KIND_MISMATCH)
        );
        CHECK(asset.high == 9);
        CHECK(asset.low == 9);
        std::array<char, 8> buffer = {'#', '#', '#', '#', '#', '#', '#', '#'};
        CHECK(
          api.ui_get_string(rig.handle(), rig.contract, UI_BINDINGS_HEALTH, buffer.data(), 8)
          == to_status(bindings_error::KIND_MISMATCH)
        );
        CHECK(std::string_view(buffer.data(), buffer.size()) == "########");
        CHECK(
          api.ui_get_bool(rig.handle(), rig.contract, UI_BINDINGS_HEALTH)
          == to_status(bindings_error::KIND_MISMATCH)
        );
    }

    TEST_CASE("ui_* - a wrong contract hash is CONTRACT_MISMATCH and a dead instance INSTANCE_NOT_ALIVE") {
        ui_bindings_rig rig = {};
        conjure_native_api &api = rig.api();
        const u64 stale = rig.contract ^ 1u;
        CHECK(
          api.ui_set_i32(rig.handle(), stale, UI_BINDINGS_HEALTH, 5)
          == to_status(bindings_error::CONTRACT_MISMATCH)
        );
        CHECK(last_error_code() == bindings_error::CONTRACT_MISMATCH);
        int32_t health = -1;
        CHECK(
          api.ui_get_i32(rig.handle(), stale, UI_BINDINGS_HEALTH, &health)
          == to_status(bindings_error::CONTRACT_MISMATCH)
        );
        CHECK(health == -1);
        // The hash is compared before the member index is read: an index no store holds is still a mismatch.
        CHECK(api.ui_set_i32(rig.handle(), stale, 900, 5) == to_status(bindings_error::CONTRACT_MISMATCH));
        REQUIRE(api.ui_get_i32(rig.handle(), rig.contract, UI_BINDINGS_HEALTH, &health) == 0);
        CHECK(health == 100);
        // Under the right hash an unknown member is INVALID_ARGUMENT, and so is an index no member_index holds.
        CHECK(api.ui_set_i32(rig.handle(), rig.contract, 900, 5) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.ui_set_i32(rig.handle(), rig.contract, -1, 5) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.ui_set_i32(rig.handle(), rig.contract, 0xFFFF, 5) == to_status(bindings_error::INVALID_ARGUMENT));

        CHECK(api.ui_is_alive(rig.handle()) == 1);
        CHECK(api.ui_matches(rig.handle(), rig.contract) == 1);
        CHECK(api.ui_matches(rig.handle(), stale) == 0);
        CONJURE_REQUIRE_OK(rig.runtime.destroy_instance(rig.instance));
        clear_last_error();
        CHECK(api.ui_is_alive(rig.handle()) == 0);
        CHECK(api.ui_matches(rig.handle(), rig.contract) == 0);
        // The predicates answer for a dead instance without recording a failure.
        CHECK(last_error_code() == bindings_error::NONE);
        CHECK(
          api.ui_set_i32(rig.handle(), rig.contract, UI_BINDINGS_HEALTH, 5)
          == to_status(bindings_error::INSTANCE_NOT_ALIVE)
        );
        CHECK(
          api.ui_get_i32(rig.handle(), rig.contract, UI_BINDINGS_HEALTH, &health)
          == to_status(bindings_error::INSTANCE_NOT_ALIVE)
        );
        CHECK(api.ui_show_screen(rig.handle()) == to_status(bindings_error::INSTANCE_NOT_ALIVE));
        uint64_t subscription = 77;
        CHECK(
          api.ui_subscribe(rig.handle(), rig.contract, UI_BINDINGS_PAUSE_CLICKED, 1, 1, &subscription)
          == to_status(bindings_error::INSTANCE_NOT_ALIVE)
        );
        CHECK(subscription == 77);
        CHECK(api.ui_is_alive(0) == 0);
    }

    TEST_CASE("ui_get_string - a short buffer gets the needed length and nothing past its capacity") {
        ui_bindings_rig rig = {};
        conjure_native_api &api = rig.api();
        const std::string_view name = "Commander";
        REQUIRE(
          api.ui_set_string(
            rig.handle(),
            rig.contract,
            UI_BINDINGS_PLAYER_NAME,
            name.data(),
            static_cast<int32_t>(name.size())
          )
          == 0
        );
        std::array<char, 8> buffer = {'#', '#', '#', '#', '#', '#', '#', '#'};
        CHECK(api.ui_get_string(rig.handle(), rig.contract, UI_BINDINGS_PLAYER_NAME, buffer.data(), 4) == 9);
        CHECK(std::string_view(buffer.data(), buffer.size()) == "Comm####");
        // A count query writes nothing; a negative capacity is refused.
        CHECK(api.ui_get_string(rig.handle(), rig.contract, UI_BINDINGS_PLAYER_NAME, nullptr, 0) == 9);
        CHECK(
          api.ui_get_string(rig.handle(), rig.contract, UI_BINDINGS_PLAYER_NAME, buffer.data(), -1)
          == to_status(bindings_error::INVALID_ARGUMENT)
        );
        CHECK(std::string_view(buffer.data(), buffer.size()) == "Comm####");
    }

    TEST_CASE("ui_set_string - 64 KiB is accepted and one byte more is refused, keeping the value") {
        ui_bindings_rig rig = {};
        conjure_native_api &api = rig.api();
        const std::string longest(ui::MAX_STRING_BYTES, 'a');
        REQUIRE(
          api.ui_set_string(
            rig.handle(),
            rig.contract,
            UI_BINDINGS_PLAYER_NAME,
            longest.data(),
            static_cast<int32_t>(longest.size())
          )
          == 0
        );
        CHECK(api.ui_get_string(rig.handle(), rig.contract, UI_BINDINGS_PLAYER_NAME, nullptr, 0) == 65536);
        const std::string over(ui::MAX_STRING_BYTES + 1u, 'b');
        CHECK(
          api.ui_set_string(
            rig.handle(),
            rig.contract,
            UI_BINDINGS_PLAYER_NAME,
            over.data(),
            static_cast<int32_t>(over.size())
          )
          == to_status(bindings_error::INVALID_ARGUMENT)
        );
        CHECK(api.ui_get_string(rig.handle(), rig.contract, UI_BINDINGS_PLAYER_NAME, nullptr, 0) == 65536);
        // A null pointer with a positive length and a negative length are refused before the runtime is asked.
        CHECK(
          api.ui_set_string(rig.handle(), rig.contract, UI_BINDINGS_PLAYER_NAME, nullptr, 3)
          == to_status(bindings_error::INVALID_ARGUMENT)
        );
        CHECK(
          api.ui_set_string(rig.handle(), rig.contract, UI_BINDINGS_PLAYER_NAME, "x", -1)
          == to_status(bindings_error::INVALID_ARGUMENT)
        );
    }

    TEST_CASE("ui_find_registered - names the GAME context's registration and 0 for any other name") {
        ui_bindings_rig rig = {};
        conjure_native_api &api = rig.api();
        constexpr std::string_view HUD = "Hud";
        CHECK(api.ui_find_registered(HUD.data(), static_cast<int32_t>(HUD.size())) == rig.handle());
        constexpr std::string_view MISSING = "Inventory";
        clear_last_error();
        CHECK(api.ui_find_registered(MISSING.data(), static_cast<int32_t>(MISSING.size())) == 0);
        CHECK(last_error_code() == bindings_error::NONE);
        CHECK(api.ui_find_registered(nullptr, 3) == 0);
        CHECK(last_error_code() == bindings_error::INVALID_ARGUMENT);
    }

    TEST_CASE("ui_subscribe - the subscription carries the managed slot and ends with unsubscribe or its instance") {
        ui_bindings_rig rig = {};
        conjure_native_api &api = rig.api();
        uint64_t first = 0;
        REQUIRE(api.ui_subscribe(rig.handle(), rig.contract, UI_BINDINGS_PAUSE_CLICKED, 11, 3, &first) == 0);
        CHECK(first != 0);
        uint64_t second = 0;
        REQUIRE(api.ui_subscribe(rig.handle(), rig.contract, UI_BINDINGS_PAUSE_CLICKED, 12, 4, &second) == 0);
        CHECK(second != first);

        // The event's index is only valid under the facade's contract, and an index past every member is refused.
        uint64_t refused = 5;
        CHECK(
          api.ui_subscribe(rig.handle(), rig.contract ^ 1u, UI_BINDINGS_PAUSE_CLICKED, 13, 1, &refused)
          == to_status(bindings_error::CONTRACT_MISMATCH)
        );
        CHECK(
          api.ui_subscribe(rig.handle(), rig.contract, 900, 13, 1, &refused)
          == to_status(bindings_error::INVALID_ARGUMENT)
        );
        CHECK(
          api.ui_subscribe(rig.handle(), rig.contract, UI_BINDINGS_PAUSE_CLICKED, 13, 1, nullptr)
          == to_status(bindings_error::INVALID_ARGUMENT)
        );
        CHECK(refused == 5);

        // Ending one twice succeeds both times.
        CHECK(api.ui_unsubscribe(first) == 0);
        CHECK(api.ui_unsubscribe(first) == 0);

        // The instance's end releases the one left, naming the slot and generation managed gave.
        CONJURE_REQUIRE_OK(rig.runtime.destroy_instance(rig.instance));
        const std::vector<ui::event_delivery> records = rig.frame();
        REQUIRE(records.size() == 1);
        CHECK(records[0].released);
        CHECK(records[0].managedSlot == 12);
        CHECK(records[0].managedGeneration == 4);
        CHECK(records[0].event == UI_BINDINGS_PAUSE_CLICKED);
        CHECK(api.ui_unsubscribe(second) == 0);
    }

    TEST_CASE("ui_subscribe - a base's facade subscribes to the base's event on a widget that extends it") {
        constexpr std::string_view BASE = R"({"format": "conjure.ui", "version": 1, "kind": "WIDGET",
"nextNodeId": 2, "nextMemberId": 3, "contract": {"name": "Row",
"properties": [{"id": 1, "name": "Count", "kind": "INT", "default": 3}], "events": [{"id": 2, "name": "Pressed"}]},
"root": {"id": 1, "type": "button"},
"routes": [{"node": 1, "on": "clicked", "do": [{"do": "emit", "event": "Pressed"}]}]})";
        constexpr std::string_view DERIVED = R"({"format": "conjure.ui", "version": 1, "kind": "WIDGET",
"extends": "assets://ui/row.ui.json", "nextNodeId": 1, "nextMemberId": 2, "contract": {"name": "SliderRow",
"properties": [{"id": 1, "name": "Value", "kind": "INT", "default": 8}]}})";
        ui_bindings_rig rig = {};
        const auto load = [&rig](std::string_view name, std::string_view text) {
            const assets::imported_asset cooked = rig.documents.cook(name, text);
            core::result<ui::ui_document> loaded = rig.documents.load<ui::ui_document>(cooked.payload);
            CONJURE_REQUIRE_OK(loaded);
            return std::move(loaded).value();
        };
        const u64 base = load("row.ui.json", BASE).contract_hash();
        rig.documents.paths.emplace_back("assets://ui/row.ui.json", core::uuid(0x1002, 1));
        const ui::ui_document derived = load("slider_row.ui.json", DERIVED);
        const core::result<ui::instance_handle> row = rig.runtime.create_instance(ui::GAME_CONTEXT, derived);
        CONJURE_REQUIRE_OK(row);

        // Pressed is the base's member 1, which in the derived contract is the property Value.
        uint64_t subscription = 0;
        REQUIRE(rig.api().ui_subscribe(row.value().to_u64(), base, 1, 21, 5, &subscription) == 0);
        rig.runtime.set_surface(ui::GAME_CONTEXT, {.min = math::vec2(0.0f), .max = math::vec2(1920.0f, 1080.0f)});
        CONJURE_REQUIRE_OK(rig.runtime.show_screen(row.value()));
        static_cast<void>(rig.frame());
        rig.runtime.update(0.0f);
        const auto route = [&rig](const platform::event &event) { static_cast<void>(rig.runtime.route_event(event)); };
        route(platform::mouse_move_event{.position = math::vec2(100.0f, 100.0f)});
        route(platform::mouse_button_event{.action = platform::button_action::PRESS});
        route(platform::mouse_button_event{.action = platform::button_action::RELEASE});
        const std::vector<ui::event_delivery> records = rig.frame();
        REQUIRE(records.size() == 1);
        CHECK(records[0].managedSlot == 21);
        CHECK(records[0].event == 1);
        // A write to Value raises nothing for it.
        CONJURE_REQUIRE_OK(
          rig.runtime.set_value(row.value(), derived.contract_hash(), 1, ui::value_view::of_int(9))
        );
        static_cast<void>(rig.frame());
        CHECK(rig.frame().empty());
    }

    TEST_CASE("ui_present - push and expected pop guard the current menu through the native table") {
        ui_bindings_rig rig = {};
        const auto cooked = rig.documents.cook("pause.ui.json", R"({"format":"conjure.ui","version":1,
"kind":"MODAL","closeOnBack":true,"nextNodeId":2,"nextMemberId":1,"contract":{"name":"Pause"},
"root":{"id":1,"type":"panel"}})");
        const auto loaded = rig.documents.load<ui::ui_document>(cooked.payload);
        CONJURE_REQUIRE_OK(loaded);
        const auto menu = rig.runtime.create_instance(ui::GAME_CONTEXT, loaded.value());
        CONJURE_REQUIRE_OK(menu);
        const u64 id = menu.value().to_u64();
        auto &api = rig.api();
        CHECK(api.ui_present(rig.handle(), 0) < 0);
        CHECK(api.ui_present(id, 99) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(api.ui_present(id, 0) == 1);
        CHECK(api.ui_present(id, 0) < 0);
        CHECK(api.ui_present(0, 2) == 0);
        CHECK(rig.frame().empty());
        CHECK(rig.runtime.top_modal(ui::GAME_CONTEXT) == menu.value());
        CHECK(api.ui_present(id, 2) == 1);
        CHECK(api.ui_present(id, 2) == 0);
        CHECK(rig.frame().empty());
        CHECK_FALSE(rig.runtime.top_modal(ui::GAME_CONTEXT).is_valid());
        CHECK(api.ui_present(id, 0) == 1);
        CHECK(api.ui_present(0, 1) == 1);
        CHECK(api.ui_present(id, 0) == 1);
        CHECK(api.ui_present(id, 3) == 1);
        CHECK(rig.frame().empty());
        CHECK_FALSE(rig.runtime.top_modal(ui::GAME_CONTEXT).is_valid());
    }

    TEST_CASE("ui_show_screen - presents the instance at the next publication") {
        ui_bindings_rig rig = {};
        conjure_native_api &api = rig.api();
        REQUIRE(api.ui_show_screen(rig.handle()) == 0);
        CHECK_FALSE(rig.runtime.active_screen(ui::GAME_CONTEXT).is_valid());
        CHECK(rig.frame().empty());
        CHECK(rig.runtime.active_screen(ui::GAME_CONTEXT) == rig.instance);
    }

    TEST_CASE("ui_* - a null output or value is INVALID_ARGUMENT and leaves the member as it was") {
        ui_bindings_rig rig = {};
        conjure_native_api &api = rig.api();
        const u64 handle = rig.handle();
        const u64 contract = rig.contract;
        const int32_t invalid = to_status(bindings_error::INVALID_ARGUMENT);
        CHECK(api.ui_get_i32(handle, contract, UI_BINDINGS_HEALTH, nullptr) == invalid);
        CHECK(last_error_message() == "ui_get_i32: out");
        CHECK(api.ui_get_f32(handle, contract, UI_BINDINGS_SPEED, nullptr) == invalid);
        CHECK(api.ui_get_colour(handle, contract, UI_BINDINGS_TINT, nullptr) == invalid);
        CHECK(api.ui_get_asset(handle, contract, UI_BINDINGS_PORTRAIT, nullptr) == invalid);
        CHECK(api.ui_set_asset(handle, contract, UI_BINDINGS_PORTRAIT, nullptr) == invalid);
        CHECK(last_error_message() == "ui_set_asset: value");
        conjure_uuid portrait = {};
        REQUIRE(api.ui_get_asset(handle, contract, UI_BINDINGS_PORTRAIT, &portrait) == 0);
        CHECK(portrait.high == ui::testing::PORTRAIT_ID.high());
        CHECK(portrait.low == ui::testing::PORTRAIT_ID.low());
    }

    TEST_CASE("ui_* - off the main thread the entries answer WRONG_THREAD and change nothing") {
        ui_bindings_rig rig = {};
        conjure_native_api &api = rig.api();
        const u64 handle = rig.handle();
        const u64 contract = rig.contract;
        clear_last_error();
        int32_t setStatus = 0;
        int32_t getStatus = 0;
        int32_t health = -7;
        int32_t alive = 0;
        u64 found = 99;
        {
            // The guard asserts and logs, then answers itself; only the assert depends on the build.
#if CONJURE_ASSERTS_ENABLED
            expect_assert guard = {};
#endif
            core::jobs::dedicated_thread caller(
              "ui-off-main",
              [&api, handle, contract, &setStatus, &getStatus, &health, &alive, &found](std::stop_token) {
                  constexpr std::string_view HUD = "Hud";
                  setStatus = api.ui_set_i32(handle, contract, UI_BINDINGS_HEALTH, 5);
                  getStatus = api.ui_get_i32(handle, contract, UI_BINDINGS_HEALTH, &health);
                  alive = api.ui_is_alive(handle);
                  found = api.ui_find_registered(HUD.data(), static_cast<int32_t>(HUD.size()));
              }
            );
            caller.join();
#if CONJURE_ASSERTS_ENABLED
            CHECK(guard.count() == 4);
#endif
        }
        CHECK(setStatus == to_status(bindings_error::WRONG_THREAD));
        CHECK(getStatus == to_status(bindings_error::WRONG_THREAD));
        CHECK(health == -7);
        // A predicate's failure is negative, so managed code reads it as false, never as true.
        CHECK(alive == to_status(bindings_error::WRONG_THREAD));
        CHECK(alive < 0);
        CHECK(found == 0);
        // The last-error buffer belongs to the main thread: the off-thread calls leave it alone.
        CHECK(last_error_code() == bindings_error::NONE);
        REQUIRE(api.ui_get_i32(handle, contract, UI_BINDINGS_HEALTH, &health) == 0);
        CHECK(health == 100);
    }

    TEST_CASE("ui_* - without a UI runtime every entry is the NOT_SUPPORTED stub") {
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        CHECK(group_compiled("ui"));
        CHECK_FALSE(group_available("ui", fixture.context));
        CHECK(is_stub_installed(api, native_function_id::ui_set_i32));
        CHECK(is_stub_installed(api, native_function_id::ui_show_screen));
        CHECK(api.ui_set_i32(1, 2, 0, 3) == to_status(bindings_error::NOT_SUPPORTED));
        CHECK(last_error_message().find("ui_set_i32") != std::string_view::npos);
        CHECK(api.ui_find_registered("Hud", 3) == 0);
        // The predicates fail too: a negative status, which managed code reads as false.
        CHECK(api.ui_is_alive(1) == to_status(bindings_error::NOT_SUPPORTED));
        CHECK(api.ui_matches(1, 2) == to_status(bindings_error::NOT_SUPPORTED));

        // binding_context::from copies the engine's UI runtime.
        engine::engine_context engineContext = {};
        CHECK(binding_context::from(engineContext).ui == nullptr);
        ui::ui_runtime runtime(ui::runtime_desc{});
        engineContext.ui = &runtime;
        CHECK(binding_context::from(engineContext).ui == &runtime);
    }
}
