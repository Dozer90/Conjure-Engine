#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/jobs/job_system.h"

#include <atomic>
#include <format>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    asset_type_desc named_desc(std::string name, u32 version = 1) {
        asset_type_desc desc = {};
        desc.id = make_asset_type_id(name);
        desc.name = std::move(name);
        desc.version = version;
        return desc;
    }
}

TEST_SUITE("assets/asset_type_registry") {

    TEST_CASE("asset_type_registry - register, find by id and name, and find the loader") {
        asset_type_registry registry = {};
        CHECK(registry.size() == 0);
        CHECK(registry.find(asset_type_traits<test_asset>::id()) == nullptr);
        CHECK(registry.find_loader(asset_type_traits<test_asset>::id()) == nullptr);

        CONJURE_REQUIRE_OK(
          registry.register_type(make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 3))
        );
        const asset_type_desc *found = registry.find(asset_type_traits<test_asset>::id());
        REQUIRE(found != nullptr);
        CHECK(found->name == "conjure.test.asset");
        CHECK(found->version == 3);
        CHECK(found->flags == asset_type_flags::NONE);
        CHECK(registry.find("conjure.test.asset") == found);
        CHECK(registry.find_loader(found->id) == found->loader.get());
        CHECK(registry.find_loader(found->id)->type() == found->id);
        CHECK(registry.types().size() == 1);
        CHECK(registry.size() == 1);
    }

    TEST_CASE("asset_type_registry - a duplicate id fails with TYPE_DUPLICATE") {
        asset_type_registry registry = {};
        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.dup")));
        CONJURE_CHECK_ERROR(
          registry.register_type(named_desc("conjure.test.dup", 2)),
          assets_error::TYPE_DUPLICATE
        );
        CHECK(registry.size() == 1);
    }

    TEST_CASE("asset_type_registry - invalid descriptions are rejected") {
        asset_type_registry registry = {};
        asset_type_desc invalid = {};
        CONJURE_CHECK_ERROR(registry.register_type(std::move(invalid)), core::error_code::INVALID_ARGUMENT);

        asset_type_desc mismatched = named_desc("conjure.test.a");
        mismatched.id = make_asset_type_id("conjure.test.b");
        CONJURE_CHECK_ERROR(registry.register_type(std::move(mismatched)), core::error_code::INVALID_ARGUMENT);

        asset_type_desc wrongLoader = named_desc("conjure.test.c");
        wrongLoader.loader = std::make_unique<test_loader>();
        CONJURE_CHECK_ERROR(registry.register_type(std::move(wrongLoader)), core::error_code::INVALID_ARGUMENT);
        CHECK(registry.size() == 0);
    }

    TEST_CASE("asset_type_registry - a type keeps its export inspector, refused on a type that is never packed") {
        asset_type_registry registry = {};
        asset_type_desc inspected = named_desc("conjure.test.inspected");
        inspected.flags = asset_type_flags::COOK_WHEN_REFERENCED;
        inspected.exportInspector = [](const cooked_blob &blob, std::string_view assetPath) {
            asset_export_inspection inspection = {};
            inspection.notices.push_back(std::format("{} {}", assetPath, blob.payload.size()));
            inspection.runtimeComponents.push_back("component");
            return inspection;
        };
        CONJURE_REQUIRE_OK(registry.register_type(std::move(inspected)));
        const asset_type_desc *found = registry.find("conjure.test.inspected");
        REQUIRE(found != nullptr);
        CHECK(has_flag(found->flags, asset_type_flags::COOK_WHEN_REFERENCED));
        REQUIRE(static_cast<bool>(found->exportInspector));
        const cooked_blob blob = make_test_blob(test_id(1), "four");
        const asset_export_inspection answer = found->exportInspector(blob, "engine://a.ta");
        CHECK(answer.notices == std::vector<std::string>{"engine://a.ta 4"});
        CHECK(answer.refusal.empty());
        CHECK(answer.runtimeComponents == std::vector<std::string>{"component"});

        // The cooker never reads a member of a type it does not pack, so the inspector would never run.
        asset_type_desc unpacked = named_desc("conjure.test.unpacked");
        unpacked.flags = asset_type_flags::EXCLUDE_FROM_PACK;
        unpacked.exportInspector = [](const cooked_blob &, std::string_view) { return asset_export_inspection{}; };
        CONJURE_CHECK_ERROR(registry.register_type(std::move(unpacked)), core::error_code::INVALID_ARGUMENT);
        CHECK(registry.find("conjure.test.unpacked") == nullptr);
        CHECK(registry.size() == 1);

        // Without an inspector the same type registers.
        asset_type_desc plain = named_desc("conjure.test.unpacked");
        plain.flags = asset_type_flags::EXCLUDE_FROM_PACK;
        CONJURE_REQUIRE_OK(registry.register_type(std::move(plain)));
        CHECK_FALSE(static_cast<bool>(registry.find("conjure.test.unpacked")->exportInspector));
    }

    TEST_CASE("asset_type_registry - MAX_ASSET_TYPES overflow fails and pointers stay valid") {
        asset_type_registry registry = {};
        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.first")));
        const asset_type_desc *first = registry.find("conjure.test.first");
        for (usize index = 1; index < MAX_ASSET_TYPES; ++index) {
            CONJURE_REQUIRE_OK(registry.register_type(named_desc(std::format("conjure.test.type{}", index))));
        }
        CHECK(registry.size() == MAX_ASSET_TYPES);
        CONJURE_CHECK_ERROR(
          registry.register_type(named_desc("conjure.test.overflow")),
          core::error_code::OUT_OF_RANGE
        );
        CHECK(registry.find("conjure.test.first") == first);
        CHECK(first->name == "conjure.test.first");
    }

    TEST_CASE("asset_type_registry - unregister removes the type and reports unknown ids") {
        asset_type_registry registry = {};
        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.a")));
        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.b")));
        CONJURE_REQUIRE_OK(registry.unregister_type(make_asset_type_id("conjure.test.a")));
        CHECK(registry.find("conjure.test.a") == nullptr);
        REQUIRE(registry.find("conjure.test.b") != nullptr);
        CHECK(registry.size() == 1);
        CONJURE_CHECK_ERROR(
          registry.unregister_type(make_asset_type_id("conjure.test.a")),
          assets_error::TYPE_UNKNOWN
        );
    }

    TEST_CASE("regression - unregistering a type leaves every other description in place") {
        asset_type_registry registry = {};
        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.a")));
        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.b")));
        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.c")));
        const asset_type_desc *b = registry.find("conjure.test.b");
        const asset_type_desc *c = registry.find("conjure.test.c");
        REQUIRE(b != nullptr);
        REQUIRE(c != nullptr);

        CONJURE_REQUIRE_OK(registry.unregister_type(make_asset_type_id("conjure.test.a")));
        CHECK(registry.find("conjure.test.b") == b);
        CHECK(registry.find("conjure.test.c") == c);
        CHECK(b->name == "conjure.test.b");
        REQUIRE(registry.types().size() == 2);
        CHECK(registry.types()[0] == b);
        CHECK(registry.types()[1] == c);

        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.d")));
        CHECK(registry.find("conjure.test.b") == b);
        CHECK(registry.find("conjure.test.c") == c);
        CHECK(registry.types().size() == 3);
    }

    TEST_CASE("asset_type_registry - unregister is refused while a slot of the type is loaded") {
        pipeline_fixture fixture = {};
        auto source = std::make_unique<memory_asset_source>();
        const asset_id id = test_id(1);
        source->add(make_test_blob(id, "loaded"));
        fixture.manager->swap_source(std::move(source));

        asset_handle handle = fixture.manager->load(id);
        settle(*fixture.manager);
        REQUIRE(handle.state() == asset_state::LOADED);
        CONJURE_CHECK_ERROR(
          fixture.manager->types().unregister_type(asset_type_traits<test_asset>::id()),
          core::error_code::INVALID_STATE
        );

        handle.reset();
        CHECK(fixture.manager->collect() == 1);
        CONJURE_CHECK_OK(fixture.manager->types().unregister_type(asset_type_traits<test_asset>::id()));
        CHECK(fixture.manager->types().find(asset_type_traits<test_asset>::id()) == nullptr);
    }

    TEST_CASE("asset_type_registry - hooks observe registration and removal") {
        asset_type_registry registry = {};
        std::string registered = {};
        asset_type_id removed = asset_type_id::INVALID;
        bool inUse = true;
        asset_type_registry_hooks hooks = {};
        hooks.onRegistered = [&registered](const asset_type_desc &desc) {
            registered = desc.name;
        };
        hooks.onUnregistered = [&removed](asset_type_id id) {
            removed = id;
        };
        hooks.isInUse = [&inUse](asset_type_id) {
            return inUse;
        };
        registry.set_hooks(std::move(hooks));

        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.hooked")));
        CHECK(registered == "conjure.test.hooked");
        CONJURE_CHECK_ERROR(
          registry.unregister_type(make_asset_type_id("conjure.test.hooked")),
          core::error_code::INVALID_STATE
        );
        inUse = false;
        CONJURE_REQUIRE_OK(registry.unregister_type(make_asset_type_id("conjure.test.hooked")));
        CHECK(removed == make_asset_type_id("conjure.test.hooked"));
    }

    TEST_CASE("asset_type_registry - is_in_use asks the hook and onUnregistering runs before the description goes") {
        asset_type_registry registry = {};
        const asset_type_id id = make_asset_type_id("conjure.test.unregistering");
        CHECK_FALSE(registry.is_in_use(id));   // no hook: nothing is in use

        bool inUse = true;
        std::vector<std::string> calls = {};
        asset_type_registry_hooks hooks = {};
        hooks.isInUse = [&inUse](asset_type_id) {
            return inUse;
        };
        hooks.onUnregistering = [&registry, &calls](asset_type_id unregistering) {
            calls.push_back(registry.find(unregistering) != nullptr ? "unregistering:present" : "unregistering:gone");
        };
        hooks.onUnregistered = [&registry, &calls](asset_type_id unregistered) {
            calls.push_back(registry.find(unregistered) != nullptr ? "unregistered:present" : "unregistered:gone");
        };
        registry.set_hooks(std::move(hooks));
        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.unregistering")));

        CHECK(registry.is_in_use(id));
        CONJURE_CHECK_ERROR(registry.unregister_type(id), core::error_code::INVALID_STATE);
        CHECK(calls.empty());   // a refused removal frees nothing

        inUse = false;
        CHECK_FALSE(registry.is_in_use(id));
        CONJURE_REQUIRE_OK(registry.unregister_type(id));
        CHECK(calls == std::vector<std::string>{"unregistering:present", "unregistered:gone"});
        CONJURE_CHECK_ERROR(registry.unregister_type(id), assets_error::TYPE_UNKNOWN);
        CHECK(calls.size() == 2);
    }

    TEST_CASE("asset_type_registry - find_loader_and_version reads the loader and the version together") {
        asset_type_registry registry = {};
        const asset_type_id id = asset_type_traits<test_asset>::id();
        const asset_loader_lookup missing = registry.find_loader_and_version(id);
        CHECK(missing.loader == nullptr);
        CHECK(missing.version == 0);

        CONJURE_REQUIRE_OK(
          registry.register_type(make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 7))
        );
        const asset_loader_lookup found = registry.find_loader_and_version(id);
        CHECK(found.loader == registry.find_loader(id));
        CHECK(CONJURE_REQUIRE_NOT_NULL(found.loader).type() == id);
        CHECK(found.version == 7);

        // A type registered without a loader still reports its version.
        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.loaderless", 4)));
        const asset_loader_lookup loaderless =
          registry.find_loader_and_version(make_asset_type_id("conjure.test.loaderless"));
        CHECK(loaderless.loader == nullptr);
        CHECK(loaderless.version == 4);
    }

    TEST_CASE("regression - code sweep F025 the hooks may look types up while the registry changes") {
        // The tables are locked while they change; the hooks run outside that lock, so a hook that calls find()
        // neither deadlocks nor reads a half-built index.
        asset_type_registry registry = {};
        const asset_type_id id = make_asset_type_id("conjure.test.hooked");
        const asset_type_desc *seenAtRegistration = nullptr;
        bool foundWhileChecking = false;
        bool goneAfterRemoval = false;
        usize sizeAfterRemoval = 99;
        asset_type_registry_hooks hooks = {};
        hooks.onRegistered = [&registry, &seenAtRegistration](const asset_type_desc &desc) {
            seenAtRegistration = registry.find(desc.name);
        };
        hooks.isInUse = [&registry, &foundWhileChecking](asset_type_id checked) {
            foundWhileChecking = registry.find_loader_and_version(checked).version == 2;
            return false;
        };
        hooks.onUnregistered = [&registry, &goneAfterRemoval, &sizeAfterRemoval](asset_type_id removed) {
            goneAfterRemoval = registry.find(removed) == nullptr;
            sizeAfterRemoval = registry.size();
        };
        registry.set_hooks(std::move(hooks));

        CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.hooked", 2)));
        CHECK(seenAtRegistration == registry.find(id));
        CHECK(seenAtRegistration != nullptr);
        CONJURE_REQUIRE_OK(registry.unregister_type(id));
        CHECK(foundWhileChecking);
        CHECK(goneAfterRemoval);
        CHECK(sizeAfterRemoval == 0);
    }

    TEST_CASE("regression - code sweep F025 lookups on workers while the main thread changes the registry [parallel]") {
        // Load jobs look types up on workers while a module attach or detach registers or removes others on the main
        // thread. Each change used to rebuild the index under the readers' feet.
        constexpr u32 READER_COUNT = 4;
        static constexpr u32 CHANGE_COUNT = 500;
        asset_type_registry registry = {};
        CONJURE_REQUIRE_OK(
          registry.register_type(make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 3))
        );
        static constexpr asset_type_id STABLE_ID = asset_type_traits<test_asset>::id();
        static constexpr asset_type_id CHURNED_ID = make_asset_type_id("conjure.test.churned");

        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = READER_COUNT;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        std::atomic<bool> stop = false;
        std::atomic<u32> started = 0;
        std::atomic<u32> badLookups = 0;
        std::vector<std::function<void()>> readers = {};
        for (u32 index = 0; index < READER_COUNT; ++index) {
            readers.emplace_back([&registry, &stop, &started, &badLookups] {
                started.fetch_add(1);
                while (!stop.load(std::memory_order_acquire)) {
                    const asset_loader_lookup lookup = registry.find_loader_and_version(STABLE_ID);
                    if (lookup.loader == nullptr || lookup.version != 3 || registry.find(STABLE_ID) == nullptr) {
                        badLookups.fetch_add(1);
                    }
                    // Only by value: the main thread may free the churned description as soon as find() returns,
                    // which the find() contract allows (a pointer lives until its type is unregistered).
                    const asset_loader_lookup churnedLookup = registry.find_loader_and_version(CHURNED_ID);
                    if (churnedLookup.loader != nullptr || churnedLookup.version > CHANGE_COUNT) {
                        badLookups.fetch_add(1);
                    }
                    if (registry.size() == 0) {
                        badLookups.fetch_add(1);
                    }
                }
            });
        }
        const core::jobs::job_handle running = jobs.schedule(std::span<const std::function<void()>>(readers));
        REQUIRE(spin_until([&started] { return started.load() == READER_COUNT; }));

        for (u32 change = 0; change < CHANGE_COUNT; ++change) {
            // Two types at once make the index grow and shrink, not only flip one entry.
            const std::string extra = std::format("conjure.test.extra{}", change % 7);
            CONJURE_REQUIRE_OK(registry.register_type(named_desc("conjure.test.churned", change + 1)));
            CONJURE_REQUIRE_OK(registry.register_type(named_desc(extra)));
            CONJURE_REQUIRE_OK(registry.unregister_type(CHURNED_ID));
            CONJURE_REQUIRE_OK(registry.unregister_type(make_asset_type_id(extra)));
        }
        stop.store(true, std::memory_order_release);
        jobs.wait(running);
        jobs.stop();

        CHECK(badLookups.load() == 0);
        CHECK(registry.size() == 1);
    }

    TEST_CASE("CONJURE_DECLARE_ASSET_TYPE - the traits id matches the registered description") {
        asset_type_registry registry = {};
        CONJURE_REQUIRE_OK(registry.register_type(make_asset_type_desc<other_asset>(std::make_unique<other_loader>())));
        const asset_type_desc *desc = registry.find(asset_type_traits<other_asset>::id());
        REQUIRE(desc != nullptr);
        CHECK(desc->name == asset_type_traits<other_asset>::NAME);
        CHECK(make_asset_type_id(desc->name) == asset_type_traits<other_asset>::id());
    }
}
