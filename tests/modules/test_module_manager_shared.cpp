#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "fake_consumer.h"
#include "fixture_descriptors.h"
#include "shared_fixtures.h"

#include "conjure/modules/module_abi.h"
#include "conjure/modules/module_error.h"
#include "conjure/modules/module_events.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_manifest.h"
#include "conjure/modules/module_registration_set.h"
#include "conjure/modules/module_types.h"

#include "conjure/core/containers/small_vector.h"
#include "conjure/core/dynamic_library.h"
#include "conjure/core/event_bus.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/log.h"
#include "conjure/core/string_id.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::modules;
using namespace conjure::modules::testing;

namespace {
    using count_fn = std::uint32_t (*)(void);

    /// <summary>
    /// How many times a refused fixture's entry ran, read through a second handle to its binary
    /// (the same module instance while the process keeps it mapped).
    /// </summary>
    std::uint32_t entry_count_of(std::string_view fixture) {
        result<dynamic_library> library = dynamic_library::load(fixture_binary(fixture));
        REQUIRE(library.has_value());
        const count_fn count = library->symbol_as<count_fn>("conjure_fixture_entry_count");
        REQUIRE(count != nullptr);
        return count();
    }

    struct discovered_host {
        conjure::testing::log_capture logs = {};
        std::vector<std::string> log = {};
        fake_consumer ecs{"ecs", &log};
        shared_host host = {};

        discovered_host() {
            host.manager.add_consumer(ecs);
            ecs.bind_registry(host.manager.registry());
            const result<discover_report> discovered = host.manager.discover(fixture_root());
            INFO("discover: ", conjure::testing::describe_error(discovered));
            REQUIRE(discovered.has_value());
            REQUIRE(discovered->rejected.empty());
        }

        [[nodiscard]] module_id id(std::string_view name) const {
            const module_id found = host.manager.registry().find(string_id(name));
            REQUIRE(found.is_valid());
            return found;
        }

        [[nodiscard]] module_state state(std::string_view name) const {
            return host.manager.registry().state(id(name));
        }
    };
}

TEST_SUITE("modules/module_manager_shared") {

    TEST_CASE("module_manager - discover registers every fixture and skips the one for other platforms") {
        discovered_host fixture = {};
        const module_registry &registry = fixture.host.manager.registry();
        CHECK(registry.size() == 11);
        CHECK(fixture.state("module_wrong_platform") == module_state::SKIPPED);
        CHECK(fixture.state("module_alpha") == module_state::DISCOVERED);
        CHECK(fixture.state("module_managed_only") == module_state::DISCOVERED);
        CHECK(registry.binary_path(fixture.id("module_alpha")) == fixture_binary("module_alpha"));
        CHECK(registry.binary_path(fixture.id("module_managed_only")).empty());
        CHECK(registry.root_directory(fixture.id("module_alpha")) == fixture_directory("module_alpha"));
        CHECK(registry.manifest(registry.all()[0]).name == "module_alpha");
    }

    TEST_CASE("module_manager - alpha loads, registers its records and logs through the host logger") {
        discovered_host fixture = {};
        const module_id alpha = fixture.id("module_alpha");
        CONJURE_REQUIRE_OK(fixture.host.manager.load(alpha));

        CHECK(fixture.state("module_alpha") == module_state::LOADED);
        CHECK(fixture.log == std::vector<std::string>{"validate:ecs:module_alpha", "attach:ecs:module_alpha"});
        CHECK(fixture.logs.contains(log_level::INFO, "module_alpha entry running on host test"));
        CHECK(fixture.logs.contains(log_level::INFO, "loaded module 'module_alpha'"));

        const module_registration_set &set = fixture.host.manager.registry().registrations(alpha);
        const small_vector<const fixtures::component_desc *, 8> components =
          extensions_of<fixtures::component_desc>(set);
        REQUIRE(components.size() == 1);
        CHECK(std::string_view(components[0]->name) == "alpha_spinner");
        CHECK(components[0]->size == 16);
        CHECK(extensions_of<fixtures::system_desc>(set).size() == 1);
        const small_vector<const fixtures::probe_desc *, 8> probes = extensions_of<fixtures::probe_desc>(set);
        REQUIRE(probes.size() == 1);
        CHECK(*probes[0]->activatedCount == 1);
        CHECK(*probes[0]->deactivatingCount == 0);
        CHECK(set.lifecycle.onActivated != nullptr);
        CHECK(set.lifecycle.onDeactivating != nullptr);

        CONJURE_REQUIRE_OK(fixture.host.manager.unload(alpha));
        CHECK(fixture.log.back() == "detach:ecs:module_alpha");
        CHECK(fixture.logs.contains(log_level::INFO, "unloaded module 'module_alpha'"));
    }

    TEST_CASE("module_manager - beta loads after alpha with its panel and both assembly paths") {
        discovered_host fixture = {};
        const module_id beta = fixture.id("module_beta");
        CONJURE_REQUIRE_OK(fixture.host.manager.load(beta));

        const module_registry &registry = fixture.host.manager.registry();
        REQUIRE(registry.load_order().size() == 2);
        CHECK(registry.load_order()[0] == fixture.id("module_alpha"));
        CHECK(registry.load_order()[1] == beta);
        const module_registration_set &set = registry.registrations(beta);
        const small_vector<const fixtures::panel_desc *, 8> panels = extensions_of<fixtures::panel_desc>(set);
        REQUIRE(panels.size() == 1);
        CHECK(std::string_view(panels[0]->title) == "Beta Panel");
        CHECK(set.managedAssemblies == std::vector<std::string>{"managed/Beta.dll", "managed/BetaExtra.dll"});
        REQUIRE(registry.dependents(fixture.id("module_alpha")).size() == 1);
        CHECK(registry.dependents(fixture.id("module_alpha"))[0] == beta);
    }

    TEST_CASE("module_manager - a subscription alpha retains fires while it is loaded and never after unload") {
        // A second handle keeps the fixture mapped across the unload so its counter stays readable;
        // the callback itself must still be gone, because the context released it before close.
        result<dynamic_library> holder = dynamic_library::load(fixture_binary("module_alpha"));
        REQUIRE(holder.has_value());
        const count_fn pingTotal = holder->symbol_as<count_fn>("conjure_alpha_ping_total");
        REQUIRE(pingTotal != nullptr);

        discovered_host fixture = {};
        fixtures::host_event_service events = {};
        events.bus = &fixture.host.events;
        fixture.host.manager.provide_service(events);
        const module_id alpha = fixture.id("module_alpha");
        const std::uint32_t before = pingTotal();

        CONJURE_REQUIRE_OK(fixture.host.manager.load(alpha));
        CHECK(fixture.host.events.subscriber_count<fixtures::host_ping>() == 1);
        fixture.host.events.publish(fixtures::host_ping{5});
        CHECK(pingTotal() == before + 5);

        CONJURE_REQUIRE_OK(fixture.host.manager.unload(alpha));
        CHECK(fixture.host.events.subscriber_count<fixtures::host_ping>() == 0);
        fixture.host.events.publish(fixtures::host_ping{7});
        CHECK(pingTotal() == before + 5);

        // Loaded again, the fresh context subscribes anew.
        CONJURE_REQUIRE_OK(fixture.host.manager.load(fixture.id("module_alpha")));
        fixture.host.events.publish(fixtures::host_ping{1});
        CHECK(pingTotal() == before + 6);
    }

    TEST_CASE("module_manager - refused binaries never run their entry") {
        discovered_host fixture = {};
        fixture.logs.allow_errors();

        const result<void> badAbi = fixture.host.manager.load(fixture.id("module_bad_abi"));
        CONJURE_CHECK_ERROR(badAbi, module_error::ABI_MISMATCH);
        CHECK(badAbi.get_error().message().find("'abiVersion'") != std::string::npos);
        CHECK(badAbi.get_error().message().find("999") != std::string::npos);
        CHECK(fixture.state("module_bad_abi") == module_state::FAILED);
        CHECK(entry_count_of("module_bad_abi") == 0);

        const result<void> badVersion = fixture.host.manager.load(fixture.id("module_bad_version"));
        CONJURE_CHECK_ERROR(badVersion, module_error::ABI_MISMATCH);
        CHECK(badVersion.get_error().message().find("'engineVersionMajor'") != std::string::npos);
        CHECK(badVersion.get_error().message().find("9000") != std::string::npos);
        CHECK(entry_count_of("module_bad_version") == 0);

        const result<void> wrongName = fixture.host.manager.load(fixture.id("module_wrong_name"));
        CONJURE_CHECK_ERROR(wrongName, module_error::NAME_MISMATCH);
        CHECK(wrongName.get_error().message().find("module_wrong_name_actual") != std::string::npos);
        CHECK(entry_count_of("module_wrong_name") == 0);

        const result<void> noSymbol = fixture.host.manager.load(fixture.id("module_no_symbol"));
        CONJURE_CHECK_ERROR(noSymbol, module_error::ENTRY_SYMBOL_MISSING);
        CHECK(noSymbol.get_error().message().find("conjure_module_describe") != std::string::npos);

        CHECK(fixture.log.empty());
        CHECK_FALSE(fixture.host.manager.any_loaded());
        CHECK(fixture.logs.count(log_level::ERR) == 4);
    }

    TEST_CASE("module_manager - a failing entry reports both reasons and applies nothing") {
        discovered_host fixture = {};
        fixture.logs.allow_errors();
        const result<void> failed = fixture.host.manager.load(fixture.id("module_bad_entry"));
        CONJURE_CHECK_ERROR(failed, module_error::ENTRY_FAILED);
        CHECK(failed.get_error().message().find("first reason") != std::string::npos);
        CHECK(failed.get_error().message().find("second reason") != std::string::npos);
        CHECK(fixture.state("module_bad_entry") == module_state::FAILED);
        CHECK(fixture.log.empty());
        CHECK(fixture.host.manager.registry().registrations(fixture.id("module_bad_entry")).extensions.empty());
    }

    TEST_CASE("module_manager - a managed-only module loads without a binary and lists its assembly") {
        discovered_host fixture = {};
        const module_id managed = fixture.id("module_managed_only");
        CONJURE_REQUIRE_OK(fixture.host.manager.load(managed));
        CHECK(fixture.state("module_managed_only") == module_state::LOADED);
        CHECK(fixture.host.manager.registry().registrations(managed).managedAssemblies
          == std::vector<std::string>{"managed/ManagedOnly.dll"});
        CHECK(fixture.host.manager.registry().registrations(managed).extensions.empty());
        CHECK(fixture.log
          == std::vector<std::string>{"validate:ecs:module_managed_only", "attach:ecs:module_managed_only"});
    }

    TEST_CASE("module_manager - load_all continues past the broken fixtures and reports the cycle") {
        discovered_host fixture = {};
        fixture.logs.allow_errors();
        const result<void> all = fixture.host.manager.load_all();
        REQUIRE_FALSE(all.has_value());

        CHECK(fixture.state("module_alpha") == module_state::LOADED);
        CHECK(fixture.state("module_beta") == module_state::LOADED);
        CHECK(fixture.state("module_managed_only") == module_state::LOADED);
        CHECK(fixture.state("module_wrong_platform") == module_state::SKIPPED);
        CHECK(fixture.state("module_bad_abi") == module_state::FAILED);
        CHECK(fixture.state("module_bad_version") == module_state::FAILED);
        CHECK(fixture.state("module_wrong_name") == module_state::FAILED);
        CHECK(fixture.state("module_no_symbol") == module_state::FAILED);
        CHECK(fixture.state("module_bad_entry") == module_state::FAILED);
        CHECK(fixture.state("module_cycle_a") == module_state::FAILED);
        CHECK(fixture.state("module_cycle_b") == module_state::FAILED);
        const module_registry &registry = fixture.host.manager.registry();
        const bool cycleReported =
          registry.last_error(fixture.id("module_cycle_a")).is(module_error::DEPENDENCY_CYCLE)
          || registry.last_error(fixture.id("module_cycle_b")).is(module_error::DEPENDENCY_CYCLE);
        CHECK(cycleReported);
        CHECK(registry.load_order().size() == 3);
        CHECK(registry.load_order()[0] == fixture.id("module_alpha"));
    }

    TEST_CASE("module_manager - alpha cannot unload while beta is loaded") {
        discovered_host fixture = {};
        CONJURE_REQUIRE_OK(fixture.host.manager.load(fixture.id("module_beta")));
        const result<void> refused = fixture.host.manager.unload(fixture.id("module_alpha"));
        CONJURE_CHECK_ERROR(refused, module_error::HAS_DEPENDENTS);
        CHECK(refused.get_error().message().find("module_beta") != std::string::npos);
        CONJURE_REQUIRE_OK(fixture.host.manager.unload(fixture.id("module_beta")));
        CONJURE_REQUIRE_OK(fixture.host.manager.unload(fixture.id("module_alpha")));
        CHECK_FALSE(fixture.host.manager.any_loaded());
    }

    TEST_CASE("module_manager - loading and unloading alpha 100 times grows nothing") {
        discovered_host fixture = {};
        const module_registry &registry = fixture.host.manager.registry();
        const usize recordCount = registry.size();
        for (u32 iteration = 0; iteration < 100; ++iteration) {
            CAPTURE(iteration);
            const module_id alpha = fixture.id("module_alpha");
            CHECK(alpha.generation == iteration);
            REQUIRE(fixture.host.manager.load(alpha).has_value());
            REQUIRE(fixture.host.manager.unload(alpha).has_value());
        }
        CHECK(registry.size() == recordCount);
        CHECK(registry.all().size() == recordCount);
        CHECK(registry.load_count(fixture.id("module_alpha")) == 100);
        CHECK(fixture.id("module_alpha").generation == 100);
        CHECK(fixture.log.size() == 400);
    }

    TEST_CASE("module_manager - a missing or unloadable binary is reported with its full path") {
        shared_host host = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const conjure::testing::temp_directory directory("modules_shared_missing_binary");
        CONJURE_REQUIRE_OK(directory.write_text(
          "ghost/module.json",
          R"({"schema": 1, "name": "ghost", "version": "1.0.0", "engine": "*", "binary": "ghost"})"
        ));
        CONJURE_REQUIRE_OK(directory.write_text(
          "bogus/module.json",
          R"({"schema": 1, "name": "bogus", "version": "1.0.0", "engine": "*", "binary": "bogus"})"
        ));
        const module_id ghost = host.manager.add_manifest(directory.file("ghost/module.json")).value();
        const module_id bogus = host.manager.add_manifest(directory.file("bogus/module.json")).value();
        const std::filesystem::path bogusBinary = host.manager.registry().binary_path(bogus);
        CONJURE_REQUIRE_OK(directory.write_text(
          std::filesystem::relative(bogusBinary, directory.path()).generic_string(), "this is not a shared library"));

        const result<void> missing = host.manager.load(ghost);
        CONJURE_CHECK_ERROR(missing, module_error::BINARY_NOT_FOUND);
        const std::string ghostBinary = host.manager.registry().binary_path(ghost).generic_string();
        CHECK(missing.get_error().message().find(ghostBinary) != std::string::npos);

        const result<void> broken = host.manager.load(bogus);
        CONJURE_CHECK_ERROR(broken, module_error::BINARY_LOAD_FAILED);
        CHECK(broken.get_error().message().find("bogus") != std::string::npos);
        CHECK(broken.get_error().message().size() > bogusBinary.generic_string().size() + 20);
    }

    TEST_CASE("regression - code sweep FU-LONGPATH a failed load names the path length from 248 characters on") {
        // A file that is not a library fails to load at every length; only the length decides the note. Linux and
        // macOS have no MAX_PATH, so there no length gets a note.
        usize targetLength = 0;
        SUBCASE("one character below the threshold") {
            targetLength = WINDOWS_EXTENDED_PATH_THRESHOLD - 1;
        }
        SUBCASE("at the threshold") {
            targetLength = WINDOWS_EXTENDED_PATH_THRESHOLD;
        }
        SUBCASE("past MAX_PATH") {
            targetLength = PAST_MAX_PATH;
        }
        CAPTURE(targetLength);
        shared_host host = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const conjure::testing::temp_directory directory("modules_long_bogus");

        // The module folder is padded so the binary's absolute path has exactly the target length, in segments of
        // at most 100 characters (a folder name has at most 255).
        module_manifest manifest = {};
        manifest.binary = "bogus";
        const std::filesystem::path probe = module_binary_path(manifest, directory.path() / "p", host_binary_triplet());
        const usize overhead = probe.native().size() - 1;
        if (overhead >= targetLength) {
            MESSAGE("the test folder is too deep to place a binary path of " << targetLength << " characters");
            return;
        }
        constexpr usize SEGMENT_LENGTH = 100;
        std::string folder = {};
        usize remaining = targetLength - overhead;
        while (remaining > SEGMENT_LENGTH + 1) {
            folder += std::string(SEGMENT_LENGTH, 'p') + "/";
            remaining -= SEGMENT_LENGTH + 1;
        }
        folder += std::string(remaining, 'p');
        CONJURE_REQUIRE_OK(directory.write_text(
          folder + "/module.json",
          R"({"schema": 1, "name": "bogus", "version": "1.0.0", "engine": "*", "binary": "bogus"})"
        ));
        const module_id bogus = host.manager.add_manifest(directory.file(folder + "/module.json")).value();
        const std::filesystem::path bogusBinary = host.manager.registry().binary_path(bogus);
        CHECK(bogusBinary.native().size() == targetLength);
        CONJURE_REQUIRE_OK(directory.write_text(
          bogusBinary.lexically_relative(directory.path()).generic_string(), "this is not a shared library"));

        const result<void> broken = host.manager.load(bogus);
        CONJURE_CHECK_ERROR(broken, module_error::BINARY_LOAD_FAILED);
        const std::string message = broken.get_error().message();
        CAPTURE(message);
        CHECK(message.find("module 'bogus'") != std::string::npos);
        CHECK(host.manager.registry().state(bogus) == module_state::FAILED);
        // The loader's message names the binary in its classic form, never the extended-length form it was opened in.
        const std::u8string classicBinary = std::filesystem::absolute(bogusBinary).u8string();
        CHECK(message.find(std::string(classicBinary.begin(), classicBinary.end())) != std::string::npos);
        CHECK(message.find(R"(\\?\)") == std::string::npos);
        if (CONJURE_PLATFORM_WINDOWS == 1 && targetLength >= WINDOWS_EXTENDED_PATH_THRESHOLD) {
            // The length is named as a fact; the file's format, not the length, is why it did not load.
            CHECK(message.find("the path has " + std::to_string(targetLength) + " characters") != std::string::npos);
            CHECK(message.find("MAX_PATH") != std::string::npos);
            CHECK(message.find("shorter") == std::string::npos);
        } else {
            CHECK(message.find("MAX_PATH") == std::string::npos);
        }
    }

    TEST_CASE("regression - code sweep FU-LONGPATH a module past MAX_PATH finds its dependency in its own folder") {
        // module_sibling imports sibling_helper, which lies next to its binary and nowhere the loader searches by
        // default. Past MAX_PATH Windows opens the module in the extended-length form, and the module's folder is
        // still searched; Linux and macOS find the helper through the module's run path at any length.
        shared_host host = {};
        const conjure::testing::temp_directory directory("modules_long_sibling");
        const std::filesystem::path deep = long_directory(directory, PAST_MAX_PATH);
        const std::filesystem::path root = copy_tree_to(sibling_fixture_directory(), deep / "module_sibling");
        const module_id sibling = host.manager.add_manifest(root / MODULE_MANIFEST_FILE_NAME).value();
        const std::filesystem::path binary = host.manager.registry().binary_path(sibling);
        const std::filesystem::path helper = binary.parent_path() / dynamic_library::decorate_name("sibling_helper");
        CHECK(binary.native().size() > PAST_MAX_PATH);
        std::error_code ignored = {};
        REQUIRE(std::filesystem::exists(extended_length_path(helper), ignored));

        // A process never loads the helper before the first SUBCASE: a loader would reuse a library of that name
        // it already holds instead of searching for it.
        SUBCASE("without the library next to it the load fails, so nothing else supplies it") {
            conjure::testing::log_capture logs = {};
            logs.allow_errors();
            std::error_code failure = {};
            REQUIRE(std::filesystem::remove(extended_length_path(helper), failure));
            const result<void> broken = host.manager.load(sibling);
            CONJURE_CHECK_ERROR(broken, module_error::BINARY_LOAD_FAILED);
            CHECK(host.manager.registry().state(sibling) == module_state::FAILED);
        }
        SUBCASE("with the library next to it the module loads and its entry calls it") {
            conjure::testing::log_capture logs = {};
            CONJURE_REQUIRE_OK(host.manager.load(sibling));
            CHECK(host.manager.registry().state(sibling) == module_state::LOADED);
            CONJURE_REQUIRE_OK(host.manager.unload(sibling));
        }
    }

    TEST_CASE("module_manager - shared libraries can be disabled per host") {
        module_manager_desc desc = shared_desc();
        desc.allowSharedLibraries = false;
        shared_host host(desc);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const module_id alpha = host.manager.add_manifest(fixture_manifest("module_alpha")).value();
        const module_id managed = host.manager.add_manifest(fixture_manifest("module_managed_only")).value();

        CONJURE_CHECK_ERROR(host.manager.load(alpha), module_error::SHARED_LIBRARIES_DISABLED);
        CONJURE_REQUIRE_OK(host.manager.load(managed));
    }

    TEST_CASE("regression - exports review 6: a plugin links a representative slice of the public surface") {
        // module_surface (tests/modules/fixtures/module_surface) touches JSON iteration, the bit_vector
        // operators, slot_map, CONJURE_ASSERT, string_id, reflection, chunk_view and material_desc
        // through the import side of conjure_shared. Linking it already proves the annotations; the
        // checksum proves the exported code behaves the same as in the static-library tests. Each area
        // occupies two decimal digits (see the fixture for the breakdown).
        using checksum_fn = std::uint64_t (*)(void);
        shared_host host = {};
        conjure::testing::log_capture logs = {};
        const result<module_id> surface = host.manager.add_manifest(surface_fixture_manifest());
        INFO("add_manifest: ", conjure::testing::describe_error(surface));
        REQUIRE(surface.has_value());
        CONJURE_REQUIRE_OK(host.manager.load(*surface));
        CHECK(logs.contains(log_level::INFO, "module_surface entry running"));

        result<dynamic_library> library = dynamic_library::load(surface_fixture_binary());
        REQUIRE(library.has_value());
        const checksum_fn checksum = library->symbol_as<checksum_fn>("conjure_surface_checksum");
        REQUIRE(checksum != nullptr);
        constexpr std::uint64_t MATERIAL_TERM = CONJURE_TEST_SURFACE_RENDERER ? 1'000'000'000'000ull : 0ull;
        constexpr std::uint64_t EXPECTED = 100'520'081'211ull + MATERIAL_TERM;
        CHECK(checksum() == EXPECTED);
        CONJURE_REQUIRE_OK(host.manager.unload(*surface));
    }

    TEST_CASE("module_manager - events accompany shared loads and unloads") {
        discovered_host fixture = {};
        std::vector<std::string> events = {};
        const event_subscription onLoaded =
          fixture.host.events.subscribe<module_loaded_event>([&](const module_loaded_event &event) {
              events.push_back("loaded:" + fixture.host.manager.registry().manifest(event.id).name);
          });
        const event_subscription onUnloaded =
          fixture.host.events.subscribe<module_unloaded_event>([&](const module_unloaded_event &event) {
              events.push_back("unloaded:" + std::string(event.name.view()));
          });
        const event_subscription onFailed =
          fixture.host.events.subscribe<module_load_failed_event>([&](const module_load_failed_event &event) {
              events.push_back("failed:" + std::string(event.error.code_name()));
          });

        fixture.logs.allow_errors();
        CONJURE_REQUIRE_OK(fixture.host.manager.load(fixture.id("module_alpha")));
        CHECK_FALSE(fixture.host.manager.load(fixture.id("module_bad_abi")).has_value());
        CONJURE_REQUIRE_OK(fixture.host.manager.unload(fixture.id("module_alpha")));
        CHECK(events
          == std::vector<std::string>{"loaded:module_alpha", "failed:ABI_MISMATCH", "unloaded:module_alpha"});
    }

    TEST_CASE("module_manager - binary_contains tells a loaded module's library from everything else") {
        discovered_host fixture = {};
        module_manager &manager = fixture.host.manager;
        const module_id alpha = fixture.id("module_alpha");
        const module_id beta = fixture.id("module_beta");
        static const int inProgram = 0;

        // A second handle to alpha's binary reaches the image the manager loads: its entry is an address in it.
        result<dynamic_library> second = dynamic_library::load(fixture_binary("module_alpha"));
        REQUIRE(second.has_value());
        const void *inAlpha = second->symbol(CONJURE_MODULE_ENTRY_SYMBOL);
        REQUIRE(inAlpha != nullptr);

        // Not loaded by the manager yet: it has no library to ask.
        CHECK_FALSE(manager.binary_contains(alpha, inAlpha));

        CONJURE_REQUIRE_OK(manager.load(beta));   // alpha loads first, as beta's dependency
        CHECK(manager.binary_contains(alpha, inAlpha));
        CHECK_FALSE(manager.binary_contains(beta, inAlpha));
        CHECK_FALSE(manager.binary_contains(alpha, &inProgram));
        CHECK_FALSE(manager.binary_contains(alpha, nullptr));
        CHECK_FALSE(manager.binary_contains(module_id{}, inAlpha));

        CONJURE_REQUIRE_OK(manager.unload(beta));
        CONJURE_REQUIRE_OK(manager.unload(alpha));
        CHECK_FALSE(manager.binary_contains(alpha, inAlpha));
        CHECK_FALSE(manager.binary_contains(fixture.id("module_alpha"), inAlpha));
    }

    TEST_CASE("module_manager - module_binary_closing_event comes once for each library closed, before it closes") {
        discovered_host fixture = {};
        fixture.logs.allow_errors();
        module_manager &manager = fixture.host.manager;
        result<dynamic_library> second = dynamic_library::load(fixture_binary("module_alpha"));
        REQUIRE(second.has_value());
        const void *inAlpha = second->symbol(CONJURE_MODULE_ENTRY_SYMBOL);
        REQUIRE(inAlpha != nullptr);

        // Each closing is noted with what the event is for: whether an address is in the library, asked while
        // the manager still holds it.
        std::vector<std::string> closings = {};
        const event_subscription onClosing =
          fixture.host.events.subscribe<module_binary_closing_event>([&](const module_binary_closing_event &event) {
              const bool holdsAlphaCode = manager.binary_contains(event.id, inAlpha);
              closings.push_back(manager.registry().manifest(event.id).name + (holdsAlphaCode ? ":alpha" : ":other"));
          });

        const module_id alpha = fixture.id("module_alpha");
        CONJURE_REQUIRE_OK(manager.load(alpha));
        CHECK(closings.empty());

        // A managed-only reload deactivates and activates the module, and closes nothing.
        CONJURE_REQUIRE_OK(manager.reload(alpha, reload_scope::MANAGED_ONLY));
        CHECK(closings.empty());

        // A full reload closes the library once before it opens it again, and an unload closes it once.
        CONJURE_REQUIRE_OK(manager.reload(alpha, reload_scope::FULL));
        CHECK(closings == std::vector<std::string>{"module_alpha:alpha"});
        CONJURE_REQUIRE_OK(manager.unload(alpha));
        CHECK(closings == std::vector<std::string>{"module_alpha:alpha", "module_alpha:alpha"});

        // A load that fails after the entry ran closes the library as well: what the entry started must go too.
        CHECK_FALSE(manager.load(fixture.id("module_bad_entry")).has_value());
        REQUIRE(closings.size() == 3);
        CHECK(closings.back() == "module_bad_entry:other");
    }

    TEST_CASE("module_manager - a manager that keeps binaries resident announces no closing library") {
        module_manager_desc desc = shared_desc();
        desc.keepBinariesResident = true;
        shared_host host(desc);
        u32 closings = 0;
        const event_subscription onClosing =
          host.events.subscribe<module_binary_closing_event>([&closings](const module_binary_closing_event &) {
              ++closings;
          });
        const result<module_id> alpha = host.manager.add_manifest(fixture_manifest("module_alpha"));
        CONJURE_REQUIRE_OK(alpha);
        CONJURE_REQUIRE_OK(host.manager.load(alpha.value()));
        CONJURE_REQUIRE_OK(host.manager.unload(alpha.value()));
        CHECK(closings == 0);
    }

    TEST_CASE("regression - code sweep A14-2 a FAULTED module's binary stays mapped after the manager goes") {
        const conjure::testing::leaked_library_directory folder = {};
        const std::filesystem::path root = copy_fixture_to("module_alpha", folder.path() / "module_alpha");
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        std::filesystem::path binary = {};
        {
            fake_consumer consumer{"assets"};
            shared_host host = {};
            host.manager.add_consumer(consumer);
            const result<module_id> added = host.manager.add_manifest(root / MODULE_MANIFEST_FILE_NAME);
            CONJURE_REQUIRE_OK(added);
            const module_id alpha = added.value();
            CONJURE_REQUIRE_OK(host.manager.load(alpha));
            binary = host.manager.registry().binary_path(alpha);

            // A consumer still has a live use after detach (an asset of a type the module defines, held by a
            // subsystem that stops after the modules): the module is FAULTED and its binary must outlive the
            // manager, because the subsystems still holding that code are destroyed later.
            consumer.liveUsesAfterDetach = 1;
            conjure::testing::expect_assert guard = {};
            CONJURE_CHECK_ERROR(host.manager.unload(alpha, unload_policy::REMOVE_INSTANCES), module_error::FAULTED);
            CHECK(guard.count() == (CONJURE_ASSERTS_ENABLED ? 1u : 0u));
            REQUIRE(host.manager.registry().state(alpha) == module_state::FAULTED);
        }
        CHECK(logs.contains(log_level::WARN, "stays mapped until the process exits"));

        // A second handle reaches the image alpha's entry activated, whose counter is 1. Had the manager closed
        // the binary, this load would map a fresh image whose counter is 0.
        const result<dynamic_library> again = dynamic_library::load(binary);
        CONJURE_REQUIRE_OK(again);
        const count_fn activated = again->symbol_as<count_fn>("conjure_alpha_activated_count");
        REQUIRE(activated != nullptr);
        CHECK(activated() == 1);
    }
}
