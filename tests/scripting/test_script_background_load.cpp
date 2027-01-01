#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/spin.h"
#include "conjure/testing/test_environment.h"
#include "scripting_test_support.h"

#include "conjure/core/error.h"
#include "conjure/core/jobs/job_handle.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/world.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_fields.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_runtime.h"

#include <atomic>
#include <format>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A scene or prefab file is decoded on an asset job thread while the game runs on the main thread: the loader
// (engine/src/scene/scene_loader.cpp) opens a registry_read_scope and reads the file's archive with
// ecs::read_archive_json. These cases take the loader's two steps on job workers, for a prefab whose entities
// carry scripts, while the main thread plays frames that create and destroy scripts (#362). The scripting module
// has no scene, so the prefab is its archive part: what the loader hands to ecs::read_archive_json.

using namespace conjure;
using namespace conjure::scripting;
using namespace conjure::testing;
using namespace scripting_test;

namespace {

    constexpr std::string_view SECOND_CLASS = "Game.Companion";
    constexpr std::string_view LOADED_CLASS = "Game.Loaded";
    constexpr u32 PREFAB_ENTITIES = 48;         // scripted entities of the prefab
    constexpr u32 LOAD_JOBS = 6;                // loads that run at once, on LOAD_WORKERS threads
    constexpr u32 LOADS_PER_JOB = 12;           // each of them a good file and a refused one
    constexpr u32 LOAD_WORKERS = 4;
    constexpr u32 SPAWNED_PER_FRAME = 24;       // scripted entities a frame of the game creates and destroys
    constexpr u32 MIN_FRAMES = 32;
    constexpr i64 SECOND_SCRIPT_HP = 1000;      // the second script of entity N holds hp N + 1000

    /// <summary>
    /// The archive part of a prefab file: PREFAB_ENTITIES entities, each with a position and two scripts whose
    /// "hp" names the entity. With 'brokenLast' the last entity's script has no class: a loader reads every
    /// entity before it, refuses the file, and destroys what it read on its own thread.
    /// </summary>
    [[nodiscard]] std::string background_prefab_text(bool brokenLast) {
        std::string text = "{\"entities\":[";
        for (u32 index = 0; index < PREFAB_ENTITIES; ++index) {
            const bool broken = brokenLast && index + 1 == PREFAB_ENTITIES;
            text += index == 0 ? "" : ",";
            text += "{\"components\":{\"conjure.scripting.script_component\":{\"scripts\":[";
            text += std::format("{{\"class\":\"{}\",\"fields\":{{\"hp\":{}}}}},", LOADED_CLASS, index);
            if (broken) {
                text += "{\"fields\":{\"hp\":0}}";
            } else {
                text += std::format(
                  "{{\"class\":\"{}\",\"fields\":{{\"hp\":{}}}}}",
                  SECOND_CLASS,
                  static_cast<i64>(index) + SECOND_SCRIPT_HP
                );
            }
            text += std::format("]}},\"test.scripting.position\":{{\"x\":{},\"y\":0,\"z\":0}}}}}}", index);
        }
        text += "]}";
        return text;
    }

    /// <summary>
    /// What one load job did. Written by its job alone and read after the job has finished.
    /// </summary>
    struct background_load_result {
        std::vector<ecs::entity_archive> loaded = {};
        u32 refused = 0;            // broken files refused, as they must be
        u32 unexpected = 0;         // a good file refused, a broken one accepted, or text that did not parse
    };

    /// <summary>
    /// The loader's work for one file, as scene_loader.cpp does it: the registry held for reading, the text
    /// parsed, the archive read. A refused archive is destroyed here, on the calling thread.
    /// </summary>
    void background_load_file(
      const ecs::component_registry &registry,
      std::string_view text,
      bool expectRefusal,
      background_load_result &out
    ) {
        const ecs::registry_read_scope reading(registry);
        const core::result<core::json::document> document = core::json::document::parse(text);
        if (!document.has_value()) {
            ++out.unexpected;
            return;
        }
        core::result<ecs::entity_archive> archive = ecs::read_archive_json(document.value().root(), registry);
        if (archive.has_value() == expectRefusal) {
            ++out.unexpected;
            return;
        }
        if (expectRefusal) {
            ++out.refused;
            return;
        }
        out.loaded.push_back(std::move(archive).value());
    }

    /// <summary>
    /// One frame of a game on the main thread: scripted entities are created, their instances made, and the
    /// entities destroyed again. Returns false when a step failed.
    /// </summary>
    [[nodiscard]] bool background_play_frame(scripting_fixture &fixture, std::vector<ecs::entity> &scratch) {
        bool ok = true;
        scratch.clear();
        for (u32 index = 0; index < SPAWNED_PER_FRAME; ++index) {
            const core::result<ecs::entity> created = fixture.world.create_entity();
            if (!created.has_value()) {
                ok = false;
                continue;
            }
            scratch.push_back(created.value());
            ok = fixture.runtime.add_script(created.value(), hash_of(LOADED_CLASS), {}).is_valid() && ok;
        }
        fixture.runtime.flush_pending();
        ok = fixture.runtime.stats().liveInstances == scratch.size() && ok;
        for (const ecs::entity entity : scratch) {
            ok = fixture.world.destroy_entity(entity).has_value() && ok;
        }
        fixture.runtime.flush_pending();
        return ok;
    }

    [[nodiscard]] std::string background_archive_json(const ecs::entity_archive &archive) {
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(ecs::write_archive_json(archive, out));
        return out.finish();
    }

    // Poll first so the waiting thread cannot take the job itself.
    template <typename Function>
    void run_on_loader(Function work) {
        core::jobs::job_system jobs = {};
        CONJURE_REQUIRE_OK(jobs.start({.workerCount = 1}));
        bool ranOnWorker = false;
        const auto load = jobs.schedule([&]() {
            ranOnWorker = !core::jobs::is_main_thread();
            work();
        });
        CHECK(spin_until_polls([&]() { return load.is_complete(); }));
        jobs.wait(load);
        jobs.stop();
        CHECK(ranOnWorker);
    }

    [[nodiscard]] std::shared_ptr<const ecs::entity_archive> load_one_script(const ecs::component_registry &registry) {
        constexpr std::string_view FILE_TEXT = R"({"entities":[{"components":{"conjure.scripting.script_component":{
          "scripts":[{"class":"Game.Loaded","fields":{"hp":42}}]}}}]})";
        background_load_result result = {};
        run_on_loader([&]() { background_load_file(registry, FILE_TEXT, false, result); });
        REQUIRE(result.loaded.size() == 1);
        return std::make_shared<const ecs::entity_archive>(std::move(result.loaded[0]));
    }
}

TEST_SUITE("scripting/script_background_load") {

    TEST_CASE("regression - #362 prefabs with scripts load on job threads while the game creates scripts [parallel]") {
        log_capture logs = {};
        scripting_fixture fixture = {};
        fixture.null_host().set_recording(false);
        const auto callbacks = {script_callback::UPDATE};
        const auto hp = make_field("hp", script_field_kind::INT32, "1");
        fixture.load_fake_classes({
          make_class(LOADED_CLASS, callbacks, {hp}),
          make_class(SECOND_CLASS, callbacks, {hp}),
        });
        fixture.runtime.set_mode(script_mode::PLAY);

        const std::string goodText = background_prefab_text(false);
        const std::string brokenText = background_prefab_text(true);

        // What a loaded prefab writes back, from a load on this thread before any worker runs.
        std::string expectedJson = {};
        {
            background_load_result reference = {};
            background_load_file(fixture.registry, goodText, false, reference);
            background_load_file(fixture.registry, brokenText, true, reference);
            REQUIRE(reference.unexpected == 0);
            REQUIRE(reference.refused == 1);
            REQUIRE(reference.loaded.size() == 1);
            expectedJson = background_archive_json(reference.loaded[0]);
        }
        const usize setsBefore = fixture.runtime.store().size();

        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = LOAD_WORKERS;
        CONJURE_REQUIRE_OK(jobs.start(desc));

        std::vector<background_load_result> results(LOAD_JOBS);
        std::vector<core::jobs::job_handle> handles = {};
        std::atomic<u32> finished = 0;
        for (u32 job = 0; job < LOAD_JOBS; ++job) {
            handles.push_back(jobs.schedule([&fixture, &goodText, &brokenText, &results, &finished, job]() {
                background_load_result &out = results[job];
                for (u32 load = 0; load < LOADS_PER_JOB; ++load) {
                    background_load_file(fixture.registry, goodText, false, out);
                    background_load_file(fixture.registry, brokenText, true, out);
                }
                finished.fetch_add(1, std::memory_order_release);
            }));
        }

        // The game plays on while the files load: no wait here, so no load runs on this thread.
        std::vector<ecs::entity> scratch = {};
        u32 frames = 0;
        u32 badFrames = 0;
        while (finished.load(std::memory_order_acquire) < LOAD_JOBS || frames < MIN_FRAMES) {
            badFrames += background_play_frame(fixture, scratch) ? 0u : 1u;
            ++frames;
        }
        for (const core::jobs::job_handle &handle : handles) {
            jobs.wait(handle);
        }
        jobs.stop();
        CHECK(badFrames == 0);

        // Every load ended as a load on one thread does.
        usize differing = 0;
        for (const background_load_result &result : results) {
            CHECK(result.unexpected == 0);
            CHECK(result.refused == LOADS_PER_JOB);
            REQUIRE(result.loaded.size() == LOADS_PER_JOB);
            for (const ecs::entity_archive &archive : result.loaded) {
                CONJURE_CHECK_OK(archive.validate());
                differing += background_archive_json(archive) == expectedJson ? 0u : 1u;
            }
        }
        CHECK(differing == 0);

        // A loaded prefab spawns: every entity gets its two scripts, with the values of its file.
        std::shared_ptr<const ecs::entity_archive> prefab =
          std::make_shared<const ecs::entity_archive>(std::move(results[LOAD_JOBS - 1].loaded.back()));
        results[LOAD_JOBS - 1].loaded.pop_back();
        std::vector<ecs::entity> roots(1);
        std::vector<ecs::entity> spawned = {};
        CONJURE_REQUIRE_OK(fixture.world.instantiate_batch(prefab, roots, nullptr, &spawned));
        fixture.runtime.flush_pending();
        REQUIRE(spawned.size() == PREFAB_ENTITIES);
        usize wrongScripts = 0;
        for (u32 index = 0; index < PREFAB_ENTITIES; ++index) {
            const std::vector<script_entry_id> scripts = fixture.runtime.scripts_of(spawned[index]);
            if (scripts.size() != 2) {
                ++wrongScripts;
                continue;
            }
            const script_entry *first = fixture.runtime.entry(scripts[0]);
            const script_entry *second = fixture.runtime.entry(scripts[1]);
            const bool right = first != nullptr && second != nullptr && first->is_live() && second->is_live()
              && first->classHash == hash_of(LOADED_CLASS) && second->classHash == hash_of(SECOND_CLASS)
              && first->fields.root()["hp"].as_i64(-1) == static_cast<i64>(index)
              && second->fields.root()["hp"].as_i64(-1) == static_cast<i64>(index) + SECOND_SCRIPT_HP;
            wrongScripts += right ? 0u : 1u;
        }
        CHECK(wrongScripts == 0);
        CHECK(fixture.runtime.stats().liveInstances == PREFAB_ENTITIES * 2);

        // Nothing is left behind once the spawned entities and every loaded prefab are gone.
        for (const ecs::entity entity : spawned) {
            CONJURE_CHECK_OK(fixture.world.destroy_entity(entity));
        }
        fixture.runtime.flush_pending();
        results.clear();
        CHECK(prefab.use_count() == 1);
        prefab.reset();
        CHECK(fixture.runtime.store().size() == setsBefore);
        CHECK(fixture.runtime.stats().liveInstances == 0);
        CHECK(fixture.runtime.stats().pendingCreates == 0);
        CHECK(fixture.runtime.stats().pendingDestroys == 0);
        CHECK(fixture.null_host().live_slot_count() == 0);
        CONJURE_CHECK_OK(fixture.world.validate());
        CHECK(logs.count(core::log_level::ERR) == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);

        fixture.runtime.set_mode(script_mode::EDIT);
    }

    TEST_CASE("regression - #362 a prefab load leaves activity callbacks on the main thread [parallel]") {
        scripting_fixture fixture = {};
        use_test_activity_tags(fixture.registry, fixture.runtime);
        const auto callbacks = {script_callback::ENABLE, script_callback::DISABLE};
        const auto hp = make_field("hp", script_field_kind::INT32, "1");
        fixture.load_fake_classes({
          make_class(LOADED_CLASS, callbacks, {hp}),
          make_class(SECOND_CLASS, callbacks, {hp}),
        });
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const script_entry_id script = fixture.runtime.add_script(entity, hash_of(LOADED_CLASS), {});
        fixture.runtime.flush_pending();
        const i32 slot = CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(script)).managedSlot;
        null_script_host &host = fixture.null_host();
        REQUIRE(host.is_slot_active(slot));

        const std::string text = background_prefab_text(false);
        const ecs::component_id disabled = fixture.registry.id_of<test_position>();
        core::jobs::job_system jobs = {};
        CONJURE_REQUIRE_OK(jobs.start({.workerCount = 1}));
        for (const bool enable : {false, true}) {
            CAPTURE(enable);
            host.reset_recorder();
            if (enable) {
                CONJURE_REQUIRE_OK(fixture.world.remove_raw(entity, disabled));
            } else {
                CONJURE_REQUIRE_OK(fixture.world.add_raw(entity, disabled));
            }
            CHECK(fixture.runtime.stats().pendingActivityChanges == 1);
            u32 workerCalls = 0;
            u32 mainCalls = 0;
            host.set_activity_hook([&](i32, bool) {
                if (core::jobs::is_main_thread()) {
                    ++mainCalls;
                } else {
                    ++workerCalls;
                }
            });

            // The main thread must neither take the job in wait() nor touch the runtime during the parse.
            background_load_result result = {};
            bool parsedOnWorker = false;
            const core::jobs::job_handle load = jobs.schedule([&]() {
                parsedOnWorker = !core::jobs::is_main_thread();
                background_load_file(fixture.registry, text, false, result);
            });
            CHECK(spin_until_polls([&]() { return load.is_complete(); }));
            jobs.wait(load);
            CHECK(parsedOnWorker);
            CHECK(workerCalls == 0);
            CHECK(host.recorder().activities().empty());
            CHECK(fixture.runtime.stats().pendingActivityChanges == 1);

            fixture.runtime.flush_pending();
            host.set_activity_hook({});
            CHECK(mainCalls == 1);
            CHECK(fixture.runtime.stats().pendingActivityChanges == 0);
            REQUIRE(host.recorder().activities().size() == 1);
            CHECK(host.recorder().activities()[0].slot == slot);
            CHECK(host.recorder().activities()[0].active == enable);
            CHECK(host.is_slot_active(slot) == enable);
            CHECK(result.unexpected == 0);
            REQUIRE(result.loaded.size() == 1);
            CONJURE_CHECK_OK(result.loaded[0].validate());
            const auto saved = json(background_archive_json(result.loaded[0]));
            const auto component = saved.root()["entities"][0]["components"]["conjure.scripting.script_component"];
            CHECK(component["scripts"][1]["fields"]["hp"].as_i64(-1) == SECOND_SCRIPT_HP);
        }
        jobs.stop();
        fixture.runtime.set_mode(script_mode::EDIT);
    }

    TEST_CASE("regression - #362 parsed handles cannot alias live or recycled script sets [parallel]") {
        scripting_fixture fixture = {};
        script_store &store = fixture.runtime.store();
        const auto serializer = script_component_serializer();
        const auto ops = script_component_ops();
        const auto first = json(R"({"scripts":[{"hash":11}]})");
        const auto second = json(R"({"scripts":[{"hash":22}]})");
        const auto broken = json(R"({"scripts":[{"hash":33},{"fields":{}}]})");
        script_component ordinary = {};
        CONJURE_REQUIRE_OK(serializer.readJson(&ordinary, first.root()));
        CHECK(store.contains(ordinary.setHandle));

        script_component parsed = {};
        const auto read = [&](const core::json::document &input) {
            core::result<void> result = core::result<void>::success();
            run_on_loader([&]() { result = serializer.readJson(&parsed, input.root()); });
            return result;
        };
        const auto hash = [&](const script_component &component) {
            core::json::writer out = {};
            CONJURE_REQUIRE_OK(serializer.writeJson(&component, out));
            return json(out.finish()).root()["scripts"][0]["hash"].as_u64();
        };
        CONJURE_REQUIRE_OK(read(first));
        CHECK_FALSE(store.contains(parsed.setHandle));
        CHECK(store.size() == 1);
        CHECK(parsed.setHandle != ordinary.setHandle);
        script_component stale = parsed;
        CONJURE_CHECK_ERROR(read(broken), core::error_code::INVALID_ARGUMENT);
        CHECK(parsed == stale);
        CHECK(hash(parsed) == 11);

        run_on_loader([&]() { ops.destruct(&parsed, 1); });
        CHECK(parsed.setHandle == INVALID_SET_HANDLE);
        CONJURE_REQUIRE_OK(read(second));
        CHECK(script_store::handle_index(parsed.setHandle) == script_store::handle_index(stale.setHandle));
        CHECK(script_store::handle_generation(parsed.setHandle) != script_store::handle_generation(stale.setHandle));
        script_component copy = {};
        ops.copy(&copy, &stale, 1);
        CHECK(copy.setHandle == INVALID_SET_HANDLE);
        ops.destruct(&stale, 1);
        CHECK(hash(parsed) == 22);
        CHECK(hash(ordinary) == 11);
        ops.destruct(&parsed, 1);
        CHECK(store.contains(ordinary.setHandle));
        ops.destruct(&ordinary, 1);
        CHECK(store.size() == 0);
    }

    TEST_CASE("regression - #362 a worker archive still spawns independent copies after runtime changes [parallel]") {
        scripting_fixture fixture = {};
        fixture.load_fake_classes({make_class(LOADED_CLASS, {script_callback::UPDATE}, {
          make_field("hp", script_field_kind::INT32, "1"),
        })});
        const auto prefab = load_one_script(fixture.registry);
        const std::string expected = background_archive_json(*prefab);
        CHECK(fixture.runtime.store().size() == 0);

        // Import also writes the parsed archive on a worker. Its caller joins before changing classes.
        core::json::writer cooked = {};
        core::result<void> written = core::result<void>::success();
        run_on_loader([&]() { written = ecs::write_archive_json(*prefab, cooked); });
        CONJURE_REQUIRE_OK(written);
        CHECK(cooked.finish() == expected);
        CHECK(expected.find(LOADED_CLASS) != std::string::npos);

        SUBCASE("clear the ordinary store") {
            fixture.runtime.store().clear();
        }
        SUBCASE("reload the game assembly") {
            CONJURE_REQUIRE_OK(fixture.runtime.reload_game_assembly({}));
            CHECK(fixture.runtime.stats().reloadCount == 1);
        }
        SUBCASE("shut down and restart the script host") {
            fixture.runtime.shutdown();
            script_runtime_config config = {};
            config.host.backend = script_backend::NULL_HOST;
            CONJURE_REQUIRE_OK(fixture.runtime.initialise(config));
            CONJURE_REQUIRE_OK(fixture.runtime.load_game_assembly({}));
        }
        CHECK(background_archive_json(*prefab) == expected);
        fixture.runtime.set_mode(script_mode::PLAY);
        const auto spawn = [&]() {
            const auto entity = fixture.world.instantiate(prefab);
            CONJURE_REQUIRE_OK(entity);
            fixture.runtime.flush_pending();
            const auto scripts = fixture.runtime.scripts_of(entity.value());
            REQUIRE(scripts.size() == 1);
            CHECK(CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(scripts[0])).is_live());
            CHECK(fixture.fields_of(scripts[0]).root()["hp"].as_i64() == 42);
            return scripts[0];
        };
        const auto first = spawn();
        const auto second = spawn();
        CHECK(first.setHandle != second.setHandle);
        CHECK(fixture.runtime.store().size() == 2);
        CONJURE_REQUIRE_OK(fixture.runtime.set_field(first, hash_of("hp"), json("7").root()));
        CHECK(fixture.fields_of(first).root()["hp"].as_i64() == 7);
        CHECK(fixture.fields_of(second).root()["hp"].as_i64() == 42);
        CHECK(background_archive_json(*prefab) == expected);
    }

    TEST_CASE("regression - #362 dropping an old worker archive leaves a new runtime intact [parallel]") {
        // The registry, whose operations the archive destructor needs, outlives both runtimes.
        ecs::component_registry registry = {};
        register_test_components(registry);
        std::shared_ptr<const ecs::entity_archive> old = {};
        {
            script_runtime runtime(create_script_host(script_backend::NULL_HOST));
            runtime.attach_registry(&registry);
            old = load_one_script(registry);
        }
        CHECK(script_runtime::active() == nullptr);
        scripting_fixture next = {};
        const auto ordinary = next.runtime.add_script(next.create_entity(), hash_of(LOADED_CLASS), {});
        REQUIRE(ordinary.is_valid());
        const auto current = load_one_script(next.registry);
        const std::string expected = background_archive_json(*current);
        old.reset();
        CHECK(next.runtime.entry(ordinary) != nullptr);
        CHECK(background_archive_json(*current) == expected);
    }

    TEST_CASE("regression - #362 a main-thread wait can parse a prefab without dispatching activity [parallel]") {
        scripting_fixture fixture = {};
        use_test_activity_tags(fixture.registry, fixture.runtime);
        fixture.load_fake_classes({
          make_class(LOADED_CLASS, {script_callback::DISABLE}),
          make_class(SECOND_CLASS, {script_callback::DISABLE}),
        });
        fixture.runtime.set_mode(script_mode::PLAY);
        const ecs::entity entity = fixture.create_entity();
        const auto script = fixture.runtime.add_script(entity, hash_of(LOADED_CLASS), {});
        fixture.runtime.flush_pending();
        const i32 slot = CONJURE_REQUIRE_NOT_NULL(fixture.runtime.entry(script)).managedSlot;
        null_script_host &host = fixture.null_host();
        REQUIRE(host.is_slot_active(slot));
        host.reset_recorder();
        CONJURE_REQUIRE_OK(fixture.world.add_raw(entity, fixture.registry.id_of<test_position>()));
        CHECK(fixture.runtime.stats().pendingActivityChanges == 1);

        // Occupy the only worker so wait() takes the queued load, as it can during a transform pass.
        const std::string text = background_prefab_text(false);
        background_load_result result = {};
        bool parsedOnMain = false;
        std::atomic<bool> entered = false;
        std::atomic<bool> release = false;
        bool released = false;
        core::jobs::job_system jobs = {};
        CONJURE_REQUIRE_OK(jobs.start({.workerCount = 1}));
        const auto blocker = jobs.schedule([&]() {
            entered.store(true);
            released = spin_until_polls([&]() { return release.load(); });
        });
        if (!spin_until_polls([&]() { return entered.load(); })) {
            release.store(true);
            jobs.wait(blocker);
            FAIL("Worker did not enter the gate");
        }
        const auto load = jobs.schedule([&]() {
            parsedOnMain = core::jobs::is_main_thread();
            background_load_file(fixture.registry, text, false, result);
        });
        {
            const ecs::iteration_scope lock = fixture.world.lock_iteration();
            jobs.wait(load);
        }
        release.store(true);
        jobs.wait(blocker);
        CHECK(released);
        CHECK(jobs.stats().helped == 1);
        jobs.stop();
        CHECK(parsedOnMain);
        CHECK(result.unexpected == 0);
        CHECK(result.loaded.size() == 1);
        CHECK(host.recorder().count("set_active") == 0);
        CHECK(host.is_slot_active(slot));
        CHECK(fixture.runtime.stats().pendingActivityChanges == 1);

        fixture.runtime.flush_pending();
        CHECK(fixture.runtime.stats().pendingActivityChanges == 0);
        REQUIRE(host.recorder().activities().size() == 1);
        CHECK(host.recorder().activities()[0].slot == slot);
        CHECK_FALSE(host.recorder().activities()[0].active);
        CHECK_FALSE(host.is_slot_active(slot));
    }
}
