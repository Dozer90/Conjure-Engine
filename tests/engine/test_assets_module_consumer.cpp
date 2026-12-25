#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/assets/asset_extension_desc.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/event_bus.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/modules/module_context.h"
#include "conjure/modules/module_entry.h"
#include "conjure/modules/module_error.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_manifest.h"
#include "conjure/modules/module_registrar.h"
#include "conjure/modules/module_registration_set.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_service.h"
#include "conjure/modules/module_types.h"
#include "conjure/modules/module_version.h"
#include "engine/module_consumers/assets_module_consumer.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The assets module consumer against a real asset_manager (code sweep A14-2, L-conc-1, A9-1): a module's asset
// type keeps the module resident while an asset of it lives, and its retired payloads die before the module can
// close its binary. The payload type below stands in for a type a plugin's shared library defines; its deleter
// counts, so a payload destroyed too late (after the module went) is visible.

using namespace conjure;
using namespace conjure::engine;

namespace {

    [[nodiscard]] i32 &live_plugin_assets() noexcept {
        static i32 sLive = 0;
        return sLive;
    }

    struct plugin_asset {
        std::string text = {};

        plugin_asset() {
            ++live_plugin_assets();
        }
        explicit plugin_asset(std::string value) :
            text(std::move(value)) {
            ++live_plugin_assets();
        }
        plugin_asset(const plugin_asset &other) :
            text(other.text) {
            ++live_plugin_assets();
        }
        plugin_asset(plugin_asset &&other) noexcept :
            text(std::move(other.text)) {
            ++live_plugin_assets();
        }
        plugin_asset &operator=(const plugin_asset &) = default;
        plugin_asset &operator=(plugin_asset &&) noexcept = default;
        ~plugin_asset() {
            --live_plugin_assets();
        }
    };
}

CONJURE_DECLARE_ASSET_TYPE(plugin_asset, "test.plugin.asset");

namespace {

    constexpr const char *PLUGIN_TYPE_NAME = "test.plugin.asset";

    class plugin_loader final : public assets::typed_asset_loader<plugin_asset, plugin_asset> {
        public:
            plugin_loader() {}
            ~plugin_loader() override {}

        protected:
            [[nodiscard]] core::result<plugin_asset> load_cpu_typed(
              const assets::load_context &,
              std::span<const std::byte> payloadBytes
            ) const override {
                std::string text = {};
                for (const std::byte value : payloadBytes) {
                    text.push_back(static_cast<char>(value));
                }
                return plugin_asset(std::move(text));
            }

            [[nodiscard]] core::result<plugin_asset> finalise_typed(
              const assets::finalise_context &,
              plugin_asset &&intermediate
            ) const override {
                return std::move(intermediate);
            }
    };

    [[nodiscard]] std::unique_ptr<assets::asset_loader> create_plugin_loader() {
        return std::make_unique<plugin_loader>();
    }

    [[nodiscard]] assets::asset_type_extension_desc plugin_type_desc() {
        assets::asset_type_extension_desc desc = {};
        desc.name = PLUGIN_TYPE_NAME;
        desc.version = 1;
        desc.createLoader = &create_plugin_loader;
        return desc;
    }

    constexpr const char *PLUGIN_IMPORTER_ID = "test.plugin.importer";

    class plugin_importer final : public assets::asset_importer {
        private:
            std::array<std::string_view, 1> mExtensions = {".thing"};

        public:
            plugin_importer() {}
            ~plugin_importer() override {}

            [[nodiscard]] std::string_view id() const noexcept override {
                return PLUGIN_IMPORTER_ID;
            }
            [[nodiscard]] u32 version() const noexcept override {
                return 1;
            }
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override {
                return mExtensions;
            }
            [[nodiscard]] core::result<assets::import_output> import(assets::import_context &) const override {
                return core::error(core::error_code::UNSUPPORTED, "the test importer imports nothing");
            }
    };

    [[nodiscard]] std::unique_ptr<assets::asset_importer> create_plugin_importer() {
        return std::make_unique<plugin_importer>();
    }

    [[nodiscard]] assets::importer_extension_desc plugin_importer_desc() {
        assets::importer_extension_desc desc = {};
        desc.id = PLUGIN_IMPORTER_ID;
        desc.create = &create_plugin_importer;
        return desc;
    }

    [[nodiscard]] assets::asset_type_id plugin_type() noexcept {
        return assets::asset_type_traits<plugin_asset>::id();
    }

    [[nodiscard]] assets::asset_id plugin_asset_id() noexcept {
        return assets::asset_id(0x5000000000000001ull, 0x4000000000000001ull);
    }

    [[nodiscard]] assets::cooked_blob plugin_blob(std::string_view text) {
        assets::cooked_blob_header header = {};
        header.type = plugin_type();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = plugin_asset_id();
        std::vector<std::byte> payload = {};
        for (const char value : text) {
            payload.push_back(static_cast<std::byte>(value));
        }
        return assets::make_cooked_blob(header, {}, std::move(payload));
    }

    /// <summary>
    /// An asset manager with one blob of the plugin type, and the inputs the consumer needs to attach a module
    /// that registers that type.
    /// </summary>
    struct plugin_fixture {
        core::jobs::job_system jobs = {};
        std::unique_ptr<assets::asset_manager> manager = nullptr;
        assets::importer_registry importers = {};
        modules::module_registry moduleRegistry = {};
        modules::service_table services = {};
        modules::module_manifest manifest = {};
        modules::module_id id = {};
        std::unique_ptr<modules::module_context> context = nullptr;
        modules::module_registration_set set = {};

        plugin_fixture() {
            live_plugin_assets() = 0;
            CONJURE_REQUIRE_OK(jobs.start(core::jobs::job_system_desc{}));
            assets::asset_manager_desc desc = {};
            desc.jobs = &jobs;
            std::unique_ptr<assets::memory_asset_source> source = std::make_unique<assets::memory_asset_source>();
            source->add(plugin_blob("payload"), "assets://plugin.thing");
            desc.source = std::move(source);
            manager = std::make_unique<assets::asset_manager>(std::move(desc));

            manifest.name = "test.plugin";
            manifest.kind = modules::module_kind::PLUGIN;
            id.index = 5;
            id.generation = 1;
            context = std::make_unique<modules::module_context>(
              id,
              modules::module_host_kind::TEST,
              modules::host_engine_version(),
              manifest,
              std::filesystem::path(),
              services
            );
            modules::module_registrar registrar(set);
            registrar.register_extension(plugin_type_desc());
        }

        ~plugin_fixture() {
            manager->shutdown();
            manager.reset();
            jobs.stop();
        }

        plugin_fixture(const plugin_fixture &) = delete;
        plugin_fixture &operator=(const plugin_fixture &) = delete;

        /// <summary>
        /// Loads the plugin asset to LOADED and returns the handle that keeps it there.
        /// </summary>
        [[nodiscard]] assets::asset_handle load_plugin_asset() {
            assets::asset_handle handle = manager->load(plugin_asset_id());
            manager->flush();
            REQUIRE(handle.state() == assets::asset_state::LOADED);
            return handle;
        }
    };

    /*-----------------------------------------------------------------------*/
    // A module with a content folder, and the asset database's view of it.

    struct content_fixture {
        testing::temp_directory directory = testing::temp_directory("assets_module_content");
        assets::asset_type_registry types = {};
        assets::importer_registry importers = {};
        std::shared_ptr<module_content_file_system> sources = std::make_shared<module_content_file_system>();
        modules::service_table services = {};
        modules::module_registration_set set = {};
        modules::module_manifest manifest = {};
        modules::module_id id = {};
        std::unique_ptr<assets_module_consumer> consumer = nullptr;
        std::unique_ptr<modules::module_context> context = nullptr;

        content_fixture() {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/own.bytes", "own"));
            manifest.name = "pack";
            manifest.kind = modules::module_kind::PLUGIN;
            id.index = 6;
            id.generation = 1;
            module_content_indexing indexing = {};
            indexing.sources = sources;
            indexing.projectRoot = directory.path() / "project";
            indexing.assetsRoot = directory.path() / "project" / "assets";
            consumer = std::make_unique<assets_module_consumer>(types, importers, nullptr, std::move(indexing));
        }

        /// <summary>
        /// Attaches a module whose manifest lies in 'root' (below the fixture's folder) and names 'content'.
        /// </summary>
        void attach(std::string_view root, std::string content) {
            manifest.contentDirectories = {std::move(content)};
            context = std::make_unique<modules::module_context>(
              id,
              modules::module_host_kind::TEST,
              modules::host_engine_version(),
              manifest,
              directory.path() / root,
              services
            );
            consumer->attach(id, *context, set);
        }
    };

    /*-----------------------------------------------------------------------*/
    // A static module that registers the plugin type, for the module manager cases.

    [[nodiscard]] modules::module_entry_status plugin_entry(modules::module_context &context) {
        context.registrar().register_extension(plugin_type_desc());
        return modules::module_entry_status::OK;
    }

    constexpr const char *PLUGIN_MANIFEST =
      R"({"schema": 1, "name": "test.plugin", "version": "1.0.0", "engine": "*"})";

    [[nodiscard]] modules::static_module_desc plugin_module_desc() {
        modules::static_module_desc desc = {};
        desc.identifier = "test.plugin";
        desc.manifestJson = PLUGIN_MANIFEST;
        desc.entry = modules::detail::static_entry<&plugin_entry>();
        return desc;
    }

    [[nodiscard]] modules::module_manager_desc test_manager_desc() noexcept {
        modules::module_manager_desc desc = {};
        desc.host = modules::module_host_kind::TEST;
        desc.allowSharedLibraries = false;
        return desc;
    }
}

TEST_SUITE("engine/module_consumers") {

    TEST_CASE("regression - code sweep A14-2 an unload is refused while an asset of the module's type is loaded") {
        plugin_fixture fixture = {};
        assets_module_consumer consumer(fixture.manager->types(), fixture.importers, nullptr);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        REQUIRE(fixture.manager->types().find(plugin_type()) != nullptr);
        CONJURE_CHECK_OK(consumer.can_detach(fixture.id, modules::unload_policy::REFUSE_IF_IN_USE));
        CHECK(consumer.live_use_count(fixture.id) == 0);

        // A queued load is in flight: its job would run the module's loader.
        assets::asset_handle handle = fixture.manager->load(plugin_asset_id());
        CHECK(handle.state() == assets::asset_state::QUEUED);
        CHECK(consumer.live_use_count(fixture.id) == 1);
        CONJURE_CHECK_ERROR(
          consumer.can_detach(fixture.id, modules::unload_policy::REFUSE_IF_IN_USE),
          modules::module_error::IN_USE
        );

        // Loaded: the payload's deleter is the module's code. A reload (REMOVE_INSTANCES) is refused as well,
        // since the consumer cannot take the asset from its holder.
        fixture.manager->flush();
        REQUIRE(handle.state() == assets::asset_state::LOADED);
        const core::result<void> refused = consumer.can_detach(fixture.id, modules::unload_policy::REFUSE_IF_IN_USE);
        CONJURE_CHECK_ERROR(refused, modules::module_error::IN_USE);
        CHECK(refused.get_error().message().find("test.plugin") != std::string::npos);
        CONJURE_CHECK_ERROR(
          consumer.can_detach(fixture.id, modules::unload_policy::REMOVE_INSTANCES),
          modules::module_error::IN_USE
        );

        // Once the asset is unloaded the module may go.
        handle.reset();
        CHECK(fixture.manager->collect() == 1);
        CHECK(consumer.live_use_count(fixture.id) == 0);
        CONJURE_CHECK_OK(consumer.can_detach(fixture.id, modules::unload_policy::REFUSE_IF_IN_USE));
        consumer.detach(fixture.id, nullptr);
        CHECK(fixture.manager->types().find(plugin_type()) == nullptr);
        CHECK(consumer.live_use_count(fixture.id) == 0);
    }

    TEST_CASE("regression - code sweep A9-1 detach frees the retired payloads of the module's types") {
        plugin_fixture fixture = {};
        assets_module_consumer consumer(fixture.manager->types(), fixture.importers, nullptr);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        {
            assets::asset_handle handle = fixture.load_plugin_asset();
            CHECK(live_plugin_assets() == 1);
        }

        // What application shutdown does before the modules go: collect() retires the payload, and no frame
        // runs afterwards to free it.
        CHECK(fixture.manager->collect() == 1);
        CHECK(fixture.manager->stats().retired == 1);
        CHECK(live_plugin_assets() == 1);

        CONJURE_CHECK_OK(consumer.can_detach(fixture.id, modules::unload_policy::REFUSE_IF_IN_USE));
        consumer.detach(fixture.id, nullptr);
        // Destroyed now, while the module's code is still loaded, not by ~asset_manager after it closed.
        CHECK(live_plugin_assets() == 0);
        CHECK(fixture.manager->stats().retired == 0);
        CHECK(fixture.manager->types().find(plugin_type()) == nullptr);
        CHECK(consumer.live_use_count(fixture.id) == 0);
    }

    TEST_CASE("regression - code sweep L-conc-1 a type that cannot be unregistered keeps the module counted") {
        plugin_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        assets_module_consumer consumer(fixture.manager->types(), fixture.importers, nullptr);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        assets::asset_handle handle = fixture.load_plugin_asset();

        // A detach without the pre-check (module_manager::unload_all at shutdown) cannot unregister the type.
        consumer.detach(fixture.id, nullptr);
        CHECK(logs.contains(core::log_level::ERR, "could not be unregistered"));
        CHECK(fixture.manager->types().find(plugin_type()) != nullptr);
        // The registry still holds the module's loader: live_use_count() makes the module manager keep the binary.
        CHECK(consumer.live_use_count(fixture.id) == 1);
        // A stale record answers for the type it kept, not for the importers or content it already released.
        CHECK(consumer.content().roots().empty());

        handle.reset();
        CHECK(fixture.manager->collect() == 1);
        CHECK(consumer.live_use_count(fixture.id) == 1);   // still registered, so still the module's code
    }

    TEST_CASE("regression - code sweep L-conc-1 an importer that cannot be unregistered keeps the module counted") {
        plugin_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        modules::module_registrar registrar(fixture.set);
        registrar.register_extension(plugin_importer_desc());
        assets_module_consumer consumer(fixture.manager->types(), fixture.importers, nullptr);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        REQUIRE(fixture.importers.find(PLUGIN_IMPORTER_ID) != nullptr);

        // An import batch in flight: the registry refuses to drop the importer, whose code is the module's.
        fixture.importers.begin_imports();
        consumer.detach(fixture.id, nullptr);
        CHECK(logs.contains(core::log_level::ERR, "could not be unregistered"));
        CHECK(fixture.manager->types().find(plugin_type()) == nullptr);
        CHECK(fixture.importers.find(PLUGIN_IMPORTER_ID) != nullptr);
        CHECK(consumer.live_use_count(fixture.id) == 1);

        // Still registered after the batch ends, so still counted; gone once the registry drops it.
        fixture.importers.end_imports();
        CHECK(consumer.live_use_count(fixture.id) == 1);
        CONJURE_REQUIRE_OK(fixture.importers.unregister_importer(PLUGIN_IMPORTER_ID));
        CHECK(consumer.live_use_count(fixture.id) == 0);
    }

    TEST_CASE("regression - code sweep A14-2 the module manager keeps a module whose asset is loaded") {
        plugin_fixture fixture = {};
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        assets_module_consumer consumer(fixture.manager->types(), fixture.importers, nullptr);
        // The descriptor must outlive the manager (module_manager.h), so it is declared first.
        const modules::static_module_desc desc = plugin_module_desc();
        core::event_bus events = {};
        modules::module_manager manager(test_manager_desc(), events);
        manager.add_consumer(consumer);
        const core::result<modules::module_id> added = manager.add_static_module(desc);
        CONJURE_REQUIRE_OK(added);
        const modules::module_id id = added.value();
        CONJURE_REQUIRE_OK(manager.load(id));
        REQUIRE(fixture.manager->types().find(plugin_type()) != nullptr);
        std::optional<assets::asset_handle> handle = fixture.load_plugin_asset();

        CONJURE_CHECK_ERROR(
          manager.unload(id, modules::unload_policy::REFUSE_IF_IN_USE),
          modules::module_error::IN_USE
        );
        CONJURE_CHECK_ERROR(manager.reload(id, modules::reload_scope::FULL), modules::module_error::IN_USE);
        CHECK(manager.registry().state(id) == modules::module_state::LOADED);
        CHECK(fixture.manager->types().find(plugin_type()) != nullptr);

        // unload_all has no pre-check: the type stays registered, so the module is faulted and stays resident.
        conjure::testing::expect_assert guard = {};
        manager.unload_all();
        CHECK(guard.count() == (CONJURE_ASSERTS_ENABLED ? 1u : 0u));
        CHECK(manager.registry().state(id) == modules::module_state::FAULTED);
        CHECK(manager.registry().last_error(id).is(modules::module_error::FAULTED));
        CHECK(fixture.manager->types().find(plugin_type()) != nullptr);
        handle.reset();
    }

    TEST_CASE("assets_module_consumer - the asset database sees a module's content, writable only in the project") {
        testing::log_capture logs = {};
        content_fixture fixture = {};
        std::string root = "project/modules/pack";
        std::string content = "content";
        bool writable = true;
        SUBCASE("a module of the project") {}
        SUBCASE("a content folder with a letter outside ASCII") {
            content = "inh\xC3\xA4lt";
        }
        SUBCASE("a plugin outside it") {
            root = "plugins/pack";
            writable = false;
        }
        SUBCASE("a folder beside the project whose name starts with the project's") {
            root = "project_tools/pack";
            writable = false;
        }
        CONJURE_REQUIRE_OK(fixture.directory.write_text(root + "/content/maps/level.bytes", "level"));
        std::error_code renamed = {};
        const std::filesystem::path module = fixture.directory.path() / root;
        std::filesystem::rename(module / "content", module / std::u8string(content.begin(), content.end()), renamed);
        REQUIRE_FALSE(renamed);
        fixture.attach(root, content);
        CHECK(fixture.sources->roots() == std::vector<std::string>{"pack"});
        const core::result<std::string> text = fixture.sources->read_text_file("pack/maps/level.bytes");
        CONJURE_REQUIRE_OK(text);
        CHECK(text.value() == "level");
        CHECK(fixture.sources->write_text_file("pack/maps/level.bytes.meta", "{}").has_value() == writable);
        // What a module opens as a file is never writable.
        CONJURE_CHECK_OK(fixture.consumer->content().read_file("pack/maps/level.bytes"));
        CHECK_FALSE(fixture.consumer->content().write_text_file("pack/maps/other.bytes", "x").has_value());
        CHECK(logs.count(core::log_level::WARN) == 0);

        fixture.consumer->detach(fixture.id, nullptr);
        CHECK(fixture.sources->roots().empty());
        CHECK(fixture.consumer->content().roots().empty());
    }

    TEST_CASE("regression - #389 module content stays indexed and only a linked plugin can create outside metas") {
        testing::log_capture logs = {};
        content_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.directory.write_text("project/modules/README", "plugins"));
        const auto link = [&](std::string_view target, std::string_view where) {
            const std::string failure =
              testing::link_folder(fixture.directory.file(target), fixture.directory.file(where));
            REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        };
        std::string_view root = "project/modules/pack";
        std::string target = "outside/pack";
        assets::meta_access expected = assets::meta_access::WRITABLE;
        SUBCASE("a linked plugin can create its own missing sidecar") {
            expected = assets::meta_access::CREATE_MISSING;
        }
        SUBCASE("a linked plugin's content leads to another outside folder") {
            target = "outside/other";
            expected = assets::meta_access::READ_ONLY;
        }
        SUBCASE("a plugin links to another folder inside the project") {
            target = "project/other";
        }
#if CONJURE_PLATFORM_WINDOWS
        SUBCASE("the module search path spells modules as Modules") {
            target = "project/modules/pack";
            root = "project/Modules/pack";
        }
#endif
        CONJURE_REQUIRE_OK(fixture.directory.write_text(target + "/content/wall.bytes", "wall"));
        if (target == "outside/other") {
            CONJURE_REQUIRE_OK(fixture.directory.write_text("outside/pack/module.json", "{}"));
            link(target + "/content", "outside/pack/content");
            link("outside/pack", root);
        } else if (target != "project/modules/pack") {
            link(target, root);
        }
        fixture.attach(root, "content");
        CHECK(fixture.sources->roots() == std::vector<std::string>{"pack"});
        CHECK(fixture.sources->access_for("pack/wall.bytes") == expected);
        const auto text = fixture.sources->read_text_file("pack/wall.bytes");
        CONJURE_REQUIRE_OK(text);
        CHECK(*text == "wall");
        const bool writable = expected != assets::meta_access::READ_ONLY;
        CHECK(fixture.sources->write_text_file("pack/wall.bytes.meta", "{}").has_value() == writable);
        CHECK(std::filesystem::exists(fixture.directory.file(target + "/content/wall.bytes.meta")) == writable);
        CHECK(logs.count(core::log_level::WARN) == 0);
        fixture.consumer->detach(fixture.id, nullptr);
    }

    TEST_CASE("assets_module_consumer - content that overlaps the assets folder or holds the project is not indexed") {
        testing::log_capture logs = {};
        content_fixture fixture = {};
        std::string content = {};
        std::string root = "project";
        std::string_view warning = {};
        SUBCASE("it is the assets folder") {
            content = "assets";
        }
        SUBCASE("it is the assets folder, spelled another way") {
            root = "project/assets/..";
            content = "assets/.";
        }
        SUBCASE("it lies in the assets folder") {
            CONJURE_REQUIRE_OK(fixture.directory.write_text("project/assets/maps/level.bytes", "level"));
            content = "assets/maps";
        }
        SUBCASE("it is the project folder") {
            content = ".";
            warning = "holds the whole project";
        }
        SUBCASE("it holds the project folder") {
            root = ".";
            content = ".";
            warning = "holds the whole project";
        }
        fixture.attach(root, content);
        CHECK(fixture.sources->roots().empty());
        CHECK(fixture.consumer->content().roots() == std::vector<std::string>{"pack"});
        CHECK(logs.count(core::log_level::WARN) == (warning.empty() ? 0 : 1));
        if (!warning.empty()) {
            CHECK(logs.contains(core::log_level::WARN, warning));
        }
        fixture.consumer->detach(fixture.id, nullptr);
        CHECK(fixture.consumer->content().roots().empty());
    }

    TEST_CASE("assets_module_consumer - content that holds an assets folder elsewhere is not indexed") {
        // "assets_root" may name a folder outside the project, and that one may lie in a plugin's content.
        testing::log_capture logs = {};
        content_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.directory.write_text("shared/content/game/own.bytes", "own"));
        module_content_indexing indexing = {};
        indexing.sources = fixture.sources;
        indexing.projectRoot = fixture.directory.path() / "project";
        indexing.assetsRoot = fixture.directory.path() / "shared" / "content" / "game";
        fixture.consumer =
          std::make_unique<assets_module_consumer>(fixture.types, fixture.importers, nullptr, std::move(indexing));
        fixture.attach("shared", "content");
        CHECK(fixture.sources->roots().empty());
        CHECK(logs.contains(core::log_level::WARN, "holds the project's assets folder"));
    }

    TEST_CASE("assets_module_consumer - a content folder that does not exist is a warning and is not indexed") {
        testing::log_capture logs = {};
        content_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.directory.write_text("project/modules/pack/module.json", "{}"));
        fixture.attach("project/modules/pack", "content");
        CHECK(fixture.sources->roots().empty());
        CHECK(logs.contains(core::log_level::WARN, "module 'pack': content folder"));
        CHECK(logs.contains(core::log_level::WARN, "does not exist"));
        fixture.consumer->detach(fixture.id, nullptr);
        CHECK(fixture.consumer->content().roots().empty());
    }

    TEST_CASE("assets_module_consumer - the module manager unloads a module once its assets are collected") {
        plugin_fixture fixture = {};
        assets_module_consumer consumer(fixture.manager->types(), fixture.importers, nullptr);
        // The descriptor must outlive the manager (module_manager.h), so it is declared first.
        const modules::static_module_desc desc = plugin_module_desc();
        core::event_bus events = {};
        modules::module_manager manager(test_manager_desc(), events);
        manager.add_consumer(consumer);
        const core::result<modules::module_id> added = manager.add_static_module(desc);
        CONJURE_REQUIRE_OK(added);
        const modules::module_id id = added.value();
        CONJURE_REQUIRE_OK(manager.load(id));
        {
            assets::asset_handle handle = fixture.load_plugin_asset();
        }
        CHECK(fixture.manager->collect() == 1);
        CHECK(live_plugin_assets() == 1);

        CONJURE_REQUIRE_OK(manager.unload(id, modules::unload_policy::REFUSE_IF_IN_USE));
        CHECK_FALSE(manager.any_loaded());   // the id itself is retired with its generation
        CHECK(fixture.manager->types().find(plugin_type()) == nullptr);
        CHECK(live_plugin_assets() == 0);
    }
}
