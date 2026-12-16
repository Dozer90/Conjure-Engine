#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "assets_test_support.h"

#include "conjure/assets/asset_manager.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::assets;
using namespace conjure::assets::testing;

namespace {
    std::unique_ptr<memory_asset_source> source_with(std::vector<std::pair<asset_id, std::string>> blobs) {
        auto source = std::make_unique<memory_asset_source>();
        for (auto &[id, content] : blobs) {
            source->add(make_test_blob(id, content), "assets://" + content + ".ta");
        }
        return source;
    }
}

TEST_SUITE("assets/asset_manager") {

    TEST_CASE("asset_manager - construction with an inline job system is cheap and empty") {
        pipeline_fixture fixture = {};
        const asset_manager_stats stats = fixture.manager->stats();
        CHECK(stats.slots == 0);
        CHECK(stats.loaded == 0);
        CHECK(stats.pending == 0);
        CHECK(stats.failed == 0);
        CHECK(stats.retired == 0);
        CHECK(stats.jobsInFlight == 0);
        CHECK(stats.bytesResident == 0);
        CHECK_FALSE(fixture.manager->is_shut_down());
        CHECK(fixture.manager->frame_index() == 0);
        CHECK(fixture.manager->types().size() == 3);
    }

    TEST_CASE("asset_manager_desc - the timing settings default to 2 ms of finalising and a 30 s blocking wait") {
        const asset_manager_desc desc = {};
        CHECK(desc.finaliseBudgetSeconds == 0.002);
        CHECK(desc.blockingTimeoutSeconds == 30.0);
        CHECK(desc.maxJobsInFlight == DEFAULT_MAX_JOBS_IN_FLIGHT);
        CHECK(desc.jobs == nullptr);
        CHECK(desc.source == nullptr);
    }

    TEST_CASE("asset_manager - bind creates a slot, never loads and agrees with bind_slot and make_handle") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));
        const asset_ref<test_asset> ref = fixture.manager->bind<test_asset>(test_id(1));
        CHECK(ref.is_bound());
        CHECK(ref.get() == nullptr);
        CHECK(ref.state() == asset_state::UNLOADED);
        CHECK(fixture.manager->state_of(test_id(1)) == asset_state::UNLOADED);
        CHECK(fixture.manager->stats().slots == 1);
        CHECK(fixture.manager->stats().pending == 0);

        CHECK(fixture.manager->bind_slot(test_id(1)) == ref.slot());
        CHECK(fixture.manager->bind_slot(test_id(1))->type.load() == asset_type_traits<test_asset>::id());
        const asset_handle handle = fixture.manager->make_handle(test_id(1));
        CHECK(handle.slot() == ref.slot());
        CHECK(handle.state() == asset_state::UNLOADED);
        CHECK(fixture.manager->stats().slots == 1);

        // The null uuid never gets a slot.
        CHECK_FALSE(fixture.manager->bind<test_asset>(asset_id()).is_bound());
        CHECK(fixture.manager->bind_slot(asset_id()) == nullptr);
        CHECK_FALSE(fixture.manager->make_handle(asset_id()).is_bound());
        CHECK_FALSE(fixture.manager->load(asset_id()).is_bound());
    }

    TEST_CASE("asset_manager - find_slot and type_of answer without creating a slot") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));
        CHECK(fixture.manager->find_slot(test_id(1)) == nullptr);
        CHECK(fixture.manager->find_slot(test_id(9)) == nullptr);
        CHECK(fixture.manager->find_slot(asset_id()) == nullptr);
        // The sources answer the type of a uuid nothing bound yet; an unknown uuid has none.
        REQUIRE(fixture.manager->type_of(test_id(1)).has_value());
        CHECK(fixture.manager->type_of(test_id(1)).value() == asset_type_traits<test_asset>::id());
        CHECK_FALSE(fixture.manager->type_of(test_id(9)).has_value());
        CHECK_FALSE(fixture.manager->type_of(asset_id()).has_value());
        CHECK(fixture.manager->stats().slots == 0);
        // Once bound, find_slot is the slot bind_slot returns and type_of reads the recorded type.
        const asset_slot *bound = fixture.manager->bind_slot(test_id(1));
        REQUIRE(bound != nullptr);
        CHECK(fixture.manager->find_slot(test_id(1)) == bound);
        CHECK(fixture.manager->type_of(test_id(1)).value() == asset_type_traits<test_asset>::id());
        // A slot bound for a uuid no source knows records no type, and type_of says so.
        const asset_slot *orphan = fixture.manager->bind_slot(test_id(9));
        REQUIRE(orphan != nullptr);
        CHECK(fixture.manager->find_slot(test_id(9)) == orphan);
        CHECK_FALSE(fixture.manager->type_of(test_id(9)).has_value());
        CHECK(fixture.manager->stats().slots == 2);
    }

    TEST_CASE("asset_manager - bind takes the type from the source and reports a mismatch once") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));

        const asset_ref<other_asset> wrong = fixture.manager->bind<other_asset>(test_id(1));
        CHECK_FALSE(wrong.is_bound());
        CHECK(wrong.id() == test_id(1));
        CHECK(logs.count(core::log_level::ERR) == 1);
        static_cast<void>(fixture.manager->bind<other_asset>(test_id(1)));
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(fixture.manager->bind<test_asset>(test_id(1)).is_bound());

        // An unknown uuid takes the type from the first typed bind; another type then mismatches.
        const asset_ref<other_asset> fresh = fixture.manager->bind<other_asset>(test_id(2));
        CHECK(fresh.is_bound());
        CHECK_FALSE(fixture.manager->bind<test_asset>(test_id(2)).is_bound());
        CHECK(logs.count(core::log_level::ERR) == 2);
        const asset_handle handle = fixture.manager->make_handle(test_id(2));
        CHECK(handle.type() == asset_type_traits<other_asset>::id());
    }

    TEST_CASE("asset_manager - find resolves paths through the sources") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}, {test_id(2), "two"}}));
        CHECK(fixture.manager->find("assets://one.ta") == test_id(1));
        CHECK(fixture.manager->find("assets://two.ta") == test_id(2));
        CHECK_FALSE(fixture.manager->find("assets://three.ta").has_value());
    }

    TEST_CASE("asset_manager - fallback is created lazily, once, pinned, and get_or_fallback uses it") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));
        test_asset *fallback = fixture.manager->fallback<test_asset>();
        REQUIRE(fallback != nullptr);
        CHECK(fallback->content == "fallback");
        CHECK(fixture.manager->fallback<test_asset>() == fallback);
        CHECK(fixture.manager->fallback<other_asset>() == nullptr);
        CHECK(fixture.manager->fallback<other_asset>() == nullptr);

        const asset_ref<test_asset> ref = fixture.manager->bind<test_asset>(test_id(1));
        CHECK(fixture.manager->get_or_fallback(ref) == fallback);
        asset_handle handle = fixture.manager->load(test_id(1));
        settle(*fixture.manager);
        CHECK(fixture.manager->get_or_fallback(ref) == ref.get());
        CHECK(fixture.manager->get_or_fallback(ref)->content == "one");

        const asset_ref<test_asset> unbound = {};
        CHECK(fixture.manager->get_or_fallback(unbound) == fallback);
        CHECK(fixture.manager->collect() == 0);   // the fallback is not a slot and the handle is live
    }

    TEST_CASE("asset_manager - a PINNED_FALLBACK type gets its fallback at registration") {
        pipeline_fixture fixture = {};
        asset_type_desc desc = {};
        desc.id = make_asset_type_id("conjure.test.pinned");
        desc.name = "conjure.test.pinned";
        desc.flags = asset_type_flags::PINNED_FALLBACK;
        desc.loader = nullptr;
        CONJURE_REQUIRE_OK(fixture.manager->types().register_type(std::move(desc)));
        // Without a loader there is nothing to create; the registration itself must not fail.
        CHECK(fixture.manager->types().find("conjure.test.pinned") != nullptr);

        // test_asset re-registered with the flag creates its fallback eagerly.
        CONJURE_REQUIRE_OK(fixture.manager->types().unregister_type(asset_type_traits<test_asset>::id()));
        CONJURE_REQUIRE_OK(fixture.manager->types().register_type(
          make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 1, asset_type_flags::PINNED_FALLBACK)
        ));
        CHECK(fixture.manager->fallback<test_asset>() != nullptr);
        CONJURE_REQUIRE_OK(fixture.manager->types().unregister_type(asset_type_traits<test_asset>::id()));
        CHECK(fixture.manager->fallback<test_asset>() == nullptr);
    }

    TEST_CASE("regression - code sweep A9-1 unregistering a type frees its retired payloads first") {
        // A retired payload's deleter is code of the module that registered its type; the module may close its
        // binary right after the unregister, so the payloads cannot wait for RETIRE_FRAMES or ~asset_manager.
        pipeline_fixture fixture = {};
        controls().liveCountedAssets = 0;
        auto source = std::make_unique<memory_asset_source>();
        source->add(make_test_blob(test_id(1), "counted", {}, asset_type_traits<counted_asset>::id()));
        source->add(make_test_blob(test_id(2), "plain"));
        fixture.manager->swap_source(std::move(source));
        {
            const asset_handle counted = fixture.manager->load(test_id(1));
            const asset_handle plain = fixture.manager->load(test_id(2));
            settle(*fixture.manager);
            REQUIRE(counted.state() == asset_state::LOADED);
            REQUIRE(plain.state() == asset_state::LOADED);
        }
        CHECK(fixture.manager->collect() == 2);
        CHECK(fixture.manager->stats().retired == 2);
        CHECK(controls().liveCountedAssets.load() == 1);

        // Retired payloads do not keep a type in use: unloaded assets never block an unregister.
        CHECK_FALSE(fixture.manager->types().is_in_use(asset_type_traits<counted_asset>::id()));
        CONJURE_REQUIRE_OK(fixture.manager->types().unregister_type(asset_type_traits<counted_asset>::id()));
        CHECK(controls().liveCountedAssets.load() == 0);
        // Only the payloads of that type went; the other one keeps its frames.
        CHECK(fixture.manager->stats().retired == 1);
        fixture.manager->begin_frame(fixture.manager->frame_index() + RETIRE_FRAMES);
        fixture.manager->update();
        fixture.manager->end_frame();
        CHECK(fixture.manager->stats().retired == 0);
    }

    TEST_CASE("asset_manager - pin protects a slot from collect") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));
        CHECK_FALSE(fixture.manager->is_pinned(test_id(1)));
        fixture.manager->pin(test_id(1), true);
        CHECK(fixture.manager->is_pinned(test_id(1)));
        {
            asset_handle handle = fixture.manager->load(test_id(1));
            settle(*fixture.manager);
        }
        CHECK(fixture.manager->collect() == 0);
        CHECK(fixture.manager->state_of(test_id(1)) == asset_state::LOADED);
        fixture.manager->pin(test_id(1), false);
        CHECK(fixture.manager->collect() == 1);
        CHECK(fixture.manager->state_of(test_id(1)) == asset_state::UNLOADED);
        CHECK_FALSE(fixture.manager->is_pinned(test_id(99)));
        fixture.manager->pin(asset_id(), true);
    }

    TEST_CASE("asset_manager - state_of and last_error for unknown and failed assets") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        fixture.manager->swap_source(source_with({}));
        CHECK(fixture.manager->state_of(test_id(1)) == asset_state::UNLOADED);
        CHECK(fixture.manager->last_error(test_id(1)) == nullptr);
        asset_handle handle = fixture.manager->load(test_id(1));
        settle(*fixture.manager);
        CHECK(fixture.manager->state_of(test_id(1)) == asset_state::FAILED);
        REQUIRE(fixture.manager->last_error(test_id(1)) != nullptr);
        CHECK(fixture.manager->last_error(test_id(1))->is(assets_error::NOT_FOUND));
        CHECK(fixture.manager->failed_ids(assets_error::NOT_FOUND) == std::vector<asset_id>{test_id(1)});
        CHECK(fixture.manager->failed_ids(assets_error::CACHE_MISS).empty());
        CHECK(fixture.manager->stats().failed == 1);
    }

    TEST_CASE("asset_manager - subscribe and unsubscribe control event delivery") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}, {test_id(2), "two"}}));
        std::vector<asset_event_kind> kinds = {};
        const asset_subscription subscription = fixture.manager->subscribe([&kinds](const asset_event &event) {
            kinds.push_back(event.kind);
        });
        CHECK(subscription.is_valid());
        CHECK_FALSE(fixture.manager->subscribe({}).is_valid());

        asset_handle one = fixture.manager->load(test_id(1));
        settle(*fixture.manager);
        REQUIRE(kinds.size() == 1);
        CHECK(kinds[0] == asset_event_kind::LOADED);

        fixture.manager->unsubscribe(subscription);
        asset_handle two = fixture.manager->load(test_id(2));
        settle(*fixture.manager);
        CHECK(kinds.size() == 1);
        fixture.manager->unsubscribe(subscription);   // idempotent
    }

    TEST_CASE("asset_manager - begin_frame, end_frame and the frame index") {
        pipeline_fixture fixture = {};
        fixture.manager->begin_frame(41);
        CHECK(fixture.manager->frame_index() == 41);
        CHECK(fixture.manager->stats().frameIndex == 41);
        fixture.manager->update();
        fixture.manager->end_frame();
        fixture.manager->begin_frame(42);
        CHECK(fixture.manager->frame_index() == 42);
        fixture.manager->end_frame();
    }

    TEST_CASE("asset_manager - shutdown refuses new work and is idempotent") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}}));
        asset_handle loaded = fixture.manager->load(test_id(1));
        settle(*fixture.manager);
        fixture.manager->shutdown();
        CHECK(fixture.manager->is_shut_down());
        fixture.manager->shutdown();

        asset_handle late = fixture.manager->load(test_id(2));
        CHECK(late.state() == asset_state::FAILED);
        REQUIRE(fixture.manager->last_error(test_id(2)) != nullptr);
        CHECK(fixture.manager->last_error(test_id(2))->is(assets_error::SHUTTING_DOWN));
        CONJURE_CHECK_ERROR(fixture.manager->load_blocking(test_id(2)), assets_error::SHUTTING_DOWN);
        fixture.manager->reload(test_id(1));
        CHECK(loaded.state() == asset_state::LOADED);
        CHECK(loaded.get<test_asset>()->content == "one");
        fixture.manager->update();
        fixture.manager->flush();
    }

    TEST_CASE("asset_manager - failed_ids follows slots through retry, success and repeated failure") {
        pipeline_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        std::unique_ptr<memory_asset_source> owned = source_with({{test_id(2), "two"}});
        memory_asset_source *source = owned.get();
        fixture.manager->swap_source(std::move(owned));

        asset_handle one = fixture.manager->load(test_id(1));
        asset_handle two = fixture.manager->load(test_id(2));
        asset_handle three = fixture.manager->load(test_id(3));
        settle(*fixture.manager);
        const std::vector<asset_id> bothMissing = {test_id(1), test_id(3)};
        CHECK(fixture.manager->failed_ids(assets_error::NOT_FOUND) == bothMissing);

        // Failing again after a retry lists the slot once.
        fixture.manager->retry_failed(test_id(1));
        settle(*fixture.manager);
        CHECK(fixture.manager->failed_ids(assets_error::NOT_FOUND) == bothMissing);
        CHECK(fixture.manager->failed_ids(assets_error::NOT_FOUND) == bothMissing);

        // A slot that loads leaves the list; the others keep their slot order.
        source->add(make_test_blob(test_id(1), "one"));
        fixture.manager->retry_failed(test_id(1));
        settle(*fixture.manager);
        CHECK(one.state() == asset_state::LOADED);
        CHECK(fixture.manager->failed_ids(assets_error::NOT_FOUND) == std::vector<asset_id>{test_id(3)});
        CHECK(fixture.manager->failed_ids(assets_error::CACHE_MISS).empty());
        CHECK(fixture.manager->stats().failed == 1);
    }

    TEST_CASE("asset_manager - a fallback asked for before its type is registered is created after registration") {
        pipeline_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.manager->types().unregister_type(asset_type_traits<test_asset>::id()));
        CHECK(fixture.manager->fallback<test_asset>() == nullptr);
        CONJURE_REQUIRE_OK(
          fixture.manager->types().register_type(make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 1))
        );
        test_asset *fallback = fixture.manager->fallback<test_asset>();
        REQUIRE(fallback != nullptr);
        CHECK(fallback->content == "fallback");

        // A PINNED_FALLBACK type creates it at registration even after an early request.
        CONJURE_REQUIRE_OK(fixture.manager->types().unregister_type(asset_type_traits<test_asset>::id()));
        CHECK(fixture.manager->fallback<test_asset>() == nullptr);
        CONJURE_REQUIRE_OK(fixture.manager->types().register_type(
          make_asset_type_desc<test_asset>(std::make_unique<test_loader>(), 1, asset_type_flags::PINNED_FALLBACK)
        ));
        REQUIRE(fixture.manager->fallback<test_asset>() != nullptr);
        CHECK(fixture.manager->fallback<test_asset>()->content == "fallback");
    }

    TEST_CASE("asset_manager - a subscriber removed during event delivery receives no further events") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}, {test_id(2), "two"}}));
        asset_manager &manager = *fixture.manager;
        asset_subscription second = {};
        usize firstEvents = 0;
        usize secondEvents = 0;
        const asset_subscription first = manager.subscribe([&manager, &second, &firstEvents](const asset_event &) {
            ++firstEvents;
            if (firstEvents == 1) {
                manager.unsubscribe(second);
            }
        });
        second = manager.subscribe([&secondEvents](const asset_event &) {
            ++secondEvents;
        });

        asset_handle one = manager.load(test_id(1));
        asset_handle two = manager.load(test_id(2));
        settle(manager);
        CHECK(one.state() == asset_state::LOADED);
        CHECK(two.state() == asset_state::LOADED);
        CHECK(firstEvents == 2);
        CHECK(secondEvents == 0);
        manager.unsubscribe(first);
    }

    TEST_CASE("asset_manager - a type mismatch is logged again by a new asset_manager") {
        for (u32 round = 0; round < 2; ++round) {
            CAPTURE(round);
            pipeline_fixture fixture = {};
            conjure::testing::log_capture logs = {};
            logs.allow_errors();
            fixture.manager->swap_source(source_with({{test_id(77), "seventy-seven"}}));
            CHECK_FALSE(fixture.manager->bind<other_asset>(test_id(77)).is_bound());
            CHECK_FALSE(fixture.manager->bind<other_asset>(test_id(77)).is_bound());
            CHECK(logs.count(core::log_level::ERR) == 1);
        }
    }

    TEST_CASE("asset_load_batch - progress, completion and loaded count") {
        const asset_load_batch empty = {};
        CHECK(empty.is_complete());
        CHECK(empty.progress() == 1.0f);
        CHECK(empty.size() == 0);
        CHECK(empty.loaded_count() == 0);

        asset_slot loaded = {};
        loaded.state.store(asset_state::LOADED);
        asset_slot failed = {};
        failed.state.store(asset_state::FAILED);
        asset_slot pending = {};
        pending.state.store(asset_state::LOADING);
        std::vector<asset_handle> handles = {};
        handles.emplace_back(&loaded);
        handles.emplace_back(&failed);
        handles.emplace_back(&pending);
        handles.emplace_back();
        const asset_load_batch batch(std::move(handles));
        CHECK(batch.size() == 4);
        CHECK_FALSE(batch.is_complete());
        CHECK(batch.progress() == doctest::Approx(0.75f));
        CHECK(batch.loaded_count() == 1);
        CHECK(batch.handles().size() == 4);
        pending.state.store(asset_state::LOADED);
        CHECK(batch.is_complete());
        CHECK(batch.progress() == 1.0f);
        CHECK(batch.loaded_count() == 2);
    }

    TEST_CASE("regression - #268 a script caller's blocking load inside a frame is reported in C# words, once per "
              "frame, and a native caller keeps the C++ text") {
        pipeline_fixture fixture = {};
        fixture.manager->swap_source(source_with({{test_id(1), "one"}, {test_id(2), "two"}, {test_id(3), "three"}}));
        conjure::testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(fixture.manager->load_blocking(test_id(1), blocking_load_warning::WARN_INSIDE_FRAME_SCRIPT));
        CHECK(logs.count(core::log_level::WARN) == 0);   // outside a frame: no hitch to report

        fixture.manager->begin_frame(1);
        CONJURE_REQUIRE_OK(fixture.manager->load_blocking(test_id(2), blocking_load_warning::WARN_INSIDE_FRAME_SCRIPT));
        CONJURE_REQUIRE_OK(fixture.manager->load_blocking(test_id(1), blocking_load_warning::WARN_INSIDE_FRAME_SCRIPT));
        CONJURE_REQUIRE_OK(fixture.manager->load_blocking(test_id(1)));
        fixture.manager->end_frame();
        std::vector<std::string> warnings = logs.messages(core::log_level::WARN);
        REQUIRE(warnings.size() == 1);
        CHECK(warnings[0].find("AssetRef.LoadBlocking()") != std::string::npos);
        CHECK(warnings[0].find("AssetRef.Load()") != std::string::npos);
        CHECK(warnings[0].find("load_blocking(") == std::string::npos);
        CHECK(warnings[0].find("load_batch") == std::string::npos);

        fixture.manager->begin_frame(2);
        CONJURE_REQUIRE_OK(fixture.manager->load_blocking(test_id(3)));
        fixture.manager->end_frame();
        warnings = logs.messages(core::log_level::WARN);
        REQUIRE(warnings.size() == 2);
        CHECK(warnings[1].find("load_blocking(") != std::string::npos);
        CHECK(warnings[1].find("load_batch()") != std::string::npos);
        CHECK(warnings[1].find("AssetRef") == std::string::npos);
    }
}
