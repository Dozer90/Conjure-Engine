#include "conjure/testing/doctest.h"

#include "conjure/testing/child_process.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/spin.h"
#include "conjure/testing/temp_directory.h"
#include "engine_test_support.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_cooker.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_pack.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/assets_error.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/core/event_bus.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/log.h"
#include "conjure/core/math/glm_types.h"
#include "conjure/core/process.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/exit_code.h"
#include "conjure/modules/module_error.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_manifest.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "engine/scripting_request.h"
#include "modules/shadow_copy.h"

#if !CONJURE_DISTRIBUTION && defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_assets.h"
    #include "engine/engine_services.h"
    #include "engine/subsystems/assets_subsystem.h"
#endif

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/collision_mesh_asset.h"
    #include "conjure/physics/components.h"
    #include "conjure/physics/physics_world.h"
#endif
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/gltf_importer.h"
    #include "conjure/renderer/model_asset.h"
    #include "conjure/renderer/renderer.h"
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// The headless application (docs/design/06_engine_loop.md 7, 10 "test_application_headless", D8): null
// backends everywhere, run() with a frame budget, the context pointers, the null-device render path, a project
// booted from a temp directory with its startup scene, the engine content only a project's asset database mounts,
// and the editor's module cache below the project (one locked folder per module manager, docs/design/07_modules.md
// D9). Also what a build without the scripting module says when a configuration asks it for scripts (D12).

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    /// <summary>
    /// A layer that answers close requests (layer::on_close_request) with 'keepOpen' and counts them, as an editor
    /// that asks about unsaved changes first does.
    /// </summary>
    class close_keeper_layer final : public layer {
        private:
            u32 mRequests = 0;

        public:
            bool keepOpen = true;

        public:
            close_keeper_layer() :
                layer("close-keeper") {}
            ~close_keeper_layer() override = default;

        public:
            [[nodiscard]] bool on_close_request(engine_context &context) override {
                CONJURE_UNUSED(context);
                ++mRequests;
                return keepOpen;
            }

            [[nodiscard]] u32 requests() const noexcept {
                return mRequests;
            }
    };

    /// <summary>
    /// Writes "scenes/start.scene.json" (two named entities under one root) into an assets directory, using a
    /// stand-alone application as the authoring registry.
    /// </summary>
    void author_start_scene(const std::filesystem::path &assetsDirectory) {
        application authoring(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(authoring.initialise());
        scene::scene &draft = authoring.context().scenes->active();
        draft.set_name("start");
        const core::result<ecs::entity> root = draft.create_entity(core::string_id("root"));
        CONJURE_REQUIRE_OK(root);
        CONJURE_REQUIRE_OK(draft.create_entity(core::string_id("child"), root.value()));
        core::vfs::native_file_system files(assetsDirectory, false);
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene_file(draft, files, "scenes/start.scene.json"));
        authoring.shutdown();
    }

    void write_text(const std::filesystem::path &path, std::string_view text) {
        std::error_code ignored = {};
        std::filesystem::create_directories(path.parent_path(), ignored);
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        REQUIRE(stream.is_open());
        stream << text;
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    /// <summary>
    /// Writes "scenes/start.scene.json" holding one dynamic sphere body of the given radius.
    /// </summary>
    void author_sphere_scene(const std::filesystem::path &assetsDirectory, f32 radius) {
        application authoring(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(authoring.initialise());
        scene::scene &draft = authoring.context().scenes->active();
        draft.set_name("start");
        const core::result<ecs::entity> ball = draft.create_entity(core::string_id("ball"));
        CONJURE_REQUIRE_OK(ball);
        ecs::world &world = *authoring.context().world;
        CONJURE_REQUIRE_OK(world.add<physics::rigid_body>(ball.value(), physics::rigid_body{}));
        physics::sphere_collider collider = {};
        collider.radius = radius;
        CONJURE_REQUIRE_OK(world.add<physics::sphere_collider>(ball.value(), collider));
        core::vfs::native_file_system files(assetsDirectory, false);
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene_file(draft, files, "scenes/start.scene.json"));
        authoring.shutdown();
    }
#endif

    /// <summary>
    /// The descriptor of a project boot: the project's settings applied over the inline configuration.
    /// </summary>
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS && defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // One triangle with an embedded buffer: three u16 indices, then three POSITION vectors.
    constexpr std::string_view TRIANGLE_GLTF = R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0, "name": "triangle"}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 1}, "indices": 0}]}],
  "buffers": [{
    "uri": "data:application/octet-stream;base64,AAABAAIAAAAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAACAPwAAAAA=",
    "byteLength": 44
  }],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 6, "target": 34963},
    {"buffer": 0, "byteOffset": 8, "byteLength": 36, "target": 34962}
  ],
  "accessors": [
    {"bufferView": 0, "componentType": 5123, "count": 3, "type": "SCALAR", "max": [2], "min": [0]},
    {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3", "max": [1, 1, 0], "min": [0, 0, 0]}
  ]
})";

    constexpr std::string_view WEDGE_OBJ = "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\nf 1 3 2\nf 1 2 4\nf 1 4 3\nf 2 3 4\n";
#endif

    [[nodiscard]] application_desc project_desc(project loaded, u64 maxFrames) {
        engine_config config = engine_test::inline_config();
        config.projectPath = loaded.root_directory();
        config.maxFrames = maxFrames;
        loaded.apply_to(config);
        application_desc desc = engine_test::make_desc(config);
        desc.project = std::move(loaded);
        return desc;
    }

    /// <summary>
    /// The assets of write_nested_project(): the startup scene uses the shelf, and the shelf the lamp.
    /// </summary>
    constexpr std::string_view NESTED_SCENE = "8f0a2c1e-0000-4000-8000-000000000001";
    constexpr std::string_view SHELF_PREFAB = "8f0a2c1e-0000-4000-8000-000000000002";
    constexpr std::string_view LAMP_PREFAB = "8f0a2c1e-0000-4000-8000-000000000003";

    [[nodiscard]] assets::asset_id id_from(std::string_view text) {
        const std::optional<assets::asset_id> parsed = assets::asset_id::parse(text);
        REQUIRE(parsed.has_value());
        return *parsed;
    }

    /// <summary>
    /// A project as it is after a clone: committed metas and no cache. Its startup scene has an instance of a
    /// prefab that has an instance of another one; "data/readme.bytes" and "data/z.bytes" are used by nothing.
    /// </summary>
    [[nodiscard]] project write_nested_project(const std::filesystem::path &directory) {
        project loaded = engine_test::write_project(directory, "nested", "scenes/start.scene.json");
        const std::filesystem::path root = loaded.assets_directory();
        const auto entity_with = [](std::string_view guid, std::string_view used) {
            const std::string instance =
              used.empty() ? "" : std::format(R"(,"conjure.scene.prefab_instance":{{"prefab":"{}"}})", used);
            return std::format(
              R"({{"entities":[{{"components":{{"conjure.scene.guid":{{"value":"{}"}},)"
              R"("conjure.scene.name":{{"value":"thing"}}{}}}}}]}})",
              guid,
              instance
            );
        };
        const auto write_meta = [&root](std::string_view path, std::string_view id, std::string_view importer) {
            assets::asset_meta meta = {};
            meta.id = id_from(id);
            meta.importerId = std::string(importer);
            meta.importerVersion = 1;
            write_text(root / assets::meta_path_of(path), assets::serialize_asset_meta(meta));
        };
        write_text(
          root / "scenes" / "start.scene.json",
          std::format(
            R"({{"format":"conjure.scene","version":1,"name":"start","settings":{{}},"roots":["{0}"],"archive":{1}}})",
            "8f0a2c1e-0000-4000-8000-0000000000a1",
            entity_with("8f0a2c1e-0000-4000-8000-0000000000a1", SHELF_PREFAB)
          )
        );
        write_meta("scenes/start.scene.json", NESTED_SCENE, scene::SCENE_IMPORTER_ID);
        write_text(
          root / "prefabs" / "shelf.prefab.json",
          std::format(
            R"({{"format":"conjure.prefab","version":1,"name":"shelf","archive":{}}})",
            entity_with("8f0a2c1e-0000-4000-8000-0000000000a2", LAMP_PREFAB)
          )
        );
        write_meta("prefabs/shelf.prefab.json", SHELF_PREFAB, scene::PREFAB_IMPORTER_ID);
        write_text(
          root / "prefabs" / "lamp.prefab.json",
          std::format(
            R"({{"format":"conjure.prefab","version":1,"name":"lamp","archive":{}}})",
            entity_with("8f0a2c1e-0000-4000-8000-0000000000a3", "")
          )
        );
        write_meta("prefabs/lamp.prefab.json", LAMP_PREFAB, scene::PREFAB_IMPORTER_ID);
        write_text(root / "data" / "readme.bytes", "read me");
        write_text(root / "data" / "z.bytes", "the last one, by its size");
        return loaded;
    }

    /// <summary>
    /// project_desc for a host that imports what the startup scene does not need after its window is open.
    /// </summary>
    [[nodiscard]] application_desc deferring_desc(project loaded) {
        application_desc desc = project_desc(std::move(loaded), 0);
        desc.config.assets.deferStartupImports = true;
        desc.config.logLevel = core::log_level::INFO;   // the start says there how much it imported
        return desc;
    }

    /// <summary>
    /// project_desc for an EDITOR host, which shadow-copies module binaries below the project's module cache.
    /// </summary>
    [[nodiscard]] application_desc editor_project_desc(project loaded) {
        application_desc desc = project_desc(std::move(loaded), 0);
        desc.config.editor = true;
        return desc;
    }

    /// <summary>
    /// The shared shadow-copy root an editor host uses for a project (07 D9).
    /// </summary>
    [[nodiscard]] std::filesystem::path module_cache_root(const project &loaded) {
        return loaded.root_directory() / ".conjure" / "module_cache";
    }

    /// <summary>
    /// True when something exists at 'path'; false when it does not or cannot be checked.
    /// </summary>
    [[nodiscard]] bool path_exists(const std::filesystem::path &path) {
        std::error_code ignored = {};
        return std::filesystem::exists(path, ignored);
    }

    /// <summary>
    /// The names of the entries directly inside 'directory', sorted; empty when it is missing or unreadable.
    /// </summary>
    [[nodiscard]] std::vector<std::string> entry_names(const std::filesystem::path &directory) {
        std::vector<std::string> names = {};
        std::error_code failure = {};
        std::filesystem::directory_iterator walker(directory, failure);
        const std::filesystem::directory_iterator end = {};
        while (!failure && walker != end) {
            names.push_back(walker->path().filename().generic_string());
            walker.increment(failure);
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    /// <summary>
    /// True for the name of an instance folder a module manager of this process makes. The name pattern is the
    /// modules library's own (modules/shadow_copy.h), which tests/modules pins on its own, so this suite cannot
    /// drift from it.
    /// </summary>
    [[nodiscard]] bool is_own_instance_name(std::string_view name) {
        return modules::detail::shadow_instance_pid(name) == std::optional<u32>(core::current_process_id());
    }

    constexpr std::string_view SHADOW_PROBE_NAME = "shadow_probe";
    constexpr std::string_view SHADOW_PROBE_MANIFEST =
      R"({"schema": 1, "name": "shadow_probe", "version": "1.0.0", "engine": "*", "binary": "shadow_probe"})";

    /// <summary>
    /// Where the host looks for shadow_probe's binary in the project 'directory' holds: the path
    /// modules::module_binary_path derives for this host (shadow_probe.dll, libshadow_probe.so or
    /// libshadow_probe.dylib below modules/shadow_probe).
    /// </summary>
    [[nodiscard]] std::filesystem::path shadow_probe_binary(const temp_directory &directory) {
        const core::result<modules::module_manifest> manifest = modules::parse_module_manifest(SHADOW_PROBE_MANIFEST);
        CONJURE_REQUIRE_OK(manifest);
        return modules::module_binary_path(
          manifest.value(),
          directory.path() / "modules" / SHADOW_PROBE_NAME,
          modules::host_binary_triplet()
        );
    }

    /// <summary>
    /// Writes a project whose search path "modules" holds one optional native plugin, shadow_probe, whose
    /// binary (at shadow_probe_binary()) is a file that is not a library. An editor boot copies it below the
    /// module cache, which makes the manager's instance folder, and then fails to load the copy: the optional
    /// module stays FAILED with BINARY_LOAD_FAILED and the instance folder stays until the manager goes.
    /// </summary>
    [[nodiscard]] project write_native_probe_project(const temp_directory &directory, std::string_view name) {
        project loaded =
          engine_test::write_project(directory.path(), name, {}, R"("modules": { "search_paths": ["modules"] })");
        CONJURE_REQUIRE_OK(
          directory.write_text(std::format("modules/{}/module.json", SHADOW_PROBE_NAME), SHADOW_PROBE_MANIFEST)
        );
        const std::string relativeBinary =
          shadow_probe_binary(directory).lexically_relative(directory.path()).generic_string();
        CONJURE_REQUIRE_OK(directory.write_text(relativeBinary, "this is not a shared library"));
        return loaded;
    }
}

TEST_SUITE("engine/application_headless") {

    TEST_CASE(
      "application_headless - construction creates no subsystem and initialise / shutdown leave the object reusable"
    ) {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CHECK(app.subsystems().empty());
        CHECK(app.state() == application_state::CREATED);
        for (u32 cycle = 0; cycle < 2; ++cycle) {
            CONJURE_REQUIRE_OK(app.initialise());
            CONJURE_REQUIRE_OK(app.step_frame());
            app.shutdown();
            CHECK(app.state() == application_state::STOPPED);
        }
    }

    TEST_CASE("application_headless - run with maxFrames 10 returns OK after ten frames") {
        engine_config config = engine_test::inline_config();
        config.maxFrames = 10;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.run() == static_cast<int>(exit_code::OK));
        CHECK(app.time().frameIndex == 10);
        CHECK(app.state() == application_state::STOPPED);
        CHECK(app.stats().total_committed() == 10);
    }

    TEST_CASE("application_headless - ten step_frame calls equal run with ten frames") {
        engine_config config = engine_test::inline_config();
        config.maxFrames = 10;
        application stepped(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(stepped.initialise());
        for (u32 frame = 0; frame < 10; ++frame) {
            CONJURE_REQUIRE_OK(stepped.step_frame());
        }
        const engine_time steppedTime = stepped.time();
        CHECK(stepped.is_quit_requested());
        stepped.shutdown();

        application ran(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(ran.initialise());
        CHECK(ran.run() == 0);
        CHECK(ran.time() == steppedTime);
    }

    TEST_CASE("application_headless - a close request from the null window ends run with OK") {
        engine_config config = engine_test::inline_config();
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        platform::null_backend *window = app.context().window->as_null();
        REQUIRE(window != nullptr);
        window->simulate_close();
        CHECK(app.run() == static_cast<int>(exit_code::OK));
        CHECK(app.time().frameIndex == 1);
    }

    TEST_CASE("application_headless - a layer that keeps the window open on a close request stops the quit") {
        std::vector<std::string> log = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        // The probe sits below the keeper: a close the keeper handles never reaches its on_event.
        app.layers().push_layer(std::make_unique<engine_test::probe_layer>("below", log));
        close_keeper_layer *keeper = static_cast<close_keeper_layer *>(
          app.layers().push_layer(std::make_unique<close_keeper_layer>())
        );
        CONJURE_REQUIRE_OK(app.initialise());
        platform::null_backend *window = app.context().window->as_null();
        REQUIRE(window != nullptr);

        window->simulate_close();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(keeper->requests() == 1);
        CHECK_FALSE(app.is_quit_requested());
        CHECK_FALSE(window->should_close());
        CHECK(std::find(log.begin(), log.end(), "below.event") == log.end());
        // The next frame asks nothing: the request was withdrawn.
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(keeper->requests() == 1);
        CHECK_FALSE(app.is_quit_requested());

        // A close from code (no close_event) is asked about the same way.
        window->request_close();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(keeper->requests() == 2);
        CHECK_FALSE(app.is_quit_requested());
        CHECK_FALSE(window->should_close());

        // Once the layer lets it go, the close quits with OK as before and the event reaches the layers.
        keeper->keepOpen = false;
        window->simulate_close();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(keeper->requests() == 3);
        CHECK(app.is_quit_requested());
        CHECK(app.current_exit_code() == exit_code::OK);
        CHECK(window->should_close());
        CHECK(std::find(log.begin(), log.end(), "below.event") != log.end());
        app.shutdown();
    }

    TEST_CASE("application_headless - context pointers are null for disabled modules and stable across frames") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        const engine_context &context = app.context();
        CHECK(context.window != nullptr);
        CHECK(context.input != nullptr);
        CHECK(context.device == nullptr);
        CHECK(context.renderer == nullptr);
        CHECK(context.scripting == nullptr);
        CHECK(context.assets != nullptr);
        CHECK(context.assetDatabase != nullptr);
        CHECK(context.components != nullptr);
        CHECK(context.world != nullptr);
        CHECK(context.scheduler != nullptr);
        CHECK(context.scenes != nullptr);
        CHECK(context.modules != nullptr);
        CHECK(context.jobs != nullptr);
        CHECK(context.frameMemory != nullptr);
        CHECK(context.filesystem != nullptr);
        CHECK(context.checks != nullptr);
        CHECK(context.stats == &app.stats());
        CHECK(context.project == nullptr);
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        CHECK(context.audio != nullptr);
#else
        CHECK(context.audio == nullptr);
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        CHECK(context.physics != nullptr);
#else
        CHECK(context.physics == nullptr);
#endif
        const engine_context snapshot = context;
        for (u32 frame = 0; frame < 5; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(context.world == snapshot.world);
            CHECK(context.assets == snapshot.assets);
            CHECK(context.scenes == snapshot.scenes);
            CHECK(context.modules == snapshot.modules);
            CHECK(context.audio == snapshot.audio);
            CHECK(context.physics == snapshot.physics);
        }
        app.shutdown();
        CHECK(app.context().world == nullptr);
        CHECK(app.context().jobs == nullptr);
        CHECK(app.context().app == &app);
    }

    TEST_CASE("application_headless - disabling audio and physics leaves their pointers null") {
        engine_config config = engine_test::inline_config();
        config.audio.enabled = false;
        config.physics.enabled = false;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.context().audio == nullptr);
        CHECK(app.context().physics == nullptr);
        CONJURE_REQUIRE_OK(app.step_frame());
        app.shutdown();
    }

    TEST_CASE("application_headless - the virtual file system mounts project and engine schemes") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        core::vfs::file_system &files = *app.context().filesystem;
        CHECK(files.exists("project://assets"));
        CHECK_FALSE(files.exists("cooked://content.cpak"));
        CONJURE_CHECK_OK(files.write_text_file("project://scratch.txt", "hello"));
        const core::result<std::string> text = files.read_text_file("project://scratch.txt");
        CONJURE_REQUIRE_OK(text);
        CHECK(text.value() == "hello");
        app.shutdown();
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("application_headless - rendering on the null device runs extraction and render_frame") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().renderer != nullptr);
        REQUIRE(app.context().device != nullptr);
        for (u32 frame = 0; frame < 3; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        CHECK(app.context().renderer->frame_count() == 3);
        CHECK(app.stats().latest().submitMilliseconds >= 0.0f);
        app.shutdown();
        CHECK(app.context().renderer == nullptr);
        CHECK(app.context().device == nullptr);
    }
#endif

    TEST_CASE("application_headless - a project boots, scans its assets and loads the startup scene") {
        log_capture logs = {};
        temp_directory directory("engine_project_boot");
        project loaded = engine_test::write_project(directory.path(), "boot", "scenes/start.scene.json");
        author_start_scene(loaded.assets_directory());

        application app(project_desc(std::move(loaded), 5));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().project != nullptr);
        CHECK(app.context().project->description().name == "boot");
        CHECK(app.context().assets->find("assets://scenes/start.scene.json").has_value());
        CHECK(app.context().scenes->loaded_scenes().size() == 1);
        CHECK(app.context().world->entity_count() == 2);
        CHECK(app.context().filesystem->exists("assets://scenes/start.scene.json"));
        CHECK(app.run() == 0);
        CHECK(app.time().frameIndex == 5);
    }

    TEST_CASE("regression - #366 a headless load remembers same-size cache damage across a restart") {
        temp_directory directory("headless_corrupt");
        const project loaded = engine_test::write_project(directory.path(), "cache");
        constexpr std::string_view DATA = "the river";
        write_text(loaded.assets_directory() / "level.bytes", DATA);
        assets::asset_id id = {};
        const auto damage = [&](const assets::asset_database &database) {
            const auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
            const std::string path = cache.blob_path(id);
            auto bytes = cache.vfs().read_file(path);
            CONJURE_REQUIRE_OK(bytes);
            REQUIRE_FALSE(bytes->empty());
            bytes->back() ^= std::byte{1};
            CONJURE_REQUIRE_OK(cache.vfs().write_file(path, *bytes));
            CONJURE_REQUIRE_OK(cache.read_header(id));
            CONJURE_CHECK_ERROR(cache.read(id), assets::assets_error::CACHE_CORRUPT);
        };
        const auto failLoad = [&](application &app, bool queued) {
            auto &manager = CONJURE_REQUIRE_NOT_NULL(app.context().assets);
            log_capture logs = {};
            if (queued) {
                const auto held = manager.load(id);
                manager.flush();
                CHECK(held.state() == assets::asset_state::FAILED);
            }
            CONJURE_CHECK_ERROR(manager.load_blocking(id), assets::assets_error::CACHE_CORRUPT);
            CONJURE_CHECK_ERROR(manager.load_blocking(id), assets::assets_error::CACHE_CORRUPT);
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(logs.contains(core::log_level::WARN, id.to_string()));
            CHECK(logs.count(core::log_level::ERR) == 0);
        };
        bool queued = false;
        bool deferred = false;
        bool damagedAgain = false;
        SUBCASE("blocking load and shutdown before an update") {}
        SUBCASE("queued load and a deferred import at the next start") {
            queued = true;
            deferred = true;
        }
        SUBCASE("fresh damage after a repair waits for the following start") {
            damagedAgain = true;
        }
        {
            const auto desc = project_desc(loaded, 0);
            REQUIRE_FALSE(desc.config.assets.hotReload);
            application app(desc);
            CONJURE_REQUIRE_OK(app.initialise());
            auto &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
            const auto found = database.find_by_path("assets://level.bytes");
            REQUIRE(found.has_value());
            id = *found;
            CHECK_FALSE(database.is_stale(id));
            damage(database);
            failLoad(app, queued);
            CHECK(database.is_stale(id));
            app.shutdown();
        }
        {
            application app(deferred ? deferring_desc(loaded) : project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            auto &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
            CHECK(database.find_by_path("assets://level.bytes") == id);
            CHECK(database.is_import_deferred(id) == deferred);
            if (damagedAgain) {
                CONJURE_REQUIRE_OK(CONJURE_REQUIRE_NOT_NULL(database.cache()).read(id));
                damage(database);
                failLoad(app, false);
                app.context().assets->flush();
                CHECK(database.is_stale(id));
                CONJURE_CHECK_ERROR(database.cache()->read(id), assets::assets_error::CACHE_CORRUPT);
            } else {
                const auto handle = app.context().assets->load_blocking(id);
                CONJURE_REQUIRE_OK(handle);
                const auto &asset = CONJURE_REQUIRE_NOT_NULL(handle->get<assets::binary_asset>());
                CHECK(std::ranges::equal(asset.bytes, std::as_bytes(std::span(DATA))));
                CHECK_FALSE(database.is_stale(id));
            }
        }
        if (damagedAgain) {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            auto &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
            CONJURE_REQUIRE_OK(app.context().assets->load_blocking(id));
            CHECK_FALSE(database.is_stale(id));
        }
    }

    TEST_CASE("regression - code sweep F732 a start can import the startup scene first and leave the rest for later") {
        log_capture logs = {};
        temp_directory directory("engine_deferred_imports");
        application app(deferring_desc(write_nested_project(directory.path())));
        CONJURE_REQUIRE_OK(app.initialise());
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().assets);

        // The scene is open, and what it uses is imported down to the prefab inside its prefab.
        CHECK(app.context().scenes->loaded_scenes().size() == 1);
        for (const std::string_view used : {NESTED_SCENE, SHELF_PREFAB, LAMP_PREFAB}) {
            CAPTURE(used);
            REQUIRE(database.find(id_from(used)).has_value());
            CHECK_FALSE(database.is_stale(id_from(used)));
        }
        const std::optional<assets::asset_id> readme = database.find_by_path("assets://data/readme.bytes");
        const std::optional<assets::asset_id> last = database.find_by_path("assets://data/z.bytes");
        REQUIRE(readme.has_value());
        REQUIRE(last.has_value());
        CHECK(database.is_import_deferred(*readme));
        CHECK(database.is_import_deferred(*last));

        // The engine imports neither by itself: the host does, between its frames.
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(database.is_import_deferred(*readme));
        CHECK(database.is_import_deferred(*last));

        // Whatever loads an asset before its turn gets it.
        const core::result<assets::asset_handle> loaded = manager.load_blocking(*last);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(loaded.value().state() == assets::asset_state::LOADED);
        CHECK_FALSE(database.is_import_deferred(*last));
        CHECK(database.is_import_deferred(*readme));

        // The rest includes the engine's own content, which every project has.
        while (database.deferred_imports().remaining > 0) {
            CONJURE_REQUIRE_OK(database.import_deferred({}, *app.context().jobs));
        }
        CHECK(database.stale_ids().empty());
    }

    TEST_CASE("application_headless - closing with imports still deferred leaves them to the next start") {
        log_capture logs = {};
        temp_directory directory("engine_deferred_close");
        const project loaded = write_nested_project(directory.path());
        {
            application first(deferring_desc(loaded));
            CONJURE_REQUIRE_OK(first.initialise());
            CHECK(logs.contains(core::log_level::INFO, ", 3 imported at startup"));   // the scene and two prefabs
            first.shutdown();
        }
        application second(deferring_desc(loaded));
        CONJURE_REQUIRE_OK(second.initialise());
        CHECK(logs.contains(core::log_level::INFO, ", 0 imported at startup"));   // they were saved
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(second.context().assetDatabase);
        const std::optional<assets::asset_id> readme = database.find_by_path("assets://data/readme.bytes");
        REQUIRE(readme.has_value());
        CHECK(database.is_import_deferred(*readme));
        second.shutdown();
    }

    TEST_CASE("application_headless - a start that does not defer imports everything before it is done") {
        log_capture logs = {};
        temp_directory directory("engine_undeferred_imports");
        application app(project_desc(write_nested_project(directory.path()), 0));
        CONJURE_REQUIRE_OK(app.initialise());
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
        CHECK(database.stale_ids().empty());
        CHECK(database.deferred_imports().total == 0);
    }

#if !CONJURE_DISTRIBUTION   // a Distribution build has no hot reload (engine_config.h)
    #if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("assets_subsystem - watching only scripts follows edits and repairs to their sidecars") {
        log_capture logs = {};
        logs.allow_errors();   // the meta can disappear or be unreadable
        temp_directory directory("engine_script_sidecars");
        const project loaded = engine_test::write_project(directory.path(), "scripts");
        engine_config config = engine_config::defaults();
        config.assets.hotReload = false;
        config.editor = true;
        engine_context context = {};
        context.config = &config;
        context.project = &loaded;
        engine_services services = {};
        CONJURE_REQUIRE_OK(services.jobs.start(core::jobs::job_system_desc{}));
        services.projectFileSystem = std::make_shared<core::vfs::memory_file_system>();
        assets_subsystem subsystem(services);
        CONJURE_REQUIRE_OK(subsystem.startup(context));
        CONJURE_REQUIRE_OK(scripting::register_asset_types(services.assetManager->types(), services.importers));
        auto &files = *services.projectFileSystem;
        CONJURE_REQUIRE_OK(files.write_text_file("assets/Swing.cs", "// saved"));
        CONJURE_REQUIRE_OK(subsystem.post_startup(context));
        auto &database = *services.assetDatabase;
        const auto swing = database.find_by_path("assets://Swing.cs");
        REQUIRE(swing.has_value());
        REQUIRE(database.status_of(*swing) == assets::asset_record_status::OK);
        auto meta = database.read_meta(*swing);
        CONJURE_REQUIRE_OK(meta);
        constexpr std::string_view SIDECAR = "assets/Swing.cs.meta";
        REQUIRE(services.fileWatcher != nullptr);
        REQUIRE(services.hotReload != nullptr);
        CONJURE_REQUIRE_OK(services.fileWatcher->snapshot());
        const auto settle = [&]() {
            CONJURE_REQUIRE_OK(services.fileWatcher->scan_now());
            CONJURE_REQUIRE_OK(services.fileWatcher->scan_now());
            subsystem.begin_frame(context);
            subsystem.end_frame(context);
            CHECK(services.hotReload->last_report().changesSeen == 1);
        };
        SUBCASE("edit the script meta beside an unrelated meta") {
            meta.value().settings.set("edited", true);
            CONJURE_REQUIRE_OK(files.write_text_file("assets/other.bytes.meta", "unrelated"));
        }
        SUBCASE("remove the script meta and put it back") {
            CONJURE_REQUIRE_OK(files.remove(SIDECAR));
            settle();
            CHECK(database.status_of(*swing) == assets::asset_record_status::IMPORT_FAILED);
            CHECK_FALSE(files.exists(SIDECAR));
        }
        SUBCASE("repair a damaged script meta without another scan") {
            CONJURE_REQUIRE_OK(files.write_text_file(SIDECAR, "<<<<<<< ours\n"));
            CONJURE_REQUIRE_OK(database.scan());
            CONJURE_REQUIRE_OK(services.fileWatcher->snapshot());
            const auto transient = database.find_by_path("assets://Swing.cs");
            REQUIRE(transient.has_value());
            REQUIRE(database.status_of(*transient) == assets::asset_record_status::META_INVALID);
        }
        CONJURE_REQUIRE_OK(assets::write_asset_meta(files, SIDECAR, meta.value()));
        settle();
        CHECK(database.find_by_path("assets://Swing.cs") == swing);
        REQUIRE(database.status_of(*swing) == assets::asset_record_status::OK);
        CHECK(database.find(*swing)->settingsHash == assets::canonical_settings_hash(meta.value().settings.root()));
        subsystem.shutdown(context);
        services.jobs.stop();
    }

    TEST_CASE("assets_subsystem - an editor watching only scripts sees additions and removals before a build") {
        // Start only the asset subsystem, over memory, so the window policy needs no window or clock.
        temp_directory directory("engine_script_watch");
        const project loaded = engine_test::write_project(directory.path(), "scripts");
        engine_config config = engine_config::defaults();
        config.assets.hotReload = false;
        config.editor = true;
        engine_context context = {};
        context.config = &config;
        context.project = &loaded;
        engine_services services = {};
        CONJURE_REQUIRE_OK(services.jobs.start(core::jobs::job_system_desc{}));
        services.projectFileSystem = std::make_shared<core::vfs::memory_file_system>();
        assets_subsystem subsystem(services);
        bool watching = false;
        SUBCASE("editor") {
            watching = true;
        }
        SUBCASE("game") {
            config.editor = false;
        }
        SUBCASE("headless") {
            config.headless = true;
        }
        SUBCASE("Safe Mode") {
            config.runsProjectCode = false;
        }
        SUBCASE("no scripting") {
            config.scripting.enabled = false;
        }
        CONJURE_REQUIRE_OK(subsystem.startup(context));
        CONJURE_REQUIRE_OK(scripting::register_asset_types(services.assetManager->types(), services.importers));
        CONJURE_REQUIRE_OK(subsystem.post_startup(context));
        REQUIRE((services.fileWatcher != nullptr) == watching);
        if (watching) {
            auto &files = *services.projectFileSystem;
            const auto save = [&files](std::string_view file, std::string_view text) {
                CONJURE_REQUIRE_OK(files.write_text_file(file, text));
            };
            const auto settle = [&]() {
                CONJURE_REQUIRE_OK(services.fileWatcher->scan_now());
                CONJURE_REQUIRE_OK(services.fileWatcher->scan_now());
                subsystem.begin_frame(context);
                subsystem.end_frame(context);
            };
            save("assets/Swing.cs", "// first");
            save("assets/unrelated.bytes", "ignored");
            settle();
            const auto &database = *services.assetDatabase;
            const auto swing = database.find_by_path("assets://Swing.cs");
            REQUIRE(swing.has_value());
            REQUIRE(database.find(*swing).has_value());
            const auto first = database.find(*swing)->sourceHash;
            CHECK(first != 0);
            CHECK_FALSE(database.find_by_path("assets://unrelated.bytes").has_value());
            CHECK_FALSE(files.exists("assets/unrelated.bytes.meta"));
            save("assets/Swing.cs", "// second save");
            settle();
            REQUIRE(database.find(*swing).has_value());
            CHECK(database.find(*swing)->sourceHash != first);
            CONJURE_REQUIRE_OK(files.remove("assets/Swing.cs"));
            save("assets/Door.cs", "// renamed");
            settle();
            REQUIRE(database.find(*swing).has_value());
            CHECK(database.find(*swing)->status == assets::asset_record_status::MISSING_SOURCE);
            CHECK(database.find_by_path("assets://Door.cs").has_value());
        }
        subsystem.shutdown(context);
        services.jobs.stop();
    }
    #endif

    TEST_CASE("regression - code sweep F314 a source saved while the engine starts up is imported by hot reload") {
        log_capture logs = {};
        temp_directory directory("engine_startup_edit");
        project loaded = engine_test::write_project(directory.path(), "startup_edit");
        core::vfs::native_file_system files(loaded.assets_directory(), false);
        const auto bytes_of = [](std::string_view text) {
            return std::as_bytes(std::span<const char>(text.data(), text.size()));
        };
        CONJURE_REQUIRE_OK(files.create_directories("data"));
        CONJURE_REQUIRE_OK(files.write_file("data/level.bytes", bytes_of("first")));

        // The engine says how many sources it imported as soon as the start-up import is over. A file saved at
        // that moment is one the import has read already. Before the fix the watcher took its first look at
        // the folder only after that line, so the new version was the state it started from.
        bool savedAgain = false;
        bool saveFailed = false;
        const auto saver = std::make_shared<core::callback_log_sink>([&](const core::log_message &message) {
            if (!savedAgain && message.text.find("imported at startup") != std::string_view::npos) {
                savedAgain = true;
                saveFailed = !files.write_file("data/level.bytes", bytes_of("second, and longer")).has_value();
            }
        });
        application_desc desc = project_desc(std::move(loaded), 0);
        desc.config.assets.hotReload = true;
        desc.config.logLevel = core::log_level::INFO;   // the line the save waits for is an INFO line
        application app(std::move(desc));
        core::log::add_sink(saver);
        const core::result<void> started = app.initialise();
        core::log::remove_sink(saver);
        CONJURE_REQUIRE_OK(started);
        REQUIRE(savedAgain);
        REQUIRE_FALSE(saveFailed);

        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
        const std::optional<assets::asset_id> level = database.find_by_path("assets://data/level.bytes");
        REQUIRE(level.has_value());
        const std::optional<assets::asset_record> imported = database.find(*level);
        REQUIRE(imported.has_value());
        REQUIRE(imported->status == assets::asset_record_status::OK);

        // The watcher looks at the folder twice a second and reports a change once another look finds it as it
        // was, so frames run until the record shows the import of the new bytes. Nothing here measures time.
        const bool noticed = spin_until_polls([&]() {
            const core::result<void> stepped = app.step_frame();
            const std::optional<assets::asset_record> now = database.find(*level);
            return !stepped.has_value() || (now.has_value() && now->sourceHash != imported->sourceHash);
        });
        CHECK(noticed);
        const std::optional<assets::asset_record> reimported = database.find(*level);
        REQUIRE(reimported.has_value());
        CHECK(reimported->status == assets::asset_record_status::OK);

        // What a game gets is the version that was saved last.
        {
            assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().assets);
            const assets::asset_handle handle = manager.load(*level);
            const bool arrived = spin_until_polls([&]() {
                return !app.step_frame().has_value() || handle.state() == assets::asset_state::LOADED;
            });
            REQUIRE(arrived);
            const assets::binary_asset *content = handle.get<assets::binary_asset>();
            REQUIRE(content != nullptr);
            const std::string_view saved = "second, and longer";
            CHECK(std::ranges::equal(content->bytes, std::as_bytes(std::span<const char>(saved.data(), saved.size()))));
        }
        app.shutdown();
    }
#endif

    TEST_CASE("application_headless - the asset database mounts the engine's content only for a project") {
        constexpr std::string_view INTER_DOCUMENT = "engine://fonts/inter/inter.font.json";
        log_capture logs = {};
        const auto engineRecords = [](const assets::asset_database &database) {
            const std::vector<assets::asset_record> records = database.records();
            return std::ranges::count_if(records, [&database](const assets::asset_record &record) {
                const std::optional<std::string> path = database.asset_path_of(record.id);
                return path.has_value() && path->starts_with("engine://");
            });
        };
        const auto hasEngineMount = [](const assets::asset_database &database) {
            return std::ranges::any_of(database.mounts(), [](const assets::asset_mount &mount) {
                return mount.name == "engine";
            });
        };

        // No project: nothing can name engine content and the cache is in memory, so the database leaves it out;
        // engine:// stays readable as a file-system mount.
        application scratch(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(scratch.initialise());
        const assets::asset_database &scratchDatabase = CONJURE_REQUIRE_NOT_NULL(scratch.context().assetDatabase);
        CHECK(scratch.context().filesystem->exists(INTER_DOCUMENT));
        CHECK_FALSE(hasEngineMount(scratchDatabase));
        CHECK_FALSE(scratchDatabase.find_by_path(INTER_DOCUMENT).has_value());
        CHECK(engineRecords(scratchDatabase) == 0);
        scratch.shutdown();

        // A project sees the six font files and each installed shape, mesh part, material and sky.
        temp_directory directory("engine_project_engine_content");
        application app(project_desc(engine_test::write_project(directory.path(), "engine_content"), 0));
        CONJURE_REQUIRE_OK(app.initialise());
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
        CHECK(hasEngineMount(database));
        CHECK(database.find_by_path(INTER_DOCUMENT).has_value());
        std::vector<std::string> expected = {
          "fonts/inter/inter.font.json", "fonts/inter/LICENSE.txt", "fonts/inter/Inter-Regular.ttf",
          "fonts/inter/Inter-Bold.ttf", "fonts/inter/Inter-Italic.ttf", "fonts/inter/Inter-BoldItalic.ttf",
          "shapes/neutral.cmat", "skies/day.hdr",
        };
        for (const char *kind : {"cube", "sphere", "plane", "cylinder", "capsule"}) {
            expected.push_back(std::format("shapes/{}.glb", kind));
            expected.push_back(std::format("shapes/{}.glb#mesh/0", kind));
        }
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        expected.push_back("shapes/cylinder-hull.obj");
#endif
        CHECK(engineRecords(database) == std::ssize(expected));
        for (const auto &file : expected) {
            CAPTURE(file);
            CHECK(database.find_by_path("engine://" + file).has_value());
        }
        app.shutdown();
    }

    TEST_CASE("application_headless - a full read-only engine scan adds no bytes to an empty pack") {
        temp_directory directory("engine_content_scan");
        application app(project_desc(engine_test::write_project(directory.path(), "inventory"), 0));
        CONJURE_REQUIRE_OK(app.initialise());
        auto &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
        const auto mounts = database.mounts();
        const auto engineMount = std::ranges::find(mounts, "engine", &assets::asset_mount::name);
        REQUIRE(engineMount != mounts.end());
        REQUIRE(engineMount->readOnly);
        for (const assets::asset_record &record : database.records()) {
            CAPTURE(record.relativePath);
            REQUIRE(record.status == assets::asset_record_status::OK);
            if (!record.is_sub_asset() && mounts[record.mountIndex].name == "engine") {
                const auto *importer = database.importers().find(record.importerId);
                REQUIRE(importer != nullptr);
                const auto meta = assets::read_asset_meta(
                  *engineMount->fileSystem,
                  assets::meta_path_of(record.relativePath)
                );
                CONJURE_REQUIRE_OK(meta);
                CHECK(meta->id == record.id);
                CHECK(meta->importerVersion == importer->version());
                CHECK(meta->importerId == importer->id());
            }
        }
        const auto rescanned = database.scan();
        CONJURE_REQUIRE_OK(rescanned);
        CHECK(rescanned->stale.empty());
        CHECK(rescanned->metasCreated == 0);
        CHECK(rescanned->missingImporters == 0);
        CHECK(rescanned->invalidMetas == 0);

        // Compare the real mounted content to a genuinely empty pack from the same writer.
        core::vfs::memory_file_system files = {};
        assets::asset_cooker cooker(database, *database.cache(), files, *app.context().jobs);
        assets::cook_settings settings = {};
        settings.outputDirectory = "empty";
        SUBCASE("ordinary") {}
        SUBCASE("include all") {
            settings.includeAll = true;
        }
        const auto cooked = cooker.cook(settings);
        CONJURE_REQUIRE_OK(cooked);
        CHECK(cooked->assetCount == 0);
        assets::pack_writer empty = {};
        CONJURE_REQUIRE_OK(empty.write(files, "baseline.cpak"));
        const auto baseline = files.read_file("baseline.cpak");
        const auto actual = files.read_file("empty/content.cpak");
        CONJURE_REQUIRE_OK(baseline);
        CONJURE_REQUIRE_OK(actual);
        CHECK(actual.value() == baseline.value());
        app.shutdown();
    }

    TEST_CASE("regression - review finding 3: an absolute assets_root indexes the assets directory, not the project") {
        log_capture logs = {};
        temp_directory directory("engine_project_absolute_assets");
        const std::filesystem::path shared = directory.path() / "shared_assets";
        project loaded = engine_test::write_project(
          directory.path() / "game",
          "absolute",
          "scenes/start.scene.json",
          {},
          shared
        );
        REQUIRE(loaded.description().assetsRoot.is_absolute());
        REQUIRE(loaded.assets_directory() == shared.lexically_normal());
        author_start_scene(loaded.assets_directory());

        application app(project_desc(std::move(loaded), 3));
        CONJURE_REQUIRE_OK(app.initialise());
        // The database and the assets:// mount agree: the scene is an asset, the project file is not.
        CHECK(app.context().assets->find("assets://scenes/start.scene.json").has_value());
        CHECK_FALSE(app.context().assets->find("assets://project.json").has_value());
        CHECK_FALSE(app.context().assets->find("assets://project.cnjr").has_value());
        CHECK(app.context().filesystem->exists("assets://scenes/start.scene.json"));
        CHECK_FALSE(app.context().filesystem->exists("assets://project.json"));
        CHECK_FALSE(app.context().filesystem->exists("assets://project.cnjr"));
        CHECK(app.context().scenes->loaded_scenes().size() == 1);
        CHECK(app.context().world->entity_count() == 2);
        CHECK(app.run() == 0);
    }

    TEST_CASE("regression - review finding 12: a scheme-qualified --scene path is used as given") {
        log_capture logs = {};
        temp_directory directory("engine_project_qualified_scene");
        project loaded = engine_test::write_project(directory.path(), "qualified");
        author_start_scene(loaded.assets_directory());

        application_desc desc = project_desc(std::move(loaded), 2);
        desc.config.startupSceneOverride = "assets://scenes/start.scene.json";
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.context().scenes->loaded_scenes().size() == 1);
        CHECK(app.context().world->entity_count() == 2);
        CHECK(app.run() == 0);
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS && defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("regression - code sweep F137 a fresh .gltf imports as a render model when physics is registered too") {
        // The whole engine, so both modules register their importers in the engine's own order: physics
        // first, which used to give it every glTF.
        log_capture logs = {};
        temp_directory directory("engine_gltf_importer");
        project loaded = engine_test::write_project(directory.path(), "models", "scenes/start.scene.json");
        author_start_scene(loaded.assets_directory());
        write_text(loaded.assets_directory() / "models" / "triangle.gltf", TRIANGLE_GLTF);
        write_text(loaded.assets_directory() / "collision" / "wedge.obj", WEDGE_OBJ);

        application app(project_desc(std::move(loaded), 2));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().assetDatabase != nullptr);
        const assets::asset_database &database = *app.context().assetDatabase;

        const std::optional<assets::asset_id> modelId = database.find_by_path("assets://models/triangle.gltf");
        REQUIRE(modelId.has_value());
        const std::optional<assets::asset_record> model = database.find(*modelId);
        REQUIRE(model.has_value());
        CHECK(model->importerId == renderer::GLTF_IMPORTER_ID);
        CHECK(model->type == assets::asset_type_traits<renderer::model_asset>::id());
        CHECK(model->status == assets::asset_record_status::OK);
        // The .meta written at the first scan is what pins the importer for good.
        const core::result<assets::asset_meta> meta = database.read_meta(*modelId);
        CONJURE_REQUIRE_OK(meta);
        CHECK(meta.value().importerId == renderer::GLTF_IMPORTER_ID);

        // The format only the collision importer claims still goes to it.
        const std::optional<assets::asset_id> wedgeId = database.find_by_path("assets://collision/wedge.obj");
        REQUIRE(wedgeId.has_value());
        const std::optional<assets::asset_record> wedge = database.find(*wedgeId);
        REQUIRE(wedge.has_value());
        CHECK(wedge->importerId == physics::COLLISION_MESH_IMPORTER_ID);
        CHECK(wedge->type == assets::asset_type_traits<physics::collision_mesh_asset>::id());
        CHECK(wedge->status == assets::asset_record_status::OK);

        // No two engine importers claim one extension: the registry would have said so.
        CHECK_FALSE(logs.contains(core::log_level::WARN, "already imports"));
        app.shutdown();
    }
#endif

    TEST_CASE("application_headless - a missing startup scene is fatal for the runtime and a warning for the editor") {
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_project_noscene");
        project loaded = engine_test::write_project(directory.path(), "noscene", "scenes/missing.scene.json");

        engine_config runtime = engine_test::inline_config();
        runtime.projectPath = loaded.root_directory();
        loaded.apply_to(runtime);
        application_desc desc = engine_test::make_desc(runtime);
        desc.project = loaded;
        application app(std::move(desc));
        CONJURE_CHECK_ERROR(app.initialise(), engine_error::STARTUP_SCENE_FAILED);
        CHECK(app.state() == application_state::CREATED);

        engine_config editor = runtime;
        editor.editor = true;
        application_desc editorDesc = engine_test::make_desc(editor);
        editorDesc.project = loaded;
        application editorApp(std::move(editorDesc));
        CONJURE_REQUIRE_OK(editorApp.initialise());
        CHECK(logs.contains(core::log_level::WARN, "missing.scene.json"));
        editorApp.shutdown();
    }

    TEST_CASE(
      "application_headless - a startup scene that no longer imports is fatal for the runtime and kept for the editor"
    ) {
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_project_stale_scene");
        project loaded = engine_test::write_project(directory.path(), "stale", "scenes/start.scene.json");
        author_start_scene(loaded.assets_directory());
        {
            // The first boot imports the scene and fills the cache.
            application first(project_desc(loaded, 1));
            CONJURE_REQUIRE_OK(first.initialise());
            CHECK(first.context().scenes->loaded_scenes().size() == 1);
            CHECK(first.run() == 0);
        }
        CONJURE_REQUIRE_OK(directory.write_text("assets/scenes/start.scene.json", R"({"version": 999})"));

        application runtime(project_desc(loaded, 1));
        CONJURE_CHECK_ERROR(runtime.initialise(), engine_error::STARTUP_SCENE_FAILED);
        CHECK(runtime.state() == application_state::CREATED);

        application_desc editorDesc = project_desc(loaded, 1);
        editorDesc.config.editor = true;
        application editor(std::move(editorDesc));
        CONJURE_REQUIRE_OK(editor.initialise());
        CHECK(editor.context().scenes->loaded_scenes().size() == 1);
        editor.shutdown();
    }

    TEST_CASE("application_headless - an editor project boot shadow-copies modules below .conjure/module_cache") {
        log_capture logs = {};
        temp_directory directory("engine_project_shadow_copy");
        project loaded = engine_test::write_project(directory.path(), "shadow");

        // The desc names the shared root; each manager makes its own folder below it at its first copy.
        application editor(editor_project_desc(loaded));
        CONJURE_REQUIRE_OK(editor.initialise());
        REQUIRE(editor.context().modules != nullptr);
        const modules::module_manager_desc &shadowed = editor.context().modules->desc();
        CHECK(shadowed.shadowCopyBinaries);
        CHECK(shadowed.shadowCopyDirectory == module_cache_root(loaded));
        // A project without native code copies nothing, so no instance folder is made.
        CHECK(entry_names(module_cache_root(loaded)).empty());
        editor.shutdown();

        // The runtime loads module binaries in place (07 D9).
        application runtime(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(runtime.initialise());
        REQUIRE(runtime.context().modules != nullptr);
        CHECK_FALSE(runtime.context().modules->desc().shadowCopyBinaries);
        runtime.shutdown();
    }

    TEST_CASE("application_headless - an editor boot copies native modules into a locked folder of its own") {
        log_capture logs = {};
        logs.allow_errors();    // the probe's copy is not a library, so its load logs an error on purpose
        temp_directory directory("engine_project_own_cache");
        project loaded = write_native_probe_project(directory, "own_cache");
        const std::filesystem::path root = module_cache_root(loaded);

        const std::string binaryName = shadow_probe_binary(directory).filename().generic_string();

        application editor(editor_project_desc(loaded));
        CONJURE_REQUIRE_OK(editor.initialise());
        REQUIRE(editor.context().modules != nullptr);
        // The probe got as far as its shadow copy: it failed to load the copy below the cache, not to make it.
        const modules::module_registry &registry = editor.context().modules->registry();
        const modules::module_id probe = registry.find(core::string_id(SHADOW_PROBE_NAME));
        REQUIRE(probe.is_valid());
        CHECK(registry.state(probe) == modules::module_state::FAILED);
        CHECK(registry.last_error(probe).is(modules::module_error::BINARY_LOAD_FAILED));
        const std::string editorError = registry.last_error(probe).message();
        CAPTURE(editorError);
        CHECK(editorError.find("module_cache") != std::string::npos);
        CHECK(editorError.find(binaryName) != std::string::npos);
        const std::vector<std::string> editorFolders = entry_names(root);
        REQUIRE(editorFolders.size() == 1);
        CHECK(is_own_instance_name(editorFolders.front()));
        // The editor holds its folder's lock, so nobody else can take it.
        const std::filesystem::path editorLock =
          root / editorFolders.front() / modules::detail::SHADOW_INSTANCE_LOCK_FILE_NAME;
        const core::result<core::file_lock> taken =
          core::file_lock::try_acquire(editorLock, core::file_lock_open::EXISTING);
        CONJURE_REQUIRE_OK(taken);
        CHECK_FALSE(taken.value().held());

        {
            // A second manager on the editor's desc, as a second engine's modules subsystem builds it, keeps the
            // editor's folder and copies into one of its own. Inside one process the shared pid keeps the two
            // apart; across processes the lock does (the regression case below).
            core::event_bus events = {};
            modules::module_manager second(editor.context().modules->desc(), events);
            CHECK(entry_names(root) == editorFolders);
            const core::result<modules::module_id> secondProbe =
              second.add_manifest(directory.file(std::format("modules/{}/module.json", SHADOW_PROBE_NAME)));
            CONJURE_REQUIRE_OK(secondProbe);
            CONJURE_CHECK_ERROR(second.load(secondProbe.value()), modules::module_error::BINARY_LOAD_FAILED);
            const std::vector<std::string> bothFolders = entry_names(root);
            REQUIRE(bothFolders.size() == 2);
            CHECK(std::find(bothFolders.begin(), bothFolders.end(), editorFolders.front()) != bothFolders.end());
            for (const std::string &name : bothFolders) {
                CAPTURE(name);
                CHECK(is_own_instance_name(name));
            }
        }
        // The second manager's destruction removed only its own folder.
        CHECK(entry_names(root) == editorFolders);

        // The editor's shutdown removes its folder; the root stays.
        editor.shutdown();
        CHECK(entry_names(root).empty());
        CHECK(path_exists(root));

        // The runtime loads the probe in place: its load fails on the original binary, and it makes no folder.
        application runtime(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(runtime.initialise());
        REQUIRE(runtime.context().modules != nullptr);
        CHECK_FALSE(runtime.context().modules->desc().shadowCopyBinaries);
        const modules::module_registry &runtimeRegistry = runtime.context().modules->registry();
        const modules::module_id runtimeProbe = runtimeRegistry.find(core::string_id(SHADOW_PROBE_NAME));
        REQUIRE(runtimeProbe.is_valid());
        CHECK(runtimeRegistry.state(runtimeProbe) == modules::module_state::FAILED);
        CHECK(runtimeRegistry.last_error(runtimeProbe).is(modules::module_error::BINARY_LOAD_FAILED));
        const std::string runtimeError = runtimeRegistry.last_error(runtimeProbe).message();
        CAPTURE(runtimeError);
        CHECK(runtimeError.find("module_cache") == std::string::npos);
        CHECK(runtimeError.find(binaryName) != std::string::npos);
        CHECK(entry_names(root).empty());
        runtime.shutdown();
    }

    TEST_CASE("application_headless - Safe Mode opens a project without starting any of its modules") {
        // Nothing may be logged as an error: a module that is held back did not fail.
        log_capture logs = {};
        temp_directory directory("engine_project_safe_mode");
        const project probe = write_native_probe_project(directory, "safe_mode");
        CONJURE_REQUIRE_OK(directory.write_text(
          "modules/content_only/module.json",
          R"({"schema": 1, "name": "content_only", "version": "1.0.0", "engine": "*"})"
        ));
        // Its own module cannot be read, and it requires one that would not load: opened normally it does not start.
        CONJURE_REQUIRE_OK(directory.write_text("module.json", "{"));
        const project loaded = engine_test::write_project(
          probe.root_directory(),
          "safe_mode",
          {},
          R"("modules": { "search_paths": ["modules"], "required": ["shadow_probe"] })"
        );

        application_desc desc = editor_project_desc(loaded);
        desc.config.runsProjectCode = false;
        application editor(std::move(desc));
        CONJURE_REQUIRE_OK(editor.initialise());
        modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().modules);
        CHECK_FALSE(manager.desc().allowSharedLibraries);
        const modules::module_registry &registry = manager.registry();
        for (const std::string_view name : {SHADOW_PROBE_NAME, std::string_view("content_only")}) {
            CAPTURE(name);
            const modules::module_id held = registry.find(core::string_id(name));
            REQUIRE(held.is_valid());
            CHECK(registry.state(held) == modules::module_state::DISCOVERED);
        }
        // The engine's own features stay: they are part of the program.
        const modules::module_id core = registry.find(core::string_id("conjure.core"));
        REQUIRE(core.is_valid());
        CHECK(registry.state(core) == modules::module_state::LOADED);

        // Asked for by name it is refused before anything is copied or opened, as the start did not.
        CONJURE_REQUIRE_OK(editor.step_frame());
        CHECK_FALSE(path_exists(module_cache_root(loaded)));
        CHECK(logs.count(core::log_level::ERR) == 0);
        logs.allow_errors();
        CONJURE_CHECK_ERROR(
          manager.load(registry.find(core::string_id(SHADOW_PROBE_NAME))),
          modules::module_error::SHARED_LIBRARIES_DISABLED
        );
        CHECK_FALSE(path_exists(module_cache_root(loaded)));
        editor.shutdown();
    }

    TEST_CASE("regression - code sweep W3-SCL-L3 an editor boot keeps the module cache folder another engine holds") {
        // Every module manager emptied the whole shared cache at its construction, so booting an editor on a
        // project another engine is still running on deleted that engine's copies (on POSIX; Windows refused to
        // delete the loaded ones, and the new copy then failed over them).
        log_capture logs = {};
        temp_directory directory("engine_project_held_cache");
        temp_directory markers("engine_project_held_cache_markers");
        project loaded = engine_test::write_project(directory.path(), "held_cache");
        const std::filesystem::path root = module_cache_root(loaded);

        // The folder of an engine in another process, held by a child that takes its lock as that engine does. No
        // process has the id 4294967295 (Windows ids are multiples of 4, Linux's pid_max is at most 4194304 and
        // macOS's is lower), so only the lock can keep it.
        constexpr std::string_view HELD_FOLDER = "p4294967295-0badf00d";
        const std::string heldFolder = std::format(".conjure/module_cache/{}", HELD_FOLDER);
        // Its module sorts before instance.lock, so on Windows too a cleanup that deletes in listing order reaches
        // the copy before the held lock file it cannot delete.
        const std::string heldCopy = std::format("{}/alpha/1/copy.bin", heldFolder);
        CONJURE_REQUIRE_OK(directory.write_text(heldCopy, "copy"));
        // What a build before per-instance folders left: <module>/<n>/ directly in the root.
        CONJURE_REQUIRE_OK(
          directory.write_text(std::format(".conjure/module_cache/{}/1/legacy.bin", SHADOW_PROBE_NAME), "legacy")
        );
        const std::filesystem::path ready = markers.file("ready");
        core::result<core::process> holder = core::process::start(conjure::testing::lock_hold_desc(
          CONJURE_ENGINE_TEST_PROCESS_CHILD,
          directory.file(heldFolder) / modules::detail::SHADOW_INSTANCE_LOCK_FILE_NAME,
          ready,
          markers.file("release")
        ));
        CONJURE_REQUIRE_OK(holder);
        REQUIRE(
          conjure::testing::wait_for_marker(ready, holder.value(), conjure::testing::CHILD_READY_TIMEOUT_SECONDS)
        );

        {
            application editor(editor_project_desc(loaded));
            CONJURE_REQUIRE_OK(editor.initialise());
            CHECK(path_exists(directory.file(heldCopy)));
            CHECK(logs.contains(core::log_level::WARN, "another running instance appears to use"));
            CHECK_FALSE(path_exists(root / SHADOW_PROBE_NAME));
            editor.shutdown();
        }
        CHECK(path_exists(directory.file(heldCopy)));

        // Once that engine has gone (the child released the lock and exited), the next boot removes its folder.
        CONJURE_REQUIRE_OK(markers.write_text("release", ""));
        const core::result<core::process_result> ended = holder.value().wait();
        CONJURE_REQUIRE_OK(ended);
        CHECK(ended.value().exitCode == 0);
        application editor(editor_project_desc(loaded));
        CONJURE_REQUIRE_OK(editor.initialise());
        CHECK_FALSE(path_exists(directory.file(heldFolder)));
        CHECK(path_exists(root));
        editor.shutdown();
    }

    TEST_CASE("application_headless - asks_for_missing_scripting_module names the requests for scripts") {
        // A windowed run enables scripting by default; without a game assembly there is no script to miss.
        engine_config windowed = engine_config::defaults();
        REQUIRE(windowed.scripting.enabled);
        CHECK_FALSE(names_game_scripts(windowed.scripting));
        CHECK_FALSE(asks_for_missing_scripting_module(windowed));
        windowed.scripting.gameAssembly = "Scripts/bin/Game.dll";
        CHECK(names_game_scripts(windowed.scripting));
        CHECK(asks_for_missing_scripting_module(windowed));
        windowed.scripting.enabled = false;
        CHECK_FALSE(names_game_scripts(windowed.scripting));
        CHECK_FALSE(asks_for_missing_scripting_module(windowed));

        // A headless run has scripting off; enabled there, somebody asked for it (--scripting), assembly or not.
        engine_config headless = engine_config::headless_defaults();
        REQUIRE_FALSE(headless.scripting.enabled);
        CHECK_FALSE(asks_for_missing_scripting_module(headless));
        headless.scripting.gameAssembly = "Scripts/bin/Game.dll";
        CHECK_FALSE(asks_for_missing_scripting_module(headless));
        headless.scripting.gameAssembly.clear();
        headless.scripting.enabled = true;
        CHECK(asks_for_missing_scripting_module(headless));

        // The editor enables scripting for its headless sessions itself; only a game assembly is a request.
        engine_config editorHeadless = headless;
        editorHeadless.editor = true;
        CHECK_FALSE(asks_for_missing_scripting_module(editorHeadless));
        editorHeadless.scripting.gameAssembly = "Scripts/bin/Game.dll";
        CHECK(asks_for_missing_scripting_module(editorHeadless));
    }

    TEST_CASE("regression - code sweep F075 a build without the scripting module warns that --scripting runs no "
      "script") {
        if (engine_test::scripting_module_built()) {
            // tests/engine/test_scripting_subsystem.cpp covers --scripting where the subsystem exists.
            MESSAGE("this build has the scripting module: the warning of a build without it cannot be seen here");
            return;
        }
        constexpr std::string_view MISSING_MODULE = "this build has no scripting module";
        log_capture logs = {};
        temp_directory directory("engine_scripting_without_module");
        const project scripted = engine_test::write_project(
          directory.path(),
          "scripted",
          {},
          R"("scripting": {"enabled": true, "assembly": "Scripts/bin/Game.dll"}, )"
          R"("modules": {"engine_plugins": false})"
        );
        REQUIRE(names_game_scripts(scripted.description().scripting));
        const std::string projectArgument = directory.path().string();
        std::vector<std::string_view> arguments = {"--project", projectArgument, "--headless", "--jobs", "0"};
        bool expectWarning = false;

        SUBCASE("--headless --scripting boots without scripts and says so") {
            arguments.emplace_back("--scripting");
            expectWarning = true;
        }
        SUBCASE("plain --headless runs no script in any build and says nothing") {}

        core::result<application_desc> desc =
          application_desc::from_command_line(std::span<const std::string_view>(arguments), engine_config::defaults());
        CONJURE_REQUIRE_OK(desc);
        CHECK(desc.value().config.scripting.enabled == expectWarning);
        application app(std::move(desc).value());
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.context().scripting == nullptr);
        CONJURE_REQUIRE_OK(app.step_frame());
        app.shutdown();
        CHECK(logs.contains(core::log_level::WARN, MISSING_MODULE) == expectWarning);
        CHECK_FALSE(logs.contains(core::log_level::INFO, MISSING_MODULE));
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("regression - #343 a collision mesh builds once and follows a change of importer and back") {
        log_capture logs = {};
        temp_directory directory("engine_mesh_importer");
        project loaded = engine_test::write_project(directory.path(), "floor", "scenes/start.scene.json");
        author_start_scene(loaded.assets_directory());
        const std::filesystem::path floorPath = loaded.assets_directory() / "floor.obj";
        write_text(floorPath, "v -1 0 -1\nv -1 0 1\nv 1 0 1\nv 1 0 -1\nf 1 2 3 4\n");

        application app(project_desc(std::move(loaded), 2));
        CONJURE_REQUIRE_OK(app.initialise());
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().assets);
        physics::physics_world &simulation = CONJURE_REQUIRE_NOT_NULL(app.context().physics);
        const auto id = database.find_by_path("assets://floor.obj");
        REQUIRE(id.has_value());
        const auto piece = app.context().scenes->active().create_entity(core::string_id("floor"));
        CONJURE_REQUIRE_OK(piece);
        physics::mesh_collider mesh = {};
        mesh.mesh = manager.bind<physics::collision_mesh_asset>(*id);
        CONJURE_REQUIRE_OK(app.context().world->add<physics::mesh_collider>(piece.value(), mesh));
        // This second collider yields exactly one diagnostic per shape build, even for an in-place rebuild.
        physics::box_collider box = {};
        box.offset = math::vec3(8.0f, 0.0f, 0.0f);
        box.isTrigger = true;
        CONJURE_REQUIRE_OK(app.context().world->add<physics::box_collider>(piece.value(), box));
        constexpr f32 STEP = 1.0f / 60.0f;
        simulation.push_transforms(STEP);
        REQUIRE_FALSE(simulation.has_body(piece.value()));

        const auto held = manager.load_blocking(*id);
        CONJURE_REQUIRE_OK(held);
        SUBCASE("the first load event arrives before the body is built") {
            manager.update();
        }
        SUBCASE("the body already used the first publish when its event arrives") {
            simulation.push_transforms(STEP);
            REQUIRE(simulation.has_body(piece.value()));
            manager.update();
        }
        simulation.push_transforms(STEP);
        REQUIRE(simulation.has_body(piece.value()));
        CHECK(std::ranges::count_if(logs.messages(core::log_level::WARN), [](const std::string &message) {
            return message.find("MIXED_TRIGGER_FLAGS") != std::string::npos;
        }) == 1);
        const auto touchesFloor = [&](f32 height) {
            std::array<ecs::entity, 1> hit = {};
            const math::vec3 point(0.2f, height + 0.05f, 0.0f);
            return simulation.overlap_sphere(point, 0.1f, hit) == 1 && hit[0] == piece.value();
        };
        REQUIRE(touchesFloor(0.0f));
        REQUIRE_FALSE(touchesFloor(2.0f));

        const auto importAs = [&](std::string_view importer) {
            CONJURE_REQUIRE_OK(database.set_importer(*id, importer));
            const auto imported = database.import(std::span(&*id, 1), *app.context().jobs);
            CONJURE_REQUIRE_OK(imported);
            REQUIRE(imported.value().failures.empty());
            manager.reload(*id);
            manager.flush();
            simulation.push_transforms(STEP);
        };
        importAs(assets::binary_importer::ID);
        REQUIRE(held.value().get<assets::binary_asset>() != nullptr);
        REQUIRE(mesh.mesh.get() == nullptr);
        REQUIRE(simulation.has_body(piece.value()));
        write_text(floorPath, "v -1 2 -1\nv -1 2 1\nv 1 2 1\nv 1 2 -1\nf 1 2 3 4\n");
        CONJURE_REQUIRE_OK(database.scan());
        importAs(physics::COLLISION_MESH_IMPORTER_ID);
        REQUIRE(mesh.mesh.get() != nullptr);
        CHECK_FALSE(touchesFloor(0.0f));
        CHECK(touchesFloor(2.0f));
    }

    TEST_CASE("regression - #343 a blocking load on a collected slot keeps a new body asleep") {
        log_capture logs = {};
        temp_directory directory("engine_mesh_revisit");
        project loaded = engine_test::write_project(directory.path(), "hull", "scenes/start.scene.json");
        author_start_scene(loaded.assets_directory());
        write_text(
          loaded.assets_directory() / "hull.obj",
          "v 0 0 0\nv 2 0 0\nv 0 2 0\nv 0 0 2\nf 1 3 2\nf 1 2 4\nf 1 4 3\nf 2 3 4\n"
        );
        application app(project_desc(std::move(loaded), 2));
        CONJURE_REQUIRE_OK(app.initialise());
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(app.context().assets);
        physics::physics_world &simulation = CONJURE_REQUIRE_NOT_NULL(app.context().physics);
        const auto id = app.context().assetDatabase->find_by_path("assets://hull.obj");
        REQUIRE(id.has_value());
        const auto hull = manager.bind<physics::collision_mesh_asset>(*id);
        {
            const auto first = manager.load_blocking(*id);
            CONJURE_REQUIRE_OK(first);
            REQUIRE(hull.get() != nullptr);
        }
        const u32 firstVersion = hull.version();
        const auto piece = app.context().scenes->active().create_entity(core::string_id("hull"));
        CONJURE_REQUIRE_OK(piece);
        ecs::world &world = CONJURE_REQUIRE_NOT_NULL(app.context().world);
        physics::rigid_body body = {};
        body.flags |= physics::rigid_body_flags::START_ASLEEP;
        SUBCASE("a convex collider with both publishes still queued") {
            physics::convex_collider convex = {};
            convex.mesh = hull;
            CONJURE_REQUIRE_OK(world.add<physics::convex_collider>(piece.value(), convex));
        }
        SUBCASE("a mesh collider after the first event was delivered") {
            manager.update();
            body.motionType = physics::motion_type::KINEMATIC;
            physics::mesh_collider mesh = {};
            mesh.mesh = hull;
            CONJURE_REQUIRE_OK(world.add<physics::mesh_collider>(piece.value(), mesh));
        }
        CONJURE_REQUIRE_OK(world.add<physics::rigid_body>(piece.value(), body));
        physics::box_collider box = {};
        box.isTrigger = true;
        CONJURE_REQUIRE_OK(world.add<physics::box_collider>(piece.value(), box));
        REQUIRE(manager.collect() > 0);
        REQUIRE(hull.get() == nullptr);
        const auto held = manager.load_blocking(*id);
        CONJURE_REQUIRE_OK(held);
        REQUIRE(hull.get() != nullptr);
        REQUIRE(hull.version() != firstVersion);
        constexpr f32 STEP = 1.0f / 60.0f;
        simulation.push_transforms(STEP);
        REQUIRE(simulation.is_sleeping(piece.value()));
        manager.update();
        simulation.push_transforms(STEP);
        CHECK(simulation.is_sleeping(piece.value()));
        CHECK(std::ranges::count_if(logs.messages(core::log_level::WARN), [](const std::string &message) {
            return message.find("MIXED_TRIGGER_FLAGS") != std::string::npos;
        }) == 1);
    }

    TEST_CASE("application_headless - unloading a scene collects the physics shapes its bodies used") {
        log_capture logs = {};
        temp_directory directory("engine_project_physics_unload");
        project loaded = engine_test::write_project(directory.path(), "shapes", "scenes/start.scene.json");
        author_sphere_scene(loaded.assets_directory(), 0.37f);

        application app(project_desc(std::move(loaded), 0));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().physics != nullptr);
        for (u32 frame = 0; frame < 4 && app.context().physics->stats().shapeCacheEntries == 0; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        REQUIRE(app.context().physics->stats().shapeCacheEntries >= 1);

        const std::vector<scene::loaded_scene_info> scenes = app.context().scenes->loaded_scenes();
        REQUIRE(scenes.size() == 1);
        CONJURE_REQUIRE_OK(app.context().scenes->unload(scenes[0].id));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.context().physics->stats().bodies == 0);
        CHECK(app.context().physics->stats().shapeCacheEntries == 0);
        app.shutdown();
    }
#endif
}
