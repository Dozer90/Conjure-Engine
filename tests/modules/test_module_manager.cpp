#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "fake_consumer.h"
#include "shared_fixtures.h"
#include "static_fixtures.h"

#include "conjure/modules/module_error.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_manifest.h"
#include "conjure/modules/module_types.h"
#include "conjure/modules/module_version.h"

#include "conjure/core/event_bus.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/string_id.h"

#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <system_error>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::modules;
using namespace conjure::modules::testing;

TEST_SUITE("modules/module_manager") {

    TEST_CASE("module_manager_desc - defaults describe a runtime host of this build") {
        const module_manager_desc desc = {};
        CHECK(desc.host == module_host_kind::RUNTIME);
        CHECK(desc.engineVersion == host_engine_version());
        CHECK(desc.engineFeatures == host_feature_flags());
        CHECK(desc.binaryConfig == host_build_config());
        CHECK(desc.allowSharedLibraries);
        CHECK_FALSE(desc.shadowCopyBinaries);
        CHECK_FALSE(desc.keepBinariesResident);
        CHECK(desc.shadowCopyDirectory.empty());
        CHECK(desc.defaultUnloadPolicy == unload_policy::REFUSE_IF_IN_USE);
        CHECK(desc.isInsideFrame == nullptr);
        CHECK(desc.insideFrameUser == nullptr);
    }

    TEST_CASE("module_manager - an empty manager has nothing registered, loaded or pending") {
        const static_host host = {};
        CHECK(host.manager.registry().size() == 0);
        CHECK(host.manager.registry().all().empty());
        CHECK_FALSE(host.manager.any_loaded());
        CHECK(host.manager.pending_count() == 0);
        CHECK(host.manager.services().size() == 0);
        CHECK(host.manager.desc().host == module_host_kind::TEST);
        CHECK_FALSE(host.manager.desc().allowSharedLibraries);
    }

    TEST_CASE("module_manager - add_static_module registers a manifest and rejects duplicates and bad manifests") {
        static_host host = {};
        static_module_source alpha("alpha", manifest_json("alpha"), nullptr);
        static_module_source alphaAgain("alpha_again", manifest_json("alpha", "2.0.0"), nullptr);
        static_module_source broken("broken", "{ nope", nullptr);
        static_module_source badName("bad_name", manifest_json("Bad Name"), nullptr);

        const result<module_id> added = host.manager.add_static_module(alpha.desc());
        CONJURE_REQUIRE_OK(added);
        CHECK(host.manager.registry().state(added.value()) == module_state::DISCOVERED);
        CHECK(host.manager.registry().manifest(added.value()).name == "alpha");
        CHECK(host.manager.registry().root_directory(added.value()).empty());

        CONJURE_CHECK_ERROR(host.manager.add_static_module(alphaAgain.desc()), module_error::DUPLICATE_NAME);
        const result<module_id> invalid = host.manager.add_static_module(broken.desc());
        CONJURE_CHECK_ERROR(invalid, module_error::MANIFEST_INVALID);
        CHECK(invalid.get_error().message().find("<static:broken>") != std::string::npos);
        CONJURE_CHECK_ERROR(host.manager.add_static_module(badName.desc()), module_error::INVALID_NAME);
        CHECK(host.manager.registry().size() == 1);
    }

    TEST_CASE("module_manager - add_manifest reads module.json and makes its directory the module root") {
        static_host host = {};
        const conjure::testing::temp_directory directory("modules_manager_manifest");
        CONJURE_REQUIRE_OK(directory.write_text("plugin/module.json", manifest_json("plugin.one")));

        const result<module_id> added = host.manager.add_manifest(directory.file("plugin/module.json"));
        CONJURE_REQUIRE_OK(added);
        CHECK(host.manager.registry().root_directory(added.value())
          == std::filesystem::absolute(directory.file("plugin")));
        CHECK(host.manager.registry().binary_path(added.value()).empty());

        const std::filesystem::path samePlugin = directory.file("plugin/module.json");
        const std::filesystem::path missingPlugin = directory.file("missing/module.json");
        CONJURE_CHECK_ERROR(host.manager.add_manifest(samePlugin), module_error::DUPLICATE_NAME);
        CONJURE_CHECK_ERROR(host.manager.add_manifest(missingPlugin), module_error::MANIFEST_NOT_FOUND);
    }

    TEST_CASE("module_manager - add_manifest derives the binary path for the configured triplet") {
        module_manager_desc desc = static_host::make_desc();
        desc.binaryConfig = build_config::DISTRIBUTION;
        static_host host(desc);
        const conjure::testing::temp_directory directory("modules_manager_binary");
        const std::string nativeManifest = manifest_json("native", "1.0.0", {}, R"(, "binary": "native")");
        CONJURE_REQUIRE_OK(directory.write_text("native/module.json", nativeManifest));

        const result<module_id> added = host.manager.add_manifest(directory.file("native/module.json"));
        CONJURE_REQUIRE_OK(added);
        const std::filesystem::path expected = module_binary_path(
          host.manager.registry().manifest(added.value()),
          std::filesystem::absolute(directory.file("native")),
          host_binary_triplet(build_config::DISTRIBUTION)
        );
        CHECK(host.manager.registry().binary_path(added.value()) == expected);
        CHECK(expected.generic_string().find("-distribution/") != std::string::npos);
    }

    TEST_CASE("module_manager - discover adds every valid subdirectory in name order and reports the rest") {
        static_host host = {};
        conjure::testing::log_capture logs = {};
        const conjure::testing::temp_directory directory("modules_manager_discover");
        CONJURE_REQUIRE_OK(directory.write_text("zeta/module.json", manifest_json("zeta")));
        CONJURE_REQUIRE_OK(directory.write_text("alpha/module.json", manifest_json("alpha")));
        CONJURE_REQUIRE_OK(directory.write_text("broken/module.json", "{"));
        CONJURE_REQUIRE_OK(directory.write_text("not_a_module/readme.txt", "nothing here"));
        CONJURE_REQUIRE_OK(directory.write_text("loose_file.json", manifest_json("loose")));

        // The bad manifest does not hide the count of the good ones (code sweep F336).
        const result<discover_report> discovered = host.manager.discover(directory.path());
        CONJURE_REQUIRE_OK(discovered);
        CHECK(discovered->added == 2);
        REQUIRE(discovered->rejected.size() == 1);
        CHECK(discovered->rejected[0].manifest == directory.file("broken/module.json"));
        CHECK(discovered->rejected[0].reason.is(module_error::MANIFEST_INVALID));
        CHECK(discovered->rejected[0].reason.message().find("broken") != std::string::npos);
        const module_registry &registry = host.manager.registry();
        REQUIRE(registry.size() == 2);
        CHECK(registry.manifest(registry.all()[0]).name == "alpha");
        CHECK(registry.manifest(registry.all()[1]).name == "zeta");
        CHECK(logs.contains(log_level::INFO, "discovered 2 module(s)"));

        const conjure::testing::temp_directory clean("modules_manager_discover_clean");
        CONJURE_REQUIRE_OK(clean.write_text("one/module.json", manifest_json("one")));
        CONJURE_REQUIRE_OK(clean.write_text("two/module.json", manifest_json("two")));
        const result<discover_report> count = host.manager.discover(clean.path());
        CONJURE_REQUIRE_OK(count);
        CHECK(count->added == 2);
        CHECK(count->rejected.empty());
        CHECK(registry.size() == 4);

        CONJURE_CHECK_ERROR(host.manager.discover(directory.file("does_not_exist")), module_error::MANIFEST_NOT_FOUND);
        const result<discover_report> again = host.manager.discover(clean.path());
        CONJURE_REQUIRE_OK(again);
        CHECK(again->added == 0);
        REQUIRE(again->rejected.size() == 2);
        CHECK(again->rejected[0].reason.is(module_error::DUPLICATE_NAME));
        CHECK(again->rejected[1].reason.is(module_error::DUPLICATE_NAME));

        // A path that cannot be listed as a directory is an error, never "zero modules".
        const result<discover_report> notADirectory = host.manager.discover(directory.file("loose_file.json"));
        CONJURE_CHECK_ERROR(notADirectory, module_error::MANIFEST_NOT_FOUND);
        CHECK(notADirectory.get_error().message().find("loose_file.json") != std::string::npos);
        CHECK(registry.size() == 4);
    }

    TEST_CASE("module_manager - rejected_manifests holds each manifest once until it is accepted") {
        static_host host = {};
        const conjure::testing::temp_directory directory("modules_manager_rejected");
        CONJURE_REQUIRE_OK(directory.write_text("alpha/module.json", manifest_json("alpha")));
        CONJURE_REQUIRE_OK(directory.write_text("broken/module.json", "{"));
        CONJURE_REQUIRE_OK(directory.write_text("copy/module.json", manifest_json("alpha")));
        CHECK(host.manager.rejected_manifests().empty());
        CONJURE_REQUIRE_OK(host.manager.discover(directory.path()));
        REQUIRE(host.manager.rejected_manifests().size() == 2);
        CHECK(host.manager.rejected_manifests()[0].manifest == directory.file("broken/module.json"));
        CHECK(host.manager.rejected_manifests()[0].reason.is(module_error::MANIFEST_INVALID));
        CHECK(host.manager.rejected_manifests()[1].manifest == directory.file("copy/module.json"));
        CHECK(host.manager.rejected_manifests()[1].reason.is(module_error::DUPLICATE_NAME));

        // Rejected again, under another spelling and for another reason: the entry has the new reason, in its place.
        // The registered module, a DUPLICATE_NAME by now, is not in the list.
        CONJURE_REQUIRE_OK(directory.write_text("broken/module.json", manifest_json("Bad Name")));
        CONJURE_REQUIRE_OK(host.manager.discover(directory.path() / "alpha" / ".."));
        REQUIRE(host.manager.rejected_manifests().size() == 2);
        CHECK(host.manager.rejected_manifests()[0].manifest == directory.file("broken/module.json"));
        CHECK(host.manager.rejected_manifests()[0].reason.is(module_error::INVALID_NAME));
        CHECK(host.manager.rejected_manifests()[1].reason.is(module_error::DUPLICATE_NAME));

        // Accepted, it leaves the list; one whose file is gone leaves it when it is added again.
        CONJURE_REQUIRE_OK(directory.write_text("broken/module.json", manifest_json("mended")));
        CONJURE_REQUIRE_OK(host.manager.add_manifest(directory.file("broken/module.json")));
        REQUIRE(host.manager.rejected_manifests().size() == 1);
        std::error_code ignored = {};
        std::filesystem::remove(directory.file("copy/module.json"), ignored);
        CONJURE_CHECK_ERROR(
          host.manager.add_manifest(directory.file("copy/module.json")),
          module_error::MANIFEST_NOT_FOUND
        );
        CHECK(host.manager.rejected_manifests().empty());
    }

    TEST_CASE("module_manager - operations on invalid, stale and unloaded ids are refused by code") {
        static_module_source alpha("alpha", manifest_json("alpha"), nullptr);
        static_host host = {};
        const module_id id = host.manager.add_static_module(alpha.desc()).value();

        CONJURE_CHECK_ERROR(host.manager.load(module_id{}), module_error::INVALID_ID);
        CONJURE_CHECK_ERROR(host.manager.load(module_id{42, 0}), module_error::INVALID_ID);
        CONJURE_CHECK_ERROR(host.manager.unload(id), module_error::NOT_LOADED);
        CONJURE_CHECK_ERROR(host.manager.reload(id, reload_scope::FULL), module_error::NOT_LOADED);
        CONJURE_CHECK_ERROR(host.manager.unload(module_id{id.index, 3}), module_error::STALE_ID);

        CONJURE_REQUIRE_OK(host.manager.load(id));
        CONJURE_CHECK_ERROR(host.manager.load(id), module_error::ALREADY_LOADED);
        CONJURE_REQUIRE_OK(host.manager.unload(id));
        const result<void> stale = host.manager.unload(id);
        CONJURE_CHECK_ERROR(stale, module_error::STALE_ID);
        CHECK(stale.get_error().message().find("alpha") != std::string::npos);
    }

    TEST_CASE("module_manager - a manifest-only module loads with empty registrations") {
        fake_consumer consumer("ecs");
        static_module_source engineLibrary(
          "conjure_ecs", manifest_json("conjure.ecs", "0.1.0", {}, R"(, "kind": "engine")"), nullptr);
        static_host host = {};
        host.manager.add_consumer(consumer);
        const module_id id = host.manager.add_static_module(engineLibrary.desc()).value();

        CONJURE_REQUIRE_OK(host.manager.load(id));
        CHECK(host.manager.registry().state(id) == module_state::LOADED);
        CHECK(host.manager.registry().registrations(id).extensions.empty());
        CHECK(host.manager.registry().registrations(id).managedAssemblies.empty());
        CHECK(consumer.is_attached(id));
        CHECK(counters().entryRuns == 0);
        CHECK(host.manager.any_loaded());
    }

    TEST_CASE("module_manager - the destructor unloads everything in reverse order") {
        std::vector<std::string> log = {};
        static_module_source alpha("alpha", manifest_json("alpha"), REGISTERING_ENTRY);
        static_module_source beta("beta", manifest_json("beta", "1.0.0", {{"alpha"}}), REGISTERING_ENTRY);
        {
            fake_consumer consumer("ecs", &log);
            static_host host = {};
            host.manager.add_consumer(consumer);
            consumer.bind_registry(host.manager.registry());
            CONJURE_REQUIRE_OK(host.manager.add_static_module(alpha.desc()));
            CONJURE_REQUIRE_OK(host.manager.add_static_module(beta.desc()));
            CONJURE_REQUIRE_OK(host.manager.load_all());
            CHECK(counters().activated == 2);
            log.clear();
        }
        REQUIRE(log.size() == 2);
        CHECK(log[0] == "detach:ecs:beta");
        CHECK(log[1] == "detach:ecs:alpha");
        CHECK(counters().deactivating == 2);
    }

    TEST_CASE("module_manager - a module whose manifest excludes the host is SKIPPED and cannot load") {
        static_module_source elsewhere(
          "elsewhere", manifest_json("elsewhere", "1.0.0", {}, R"(, "platforms": [])"), nullptr);
        static_host host = {};
        const module_id id = host.manager.add_static_module(elsewhere.desc()).value();
        CHECK(host.manager.registry().state(id) == module_state::SKIPPED);
        CONJURE_CHECK_ERROR(host.manager.load(id), module_error::PLATFORM_UNSUPPORTED);
        CONJURE_REQUIRE_OK(host.manager.load_all());
        CHECK(host.manager.registry().state(id) == module_state::SKIPPED);
    }

    TEST_CASE("module_manager - under the runtime-loading gate a binary loads only at startup and only as listed") {
        // The gate as a Distribution build has it (docs/CONVENTIONS.md section 9). It refuses before the binary is
        // opened, so the file needs no code; the defaults are back after the case.
        struct gate_restore {
            gate_restore() {
                runtime_loading::set_enforced(true);
            }
            ~gate_restore() {
                runtime_loading::set_enforced(CONJURE_DISTRIBUTION != 0);
                runtime_loading::clear_listing();
                runtime_loading::open_startup_window();
            }
            gate_restore(const gate_restore &) = delete;
            gate_restore &operator=(const gate_restore &) = delete;
        };

        module_manager_desc desc = static_host::make_desc();
        desc.allowSharedLibraries = true;
        static_host host(desc);
        const conjure::testing::temp_directory directory("modules_manager_gate");
        const std::string manifest = manifest_json("game", "1.0.0", {}, R"(, "binary": "game")");
        CONJURE_REQUIRE_OK(directory.write_text("game/module.json", manifest));
        const module_id id = host.manager.add_manifest(directory.file("game/module.json")).value();
        const std::filesystem::path binary =
          host.manager.registry().binary_path(id).lexically_relative(std::filesystem::absolute(directory.path()));
        CONJURE_REQUIRE_OK(directory.write_text(binary.generic_string(), "no code"));

        const gate_restore restore = {};
        runtime_loading::close_startup_window();
        const result<void> afterStartup = host.manager.load(id);
        CONJURE_CHECK_ERROR(afterStartup, module_error::BINARY_LOAD_FAILED);
        CHECK(afterStartup.get_error().message().find("module 'game'") != std::string::npos);
        CHECK(afterStartup.get_error().message().find("only at startup") != std::string::npos);
        CHECK(host.manager.registry().state(id) != module_state::LOADED);

        runtime_loading::open_startup_window();
        runtime_loading::set_listing(directory.path(), {});
        const result<void> unlisted = host.manager.load(id);
        CONJURE_CHECK_ERROR(unlisted, module_error::BINARY_LOAD_FAILED);
        CHECK(unlisted.get_error().message().find("does not list") != std::string::npos);
    }

    TEST_CASE("module_manager - the exported binary is admitted where the export lists it, only with its identity") {
        // Joins the export's listing to the loader's admit() (code review of #222): export step 4 lists each shipped
        // binary as module_binary_path(manifest, "modules/<name>", triplet) below the export, with its file
        // identity (export_pipeline.cpp); the manager must ask admit() for that same file. The exports use this
        // build's configuration, the one its fixture binaries were built in.
        struct gate_restore {
            gate_restore() {
                runtime_loading::clear_listing();
                runtime_loading::open_startup_window();
                runtime_loading::set_enforced(true);
            }
            ~gate_restore() {
                runtime_loading::set_enforced(CONJURE_DISTRIBUTION != 0);
                runtime_loading::clear_listing();
                runtime_loading::open_startup_window();
            }
            gate_restore(const gate_restore &) = delete;
            gate_restore &operator=(const gate_restore &) = delete;
        };

        const conjure::testing::temp_directory exported("mm_gate_out");
        const conjure::testing::temp_directory changed("mm_gate_changed");
        std::filesystem::path listedBinary = {};
        {
            shared_host exporter = {};
            const module_id alpha = exporter.manager.add_manifest(fixture_manifest("module_alpha")).value();
            CONJURE_REQUIRE_OK(exporter.manager.load_all());
            CONJURE_REQUIRE_OK(exporter.manager.export_layout(exported.path(), host_build_config()));
            CONJURE_REQUIRE_OK(exporter.manager.export_layout(changed.path(), host_build_config()));
            const module_manifest &manifest = exporter.manager.registry().manifest(alpha);
            const std::filesystem::path relativeRoot = std::filesystem::path("modules") / manifest.name;
            listedBinary = module_binary_path(manifest, relativeRoot, host_binary_triplet(host_build_config()));
        }
        REQUIRE_FALSE(listedBinary.empty());
        const result<std::string> identity = runtime_loading::file_identity(exported.path() / listedBinary);
        CONJURE_REQUIRE_OK(identity);
        // Another build of the module in the listed place: one byte more.
        {
            std::ofstream append(changed.path() / listedBinary, std::ios::binary | std::ios::app);
            REQUIRE(append.is_open());
            append.put('\0');
        }

        const gate_restore restore = {};
        const std::vector<runtime_component_listing> listed = {
          {runtime_component::GAME_MODULE, listedBinary, identity.value()},
        };

        runtime_loading::set_listing(changed.path(), listed);
        shared_host refusing = {};
        const std::filesystem::path changedManifest =
          changed.path() / "modules" / "module_alpha" / MODULE_MANIFEST_FILE_NAME;
        const module_id refused = refusing.manager.add_manifest(changedManifest).value();
        const result<void> changedLoad = refusing.manager.load(refused);
        CONJURE_CHECK_ERROR(changedLoad, module_error::BINARY_LOAD_FAILED);
        CHECK(changedLoad.get_error().message().find("identity") != std::string::npos);
        CHECK(refusing.manager.registry().state(refused) != module_state::LOADED);

        runtime_loading::set_listing(exported.path(), listed);
        shared_host runtime = {};
        const std::filesystem::path exportedManifest =
          exported.path() / "modules" / "module_alpha" / MODULE_MANIFEST_FILE_NAME;
        const module_id admitted = runtime.manager.add_manifest(exportedManifest).value();
        std::error_code failure = {};
        CHECK(std::filesystem::equivalent(
          runtime.manager.registry().binary_path(admitted), exported.path() / listedBinary, failure
        ));
        CONJURE_CHECK_OK(runtime.manager.load(admitted));
        CHECK(runtime.manager.registry().state(admitted) == module_state::LOADED);
    }
}
