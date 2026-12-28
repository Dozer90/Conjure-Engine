#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "engine_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_extension_desc.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/error.h"
#include "conjure/core/event_bus.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/project.h"
#include "conjure/modules/module_consumer.h"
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
#include "conjure/scene/prefab.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene_serializer.h"
#include "engine/module_consumers/assets_module_consumer.h"
#include "engine/module_consumers/ecs_module_consumer.h"
#include "engine/module_consumers/module_content_file_system.h"
#include "engine/module_consumers/scripting_module_consumer.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_host.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

// The module consumers (docs/design/07_modules.md D3, D6, 9; R2, R19, R24): the ECS consumer turns
// extension records into components and systems, counts live uses and strips instances on unload; the
// assets consumer validates importer and type records and mounts module content; the scripting consumer
// records assemblies; module_content_file_system routes modules://<name>/ paths.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    struct spinner {
        f32 speed = 1.0f;
    };

    /// <summary>
    /// A module component that is not trivially copyable: its ops are the module binary's code.
    /// </summary>
    struct module_label {
        std::string text = "module default";
    };

    /// <summary>
    /// A trivially copyable module component with member initialisers, as the first build of its module
    /// compiled it.
    /// </summary>
    struct dial {
        f32 speed = 1.0f;
        f32 scale = 2.0f;
    };

    /// <summary>
    /// The same component as the rebuilt module compiles it: other initialisers, and the first member
    /// renamed in place. The layout is the same, so a reload accepts it. It has no CONJURE_REFLECT_STRUCT:
    /// the process-wide reflection registry holds one description for a name, and both builds live in this
    /// one test binary (rebuilt_dial_set).
    /// </summary>
    struct dial_rebuilt {
        f32 pace = 3.0f;
        f32 scale = 4.0f;
    };

    /// <summary>
    /// The dial as a rebuilt module really presents it: another type described under the same reflected name,
    /// with its first member renamed. The process-wide reflection registry keeps the first description of a
    /// name, so describe_component gives this one a record without a description (renamed_dial_set).
    /// </summary>
    struct dial_renamed {
        f32 pace = 7.0f;
        f32 scale = 8.0f;
    };

    struct aliased_dial {
        f32 speed = 1.0f;
        f32 factor = 2.0f;
    };
}

CONJURE_REFLECT_STRUCT(dial, "test.module.dial", CONJURE_FIELD(speed), CONJURE_FIELD(scale));
CONJURE_COMPONENT(dial, "test.module.dial");
CONJURE_REFLECT_STRUCT(dial_renamed, "test.module.dial", CONJURE_FIELD(pace), CONJURE_FIELD(scale));
CONJURE_COMPONENT(dial_renamed, "test.module.dial");
CONJURE_REFLECT_STRUCT(aliased_dial, "test.module.dial", CONJURE_FIELD(speed), CONJURE_FIELD(factor));
CONJURE_COMPONENT(aliased_dial, "test.module.control");
CONJURE_COMPONENT(spinner, "test.module.spinner");
CONJURE_REFLECT_STRUCT(module_label, "test.module.label", CONJURE_FIELD(text));
CONJURE_COMPONENT(module_label, "test.module.label");

namespace {

    u32 sSpinnerRuns = 0;

    void spin(ecs::system_context &) {
        ++sSpinnerRuns;
    }

    constexpr core::string_id SPINNER_NAME{"test.module.spinner"};

    /// <summary>
    /// The record of a trivially copyable, transient component with spinner's layout.
    /// </summary>
    [[nodiscard]] ecs::component_type_desc trivial_component(const char *name) {
        ecs::component_type_desc component = {};
        component.name = name;
        component.size = sizeof(spinner);
        component.alignment = alignof(spinner);
        component.flags = ecs::component_flags::TRIVIAL | ecs::component_flags::TRANSIENT;
        return component;
    }

    /// <summary>
    /// The record of an UPDATE system that runs spin() and names the given components. The lists must
    /// outlive the registration set, as a module's static tables do.
    /// </summary>
    [[nodiscard]] ecs::system_extension_desc system_naming(
      const char *name,
      std::span<const core::string_id> reads,
      std::span<const core::string_id> writes
    ) {
        ecs::system_extension_desc system = {};
        system.name = name;
        system.phase = ecs::system_phase::UPDATE;
        system.reads = reads.data();
        system.readCount = static_cast<u32>(reads.size());
        system.writes = writes.data();
        system.writeCount = static_cast<u32>(writes.size());
        system.run = &spin;
        return system;
    }

    /// <summary>
    /// The calls each binary of module_label's module made through the label's ops: index 0 for the first
    /// build, 1 for the rebuilt one (or another module registering the same type).
    /// </summary>
    std::array<u32, 2> sLabelOpsCalls = {};

    /// <summary>
    /// module_label's ops as one binary compiled them: counted per binary, then the real lifecycle, so
    /// values stay valid whichever binary built them (the layout is the same).
    /// </summary>
    template <usize Binary>
    struct label_binary {
        static void construct(void *destination, u32 count) {
            ++sLabelOpsCalls[Binary];
            ecs::make_component_ops<module_label>().constructDefault(destination, count);
        }

        static void destruct(void *object, u32 count) {
            ++sLabelOpsCalls[Binary];
            ecs::make_component_ops<module_label>().destruct(object, count);
        }

        static void relocate(void *destination, void *source, u32 count) {
            ++sLabelOpsCalls[Binary];
            ecs::make_component_ops<module_label>().relocate(destination, source, count);
        }

        static void copy(void *destination, const void *source, u32 count) {
            ++sLabelOpsCalls[Binary];
            ecs::make_component_ops<module_label>().copy(destination, source, count);
        }

        /// <summary>
        /// Registers the label component as this binary describes it into 'set'.
        /// </summary>
        static void register_into(modules::module_registration_set &set) {
            ecs::component_type_desc described = ecs::describe_component<module_label>();
            described.ops = ecs::component_ops{&construct, &destruct, &relocate, &copy};
            modules::module_registrar registrar(set);
            registrar.register_extension(described);
        }
    };

    /// <summary>
    /// An application over a project, which runs until it is told to stop.
    /// </summary>
    [[nodiscard]] application_desc module_content_app(project loaded) {
        engine_config config = engine_test::inline_config();
        config.projectPath = loaded.root_directory();
        loaded.apply_to(config);
        application_desc desc = engine_test::make_desc(config);
        desc.project = std::move(loaded);
        return desc;
    }

    /// <summary>
    /// The bytes of a label value, for world::add_raw (which copies them through the type's ops.copy).
    /// </summary>
    [[nodiscard]] std::span<const std::byte> bytes_of(const module_label &value) {
        return std::span<const std::byte>(reinterpret_cast<const std::byte *>(&value), sizeof(module_label));
    }

    [[nodiscard]] ecs::component_mask mask_of(ecs::component_id id) {
        ecs::component_mask mask = {};
        mask.set(id);
        return mask;
    }

    [[nodiscard]] modules::module_manifest manifest_named(std::string name) {
        modules::module_manifest manifest = {};
        manifest.name = std::move(name);
        manifest.kind = modules::module_kind::PLUGIN;
        manifest.managedAssemblies = {"managed/Game.dll"};
        manifest.contentDirectories = {"content"};
        return manifest;
    }

    /// <summary>
    /// A cooked scene or prefab blob whose one entity carries a module_label read from the file.
    /// </summary>
    [[nodiscard]] assets::cooked_blob labelled_blob(assets::asset_id id, assets::asset_type_id type, bool prefab) {
        const std::string components = "{\"conjure.scene.guid\":{\"value\":\"7d1c6a52-9a4e-4f0e-8a51-0c3c0d6a1b2e\"},"
          "\"conjure.scene.name\":{\"value\":\"holder\"},\"test.module.label\":{\"text\":\"from the file\"}}";
        const std::string text = prefab
          ? "{\"format\":\"conjure.prefab\",\"version\":1,\"name\":\"labelled\",\"archive\":{\"entities\":"
            "[{\"components\":" + components + "}]}}"
          : "{\"format\":\"conjure.scene\",\"version\":1,\"name\":\"labelled\",\"settings\":{},\"roots\":"
            "[\"7d1c6a52-9a4e-4f0e-8a51-0c3c0d6a1b2e\"],\"archive\":{\"entities\":[{\"components\":" + components
            + "}]}}";
        assets::cooked_blob_header header = {};
        header.type = type;
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = id;
        const std::span<const std::byte> bytes = std::as_bytes(std::span<const char>(text.data(), text.size()));
        return assets::make_cooked_blob(header, {}, std::vector<std::byte>(bytes.begin(), bytes.end()));
    }

    /// <summary>
    /// The archive of a loaded scene or prefab asset; nullptr while nothing is published.
    /// </summary>
    [[nodiscard]] const ecs::entity_archive *published_archive(const assets::asset_handle &handle, bool prefab) {
        if (prefab) {
            const scene::prefab_asset *asset = handle.get<scene::prefab_asset>();
            return asset == nullptr ? nullptr : asset->archive.get();
        }
        const scene::scene_asset *asset = handle.get<scene::scene_asset>();
        return asset == nullptr ? nullptr : asset->archive.get();
    }

    struct consumer_fixture {
        ecs::component_registry registry = {};
        ecs::world world;                               // no default: built on the registry
        ecs::scheduler scheduler;                       // no default: built on the world
        modules::module_registry moduleRegistry = {};
        modules::service_table services = {};
        modules::module_manifest manifest = manifest_named("test.module");
        modules::module_id id = {};
        std::unique_ptr<modules::module_context> context = nullptr;
        modules::module_registration_set set = {};

        consumer_fixture() :
            world(registry),
            scheduler(world, nullptr) {
            id.index = 3;
            id.generation = 1;
            context = std::make_unique<modules::module_context>(
              id,
              modules::module_host_kind::TEST,
              modules::host_engine_version(),
              manifest,
              std::filesystem::path("C:/modules/test"),
              services
            );
        }

        void register_spinner(u32 size = sizeof(spinner), u32 alignment = alignof(spinner)) {
            modules::module_registrar registrar(set);
            ecs::component_type_desc component = {};
            component.name = "test.module.spinner";
            component.size = size;
            component.alignment = alignment;
            component.flags = ecs::component_flags::TRIVIAL | ecs::component_flags::TRANSIENT;
            registrar.register_extension(component);

            static const core::string_id WRITES[] = {SPINNER_NAME};
            ecs::system_extension_desc system = {};
            system.name = "test.module.spin";
            system.phase = ecs::system_phase::UPDATE;
            system.flags = ecs::system_flags::NONE;
            system.writes = WRITES;
            system.writeCount = 1;
            system.run = &spin;
            registrar.register_extension(system);
        }
    };

    /// <summary>
    /// A registration set holding the dial component as the first build of its module describes it.
    /// </summary>
    [[nodiscard]] modules::module_registration_set dial_set() {
        modules::module_registration_set set = {};
        modules::module_registrar registrar(set);
        registrar.register_extension(ecs::describe_component<dial>());
        return set;
    }

    /// <summary>
    /// The manager that refuses the static dial module below from its onActivated; nullptr: it activates.
    /// </summary>
    modules::module_manager *sDialRefusedBy = nullptr;

    void dial_activated(modules::module_context &context) {
        CONJURE_UNUSED(context);
        if (sDialRefusedBy != nullptr) {
            sDialRefusedBy->refuse_loading("the host refuses what it activates");
        }
    }

    modules::module_entry_status dial_entry(modules::module_context &context) {
        context.registrar().register_extension(ecs::describe_component<dial>());
        context.registrar().set_lifecycle(modules::module_lifecycle{.onActivated = &dial_activated});
        return modules::module_entry_status::OK;
    }

    /// <summary>
    /// The same, as the rebuilt module describes it: dial_rebuilt's initialisers, and a description of its
    /// own in which the first member has its new name.
    /// </summary>
    [[nodiscard]] modules::module_registration_set rebuilt_dial_set() {
        static const core::reflect::type_info sDescription = [] {
            const core::reflect::type_info *first = core::reflect::type_info_of<dial>();
            REQUIRE(first != nullptr);
            core::reflect::type_info described = *first;
            described.fields.at(0).name = "pace";
            return described;
        }();
        ecs::component_type_desc record = ecs::describe_component<dial>();
        record.reflection = &sDescription;
        const std::span<const std::byte> values = ecs::default_component_image<dial_rebuilt>();
        record.defaultValue = values.data();
        record.defaultValueSize = static_cast<u32>(values.size());
        modules::module_registration_set set = {};
        modules::module_registrar registrar(set);
        registrar.register_extension(record);
        return set;
    }

    /// <summary>
    /// The dial as describe_component gives it in a module rebuilt with a renamed member. Call it after
    /// dial_set(): the first description of the name is the one the reflection registry keeps.
    /// </summary>
    [[nodiscard]] modules::module_registration_set renamed_dial_set() {
        modules::module_registration_set set = {};
        modules::module_registrar registrar(set);
        registrar.register_extension(ecs::describe_component<dial_renamed>());
        return set;
    }

    /// <summary>
    /// The two members of a dial added to a new entity without a value: what a new component starts from.
    /// </summary>
    [[nodiscard]] std::array<f32, 2> new_dial(consumer_fixture &fixture, ecs::component_id component) {
        const core::result<ecs::entity> holder = fixture.world.create_entity();
        REQUIRE(holder.has_value());
        REQUIRE(fixture.world.add_raw(holder.value(), component).has_value());
        const void *stored = fixture.world.get_raw(holder.value(), component, false);
        REQUIRE(stored != nullptr);
        std::array<f32, 2> values = {};
        std::memcpy(values.data(), stored, sizeof(values));
        return values;
    }

    /// <summary>
    /// The name the registry's description gives the first member of the dial.
    /// </summary>
    [[nodiscard]] std::string first_member(const consumer_fixture &fixture, ecs::component_id component) {
        const core::reflect::type_info *described = fixture.registry.info(component).reflection;
        REQUIRE(described != nullptr);
        REQUIRE(described->fields.size() == 2);
        return described->fields[0].name;
    }

    /// <summary>
    /// A scene or prefab asset, loaded through a real asset_manager and the scene loaders, whose one entity holds a
    /// module_label made by label_binary<0>; the module is attached to an ecs_module_consumer whose archive-release
    /// hook calls the asset manager with the given reason, as modules_subsystem wires it (before-U0 W1 S3).
    /// </summary>
    struct cached_label_fixture {
        consumer_fixture fixture = {};
        core::jobs::job_system jobs = {};
        assets::importer_registry importers = {};
        std::unique_ptr<assets::asset_manager> manager = nullptr;
        ecs_module_consumer consumer;
        assets::asset_id id = assets::asset_id(0x5300000000000001ull, 0x4000000000000001ull);
        bool prefab = false;
        bool attached = false;
        bool closed = false;
        ecs::component_id label = {};
        assets::asset_handle handle = {};
        u32 decodeCalls = 0;   // label_binary<0>'s calls during the first decode

        cached_label_fixture(bool isPrefab, assets::component_release_reason reason) :
            consumer(fixture.registry, fixture.world, fixture.scheduler),
            prefab(isPrefab) {
            CONJURE_REQUIRE_OK(scene::register_components(fixture.registry));
            CONJURE_REQUIRE_OK(jobs.start(core::jobs::job_system_desc{}));
            const assets::asset_type_id type = prefab
              ? assets::asset_type_traits<scene::prefab_asset>::id()
              : assets::asset_type_traits<scene::scene_asset>::id();
            assets::asset_manager_desc desc = {};
            desc.jobs = &jobs;
            std::unique_ptr<assets::memory_asset_source> source = std::make_unique<assets::memory_asset_source>();
            source->add(labelled_blob(id, type, prefab));
            desc.source = std::move(source);
            manager = std::make_unique<assets::asset_manager>(std::move(desc));
            CONJURE_REQUIRE_OK(scene::register_asset_types(manager->types(), importers, fixture.registry));

            label_binary<0>::register_into(fixture.set);
            assets::asset_manager *assetManager = manager.get();
            consumer.set_archive_release_hook([assetManager, reason](std::span<const ecs::component_id> components) {
                std::vector<u16> ids = {};
                for (const ecs::component_id component : components) {
                    ids.push_back(component.value);
                }
                static_cast<void>(assetManager->release_component_values(ids, reason));
            });
            CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
            consumer.attach(fixture.id, *fixture.context, fixture.set);
            attached = true;
            label = consumer.components_of(fixture.id).at(0);

            sLabelOpsCalls = {};
            core::result<assets::asset_handle> loaded = manager->load_blocking(id);
            CONJURE_REQUIRE_OK(loaded);
            handle = std::move(loaded).value();
            const ecs::entity_archive &decoded = CONJURE_REQUIRE_NOT_NULL(archive());
            CHECK(decoded.entries()[0].mask.test(label));
            CHECK(sLabelOpsCalls[0] > 0);
            CHECK(sLabelOpsCalls[1] == 0);
            decodeCalls = sLabelOpsCalls[0];
        }

        cached_label_fixture(const cached_label_fixture &) = delete;
        cached_label_fixture &operator=(const cached_label_fixture &) = delete;

        ~cached_label_fixture() {
            close();
        }

        /// <summary>
        /// The asset's published archive; nullptr while nothing is published.
        /// </summary>
        [[nodiscard]] const ecs::entity_archive *archive() const {
            return published_archive(handle, prefab);
        }

        void detach(modules::reload_context *reload) {
            consumer.detach(fixture.id, reload);
            attached = false;
        }

        /// <summary>
        /// Unloads the module if it is attached, then shuts the asset manager and the jobs down.
        /// </summary>
        void close() {
            if (closed) {
                return;
            }
            closed = true;
            if (attached) {
                detach(nullptr);
            }
            handle.reset();
            manager->shutdown();
            manager.reset();
            jobs.stop();
        }
    };
}

TEST_SUITE("engine/module_consumers") {

    TEST_CASE("ecs_module_consumer - attach registers the component and the system, detach removes them") {
        consumer_fixture fixture = {};
        fixture.register_spinner();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        CHECK(consumer.name() == core::string_id("ecs"));
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);

        const std::vector<ecs::component_id> components = consumer.components_of(fixture.id);
        REQUIRE(components.size() == 1);
        CHECK(fixture.registry.find(SPINNER_NAME) == components[0]);
        CHECK(consumer.systems_of(fixture.id).size() == 1);
        CHECK(fixture.scheduler.system_count() == 1);

        // An entity with the module's component counts as a live use.
        const core::result<ecs::entity> entity = fixture.world.create_entity();
        CONJURE_REQUIRE_OK(entity);
        std::array<std::byte, sizeof(spinner)> bytes = {};
        CONJURE_REQUIRE_OK(fixture.world.add_raw(entity.value(), components[0], bytes));
        CHECK(consumer.live_use_count(fixture.id) == 1);
        CONJURE_CHECK_ERROR(
          consumer.can_detach(fixture.id, modules::unload_policy::REFUSE_IF_IN_USE),
          modules::module_error::IN_USE
        );
        CONJURE_CHECK_OK(consumer.can_detach(fixture.id, modules::unload_policy::REMOVE_INSTANCES));

        sSpinnerRuns = 0;
        ecs::frame_info frame = {};
        fixture.scheduler.run_phase(ecs::system_phase::UPDATE, frame);
        CHECK(sSpinnerRuns == 1);

        consumer.detach(fixture.id, nullptr);
        CHECK(fixture.scheduler.system_count() == 0);
        CHECK(fixture.world.instance_count(components[0]) == 0);
        CHECK(consumer.live_use_count(fixture.id) == 0);
        CHECK(consumer.components_of(fixture.id).empty());
    }

    TEST_CASE("ecs_module_consumer - validate rejects a layout conflict and a system without access") {
        consumer_fixture fixture = {};
        CONJURE_REQUIRE_OK(fixture.registry.register_component<spinner>(ecs::component_flags::TRANSIENT));
        fixture.register_spinner(64, 16);
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        CONJURE_CHECK_ERROR(
          consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry),
          modules::module_error::REGISTRATION_CONFLICT
        );

        consumer_fixture noAccess = {};
        {
            modules::module_registrar registrar(noAccess.set);
            ecs::system_extension_desc system = {};
            system.name = "test.module.lazy";
            system.run = &spin;
            registrar.register_extension(system);
        }
        ecs_module_consumer strict(noAccess.registry, noAccess.world, noAccess.scheduler);
        CONJURE_CHECK_ERROR(
          strict.validate(noAccess.id, noAccess.set, noAccess.moduleRegistry),
          modules::module_error::REGISTRATION_CONFLICT
        );
        {
            modules::module_registrar registrar(noAccess.set);
            ecs::system_extension_desc exclusive = {};
            exclusive.name = "test.module.exclusive";
            exclusive.flags = ecs::system_flags::EXCLUSIVE;
            exclusive.run = &spin;
            registrar.register_extension(exclusive);
        }
        noAccess.set.extensions.erase(noAccess.set.extensions.begin());
        CONJURE_CHECK_OK(strict.validate(noAccess.id, noAccess.set, noAccess.moduleRegistry));
    }

    TEST_CASE("regression - code sweep F259 ecs_module_consumer validate refuses a system name its phase holds") {
        // scheduler::add_system answers NAME_CONFLICT for a name its phase already holds. validate() used
        // to accept such a record, and attach() then logged an ERROR and dropped the system; the clash
        // fails the module load now.
        consumer_fixture fixture = {};
        fixture.register_spinner();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);

        // The name in another phase is no clash.
        ecs::system_desc elsewhere = {};
        elsewhere.name = core::string_id("test.module.spin");
        elsewhere.phase = ecs::system_phase::LATE_UPDATE;
        elsewhere.run = [](ecs::system_context &) {};
        CONJURE_REQUIRE_OK(fixture.scheduler.add_system(std::move(elsewhere)));
        CONJURE_CHECK_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));

        // The name in the record's own phase is: nothing of the module is applied.
        ecs::system_desc taken = {};
        taken.name = core::string_id("test.module.spin");
        taken.phase = ecs::system_phase::UPDATE;
        taken.run = [](ecs::system_context &) {};
        const core::result<ecs::system_id> holder = fixture.scheduler.add_system(std::move(taken));
        CONJURE_REQUIRE_OK(holder);
        const core::result<void> refused = consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry);
        REQUIRE_FALSE(refused.has_value());
        CONJURE_CHECK_ERROR(refused, modules::module_error::REGISTRATION_CONFLICT);
        CHECK(refused.get_error().message().find("'test.module.spin'") != std::string::npos);
        CHECK(refused.get_error().message().find("UPDATE") != std::string::npos);
        CHECK(fixture.scheduler.system_count() == 2);
        CHECK_FALSE(fixture.registry.find(SPINNER_NAME).is_valid());

        // Once the holder is gone the same set validates and attaches without an ERROR.
        CONJURE_REQUIRE_OK(fixture.scheduler.remove_system(holder.value()));
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        {
            const log_capture logs = {};
            consumer.attach(fixture.id, *fixture.context, fixture.set);
            CHECK(logs.count(core::log_level::ERR) == 0);
        }
        CHECK(consumer.systems_of(fixture.id).size() == 1);
        CHECK(fixture.scheduler.system_count() == 2);

        // A second module bringing the same system clashes with the first one's.
        consumer_fixture second = {};
        second.register_spinner();
        modules::module_id secondId = {};
        secondId.index = 4;
        secondId.generation = 1;
        CONJURE_CHECK_ERROR(
          consumer.validate(secondId, second.set, fixture.moduleRegistry),
          modules::module_error::REGISTRATION_CONFLICT
        );
        CHECK(consumer.systems_of(secondId).empty());

        // After the first module is detached (an unload, or the first half of a reload) the name is free.
        consumer.detach(fixture.id, nullptr);
        CONJURE_CHECK_OK(consumer.validate(secondId, second.set, fixture.moduleRegistry));
    }

    TEST_CASE("ecs_module_consumer - validate refuses a system a module registers twice in one phase") {
        static const core::string_id WRITES[] = {SPINNER_NAME};
        const auto system_record = [](const char *name, ecs::system_phase phase) {
            ecs::system_extension_desc system = {};
            system.name = name;
            system.phase = phase;
            system.writes = WRITES;
            system.writeCount = 1;
            system.run = &spin;
            return system;
        };

        // The same name in two phases is two systems.
        consumer_fixture twoPhases = {};
        {
            modules::module_registrar registrar(twoPhases.set);
            registrar.register_extension(system_record("test.module.tick", ecs::system_phase::UPDATE));
            registrar.register_extension(system_record("test.module.tick", ecs::system_phase::FIXED_UPDATE));
        }
        ecs_module_consumer lenient(twoPhases.registry, twoPhases.world, twoPhases.scheduler);
        CONJURE_REQUIRE_OK(lenient.validate(twoPhases.id, twoPhases.set, twoPhases.moduleRegistry));
        {
            const log_capture logs = {};
            lenient.attach(twoPhases.id, *twoPhases.context, twoPhases.set);
            CHECK(logs.count(core::log_level::ERR) == 0);
        }
        CHECK(lenient.systems_of(twoPhases.id).size() == 2);
        lenient.detach(twoPhases.id, nullptr);

        // Twice in one phase is refused before anything reaches the scheduler.
        consumer_fixture twice = {};
        {
            modules::module_registrar registrar(twice.set);
            registrar.register_extension(system_record("test.module.tick", ecs::system_phase::UPDATE));
            registrar.register_extension(system_record("test.module.other", ecs::system_phase::UPDATE));
            registrar.register_extension(system_record("test.module.tick", ecs::system_phase::UPDATE));
        }
        ecs_module_consumer strict(twice.registry, twice.world, twice.scheduler);
        const core::result<void> refused = strict.validate(twice.id, twice.set, twice.moduleRegistry);
        REQUIRE_FALSE(refused.has_value());
        CONJURE_CHECK_ERROR(refused, modules::module_error::REGISTRATION_CONFLICT);
        CHECK(refused.get_error().message().find("'test.module.tick' is registered twice") != std::string::npos);
        CHECK(twice.scheduler.system_count() == 0);
    }

    TEST_CASE("ecs_module_consumer - a system added after a module attached cannot take a name the module holds") {
        // validate() compares a module's systems with the ones the scheduler holds when the module loads.
        // The engine adds its own systems at startup step 18, after the modules loaded at startup, so a
        // startup module that uses the name of an engine system is not refused: it keeps the name, and
        // the later add_system is the one that answers NAME_CONFLICT (01_ecs.md D13).
        consumer_fixture fixture = {};
        fixture.register_spinner();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const std::vector<ecs::system_id> moduleSystems = consumer.systems_of(fixture.id);
        REQUIRE(moduleSystems.size() == 1);

        const core::string_id name("test.module.spin");
        u32 lateRuns = 0;
        const auto late_system = [&lateRuns, name](ecs::system_phase phase) {
            ecs::system_desc late = {};
            late.name = name;
            late.phase = phase;
            late.flags = ecs::system_flags::EXCLUSIVE;
            late.run = [&lateRuns](ecs::system_context &) {
                ++lateRuns;
            };
            return late;
        };

        const core::result<ecs::system_id> refused =
          fixture.scheduler.add_system(late_system(ecs::system_phase::UPDATE));
        REQUIRE_FALSE(refused.has_value());
        CONJURE_CHECK_ERROR(refused, ecs::ecs_error::NAME_CONFLICT);
        CHECK(fixture.scheduler.system_count() == 1);
        CHECK(fixture.scheduler.find_system(ecs::system_phase::UPDATE, name) == moduleSystems[0]);

        // The module's system is the one that runs under the name.
        sSpinnerRuns = 0;
        const ecs::frame_info frame = {};
        fixture.scheduler.run_phase(ecs::system_phase::UPDATE, frame);
        CHECK(sSpinnerRuns == 1);
        CHECK(lateRuns == 0);

        // Another phase is free, and so is the module's phase once the module is detached.
        CONJURE_CHECK_OK(fixture.scheduler.add_system(late_system(ecs::system_phase::LATE_UPDATE)));
        consumer.detach(fixture.id, nullptr);
        CONJURE_CHECK_OK(fixture.scheduler.add_system(late_system(ecs::system_phase::UPDATE)));
        fixture.scheduler.run_phase(ecs::system_phase::UPDATE, frame);
        CHECK(sSpinnerRuns == 1);
        CHECK(lateRuns == 1);
    }

    TEST_CASE("ecs_module_consumer - module_of_system and module_holding name the module that added a system") {
        consumer_fixture fixture = {};
        fixture.register_spinner();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const std::vector<ecs::system_id> moduleSystems = consumer.systems_of(fixture.id);
        REQUIRE(moduleSystems.size() == 1);
        const core::string_id spin("test.module.spin");
        CHECK(consumer.module_of_system(moduleSystems[0]) == fixture.id);
        CHECK(consumer.module_holding(ecs::system_phase::UPDATE, spin) == fixture.id);

        // A system no module added, a name the phase does not hold, another phase and the invalid id name nothing.
        ecs::system_desc own = {};
        own.name = core::string_id("test.engine.own");
        own.phase = ecs::system_phase::UPDATE;
        own.flags = ecs::system_flags::EXCLUSIVE;
        own.run = [](ecs::system_context &) {};
        const core::result<ecs::system_id> added = fixture.scheduler.add_system(std::move(own));
        CONJURE_REQUIRE_OK(added);
        CHECK_FALSE(consumer.module_of_system(added.value()).is_valid());
        CHECK_FALSE(consumer.module_holding(ecs::system_phase::UPDATE, core::string_id("test.engine.own")).is_valid());
        CHECK_FALSE(consumer.module_holding(ecs::system_phase::UPDATE, core::string_id("test.nobody")).is_valid());
        CHECK_FALSE(consumer.module_holding(ecs::system_phase::LATE_UPDATE, spin).is_valid());
        CHECK_FALSE(consumer.module_of_system(ecs::system_id{}).is_valid());

        // Once the module is detached its old system id names nothing.
        consumer.detach(fixture.id, nullptr);
        CHECK_FALSE(consumer.module_of_system(moduleSystems[0]).is_valid());
        CHECK_FALSE(consumer.module_holding(ecs::system_phase::UPDATE, spin).is_valid());
    }

    TEST_CASE("regression - code sweep F077 a module system gains a component registered after its attach") {
        // The consumer used to drop a read or write name the registry did not know, silently and for good:
        // the system kept a smaller access set and shared a stage with a writer of the component once the
        // module that owns it had loaded. The name is warned about at attach and the scheduler resolves it
        // when the component is registered.
        static const core::string_id GEAR_NAME = core::string_id::intern("test.optional.gear");
        static const core::string_id WATCH_READS[] = {GEAR_NAME};
        static const core::string_id WATCH_WRITES[] = {SPINNER_NAME};
        static const core::string_id TURN_WRITES[] = {GEAR_NAME};

        consumer_fixture fixture = {};
        {
            modules::module_registrar registrar(fixture.set);
            registrar.register_extension(trivial_component("test.module.spinner"));
            registrar.register_extension(system_naming("test.module.watch", WATCH_READS, WATCH_WRITES));
        }
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        {
            const log_capture logs = {};
            consumer.attach(fixture.id, *fixture.context, fixture.set);
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(logs.contains(core::log_level::WARN, "module 'test.module'"));
            CHECK(logs.contains(core::log_level::WARN, "system 'test.module.watch'"));
            CHECK(logs.contains(core::log_level::WARN, "component 'test.optional.gear' (reads[0])"));
        }
        const std::vector<ecs::system_id> watchSystems = consumer.systems_of(fixture.id);
        REQUIRE(watchSystems.size() == 1);
        const ecs::system_desc *watch = fixture.scheduler.system(watchSystems[0]);
        REQUIRE(watch != nullptr);
        const ecs::component_mask spinnerMask = mask_of(fixture.registry.find(SPINNER_NAME));
        CHECK(watch->reads.none());
        CHECK(watch->writes == spinnerMask);
        CHECK(fixture.scheduler.stages(ecs::system_phase::UPDATE).size() == 1);

        // The optional module loads afterwards: it owns the component and a system that writes it.
        consumer_fixture optional = {};
        modules::module_id optionalId = {};
        optionalId.index = 4;
        optionalId.generation = 1;
        {
            modules::module_registrar registrar(optional.set);
            registrar.register_extension(trivial_component("test.optional.gear"));
            registrar.register_extension(system_naming("test.optional.turn", {}, TURN_WRITES));
        }
        CONJURE_REQUIRE_OK(consumer.validate(optionalId, optional.set, fixture.moduleRegistry));
        {
            const log_capture logs = {};
            consumer.attach(optionalId, *optional.context, optional.set);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        const ecs::component_id gear = fixture.registry.find(GEAR_NAME);
        REQUIRE(gear.is_valid());
        const ecs::component_mask gearMask = mask_of(gear);

        // Its attach finalised the scheduler, which resolved the first module's system again: the reader
        // and the writer of the component are in two stages.
        CHECK(watch->reads == gearMask);
        CHECK(watch->writes == spinnerMask);
        const std::vector<ecs::system_id> turnSystems = consumer.systems_of(optionalId);
        REQUIRE(turnSystems.size() == 1);
        const std::span<const ecs::stage_info> stages = fixture.scheduler.stages(ecs::system_phase::UPDATE);
        REQUIRE(stages.size() == 2);
        CHECK(stages[0].systems == std::vector<ecs::system_id>{watchSystems[0]});
        CHECK(stages[1].systems == std::vector<ecs::system_id>{turnSystems[0]});
        sSpinnerRuns = 0;
        const ecs::frame_info frame = {};
        fixture.scheduler.run_phase(ecs::system_phase::UPDATE, frame);
        CHECK(sSpinnerRuns == 2);

        // The component stays registered when its module unloads (ids are never reused), so the access
        // stays as well.
        consumer.detach(optionalId, nullptr);
        CHECK(watch->reads == gearMask);
        CHECK(fixture.scheduler.stages(ecs::system_phase::UPDATE).size() == 1);
        consumer.detach(fixture.id, nullptr);
        CHECK(fixture.scheduler.system_count() == 0);
    }

    TEST_CASE("ecs_module_consumer - attach warns once for each component name that is not registered") {
        static const core::string_id MISSING_READ = core::string_id::intern("test.missing.read");
        // Constant-initialised and never interned, as a module's table usually is: the name prints as its hash.
        static constexpr core::string_id MISSING_WRITE{"test.missing.write.never_interned"};
        static const core::string_id TYPO_READS[] = {SPINNER_NAME, MISSING_READ};
        static const core::string_id TYPO_WRITES[] = {MISSING_WRITE};
        static const core::string_id BLIND_READS[] = {MISSING_READ};

        consumer_fixture fixture = {};
        {
            modules::module_registrar registrar(fixture.set);
            registrar.register_extension(trivial_component("test.module.spinner"));
            registrar.register_extension(system_naming("test.module.typo", TYPO_READS, TYPO_WRITES));
            registrar.register_extension(system_naming("test.module.blind", BLIND_READS, {}));
        }
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);

        // An unknown name is no reason to refuse the module, even when a system knows none of its names.
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        {
            const log_capture logs = {};
            consumer.attach(fixture.id, *fixture.context, fixture.set);
            CHECK(logs.count(core::log_level::WARN) == 3);
            CHECK(logs.contains(
              core::log_level::WARN,
              "system 'test.module.typo' names component 'test.missing.read' (reads[1])"
            ));
            CHECK(logs.contains(core::log_level::WARN, "system 'test.module.typo' names component '#"));
            CHECK(logs.contains(core::log_level::WARN, "(writes[0]), which is not registered"));
            CHECK(logs.contains(
              core::log_level::WARN,
              "system 'test.module.blind' names component 'test.missing.read' (reads[0])"
            ));
            CHECK_FALSE(logs.contains(core::log_level::WARN, "'test.module.spinner'"));
        }

        // Both systems are registered and run; each holds the access of the names that resolved.
        const std::vector<ecs::system_id> systems = consumer.systems_of(fixture.id);
        REQUIRE(systems.size() == 2);
        const ecs::system_desc *typo = fixture.scheduler.system(systems[0]);
        const ecs::system_desc *blind = fixture.scheduler.system(systems[1]);
        REQUIRE(typo != nullptr);
        REQUIRE(blind != nullptr);
        const ecs::component_mask spinnerMask = mask_of(fixture.registry.find(SPINNER_NAME));
        CHECK(typo->reads == spinnerMask);
        CHECK(typo->writes.none());
        CHECK(blind->reads.none());
        CHECK(blind->writes.none());
        sSpinnerRuns = 0;
        const ecs::frame_info frame = {};
        fixture.scheduler.run_phase(ecs::system_phase::UPDATE, frame);
        CHECK(sSpinnerRuns == 2);

        // A name nothing ever registers stays out, and the warning is not repeated when the registry grows.
        {
            const log_capture logs = {};
            CONJURE_REQUIRE_OK(fixture.registry.register_described(trivial_component("test.module.unrelated")));
            CONJURE_REQUIRE_OK(fixture.scheduler.finalise());
            fixture.scheduler.run_phase(ecs::system_phase::UPDATE, frame);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        CHECK(typo->reads == spinnerMask);
        CHECK(typo->writes.none());
        CHECK(blind->reads.none());

        // A reload adds the systems again and says it again; a set whose names all resolve is quiet.
        consumer.detach(fixture.id, nullptr);
        {
            const log_capture logs = {};
            consumer.attach(fixture.id, *fixture.context, fixture.set);
            CHECK(logs.count(core::log_level::WARN) == 3);
        }
        consumer.detach(fixture.id, nullptr);
        consumer_fixture clean = {};
        clean.register_spinner();
        ecs_module_consumer quiet(clean.registry, clean.world, clean.scheduler);
        CONJURE_REQUIRE_OK(quiet.validate(clean.id, clean.set, clean.moduleRegistry));
        {
            const log_capture logs = {};
            quiet.attach(clean.id, *clean.context, clean.set);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        quiet.detach(clean.id, nullptr);
    }

    TEST_CASE("ecs_module_consumer - a reload keeps trivial columns in place and stores the snapshot") {
        consumer_fixture fixture = {};
        fixture.register_spinner();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id component = consumer.components_of(fixture.id)[0];
        const core::result<ecs::entity> entity = fixture.world.create_entity();
        CONJURE_REQUIRE_OK(entity);
        std::array<std::byte, sizeof(spinner)> bytes = {};
        CONJURE_REQUIRE_OK(fixture.world.add_raw(entity.value(), component, bytes));

        modules::reload_context snapshot = {};
        consumer.detach(fixture.id, &snapshot);
        CHECK(snapshot.size() == 1);
        CHECK(fixture.world.instance_count(component) == 1);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        consumer.restore(fixture.id, snapshot);
        CHECK(consumer.components_of(fixture.id)[0] == component);
        CHECK(consumer.live_use_count(fixture.id) == 1);
        consumer.detach(fixture.id, nullptr);
    }

    TEST_CASE("regression - code sweep F073 a reload the host refuses from onActivated leaves the component values "
              "on the entities") {
        // The descriptor and the consumer outlive the manager, whose destructor unloads the module.
        modules::static_module_desc desc = {};
        desc.identifier = "test.dial_module";
        desc.manifestJson = R"({"schema": 1, "name": "test.dial_module", "version": "1.0.0", "engine": "*"})";
        desc.entry = &modules::detail::entry_thunk<&dial_entry>;
        consumer_fixture fixture = {};
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        log_capture logs = {};
        logs.allow_errors();   // the refused reload is an ERROR line of the module manager
        core::event_bus events = {};
        modules::module_manager_desc managerDesc = {};
        managerDesc.host = modules::module_host_kind::TEST;
        managerDesc.allowSharedLibraries = false;
        modules::module_manager manager(managerDesc, events);
        manager.add_consumer(consumer);
        const core::result<modules::module_id> added = manager.add_static_module(desc);
        CONJURE_REQUIRE_OK(added);
        sDialRefusedBy = nullptr;
        CONJURE_REQUIRE_OK(manager.load(added.value()));
        const ecs::component_id component = consumer.components_of(added.value()).at(0);
        const core::result<ecs::entity> holder = fixture.world.create_entity();
        CONJURE_REQUIRE_OK(holder);
        const dial placed = {.speed = 5.0f, .scale = 6.0f};
        CONJURE_REQUIRE_OK(fixture.world.add_raw(holder.value(), component, std::as_bytes(std::span(&placed, 1))));

        // The game maker rebuilds the module with an onActivated the host refuses.
        sDialRefusedBy = &manager;
        const core::result<void> refused = manager.reload(added.value(), modules::reload_scope::FULL);
        sDialRefusedBy = nullptr;
        CONJURE_CHECK_ERROR(refused, modules::module_error::ENTRY_FAILED);
        CHECK(manager.registry().state(added.value()) == modules::module_state::FAILED);
        CHECK(fixture.world.instance_count(component) == 1);

        // The repaired module loads: the entity still holds what was placed.
        CONJURE_REQUIRE_OK(manager.load(added.value()));
        REQUIRE(fixture.world.has_raw(holder.value(), component));
        const dial *kept = static_cast<const dial *>(fixture.world.get_raw(holder.value(), component, false));
        CHECK(CONJURE_REQUIRE_NOT_NULL(kept).speed == 5.0f);
        CHECK(kept->scale == 6.0f);
    }

    TEST_CASE("regression - code sweep A14-3 a reloaded module's non-trivial component runs the new binary's ops") {
        consumer_fixture fixture = {};
        label_binary<0>::register_into(fixture.set);
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id label = consumer.components_of(fixture.id).at(0);
        sLabelOpsCalls = {};
        const core::result<ecs::entity> holder = fixture.world.create_entity();
        CONJURE_REQUIRE_OK(holder);
        CONJURE_REQUIRE_OK(fixture.world.add_raw(holder.value(), label));
        CHECK(sLabelOpsCalls[0] == 1);

        // A FULL reload: detach strips the instance with the old code, which then leaves the type.
        modules::reload_context snapshot = {};
        CONJURE_REQUIRE_OK(consumer.can_detach(fixture.id, modules::unload_policy::REMOVE_INSTANCES));
        consumer.detach(fixture.id, &snapshot);
        CHECK(fixture.world.instance_count(label) == 0);
        CHECK_FALSE(fixture.registry.is_available(label));
        CHECK(consumer.live_use_count(fixture.id) == 0);
        const u32 oldBinaryCalls = sLabelOpsCalls[0];

        // The rebuilt binary attaches: the same id, the new binary's ops for every later value.
        fixture.set = {};
        label_binary<1>::register_into(fixture.set);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        consumer.restore(fixture.id, snapshot);
        CHECK(consumer.components_of(fixture.id).at(0) == label);
        CHECK(fixture.registry.is_available(label));
        CONJURE_REQUIRE_OK(fixture.world.add_raw(holder.value(), label));
        const module_label copied = {.text = "copied"};
        const core::result<ecs::entity> copy = fixture.world.create_entity();
        CONJURE_REQUIRE_OK(copy);
        CONJURE_REQUIRE_OK(fixture.world.add_raw(copy.value(), label, bytes_of(copied)));
        CHECK(sLabelOpsCalls[0] == oldBinaryCalls);
        CHECK(sLabelOpsCalls[1] >= 2);
        const module_label *read = static_cast<const module_label *>(fixture.world.get_raw(copy.value(), label, false));
        CHECK(CONJURE_REQUIRE_NOT_NULL(read).text == "copied");
        consumer.detach(fixture.id, nullptr);
        CHECK(sLabelOpsCalls[0] == oldBinaryCalls);
    }

    TEST_CASE("regression - code sweep A14-3 an unloaded module's component makes no instance until code is supplied") {
        consumer_fixture fixture = {};
        label_binary<0>::register_into(fixture.set);
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id label = consumer.components_of(fixture.id).at(0);
        consumer.detach(fixture.id, nullptr);
        sLabelOpsCalls = {};

        // A plain unload: the type keeps its id and name, but nothing may make a value of it.
        CHECK(fixture.registry.find(core::string_id("test.module.label")) == label);
        CHECK_FALSE(fixture.registry.is_available(label));
        const core::result<ecs::entity> target = fixture.world.create_entity();
        CONJURE_REQUIRE_OK(target);
        CONJURE_CHECK_ERROR(fixture.world.add_raw(target.value(), label), ecs::ecs_error::UNKNOWN_COMPONENT);
        CONJURE_CHECK_ERROR(fixture.world.create_entity(mask_of(label)), ecs::ecs_error::UNKNOWN_COMPONENT);
        CHECK(sLabelOpsCalls[0] == 0);

        // Another module that registers the type supplies its code.
        consumer_fixture other = {};
        modules::module_id otherId = {};
        otherId.index = 4;
        otherId.generation = 1;
        modules::module_context otherContext(
          otherId,
          modules::module_host_kind::TEST,
          modules::host_engine_version(),
          other.manifest,
          std::filesystem::path("C:/modules/other"),
          other.services
        );
        label_binary<1>::register_into(other.set);
        consumer.attach(otherId, otherContext, other.set);
        CHECK(fixture.registry.is_available(label));
        CONJURE_REQUIRE_OK(fixture.world.add_raw(target.value(), label));
        CHECK(sLabelOpsCalls[0] == 0);
        CHECK(sLabelOpsCalls[1] == 1);
        consumer.detach(otherId, nullptr);
    }

    TEST_CASE("regression - code sweep F008 a reloaded module's component takes the rebuilt binary's values") {
        consumer_fixture fixture = {};
        fixture.set = dial_set();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id component = consumer.components_of(fixture.id).at(0);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{1.0f, 2.0f});
        CHECK(first_member(fixture, component) == "speed");
        // A value that lives across the reloads: its column stays in place.
        const core::result<ecs::entity> kept = fixture.world.create_entity();
        CONJURE_REQUIRE_OK(kept);
        const std::array<f32, 2> keptValues = {7.0f, 8.0f};
        CONJURE_REQUIRE_OK(fixture.world.add_raw(kept.value(), component, std::as_bytes(std::span(keptValues))));
        const u32 before = fixture.world.instance_count(component);

        // The module is rebuilt with other initialisers and a renamed member, and hot reloaded.
        const log_capture logs = {};
        modules::reload_context snapshot = {};
        CONJURE_REQUIRE_OK(consumer.can_detach(fixture.id, modules::unload_policy::REMOVE_INSTANCES));
        consumer.detach(fixture.id, &snapshot);
        CHECK(fixture.world.instance_count(component) == before);
        fixture.set = rebuilt_dial_set();
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        consumer.restore(fixture.id, snapshot);
        CHECK(consumer.components_of(fixture.id).at(0) == component);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{3.0f, 4.0f});
        CHECK(first_member(fixture, component) == "pace");
        std::array<f32, 2> stored = {};
        std::memcpy(stored.data(), fixture.world.get_raw(kept.value(), component, false), sizeof(stored));
        CHECK(stored == keptValues);

        // A second reload, back to the first build: the type is still this module's to supply.
        modules::reload_context second = {};
        consumer.detach(fixture.id, &second);
        fixture.set = dial_set();
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        consumer.restore(fixture.id, second);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{1.0f, 2.0f});
        CHECK(first_member(fixture, component) == "speed");
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
        consumer.detach(fixture.id, nullptr);
    }

    TEST_CASE("regression - code sweep F008 a module loaded again after an unload brings its own starting values") {
        consumer_fixture fixture = {};
        fixture.set = dial_set();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id component = consumer.components_of(fixture.id).at(0);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{1.0f, 2.0f});

        const log_capture logs = {};
        consumer.detach(fixture.id, nullptr);
        CHECK(fixture.world.instance_count(component) == 0);
        fixture.set = rebuilt_dial_set();
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        CHECK(consumer.components_of(fixture.id).at(0) == component);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{3.0f, 4.0f});
        CHECK(first_member(fixture, component) == "pace");
        CHECK(logs.count(core::log_level::WARN) == 0);
        consumer.detach(fixture.id, nullptr);
    }

    TEST_CASE("regression - code sweep F008 a shared component takes the values of the module that stays loaded") {
        consumer_fixture fixture = {};
        fixture.set = dial_set();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id component = consumer.components_of(fixture.id).at(0);

        consumer_fixture other = {};
        modules::module_id otherId = {};
        otherId.index = 4;
        otherId.generation = 1;
        modules::module_context otherContext(
          otherId,
          modules::module_host_kind::TEST,
          modules::host_engine_version(),
          other.manifest,
          std::filesystem::path("C:/modules/other"),
          other.services
        );
        other.set = rebuilt_dial_set();
        {
            // Two loaded modules that disagree: the first one's values stand, and the difference is said.
            const log_capture logs = {};
            consumer.attach(otherId, otherContext, other.set);
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
        CHECK(consumer.components_of(otherId).at(0) == component);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{1.0f, 2.0f});

        // The first module unloads: the type is now the other module's, with its values and its description.
        consumer.detach(fixture.id, nullptr);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{3.0f, 4.0f});
        CHECK(first_member(fixture, component) == "pace");

        // It comes back while the other is loaded, and is again the one that registered the name second.
        {
            const log_capture logs = {};
            consumer.attach(fixture.id, *fixture.context, fixture.set);
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{3.0f, 4.0f});
        consumer.detach(otherId, nullptr);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{1.0f, 2.0f});
        consumer.detach(fixture.id, nullptr);
    }

    TEST_CASE("ecs_module_consumer - a component taken over while the registry is busy takes its values later") {
        consumer_fixture fixture = {};
        fixture.set = dial_set();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id component = consumer.components_of(fixture.id).at(0);
        consumer.detach(fixture.id, nullptr);

        // A reader on another thread: the registry refuses to swap the type's description.
        std::atomic<bool> opened = false;
        core::jobs::dedicated_thread reader("registry reader", [&](std::stop_token stop) {
            const ecs::registry_read_scope reading(fixture.registry);
            opened.store(true, std::memory_order_release);
            while (!stop.stop_requested()) {
                std::this_thread::yield();
            }
        });
        while (!opened.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        fixture.set = rebuilt_dial_set();
        {
            // One WARN from the consumer, which names the module and the remedy, and the registry's own.
            const log_capture logs = {};
            consumer.attach(fixture.id, *fixture.context, fixture.set);
            CHECK(logs.count(core::log_level::WARN) == 2);
            CHECK(logs.count(core::log_level::ERR) == 0);
        }
        reader.request_stop();
        reader.join();
        CHECK(consumer.components_of(fixture.id).at(0) == component);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{1.0f, 2.0f});

        // The module's next reload finds the registry quiet.
        modules::reload_context snapshot = {};
        consumer.detach(fixture.id, &snapshot);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        consumer.restore(fixture.id, snapshot);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{3.0f, 4.0f});
        CHECK(first_member(fixture, component) == "pace");
        consumer.detach(fixture.id, nullptr);
    }

    TEST_CASE("ecs_module_consumer - a reload keeps a component off, and a module that drops the switch turns it on") {
        const auto set_of = [](bool switchable) {
            modules::module_registration_set set = {};
            modules::module_registrar registrar(set);
            registrar.register_extension(ecs::describe_component<dial>(
              switchable ? ecs::component_flags::SWITCHABLE : ecs::component_flags::NONE
            ));
            return set;
        };
        consumer_fixture fixture = {};
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        const auto reload = [&](bool switchable) {
            modules::reload_context snapshot = {};
            CONJURE_REQUIRE_OK(consumer.can_detach(fixture.id, modules::unload_policy::REMOVE_INSTANCES));
            consumer.detach(fixture.id, &snapshot);
            fixture.set = set_of(switchable);
            CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
            consumer.attach(fixture.id, *fixture.context, fixture.set);
            consumer.restore(fixture.id, snapshot);
        };
        fixture.set = set_of(true);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id component = consumer.components_of(fixture.id).at(0);
        const core::result<ecs::entity> holder = fixture.world.create_entity();
        CONJURE_REQUIRE_OK(holder);
        const std::array<f32, 2> values = {7.0f, 8.0f};
        CONJURE_REQUIRE_OK(fixture.world.add_raw(holder.value(), component, std::as_bytes(std::span(values))));
        CONJURE_REQUIRE_OK(fixture.world.set_component_enabled(holder.value(), component, false));

        // The same module again: off stays off.
        reload(true);
        CHECK(fixture.world.has_raw(holder.value(), component));
        CHECK_FALSE(fixture.world.is_component_enabled(holder.value(), component));

        // Rebuilt without the flag: nothing stays off that nobody can switch on.
        reload(false);
        CHECK(fixture.world.is_component_enabled(holder.value(), component));
        std::array<f32, 2> stored = {};
        std::memcpy(stored.data(), fixture.world.get_raw(holder.value(), component, false), sizeof(stored));
        CHECK(stored == values);
        CONJURE_CHECK_ERROR(
          fixture.world.set_component_enabled(holder.value(), component, false),
          ecs::ecs_error::COMPONENT_NOT_SWITCHABLE
        );

        // And with it again, on the live instance.
        reload(true);
        CONJURE_REQUIRE_OK(fixture.world.set_component_enabled(holder.value(), component, false));
        CHECK_FALSE(fixture.world.is_component_enabled(holder.value(), component));

        // An unload takes the component and its switch.
        CONJURE_REQUIRE_OK(consumer.can_detach(fixture.id, modules::unload_policy::REMOVE_INSTANCES));
        consumer.detach(fixture.id, nullptr);
        CHECK(fixture.world.mask_of(holder.value()).none());
        CONJURE_CHECK_OK(fixture.world.validate());
    }

    TEST_CASE("ecs_module_consumer - a refused reload names the component and the first conflicting field") {
        consumer_fixture fixture = {};
        fixture.set = dial_set();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id component = consumer.components_of(fixture.id).at(0);
        modules::reload_context snapshot = {};
        consumer.detach(fixture.id, &snapshot);

        log_capture logs = {};
        logs.allow_errors();
        fixture.set = renamed_dial_set();
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        consumer.restore(fixture.id, snapshot);
        const auto errors = logs.messages(core::log_level::ERR);
        CHECK(std::ranges::any_of(errors, [](const std::string &message) {
            return message.find("component 'test.module.dial'") != std::string::npos &&
              message.find("field 'speed'") != std::string::npos && message.find("'pace'") != std::string::npos;
        }));
        CHECK(logs.contains(core::log_level::WARN, "restart the engine"));
        CHECK(consumer.components_of(fixture.id).empty());
        CHECK(first_member(fixture, component) == "speed");
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{1.0f, 2.0f});
        consumer.detach(fixture.id, nullptr);
    }

    TEST_CASE("ecs_module_consumer - a different reflection name does not hide the component in a conflict") {
        (void) dial_set();
        log_capture logs = {};
        logs.allow_errors();
        CHECK(ecs::describe_component<aliased_dial>().reflection == nullptr);
        const auto errors = logs.messages(core::log_level::ERR);
        CHECK(std::ranges::any_of(errors, [](const std::string &message) {
            return message.find("component 'test.module.control'") != std::string::npos &&
              message.find("field 'scale'") != std::string::npos && message.find("'factor'") != std::string::npos;
        }));
    }

    TEST_CASE("ecs_module_consumer - a module rebuilt with a renamed member keeps its old component until a restart") {
        // What a real rebuilt module does, which rebuilt_dial_set() does not: its describe_component finds the
        // name taken by the first build's description, so its record has none. This pins what happens today.
        // The component stays as the first build made it, the module does not get it, and a second reload
        // ends the same way: only a restart of the engine empties the reflection registry.
        consumer_fixture fixture = {};
        fixture.set = dial_set();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id component = consumer.components_of(fixture.id).at(0);
        const core::result<ecs::entity> kept = fixture.world.create_entity();
        CONJURE_REQUIRE_OK(kept);
        CONJURE_REQUIRE_OK(fixture.world.add_raw(kept.value(), component));
        const u32 before = fixture.world.instance_count(component);

        log_capture logs = {};
        logs.allow_errors();
        for (u32 reload = 0; reload < 2; ++reload) {
            CAPTURE(reload);
            modules::reload_context snapshot = {};
            consumer.detach(fixture.id, &snapshot);
            fixture.set = renamed_dial_set();
            REQUIRE(modules::extensions_of<ecs::component_type_desc>(fixture.set).size() == 1);
            CHECK(modules::extensions_of<ecs::component_type_desc>(fixture.set)[0]->reflection == nullptr);
            CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
            consumer.attach(fixture.id, *fixture.context, fixture.set);
            consumer.restore(fixture.id, snapshot);

            CHECK(consumer.components_of(fixture.id).empty());
            CHECK(new_dial(fixture, component) == std::array<f32, 2>{1.0f, 2.0f});
            CHECK(first_member(fixture, component) == "speed");
        }
        // The advice fits the cause: a reload is offered only when the registry was busy.
        CHECK(logs.contains(core::log_level::WARN, "restart the engine"));
        CHECK_FALSE(logs.contains("reload the module to apply"));
        CHECK(logs.count(core::log_level::ERR) > 0);
        // The module does not own the type, so its unload leaves the instances.
        consumer.detach(fixture.id, nullptr);
        CHECK(fixture.world.instance_count(component) == before + 2);
    }

    TEST_CASE("ecs_module_consumer - an engine component a module registers too keeps the engine's values") {
        consumer_fixture fixture = {};
        const core::result<ecs::component_id> engineOwn = fixture.registry.register_component<dial>();
        CONJURE_REQUIRE_OK(engineOwn);
        const ecs::component_id component = engineOwn.value();
        fixture.set = rebuilt_dial_set();
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        CONJURE_REQUIRE_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        CHECK(consumer.components_of(fixture.id).at(0) == component);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{1.0f, 2.0f});

        // Reloaded and loaded again, the module never becomes the type's supplier.
        modules::reload_context snapshot = {};
        consumer.detach(fixture.id, &snapshot);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        consumer.restore(fixture.id, snapshot);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{1.0f, 2.0f});
        consumer.detach(fixture.id, nullptr);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        CHECK(new_dial(fixture, component) == std::array<f32, 2>{1.0f, 2.0f});
        CHECK(first_member(fixture, component) == "speed");
        consumer.detach(fixture.id, nullptr);
    }

    TEST_CASE("regression - before-U0 W1 S3 a FULL reload destroys a cached archive's module values with the old "
              "binary and decodes them again with the new one") {
        // A scene or prefab asset decoded with a module component keeps values that module's binary made. Before
        // the binary closes, detach has the payload drop them, by the old binary's code; once the rebuilt binary
        // attached, the asset decodes again and its values are the new binary's.
        bool prefab = false;
        SUBCASE("a cached prefab") {
            prefab = true;
        }
        SUBCASE("a cached scene") {
            prefab = false;
        }
        log_capture logs = {};
        cached_label_fixture cached(prefab, assets::component_release_reason::MODULE_CHANGE);
        const ecs::component_id label = cached.label;

        // The FULL reload's detach: the archived value is destroyed by the old binary (one destruct), and the asset
        // goes back to its blob, with one WARN.
        modules::reload_context snapshot = {};
        CONJURE_REQUIRE_OK(cached.consumer.can_detach(cached.fixture.id, modules::unload_policy::REMOVE_INSTANCES));
        cached.detach(&snapshot);
        CHECK(sLabelOpsCalls[0] == cached.decodeCalls + 1);
        CHECK(cached.manager->state_of(cached.id) == assets::asset_state::RELOADING);
        const ecs::entity_archive &stripped = CONJURE_REQUIRE_NOT_NULL(cached.archive());
        CHECK_FALSE(stripped.entries()[0].mask.test(label));
        CHECK(stripped.entity_count() == 1);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "decodes again"));
        const u32 oldBinaryCalls = sLabelOpsCalls[0];

        // The rebuilt binary attaches; the next update decodes the asset with its code.
        cached.fixture.set = {};
        label_binary<1>::register_into(cached.fixture.set);
        CONJURE_REQUIRE_OK(
          cached.consumer.validate(cached.fixture.id, cached.fixture.set, cached.fixture.moduleRegistry)
        );
        cached.consumer.attach(cached.fixture.id, *cached.fixture.context, cached.fixture.set);
        cached.attached = true;
        cached.consumer.restore(cached.fixture.id, snapshot);
        cached.manager->flush();
        CHECK(cached.manager->state_of(cached.id) == assets::asset_state::LOADED);
        const ecs::entity_archive &redecoded = CONJURE_REQUIRE_NOT_NULL(cached.archive());
        REQUIRE(redecoded.entries()[0].mask.test(label));
        const std::span<const std::byte> bytes = redecoded.component_bytes(0, label);
        REQUIRE(bytes.size() == sizeof(module_label));
        const module_label *value = reinterpret_cast<const module_label *>(bytes.data());
        CHECK(CONJURE_REQUIRE_NOT_NULL(value).text == "from the file");
        CHECK(sLabelOpsCalls[1] > 0);

        // Whatever happens to the asset from here on, the old binary's code is never called again.
        cached.close();
        CHECK(sLabelOpsCalls[0] == oldBinaryCalls);
    }

    TEST_CASE("regression - before-U0 W1 S3 an unload destroys a cached archive's module values and the asset keeps "
              "the data unresolved, while at shutdown nothing decodes again or warns") {
        bool prefab = false;
        bool shutdown = false;
        SUBCASE("a cached prefab, unloaded") {
            prefab = true;
        }
        SUBCASE("a cached scene, unloaded") {
            prefab = false;
        }
        SUBCASE("a cached prefab, at shutdown") {
            prefab = true;
            shutdown = true;
        }
        SUBCASE("a cached scene, at shutdown") {
            prefab = false;
            shutdown = true;
        }
        CAPTURE(prefab);
        CAPTURE(shutdown);
        log_capture logs = {};
        cached_label_fixture cached(
          prefab,
          shutdown ? assets::component_release_reason::SHUTDOWN : assets::component_release_reason::MODULE_CHANGE
        );
        const ecs::component_id label = cached.label;

        // A plain unload: no rebuilt binary follows. The archived value is destroyed by the binary's own code.
        cached.detach(nullptr);
        CHECK(sLabelOpsCalls[0] == cached.decodeCalls + 1);
        const ecs::entity_archive &stripped = CONJURE_REQUIRE_NOT_NULL(cached.archive());
        CHECK_FALSE(stripped.entries()[0].mask.test(label));
        if (shutdown) {
            CHECK(cached.manager->state_of(cached.id) == assets::asset_state::LOADED);
            CHECK(logs.count(core::log_level::WARN) == 0);
        } else {
            CHECK(cached.manager->state_of(cached.id) == assets::asset_state::RELOADING);
            CHECK(logs.count(core::log_level::WARN) == 1);
            // Decoded again with the type unavailable, the label is kept as unresolved data, not a failure.
            cached.manager->flush();
            CHECK(cached.manager->state_of(cached.id) == assets::asset_state::LOADED);
            const ecs::entity_archive &kept = CONJURE_REQUIRE_NOT_NULL(cached.archive());
            CHECK_FALSE(kept.entries()[0].mask.test(label));
            const std::span<const std::byte> bytes = kept.component_bytes(0, ecs::component_id{0});
            REQUIRE(bytes.size() == sizeof(ecs::unresolved_components));
            const ecs::unresolved_components *unresolved =
              reinterpret_cast<const ecs::unresolved_components *>(bytes.data());
            REQUIRE(CONJURE_REQUIRE_NOT_NULL(unresolved).entries.size() == 1);
            CHECK(unresolved->entries[0].name == "test.module.label");
        }
        CHECK(logs.count(core::log_level::ERR) == 0);

        // No binary's code runs on the asset again.
        cached.close();
        CHECK(sLabelOpsCalls[0] == cached.decodeCalls + 1);
        CHECK(sLabelOpsCalls[1] == 0);
    }

    TEST_CASE("ecs_module_consumer - an unload hands a shared component's code to the module still loaded") {
        consumer_fixture fixture = {};
        label_binary<0>::register_into(fixture.set);
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id label = consumer.components_of(fixture.id).at(0);

        consumer_fixture other = {};
        modules::module_id otherId = {};
        otherId.index = 4;
        otherId.generation = 1;
        modules::module_context otherContext(
          otherId,
          modules::module_host_kind::TEST,
          modules::host_engine_version(),
          other.manifest,
          std::filesystem::path("C:/modules/other"),
          other.services
        );
        label_binary<1>::register_into(other.set);
        consumer.attach(otherId, otherContext, other.set);
        CHECK(consumer.components_of(otherId).at(0) == label);
        sLabelOpsCalls = {};

        // The first module supplied the code; when it unloads, the module that registered the type too does.
        consumer.detach(fixture.id, nullptr);
        CHECK(fixture.registry.is_available(label));
        const core::result<ecs::entity> target = fixture.world.create_entity();
        CONJURE_REQUIRE_OK(target);
        CONJURE_REQUIRE_OK(fixture.world.add_raw(target.value(), label));
        CHECK(sLabelOpsCalls[0] == 0);
        CHECK(sLabelOpsCalls[1] == 1);

        // The last one takes the code out.
        consumer.detach(otherId, nullptr);
        CHECK_FALSE(fixture.registry.is_available(label));
        CHECK(consumer.live_use_count(otherId) == 0);
    }

    TEST_CASE("ecs_module_consumer - a busy registry blocks the unload of a module that supplies component code") {
        consumer_fixture fixture = {};
        label_binary<0>::register_into(fixture.set);
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id label = consumer.components_of(fixture.id).at(0);

        std::atomic<bool> opened = false;
        core::jobs::dedicated_thread reader("registry reader", [&](std::stop_token stop) {
            const ecs::registry_read_scope reading(fixture.registry);
            opened.store(true, std::memory_order_release);
            while (!stop.stop_requested()) {
                std::this_thread::yield();
            }
        });
        while (!opened.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        CONJURE_CHECK_ERROR(
          consumer.can_detach(fixture.id, modules::unload_policy::REMOVE_INSTANCES),
          modules::module_error::UNLOAD_BLOCKED
        );
        CONJURE_CHECK_ERROR(
          consumer.can_detach(fixture.id, modules::unload_policy::REFUSE_IF_IN_USE),
          modules::module_error::UNLOAD_BLOCKED
        );
        reader.request_stop();
        reader.join();
        CONJURE_CHECK_OK(consumer.can_detach(fixture.id, modules::unload_policy::REMOVE_INSTANCES));

        // A module with only trivial, hook-less components supplies no code and is never blocked.
        consumer_fixture trivial = {};
        trivial.register_spinner();
        ecs_module_consumer plain(trivial.registry, trivial.world, trivial.scheduler);
        plain.attach(trivial.id, *trivial.context, trivial.set);
        CONJURE_CHECK_OK(plain.can_detach(trivial.id, modules::unload_policy::REMOVE_INSTANCES));
        plain.detach(trivial.id, nullptr);
        consumer.detach(fixture.id, nullptr);
        CHECK_FALSE(fixture.registry.is_available(label));
    }

    TEST_CASE("regression - code sweep A14-3 component code the registry keeps holds the module's binary") {
        // An instance in a second world (which the consumer does not strip) keeps detach_ops from taking the
        // code out: the record stays and live_use_count keeps the module counted, so the manager keeps the
        // binary resident instead of closing it under the type.
        consumer_fixture fixture = {};
        label_binary<0>::register_into(fixture.set);
        ecs_module_consumer consumer(fixture.registry, fixture.world, fixture.scheduler);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const ecs::component_id label = consumer.components_of(fixture.id).at(0);
        {
            ecs::world preview(fixture.registry);
            const core::result<ecs::entity> held = preview.create_entity(mask_of(label));
            CONJURE_REQUIRE_OK(held);

            log_capture logs = {};
            logs.allow_errors();
            consumer.detach(fixture.id, nullptr);
            CHECK(logs.count(core::log_level::ERR) == 1);
            CHECK(fixture.registry.is_available(label));
            CHECK(consumer.live_use_count(fixture.id) == 1);
            CHECK(consumer.components_of(fixture.id).empty());
            consumer.detach(fixture.id, nullptr);
            CHECK(consumer.live_use_count(fixture.id) == 1);
        }
    }

    TEST_CASE("module_content_file_system - routes by module name and lists the roots") {
        module_content_file_system content = {};
        std::shared_ptr<core::vfs::memory_file_system> alpha = std::make_shared<core::vfs::memory_file_system>();
        CONJURE_REQUIRE_OK(alpha->write_text_file("textures/a.txt", "A"));
        CONJURE_REQUIRE_OK(content.add_root("alpha", alpha));
        CONJURE_CHECK_ERROR(content.add_root("alpha", alpha), core::error_code::ALREADY_EXISTS);
        CONJURE_CHECK_ERROR(content.add_root("bad/name", alpha), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(content.add_root("", alpha), core::error_code::INVALID_ARGUMENT);

        const core::result<std::string> text = content.read_text_file("alpha/textures/a.txt");
        CONJURE_REQUIRE_OK(text);
        CHECK(text.value() == "A");
        CHECK(content.exists("alpha/textures/a.txt"));
        CHECK_FALSE(content.exists("beta/textures/a.txt"));
        CONJURE_CHECK_ERROR(content.read_file("beta/x"), core::error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(content.read_file(""), core::error_code::INVALID_ARGUMENT);
        CHECK(content.roots() == std::vector<std::string>{"alpha"});
        CHECK_FALSE(content.is_read_only());

        std::vector<std::string> listed = {};
        const core::vfs::enumerate_callback collect = [&listed](std::string_view path, const core::vfs::file_stat &) {
            listed.emplace_back(path);
        };
        CONJURE_REQUIRE_OK(content.enumerate("", core::vfs::enumerate_flags::RECURSIVE, collect));
        CHECK(std::find(listed.begin(), listed.end(), "alpha") != listed.end());
        CHECK(std::find(listed.begin(), listed.end(), "alpha/textures/a.txt") != listed.end());

        CONJURE_REQUIRE_OK(content.remove_root("alpha"));
        CONJURE_CHECK_ERROR(content.remove_root("alpha"), core::error_code::NOT_FOUND);
        CHECK(content.roots().empty());
    }

    TEST_CASE("module_content_file_system - listing the root skips a module whose folder is gone") {
        const temp_directory directory("module_content_gone");
        CONJURE_REQUIRE_OK(directory.write_text("kept/a.bytes", "a"));
        CONJURE_REQUIRE_OK(directory.write_text("removed/b.bytes", "b"));
        module_content_file_system content = {};
        for (const std::string_view name : {"kept", "removed"}) {
            CONJURE_REQUIRE_OK(
              content.add_root(name, std::make_shared<core::vfs::native_file_system>(directory.path() / name, true))
            );
        }
        std::error_code error = {};
        std::filesystem::remove_all(directory.path() / "removed", error);
        REQUIRE_FALSE(error);

        std::vector<std::string> listed = {};
        const core::vfs::enumerate_callback collect = [&listed](std::string_view path, const core::vfs::file_stat &) {
            listed.emplace_back(path);
        };
        CONJURE_REQUIRE_OK(content.enumerate("", core::vfs::enumerate_flags::RECURSIVE, collect));
        std::sort(listed.begin(), listed.end());
        CHECK(listed == std::vector<std::string>{"kept", "kept/a.bytes"});

        const core::result<std::vector<std::byte>> unknown = content.read_file("beta/x.bytes");
        CONJURE_CHECK_ERROR(unknown, core::error_code::NOT_FOUND);
        CHECK(unknown.get_error().message().find("load it through the asset manager") != std::string::npos);
    }

    TEST_CASE("modules - the content of a module loaded at startup is an asset of the project") {
        log_capture logs = {};
        const temp_directory directory("module_content_assets");
        const project loaded = engine_test::write_project(directory.path() / "project", "content");
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/modules/pack_a/module.json",
          R"({"schema": 1, "name": "pack_a", "version": "1.0.0", "kind": "plugin", "engine": "*",
          "content": ["content"]})"
        ));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/pack_a/content/maps/level.bytes", "level one"));
        assets::asset_id first = {};
        // The second start reads the .meta file the first one wrote, so a reference to the asset holds.
        for (u32 start = 0; start < 2; ++start) {
            CAPTURE(start);
            application app(module_content_app(loaded));
            CONJURE_REQUIRE_OK(app.initialise());
            const assets::asset_database *database = app.context().assetDatabase;
            REQUIRE(database != nullptr);
            const std::optional<assets::asset_id> id = database->find_by_path("modules://pack_a/maps/level.bytes");
            REQUIRE(id.has_value());
            CHECK(database->find(*id)->status == assets::asset_record_status::OK);
            CHECK(std::filesystem::is_regular_file(
              directory.path() / "project/modules/pack_a/content/maps/level.bytes.meta"
            ));
            if (start == 0) {
                first = *id;
            }
            CHECK(*id == first);
            REQUIRE(app.context().assets != nullptr);
            {
                const assets::asset_handle handle = app.context().assets->load(*id);
                app.context().assets->flush();
                CHECK(handle.state() == assets::asset_state::LOADED);
            }
            app.shutdown();
        }
    }

    TEST_CASE("regression - F034 a game module whose content is the assets folder adds no asset twice") {
        log_capture logs = {};
        const temp_directory directory("module_content_is_assets");
        const project loaded = engine_test::write_project(directory.path() / "project", "content");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/level.bytes", "level one"));
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/module.json",
          R"({"schema": 1, "name": "game_module", "version": "1.0.0", "kind": "game", "engine": "*",
          "content": ["assets"]})"
        ));
        application app(module_content_app(loaded));
        CONJURE_REQUIRE_OK(app.initialise());
        const assets::asset_database *database = app.context().assetDatabase;
        REQUIRE(database != nullptr);
        CHECK(app.context().modules->registry().find(core::string_id("game_module")).is_valid());
        CHECK(database->find_by_path("assets://level.bytes").has_value());
        for (const assets::asset_record &record : database->records()) {
            const std::optional<std::string> path = database->asset_path_of(record.id);
            REQUIRE(path.has_value());
            CAPTURE(*path);
            CHECK(record.status != assets::asset_record_status::DUPLICATE_UUID);
            CHECK_FALSE(path->starts_with("modules://"));
        }
        app.shutdown();
    }

    TEST_CASE("assets_module_consumer - validate rejects records without factories or with known names") {
        assets::asset_type_registry types = {};
        assets::importer_registry importers = {};
        consumer_fixture fixture = {};
        assets_module_consumer consumer(types, importers, nullptr);
        CHECK(consumer.name() == core::string_id("assets"));
        CONJURE_CHECK_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        {
            modules::module_registrar registrar(fixture.set);
            assets::importer_extension_desc importer = {};
            importer.id = "test.importer";
            registrar.register_extension(importer);
        }
        CONJURE_CHECK_ERROR(
          consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry),
          modules::module_error::REGISTRATION_CONFLICT
        );
        fixture.set.extensions.clear();
        {
            modules::module_registrar registrar(fixture.set);
            assets::asset_type_extension_desc type = {};
            type.name = "";
            registrar.register_extension(type);
        }
        CONJURE_CHECK_ERROR(
          consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry),
          modules::module_error::REGISTRATION_CONFLICT
        );
        CONJURE_CHECK_OK(consumer.can_detach(fixture.id, modules::unload_policy::REFUSE_IF_IN_USE));
        CHECK(consumer.live_use_count(fixture.id) == 0);
    }

    TEST_CASE("assets_module_consumer - attach mounts the module content and detach unmounts it") {
        log_capture logs = {};
        assets::asset_type_registry types = {};
        assets::importer_registry importers = {};
        consumer_fixture fixture = {};
        assets_module_consumer consumer(types, importers, nullptr);
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        CHECK(consumer.content().roots() == std::vector<std::string>{"test.module"});
        consumer.detach(fixture.id, nullptr);
        CHECK(consumer.content().roots().empty());
    }

    TEST_CASE("scripting_module_consumer - records manifest and registrar assemblies and joins managed reloads") {
        consumer_fixture fixture = {};
        {
            modules::module_registrar registrar(fixture.set);
            registrar.register_managed_assembly("managed/Extra.dll");
            registrar.register_managed_assembly("managed/Game.dll");
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        scripting_module_consumer consumer(nullptr);
#else
        scripting_module_consumer consumer = {};
#endif
        CHECK(consumer.name() == core::string_id("scripting"));
        CHECK(consumer.participates_in_managed_reload());
        CONJURE_CHECK_OK(consumer.validate(fixture.id, fixture.set, fixture.moduleRegistry));
        consumer.attach(fixture.id, *fixture.context, fixture.set);
        const std::vector<std::filesystem::path> assemblies = consumer.assemblies_of(fixture.id);
        REQUIRE(assemblies.size() == 2);
        CHECK(assemblies[0] == std::filesystem::path("C:/modules/test") / "managed/Game.dll");
        CHECK(assemblies[1] == std::filesystem::path("C:/modules/test") / "managed/Extra.dll");
        CHECK(consumer.live_use_count(fixture.id) == 0);
        modules::reload_context reload = {};
        consumer.detach(fixture.id, &reload);
        CHECK(consumer.assemblies_of(fixture.id).empty());
        CHECK(consumer.managed_reload_count() == 0);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("scripting_module_consumer - a managed reload skips a runtime cleared with set_runtime(nullptr)") {
        log_capture logs = {};
        scripting::script_runtime runtime(scripting::create_script_host(scripting::script_backend::NULL_HOST));
        scripting::script_runtime_config config = {};
        config.host.backend = scripting::script_backend::NULL_HOST;
        CONJURE_REQUIRE_OK(runtime.initialise(config));
        CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
        REQUIRE(runtime.is_assembly_loaded());

        // Control: a consumer that keeps the runtime reloads the game assembly once.
        consumer_fixture kept = {};
        scripting_module_consumer keeping(&runtime);
        keeping.attach(kept.id, *kept.context, kept.set);
        modules::reload_context keptReload = {};
        keeping.detach(kept.id, &keptReload);
        CHECK(keeping.managed_reload_count() == 1);

        // The editor's check refuses a file that is not the current build: the scripts stay, and a WARN says why.
        CHECK(logs.count(core::log_level::WARN) == 0);
        runtime.set_load_check([](const std::filesystem::path &) -> core::result<void> {
            return core::make_error(core::error_code::INVALID_STATE, "the build is outdated");
        });
        consumer_fixture refused = {};
        scripting_module_consumer refusing(&runtime);
        refusing.attach(refused.id, *refused.context, refused.set);
        modules::reload_context refusedReload = {};
        refusing.detach(refused.id, &refusedReload);
        CHECK(runtime.is_assembly_loaded());
        CHECK(logs.contains(
          core::log_level::WARN,
          "the scripts were not loaded again after a native module changed: the build is outdated"
        ));

        // The scripting subsystem clears the pointer before it destroys the runtime (disable or shutdown).
        consumer_fixture cleared = {};
        scripting_module_consumer clearing(&runtime);
        clearing.set_runtime(nullptr);
        clearing.attach(cleared.id, *cleared.context, cleared.set);
        modules::reload_context clearedReload = {};
        clearing.detach(cleared.id, &clearedReload);
        CHECK(clearing.managed_reload_count() == 0);
        runtime.shutdown();
    }
#endif
}
