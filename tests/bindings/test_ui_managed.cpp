#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "bindings_test_support.h"
#include "ui_test_support.h"

#include "conjure/core/log.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/script_runtime.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_runtime.h"
#include "engine/subsystems/ui_subsystem.h"

#include <string>
#include <string_view>

// The game UI's C# surface over the real CLR inside a headless application (docs/design/19_ui_system.md 8.2-8.6,
// 21.3): the facades the editor generated for the HUD fixture of tests/ui/data read and write through
// UI.Instances and read their own writes; UI.ShowScreen presents an instance; a handler subscribed to a Changed
// member runs once per published change, in the next frame's UPDATE; Dispose, the owner's destruction, the
// instance's destruction and a hot reload end subscriptions, the last one without keeping the old load context alive;
// a handler that throws three times in a row is disabled for its subscription only, and a success resets its count; a
// handler that disposes another subscription stops the delivery already taken for it. The statuses managed writes
// back are read from the UI subsystem's event counters. The probes are Conjure.TestScripts/UiProbes.cs.

using namespace conjure;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    constexpr std::string_view UI_FACADE_PROBE = "Conjure.TestScripts.UiFacadeProbe";
    constexpr std::string_view UI_SUBSCRIBER_PROBE = "UiProbeScripts.UiSubscriberProbe";

    // The contract hash GameplayHud.g.cs was generated with.
    constexpr u64 UI_MANAGED_HUD_CONTRACT = 0x9CE0E54439DDE6A1ULL;

    /// <summary>
    /// A headless application over the real CLR whose game UI holds two instances of the HUD fixture, registered as
    /// "Hud" and "SecondHud". The documents come first so the application, which owns the instances, goes before
    /// them.
    /// </summary>
    class ui_managed_rig {
        public:
            ui::testing::ui_import_fixture documents = {};
            ui::ui_document hud;
            managed_app fixture;
            ui::instance_handle first = {};
            ui::instance_handle second = {};

        public:
            ui_managed_rig() :
                hud(documents.hud()) {
                REQUIRE(hud.contract_hash() == UI_MANAGED_HUD_CONTRACT);
                ui::ui_runtime &runtime = this->runtime();
                const core::result<ui::instance_handle> created = runtime.create_instance(ui::GAME_CONTEXT, hud);
                REQUIRE(created.has_value());
                first = created.value();
                const core::result<ui::instance_handle> other = runtime.create_instance(ui::GAME_CONTEXT, hud);
                REQUIRE(other.has_value());
                second = other.value();
                CONJURE_REQUIRE_OK(runtime.register_instance(ui::GAME_CONTEXT, "Hud", first));
                CONJURE_REQUIRE_OK(runtime.register_instance(ui::GAME_CONTEXT, "SecondHud", second));
            }

        public:
            [[nodiscard]] ui::ui_runtime &runtime() {
                return CONJURE_REQUIRE_NOT_NULL(fixture.app().context().ui);
            }

            [[nodiscard]] engine::ui_event_counters counters() {
                const engine::ui_subsystem *subsystem = engine::ui_subsystem::find(fixture.app().subsystems());
                return CONJURE_REQUIRE_NOT_NULL(subsystem).event_counters();
            }

            [[nodiscard]] u64 returned(conjure_ui_event_status status) {
                return counters().returnedByStatus[static_cast<usize>(status)];
            }

            /// <summary>
            /// The probe's bool field 'name'; false when it is absent.
            /// </summary>
            [[nodiscard]] bool flag(scripting::script_entry_id probe, std::string_view name) {
                return fixture.fields_of(probe).root()[name].as_bool();
            }
    };
}

TEST_SUITE("bindings/ui_managed") {

    TEST_CASE("UI - the generated facades read and write every kind through UI.Instances and show a screen [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();                    // the shown HUD's labels find no font in a headless application
        ui_managed_rig rig = {};
        const scripting::script_entry_id probe = rig.fixture.attach(rig.fixture.create("facades"), UI_FACADE_PROBE, 2);
        CHECK(rig.fixture.field_string(probe, "Errors").empty());
        CHECK(rig.flag(probe, "Valid"));
        CHECK(rig.flag(probe, "Alive"));
        CHECK(rig.fixture.field_string(probe, "Defaults") == "100,100,Player,False,1500,1000,False");
        // A read sees this frame's write, through any facade of the instance.
        CHECK(rig.fixture.field_string(probe, "ReadBack") == "42,Ada,True,2250,True");
        CHECK(rig.fixture.field_i64(probe, "SecondHealth") == 100);
        CHECK(rig.fixture.field_string(probe, "TintWrite") == "UiReadOnlyException");
        CHECK_FALSE(rig.flag(probe, "UnknownValid"));
        CHECK(rig.fixture.field_string(probe, "UnknownRead") == "UiInstanceNotAliveException");
        CHECK_FALSE(rig.flag(probe, "StaleMatches"));
        CHECK(rig.fixture.field_string(probe, "StaleRead") == "UiContractMismatchException");
        // Every C# entry refuses another thread before native is called, IsValid included.
        CHECK(rig.fixture.field_string(probe, "ValidOffThread") == "InvalidOperationException");
        CHECK(rig.runtime().active_screen(ui::GAME_CONTEXT) == rig.first);
        for (const std::string &error : logs.messages(core::log_level::ERR)) {
            CHECK_MESSAGE(error.find("font") != std::string::npos, error);
        }
    }

    TEST_CASE("UI - a Changed handler runs once per published change until Dispose, which a second Dispose keeps "
              "[dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        ui_managed_rig rig = {};
        // Update 1 subscribes and writes; each later update writes, and the change it published reaches the
        // handler in the next one. Update 6 disposes.
        const scripting::script_entry_id probe =
          rig.fixture.attach(rig.fixture.create("subscriber"), UI_SUBSCRIBER_PROBE, 0, R"({"DisposeAtUpdate": 6})");
        rig.fixture.step(4);
        const i64 updates = rig.fixture.field_i64(probe, "Updates");
        REQUIRE(updates >= 3);
        CHECK(rig.fixture.field_string(probe, "Errors").empty());
        CHECK(rig.flag(probe, "ActiveAfterSubscribe"));
        CHECK(rig.fixture.field_string(probe, "PauseSubscribe") == "disposed");
        CHECK(rig.fixture.field_i64(probe, "Counted") == updates - 1);
        CHECK(rig.fixture.field_i64(probe, "Mismatched") == 0);
        CHECK(rig.returned(conjure_ui_event_status::DELIVERED) == static_cast<u64>(updates - 1));

        rig.fixture.step(6);
        CHECK_FALSE(rig.flag(probe, "ActiveAfterDispose"));
        // The change update 5 published was taken in update 6 before the probe disposed: the last delivery.
        CHECK(rig.fixture.field_i64(probe, "Counted") == 5);
        CHECK(rig.returned(conjure_ui_event_status::DELIVERED) == 5);
        CHECK(rig.returned(conjure_ui_event_status::FAULTED) == 0);
        CHECK(rig.returned(conjure_ui_event_status::TARGET_GONE) == 0);
        CHECK(rig.fixture.field_string(probe, "Errors").empty());
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("UI - destroying a handler's owner ends its subscriptions and leaves the others delivering [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        ui_managed_rig rig = {};
        const scripting::script_entry_id writer =
          rig.fixture.attach(rig.fixture.create("writer"), UI_SUBSCRIBER_PROBE, 0);
        const ecs::entity listenerEntity = rig.fixture.create("listener");
        const scripting::script_entry_id listener =
          rig.fixture.attach(listenerEntity, UI_SUBSCRIBER_PROBE, 0, R"({"Writing": false})");
        rig.fixture.step(4);
        REQUIRE(rig.fixture.field_i64(listener, "Counted") >= 2);
        const u64 taken = rig.counters().recordsTaken;
        rig.fixture.step(1);
        CHECK(rig.counters().recordsTaken == taken + 2);

        // Removed between frames: the change the last frame published is fanned out at the next take to the
        // subscriptions live then, so the listener's ended ones get no record at all.
        rig.fixture.runtime().remove_script(listenerEntity, listener);
        rig.fixture.step(1);
        CHECK(rig.counters().recordsTaken == taken + 2 + 1);
        const u64 afterRemove = rig.counters().recordsTaken;
        const i64 counted = rig.fixture.field_i64(writer, "Counted");
        rig.fixture.step(3);
        CHECK(rig.counters().recordsTaken == afterRemove + 3);
        CHECK(rig.fixture.field_i64(writer, "Counted") == counted + 3);
        CHECK(rig.returned(conjure_ui_event_status::TARGET_GONE) == 0);
        CHECK(rig.returned(conjure_ui_event_status::FAULTED) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("UI - a handler that throws three times in a row is disabled for its subscription only [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();                                            // the throwing handler logs each fault
        ui_managed_rig rig = {};
        const scripting::script_entry_id probe =
          rig.fixture.attach(rig.fixture.create("thrower"), UI_SUBSCRIBER_PROBE, 0, R"({"Throwing": true})");
        rig.fixture.step(8);
        CHECK(rig.fixture.field_string(probe, "Errors").empty());
        CHECK(rig.fixture.field_i64(probe, "Thrown") == 3);
        CHECK_FALSE(rig.flag(probe, "ThrowerActive"));
        const i64 updates = rig.fixture.field_i64(probe, "Updates");
        // The counting subscription of the same owner on the same member keeps delivering.
        CHECK(rig.fixture.field_i64(probe, "Counted") == updates - 1);
        CHECK(rig.returned(conjure_ui_event_status::FAULTED) == 2);
        CHECK(rig.returned(conjure_ui_event_status::DISABLED) == static_cast<u64>(updates - 1 - 2));
        CHECK(rig.returned(conjure_ui_event_status::DELIVERED) == static_cast<u64>(updates - 1));
        CHECK(logs.count(core::log_level::ERR) == 3);
        CHECK(logs.contains(core::log_level::ERR, "OnHealthChangedThrows"));
        CHECK(logs.contains(core::log_level::WARN, "disabled after 3 consecutive faults"));
    }

    TEST_CASE("UI - a handler's success resets its consecutive faults, so it is not disabled [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();                                            // the throwing handler logs each fault
        ui_managed_rig rig = {};
        // Throws twice, returns once, throws twice, then returns: never three faults in a row.
        const scripting::script_entry_id probe = rig.fixture.attach(
          rig.fixture.create("thrower"),
          UI_SUBSCRIBER_PROBE,
          0,
          R"({"Throwing": true, "ThrowPattern": "TTSTT"})"
        );
        rig.fixture.step(8);
        const i64 updates = rig.fixture.field_i64(probe, "Updates");
        REQUIRE(updates - 1 > 5);
        CHECK(rig.fixture.field_string(probe, "Errors").empty());
        CHECK(rig.fixture.field_i64(probe, "Thrown") == 4);
        CHECK(rig.flag(probe, "ThrowerActive"));
        CHECK(rig.fixture.field_i64(probe, "Counted") == updates - 1);
        CHECK(rig.returned(conjure_ui_event_status::FAULTED) == 4);
        CHECK(rig.returned(conjure_ui_event_status::DISABLED) == 0);
        // Every counting delivery, and each of the throwing handler's calls that returned.
        CHECK(rig.returned(conjure_ui_event_status::DELIVERED) == static_cast<u64>((updates - 1) + (updates - 1 - 4)));
        CHECK(logs.count(core::log_level::ERR) == 4);
        CHECK_FALSE(logs.contains(core::log_level::WARN, "consecutive faults"));
    }

    TEST_CASE("UI - a handler that disposes another subscription stops the delivery already taken for it [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        ui_managed_rig rig = {};
        // Both subscriptions get a record for each change, the counting one first; on its second delivery the
        // counting handler disposes the other, whose record of that change is then TARGET_GONE.
        const scripting::script_entry_id probe = rig.fixture.attach(
          rig.fixture.create("disposer"),
          UI_SUBSCRIBER_PROBE,
          0,
          R"({"Throwing": true, "ThrowPattern": "S", "DisposeSiblingAtDelivery": 2})"
        );
        rig.fixture.step(6);
        const i64 updates = rig.fixture.field_i64(probe, "Updates");
        REQUIRE(updates - 1 > 2);
        CHECK(rig.fixture.field_string(probe, "Errors").empty());
        CHECK(rig.fixture.field_i64(probe, "Counted") == updates - 1);
        CHECK(rig.fixture.field_i64(probe, "Thrown") == 0);
        CHECK_FALSE(rig.flag(probe, "ThrowerActive"));
        CHECK(rig.flag(probe, "CountingActive"));
        CHECK(rig.returned(conjure_ui_event_status::TARGET_GONE) == 1);
        CHECK(rig.returned(conjure_ui_event_status::DELIVERED) == static_cast<u64>((updates - 1) + 1));
        CHECK(rig.counters().recordsTaken == static_cast<u64>((updates - 1) + 2));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("UI - destroying an instance releases its subscriptions, which a later Dispose and the owner's "
              "destruction leave alone [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        ui_managed_rig rig = {};
        const scripting::script_entry_id writer =
          rig.fixture.attach(rig.fixture.create("writer"), UI_SUBSCRIBER_PROBE, 0);
        const ecs::entity listenerEntity = rig.fixture.create("listener");
        const scripting::script_entry_id listener = rig.fixture.attach(
          listenerEntity,
          UI_SUBSCRIBER_PROBE,
          0,
          R"({"Target": "SecondHud", "Writing": false, "DisposeAtUpdate": 7})"
        );
        rig.fixture.step(2);
        REQUIRE(rig.flag(listener, "CountingActive"));

        // The next take hands managed one RELEASED record for the listener's one live subscription.
        CONJURE_REQUIRE_OK(rig.runtime().destroy_instance(rig.second));
        rig.fixture.step(2);
        CHECK_FALSE(rig.flag(listener, "CountingActive"));
        CHECK(rig.returned(conjure_ui_event_status::RELEASED) == 1);

        // Update 7 disposes the released subscription twice: nothing to end.
        rig.fixture.step(4);
        REQUIRE(rig.fixture.field_i64(listener, "Updates") >= 7);
        CHECK_FALSE(rig.flag(listener, "ActiveAfterDispose"));
        CHECK(rig.fixture.field_string(listener, "Errors").empty());
        rig.fixture.runtime().remove_script(listenerEntity, listener);

        // A slot freed twice would be handed to two of the late subscriber's subscriptions: its counting one would
        // end with the Pause subscription it disposes at once.
        const scripting::script_entry_id late =
          rig.fixture.attach(rig.fixture.create("late"), UI_SUBSCRIBER_PROBE, 0, R"({"Writing": false})");
        rig.fixture.step(4);
        CHECK(rig.flag(late, "CountingActive"));
        CHECK(rig.fixture.field_i64(late, "Counted") == rig.fixture.field_i64(late, "Updates") - 1);
        CHECK(rig.fixture.field_i64(writer, "Counted") == rig.fixture.field_i64(writer, "Updates") - 1);
        CHECK(rig.returned(conjure_ui_event_status::RELEASED) == 1);
        CHECK(rig.returned(conjure_ui_event_status::TARGET_GONE) == 0);
        CHECK(rig.returned(conjure_ui_event_status::FAULTED) == 0);
        CHECK(rig.fixture.field_string(writer, "Errors").empty());
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("UI - a hot reload drops every subscription, collects the old load context and runs no old handler "
              "[dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        ui_managed_rig rig = {};
        const scripting::script_entry_id dropped =
          rig.fixture.attach(rig.fixture.create("dropped"), UI_SUBSCRIBER_PROBE, 0);
        const scripting::script_entry_id resubscribed = rig.fixture.attach(
          rig.fixture.create("resubscribed"),
          UI_SUBSCRIBER_PROBE,
          0,
          R"({"Target": "SecondHud", "ResubscribeOnReload": true})"
        );
        rig.fixture.step(4);
        REQUIRE(rig.fixture.field_i64(dropped, "Counted") >= 2);
        REQUIRE(rig.fixture.field_i64(resubscribed, "Counted") >= 2);

        // The changes the last frame published are fanned out at the next take to the subscriptions live then: the
        // one OnReload made gets SecondHud's, and the dropped ones get no record, so no old handler can run.
        const u64 delivered = rig.returned(conjure_ui_event_status::DELIVERED);
        const u64 gone = rig.returned(conjure_ui_event_status::TARGET_GONE);
        const u64 taken = rig.counters().recordsTaken;
        CONJURE_REQUIRE_OK(rig.fixture.runtime().reload_game_assembly(test_scripts_assembly()));
        CHECK(rig.fixture.runtime().stats().zombieAssemblies == 0);
        const i64 droppedCounted = rig.fixture.field_i64(dropped, "Counted");
        const i64 resubscribedCounted = rig.fixture.field_i64(resubscribed, "Counted");
        rig.fixture.step(4);
        CHECK(rig.fixture.field_i64(dropped, "Counted") == droppedCounted);
        // The change published before the reload, delivered exactly once, then one per update.
        CHECK(rig.fixture.field_i64(resubscribed, "Counted") == resubscribedCounted + 4);
        CHECK(rig.returned(conjure_ui_event_status::DELIVERED) == delivered + 4);
        CHECK(rig.returned(conjure_ui_event_status::TARGET_GONE) == gone);
        CHECK(rig.counters().recordsTaken == taken + 4);
        CHECK(rig.fixture.field_string(dropped, "Errors").empty());
        CHECK(rig.fixture.field_string(resubscribed, "Errors").empty());
        CHECK_FALSE(logs.contains("ASSEMBLY_LEAKED"));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
}
