#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "fake_consumer.h"
#include "fixture_descriptors.h"
#include "static_fixtures.h"

#include "conjure/modules/module_context.h"
#include "conjure/modules/module_entry.h"
#include "conjure/modules/module_error.h"
#include "conjure/modules/module_events.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registrar.h"
#include "conjure/modules/module_registration_set.h"
#include "conjure/modules/module_types.h"

#include "conjure/core/error.h"
#include "conjure/core/event_bus.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <string>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::modules;
using namespace conjure::modules::testing;

// A consumer that joins loaded modules (add_late_consumer), and a host that fails the load of the module whose code is
// running (loading(), refuse_loading()). The modules are static, so no library is involved: what a refused load does
// to a library is covered where a plugin is refused for real.

namespace {
    /// <summary>
    /// What the entries below, which stand for a host service called by a loading module, talk to and record. A
    /// case resets it through probe_scope.
    /// </summary>
    struct loading_probe {
        module_manager *manager = nullptr;
        module_id duringEntry = {};
        module_id duringActivated = {};
        bool refuseInActivated = false;

        // nesting_entry
        module_id nested = {};
        bool nestInEntry = false;
        bool nestBeforeRefusal = false;
        bool nestedLoaded = false;
        module_id afterNested = {};
    };

    loading_probe &probe() noexcept {
        static loading_probe sProbe = {};
        return sProbe;
    }

    struct probe_scope {
        explicit probe_scope(module_manager &manager) {
            probe() = {};
            probe().manager = &manager;
        }

        ~probe_scope() {
            probe() = {};
        }

        probe_scope(const probe_scope &) = delete;
        probe_scope &operator=(const probe_scope &) = delete;
    };

    void probing_activated(module_context &context) {
        on_activated(context);
        probe().duringActivated = probe().manager->loading();
        if (probe().refuseInActivated) {
            probe().manager->refuse_loading("the host has no room for what it activates");
        }
    }

    /// <summary>
    /// Registers as registering_entry does and notes which module the manager says is loading, in the entry and in
    /// onActivated; its onActivated refuses the load when the probe says so.
    /// </summary>
    module_entry_status probing_entry(module_context &context) {
        ++counters().entryRuns;
        probe().duringEntry = probe().manager->loading();
        module_registrar &registrar = context.registrar();
        registrar.register_extension(fixtures::component_desc{context.manifest().name.c_str(), 32, 8});
        registrar.set_lifecycle(module_lifecycle{&probing_activated, &on_deactivating});
        return module_entry_status::OK;
    }

    /// <summary>
    /// Is refused twice by the host while its entry runs, and returns OK all the same.
    /// </summary>
    module_entry_status refused_entry(module_context &context) {
        ++counters().entryRuns;
        context.registrar().set_lifecycle(module_lifecycle{&on_activated, &on_deactivating});
        probe().manager->refuse_loading("it adds an engine subsystem");
        probe().manager->refuse_loading("it adds another");
        return module_entry_status::OK;
    }

    /// <summary>
    /// The host refuses the module, which also loads the module 'nested' itself, before or after the refusal.
    /// </summary>
    void refuse_and_load_nested() {
        const auto refuse = []() {
            probe().manager->refuse_loading("the host has no room for the outer module");
        };
        if (!probe().nestBeforeRefusal) {
            refuse();
        }
        probe().nestedLoaded = probe().manager->load(probe().nested).has_value();
        probe().afterNested = probe().manager->loading();
        if (probe().nestBeforeRefusal) {
            refuse();
        }
    }

    void nesting_activated(module_context &context) {
        on_activated(context);
        if (!probe().nestInEntry) {
            refuse_and_load_nested();
        }
    }

    module_entry_status nesting_entry(module_context &context) {
        ++counters().entryRuns;
        context.registrar().set_lifecycle(module_lifecycle{&nesting_activated, &on_deactivating});
        if (probe().nestInEntry) {
            refuse_and_load_nested();
        }
        return module_entry_status::OK;
    }

    constexpr conjure_module_entry_fn NESTING_ENTRY = &modules::detail::entry_thunk<&nesting_entry>;
    constexpr conjure_module_entry_fn PROBING_ENTRY = &modules::detail::entry_thunk<&probing_entry>;
    constexpr conjure_module_entry_fn REFUSED_ENTRY = &modules::detail::entry_thunk<&refused_entry>;

    /// <summary>
    /// gamma depends on beta depends on alpha, every one registering, with the consumer "ecs" added before any load.
    /// </summary>
    struct loaded_chain {
        std::vector<std::string> log = {};
        fake_consumer consumer{"ecs", &log};
        static_module_source alpha{"alpha", manifest_json("alpha", "1.0.0"), REGISTERING_ENTRY};
        static_module_source beta{"beta", manifest_json("beta", "1.0.0", {{"alpha"}}), REGISTERING_ENTRY};
        static_module_source gamma{"gamma", manifest_json("gamma", "1.0.0", {{"beta"}}), REGISTERING_ENTRY};
        static_host host = {};
        module_id alphaId = {};
        module_id betaId = {};
        module_id gammaId = {};

        loaded_chain() {
            host.manager.add_consumer(consumer);
            consumer.bind_registry(host.manager.registry());
            alphaId = host.manager.add_static_module(alpha.desc()).value();
            betaId = host.manager.add_static_module(beta.desc()).value();
            gammaId = host.manager.add_static_module(gamma.desc()).value();
            CONJURE_REQUIRE_OK(host.manager.load(gammaId));
            log.clear();
        }
    };

    /// <summary>
    /// One static module with the entry given, the consumer "ecs", and counts of the two events that end a load.
    /// </summary>
    struct single_module {
        std::vector<std::string> log = {};
        fake_consumer consumer{"ecs", &log};
        static_module_source source;
        static_host host = {};
        probe_scope scope{host.manager};
        module_id id = {};
        u32 loadedEvents = 0;
        u32 failedEvents = 0;
        module_id loadingDuringLoadedEvent = {};
        module_id loadingDuringFailedEvent = {};
        event_subscription onLoaded = {};
        event_subscription onFailed = {};

        explicit single_module(conjure_module_entry_fn entry) :
            source("plugin", manifest_json("plugin"), entry) {
            host.manager.add_consumer(consumer);
            consumer.bind_registry(host.manager.registry());
            id = host.manager.add_static_module(source.desc()).value();
            onLoaded = host.events.subscribe<module_loaded_event>([this](const module_loaded_event &) {
                ++loadedEvents;
                loadingDuringLoadedEvent = host.manager.loading();
            });
            onFailed = host.events.subscribe<module_load_failed_event>([this](const module_load_failed_event &) {
                ++failedEvents;
                loadingDuringFailedEvent = host.manager.loading();
            });
        }

        [[nodiscard]] module_state state() const noexcept {
            return host.manager.registry().state(id);
        }
    };
}

TEST_SUITE("modules/module_manager_loading") {

    TEST_CASE("module_manager - a late consumer validates and attaches every loaded module in load order") {
        fake_consumer late("editor");
        loaded_chain chain = {};
        late.bind_registry(chain.host.manager.registry());

        CONJURE_REQUIRE_OK(chain.host.manager.add_late_consumer(late));

        const std::vector<std::string> expected = {
          "validate:editor:alpha",
          "attach:editor:alpha",
          "validate:editor:beta",
          "attach:editor:beta",
          "validate:editor:gamma",
          "attach:editor:gamma",
        };
        CHECK(late.calls() == expected);
        // Nothing was unloaded for it: the consumer that was there heard nothing, and no entry ran again.
        CHECK(chain.log.empty());
        CHECK(counters().entryRuns == 3);
        CHECK(counters().activated == 3);
        CHECK(counters().deactivating == 0);
        const module_registry &registry = chain.host.manager.registry();
        CHECK(registry.load_count(chain.alphaId) == 1);
        CHECK(registry.load_count(chain.betaId) == 1);
        CHECK(registry.load_count(chain.gammaId) == 1);

        // From here on it is a consumer like any other: it detaches first, having attached last.
        late.clear_calls();
        CONJURE_REQUIRE_OK(chain.host.manager.unload(chain.gammaId));
        const std::vector<std::string> ofLate = {"can_detach(refuse):editor:gamma", "detach:editor:gamma"};
        CHECK(late.calls() == ofLate);
        CHECK_FALSE(late.is_attached(chain.gammaId));
        CHECK(late.is_attached(chain.betaId));
    }

    TEST_CASE("module_manager - a late consumer that refuses one module leaves it loaded and attaches the others") {
        fake_consumer late("editor");
        loaded_chain chain = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        late.bind_registry(chain.host.manager.registry());
        late.refusedModule = "beta";

        const result<void> joined = chain.host.manager.add_late_consumer(late);

        CONJURE_CHECK_ERROR(joined, module_error::REGISTRATION_CONFLICT);
        CHECK(joined.get_error().message().find("'editor'") != std::string::npos);
        CHECK(joined.get_error().message().find("'beta'") != std::string::npos);
        CHECK(joined.get_error().message().find("stays loaded") != std::string::npos);
        const module_registry &registry = chain.host.manager.registry();
        CHECK(registry.state(chain.alphaId) == module_state::LOADED);
        CHECK(registry.state(chain.betaId) == module_state::LOADED);
        CHECK(registry.state(chain.gammaId) == module_state::LOADED);
        CHECK(late.is_attached(chain.alphaId));
        CHECK_FALSE(late.is_attached(chain.betaId));
        CHECK(late.is_attached(chain.gammaId));
        // The consumer that was there keeps all three.
        CHECK(chain.consumer.is_attached(chain.betaId));
        CHECK(chain.log.empty());

        // The refused module still unloads, and so do the others.
        CONJURE_REQUIRE_OK(chain.host.manager.unload(chain.gammaId));
        CONJURE_REQUIRE_OK(chain.host.manager.unload(chain.betaId));
        CONJURE_REQUIRE_OK(chain.host.manager.unload(chain.alphaId));
        CHECK_FALSE(chain.host.manager.any_loaded());
        CHECK(late.attached().empty());
    }

    TEST_CASE("module_manager - add_late_consumer refuses a consumer that was already added and joins it to nothing") {
        loaded_chain chain = {};
        conjure::testing::expect_assert guard = {};

        const result<void> again = chain.host.manager.add_late_consumer(chain.consumer);

        CHECK(guard.count() == conjure::testing::expected_asserts(1));
        CONJURE_CHECK_ERROR(again, error_code::INVALID_ARGUMENT);
        CHECK(chain.log.empty());
    }

    TEST_CASE("module_manager - a late consumer added before any load is attached by the loads that follow") {
        std::vector<std::string> log = {};
        fake_consumer first("ecs", &log);
        fake_consumer late("editor", &log);
        static_module_source alpha("alpha", manifest_json("alpha"), REGISTERING_ENTRY);
        static_host host = {};
        host.manager.add_consumer(first);
        const module_id alphaId = host.manager.add_static_module(alpha.desc()).value();

        CONJURE_REQUIRE_OK(host.manager.add_late_consumer(late));
        CHECK(log.empty());
        CONJURE_REQUIRE_OK(host.manager.load(alphaId));

        const std::vector<std::string> expected = {
          "validate:ecs:alpha",
          "validate:editor:alpha",
          "attach:ecs:alpha",
          "attach:editor:alpha",
        };
        CHECK(log == expected);
    }

    TEST_CASE("module_manager - loading names the module from its entry to the end of onActivated, and none after") {
        single_module fixture(PROBING_ENTRY);
        CHECK_FALSE(fixture.host.manager.loading().is_valid());

        CONJURE_REQUIRE_OK(fixture.host.manager.load(fixture.id));

        CHECK(probe().duringEntry == fixture.id);
        CHECK(probe().duringActivated == fixture.id);
        REQUIRE(fixture.loadedEvents == 1);
        CHECK_FALSE(fixture.loadingDuringLoadedEvent.is_valid());
        CHECK_FALSE(fixture.host.manager.loading().is_valid());
    }

    TEST_CASE("module_manager - loading names no module once a load has failed") {
        single_module fixture(FAILING_ENTRY);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();

        CONJURE_CHECK_ERROR(fixture.host.manager.load(fixture.id), module_error::ENTRY_FAILED);

        REQUIRE(fixture.failedEvents == 1);
        CHECK_FALSE(fixture.loadingDuringFailedEvent.is_valid());
        CHECK_FALSE(fixture.host.manager.loading().is_valid());
    }

    TEST_CASE("module_manager - refuse_loading during the entry fails the load as an entry failure, nothing attached") {
        single_module fixture(REFUSED_ENTRY);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();

        const result<void> loaded = fixture.host.manager.load(fixture.id);

        CONJURE_CHECK_ERROR(loaded, module_error::ENTRY_FAILED);
        CHECK(loaded.get_error().message().find("'plugin'") != std::string::npos);
        CHECK(loaded.get_error().message().find("it adds an engine subsystem; it adds another") != std::string::npos);
        CHECK(fixture.state() == module_state::FAILED);
        // The entry returned OK, but no consumer was asked and the module never activated.
        CHECK(fixture.log.empty());
        CHECK(counters().activated == 0);
        CHECK(fixture.loadedEvents == 0);
        CHECK(fixture.failedEvents == 1);
        CHECK_FALSE(fixture.loadingDuringFailedEvent.is_valid());
        CHECK_FALSE(fixture.host.manager.any_loaded());
        CHECK_FALSE(fixture.host.manager.loading().is_valid());
    }

    TEST_CASE("module_manager - refuse_loading from onActivated takes the module out again and fails the load") {
        single_module fixture(PROBING_ENTRY);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        probe().refuseInActivated = true;

        const result<void> loaded = fixture.host.manager.load(fixture.id);

        CONJURE_CHECK_ERROR(loaded, module_error::ENTRY_FAILED);
        CHECK(loaded.get_error().message().find("'plugin'") != std::string::npos);
        CHECK(loaded.get_error().message().find("the host has no room for what it activates") != std::string::npos);
        // It was attached, activated, and then taken out as an unload takes a module out.
        const std::vector<std::string> expected = {"validate:ecs:plugin", "attach:ecs:plugin", "detach:ecs:plugin"};
        CHECK(fixture.log == expected);
        CHECK(counters().activated == 1);
        CHECK(counters().deactivating == 1);
        CHECK(fixture.consumer.attached().empty());
        // It ends FAILED under the id it had, was never announced as loaded, and left nothing behind.
        REQUIRE(fixture.host.manager.registry().is_valid(fixture.id));
        CHECK(fixture.state() == module_state::FAILED);
        CHECK(fixture.host.manager.registry().last_error(fixture.id).message() == loaded.get_error().message());
        CHECK(fixture.loadedEvents == 0);
        CHECK(fixture.failedEvents == 1);
        CHECK(fixture.host.manager.registry().load_order().empty());
        CHECK(fixture.host.manager.registry().registrations(fixture.id).extensions.empty());
        CHECK_FALSE(fixture.host.manager.any_loaded());
        CHECK_FALSE(fixture.host.manager.loading().is_valid());

        // A later load that is not refused succeeds.
        probe().refuseInActivated = false;
        fixture.log.clear();
        CONJURE_REQUIRE_OK(fixture.host.manager.load(fixture.id));
        CHECK(fixture.state() == module_state::LOADED);
        CHECK(fixture.loadedEvents == 1);
        CHECK(fixture.consumer.is_attached(fixture.id));
    }

    TEST_CASE("module_manager - a reload refused from onActivated keeps the snapshot for the next successful load") {
        single_module fixture(PROBING_ENTRY);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        CONJURE_REQUIRE_OK(fixture.host.manager.load(fixture.id));
        fixture.consumer.snapshotPayload = "keep me";
        std::vector<bool> reloading = {};
        const event_subscription onUnloading =
          fixture.host.events.subscribe<module_unloading_event>([&reloading](const module_unloading_event &event) {
              reloading.push_back(event.reloading);
          });
        fixture.log.clear();
        probe().refuseInActivated = true;

        // The rebuilt module gets its state back and is then refused: it leaves as a reload takes a module out, so
        // the consumer keeps what it keeps for one, and a snapshot is taken again.
        CONJURE_CHECK_ERROR(
          fixture.host.manager.reload(fixture.id, reload_scope::FULL),
          module_error::ENTRY_FAILED
        );
        const std::vector<std::string> expected = {
            "can_detach(remove):ecs:plugin", "detach(reload):ecs:plugin",
            "validate:ecs:plugin", "attach:ecs:plugin", "restore:ecs:plugin", "detach(reload):ecs:plugin",
        };
        CHECK(fixture.log == expected);
        CHECK(reloading == std::vector<bool>{true, true});
        REQUIRE(fixture.host.manager.registry().is_valid(fixture.id));
        CHECK(fixture.state() == module_state::FAILED);

        // Loaded once more and refused once more: still kept.
        CONJURE_CHECK_ERROR(fixture.host.manager.load(fixture.id), module_error::ENTRY_FAILED);
        CHECK(fixture.consumer.restoreCount == 2);

        // The repaired module gets it back.
        fixture.consumer.snapshotPayload = "overwritten if detach ran again";
        fixture.consumer.restoredPayload.clear();
        probe().refuseInActivated = false;
        CONJURE_REQUIRE_OK(fixture.host.manager.load(fixture.id));
        CHECK(fixture.state() == module_state::LOADED);
        CHECK(fixture.consumer.restoreCount == 3);
        CHECK(fixture.consumer.restoredPayload == "keep me");
    }

    TEST_CASE("module_manager - a module that loads another one from its own code stays the one a refusal fails") {
        static_module_source inner("inner", manifest_json("inner"), REGISTERING_ENTRY);
        static_module_source plainInner("plain_inner", manifest_json("plain_inner"), nullptr);
        single_module fixture(NESTING_ENTRY);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const module_id innerId = fixture.host.manager.add_static_module(inner.desc()).value();
        const module_id plainInnerId = fixture.host.manager.add_static_module(plainInner.desc()).value();
        probe().nested = innerId;
        SUBCASE("from onActivated, after the refusal") {}
        SUBCASE("from onActivated, before the refusal") {
            probe().nestBeforeRefusal = true;
        }
        SUBCASE("from onActivated, a module without an entry") {
            probe().nested = plainInnerId;
        }
        SUBCASE("from the entry, after the refusal") {
            probe().nestInEntry = true;
        }
        SUBCASE("from the entry, before the refusal") {
            probe().nestInEntry = true;
            probe().nestBeforeRefusal = true;
        }

        const conjure::testing::expect_assert asserts;
        const result<void> loaded = fixture.host.manager.load(fixture.id);

        CHECK(asserts.count() == 0);
        CONJURE_CHECK_ERROR(loaded, module_error::ENTRY_FAILED);
        CHECK(fixture.state() == module_state::FAILED);
        const std::string reason = fixture.host.manager.registry().last_error(fixture.id).message();
        CHECK(reason.find("no room for the outer module") != std::string::npos);
        // The module it loaded is not the refused one: it stays.
        CHECK(probe().nestedLoaded);
        CHECK(probe().afterNested == fixture.id);
        CHECK(fixture.host.manager.registry().state(probe().nested) == module_state::LOADED);
        CHECK_FALSE(fixture.host.manager.loading().is_valid());
    }

    TEST_CASE("module_manager - refuse_loading with no module loading asserts and fails no later load") {
        single_module fixture(PROBING_ENTRY);

        CONJURE_CHECK_ASSERTS(fixture.host.manager.refuse_loading("nobody is loading"));

        CONJURE_REQUIRE_OK(fixture.host.manager.load(fixture.id));
        CHECK(fixture.state() == module_state::LOADED);
    }
}
