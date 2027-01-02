#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "engine_test_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/error.h"
#include "conjure/core/executable_path.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/image.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/ecs/world.h"
#include "conjure/ecs/world_hash.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/model_prefab.h"
#include "conjure/engine/project.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/debug_draw.h"
#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/render_target.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/texture_asset.h"
#include "conjure/renderer/ui_draw_list.h"
#include "conjure/rhi/backend.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/null_device_stats.h"
#include "conjure/rhi/texture_format.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/transform_system.h"
#include "conjure/text/glyph_pool.h"
#include "engine/engine_services.h"
#include "engine/subsystems/model_prefab_converter.h"
#include "engine/subsystems/renderer_components.h"
#include "engine/subsystems/renderer_subsystem.h"
#include "engine/subsystems/rhi_subsystem.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// renderer_subsystem (docs/design/06_engine_loop.md 3.4 step 13, 09 R7/R8/R10 and section 3): the renderer
// components exist even headless, a LOADED mesh asset becomes a GPU mirror through the asset events, a mesh
// renderer's entity carries its loaded mesh's bounds as local_bounds with or without a renderer (13_scene.md 6), the
// extraction fills views, instances and lights from render_world_transform, and a model_asset converts into
// a prefab document through prefab_builder. The project's rendering defaults (render-settings design 2.3, 2.4)
// are read at startup, strictly by a runtime and leniently by the editor, their anti-aliasing group is what the
// renderer is created with, and the extraction resolves them with the render_settings and post_process components
// into the scene's settings groups and the camera views. The editor presents no camera to the swapchain and starts
// with a back-buffer clear (04_editor.md 3.10, 3.14); the runtime presents its cameras and clears nothing. A
// headless runtime with an off-screen size draws its cameras into the engine's off-screen target instead
// (W5-GOLDEN-NIGHTLY-B): its creation against the device's texture limit, its refusal by the renderer, the views and
// the debug text size are checked on the null device through a start that bypasses engine_config::validate; the
// [gpu] case draws them on D3D12's software adapter and skips where D3D12 is not compiled.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    // Frames the empty-frame baseline is taken over (test_hierarchy_propagation.cpp uses the same count): the
    // maximum over several frames absorbs a periodic block (an asset manager sweep, a stats sample) that two
    // frames would miss and the relative gate below would then report against the extraction.
    constexpr u32 BASELINE_FRAMES = 5;

    [[nodiscard]] assets::cooked_blob mesh_blob(const assets::asset_id &id, const renderer::mesh_asset &mesh) {
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<renderer::mesh_asset>::id();
        header.typeVersion = renderer::MESH_BLOB_VERSION;
        header.importerVersion = 1;
        header.id = id;
        return assets::make_cooked_blob(header, {}, mesh.write_blob());
    }

    [[nodiscard]] assets::cooked_blob mesh_blob(const assets::asset_id &id) {
        return mesh_blob(id, renderer::mesh_asset::unit_cube());
    }

    /// <summary>
    /// The WARN lines 'logs' captured that contain 'text'.
    /// </summary>
    [[nodiscard]] usize count_warnings(const log_capture &logs, std::string_view text) {
        const std::vector<std::string> warnings = logs.messages(core::log_level::WARN);
        return static_cast<usize>(std::count_if(warnings.begin(), warnings.end(), [text](const std::string &line) {
            return line.find(text) != std::string::npos;
        }));
    }

    /// <summary>
    /// A cooked material blob holding 'payload': a material's write_blob() loads, other bytes fail its loader.
    /// </summary>
    [[nodiscard]] assets::cooked_blob material_blob(const assets::asset_id &id, std::vector<std::byte> payload) {
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<renderer::material_asset>::id();
        header.typeVersion = renderer::MATERIAL_IMPORTER_VERSION;
        header.importerVersion = 1;
        header.id = id;
        return assets::make_cooked_blob(header, {}, std::move(payload));
    }

    /// <summary>
    /// An application with a unit cube and a sphere of radius 2 loaded from a memory source (kept as 'source' so a
    /// case can replace a blob and reload it), on the null device or with rendering disabled: the local_bounds cases
    /// (code sweep W5-FEATURE-TEST-H) run on both, since the bounds come from the asset, not the GPU.
    /// </summary>
    struct bounds_fixture {
        application app;
        assets::asset_id cubeId = core::uuid::generate();
        assets::asset_id sphereId = core::uuid::generate();
        assets::memory_asset_source *source = nullptr;
        assets::asset_handle cube = {};
        assets::asset_handle sphere = {};
        std::vector<ecs::entity> meshEntities = {};

        explicit bounds_fixture(bool nullRendering) :
            app(engine_test::make_desc(bounds_config(nullRendering))) {
            CONJURE_REQUIRE_OK(app.initialise());
            REQUIRE((app.context().renderer != nullptr) == nullRendering);
            std::unique_ptr<assets::memory_asset_source> owned = std::make_unique<assets::memory_asset_source>();
            owned->add(mesh_blob(cubeId), "assets://meshes/cube.mesh");
            owned->add(mesh_blob(sphereId, renderer::mesh_asset::uv_sphere(2.0f)), "assets://meshes/sphere.mesh");
            source = owned.get();
            app.context().assets->add_source(std::move(owned));
            cube = app.context().assets->load(cubeId);
            sphere = app.context().assets->load(sphereId);
            CONJURE_REQUIRE_OK(engine_test::step_until(app, [this] {
                return cube.is_terminal() && sphere.is_terminal();
            }));
            REQUIRE(cube.state() == assets::asset_state::LOADED);
            REQUIRE(sphere.state() == assets::asset_state::LOADED);
        }

        ~bounds_fixture() {
            // The handles go before shutdown (the manager asserts on live ones), the entities that bind them first.
            for (const ecs::entity entity : meshEntities) {
                if (app.context().world->is_alive(entity)) {
                    CONJURE_CHECK_OK(app.context().world->destroy_entity(entity));
                }
            }
            cube = assets::asset_handle{};
            sphere = assets::asset_handle{};
            app.shutdown();
        }

        bounds_fixture(const bounds_fixture &) = delete;
        bounds_fixture &operator=(const bounds_fixture &) = delete;

        [[nodiscard]] static engine_config bounds_config(bool nullRendering) {
            engine_config config = engine_test::inline_config();
            if (nullRendering) {
                engine_test::enable_null_rendering(config);
            }
            return config;
        }

        /// <summary>
        /// A new entity of the active scene at 'where', with a mesh renderer bound to 'mesh' (a null uuid leaves the
        /// reference null).
        /// </summary>
        [[nodiscard]] ecs::entity create_mesh_entity(
          std::string_view name,
          const assets::asset_id &mesh,
          const scene::local_transform &where = {},
          ecs::entity parent = ecs::NULL_ENTITY
        ) {
            scene::scene &active = app.context().scenes->active();
            const core::result<ecs::entity> entity = active.create_entity(core::string_id::intern(name), parent);
            CONJURE_REQUIRE_OK(entity);
            CONJURE_REQUIRE_OK(active.set_local_transform(entity.value(), where));
            renderer::mesh_renderer_component meshRenderer = {};
            if (!mesh.is_null()) {
                meshRenderer.mesh = app.context().assets->bind<renderer::mesh_asset>(mesh);
            }
            ecs::world &world = *app.context().world;
            CONJURE_REQUIRE_OK(world.add<renderer::mesh_renderer_component>(entity.value(), meshRenderer));
            meshEntities.push_back(entity.value());
            return entity.value();
        }

        /// <summary>
        /// The bounds the loaded mesh asset 'mesh' reports (the model-space box local_bounds must equal).
        /// </summary>
        [[nodiscard]] math::aabb asset_bounds(const assets::asset_id &mesh) {
            const renderer::mesh_asset *loaded = app.context().assets->bind<renderer::mesh_asset>(mesh).get();
            REQUIRE(loaded != nullptr);
            return loaded->bounds();
        }

        /// <summary>
        /// The entity's local_bounds box, nullopt without the component.
        /// </summary>
        [[nodiscard]] std::optional<math::aabb> bounds_of(ecs::entity entity) const {
            const scene::local_bounds *bounds = std::as_const(*app.context().world).get<scene::local_bounds>(entity);
            if (bounds == nullptr) {
                return std::nullopt;
            }
            return bounds->box;
        }
    };

    /// <summary>
    /// Switches a component of an entity on or off.
    /// </summary>
    template <typename ComponentType>
    void enable_component(ecs::world &world, ecs::entity entity, bool enabled) {
        const ecs::component_id id = world.registry().id_of<ComponentType>();
        CONJURE_REQUIRE_OK(world.set_component_enabled(entity, id, enabled));
    }

    [[nodiscard]] ecs::entity create_camera(application &app) {
        scene::scene &active = app.context().scenes->active();
        const core::result<ecs::entity> entity = active.create_entity(core::string_id("camera"));
        CONJURE_REQUIRE_OK(entity);
        scene::local_transform where = {};
        where.position = math::vec3(0.0f, 1.0f, 5.0f);
        CONJURE_REQUIRE_OK(active.set_local_transform(entity.value(), where));
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::camera_component>(entity.value()));
        return entity.value();
    }

    /// <summary>
    /// The descriptor of a project whose project.json carries 'rendering' (the JSON of the "rendering" member) in
    /// 'directory', started as the editor or as a runtime, with rendering on the null device or disabled.
    /// </summary>
    [[nodiscard]] application_desc rendering_project_desc(
      const temp_directory &directory,
      std::string_view rendering,
      bool editor,
      bool nullRendering
    ) {
        const std::string member = std::format(R"("rendering": {})", rendering);
        project loaded = engine_test::write_project(directory.path(), "rendering_defaults", {}, member);
        engine_config config = engine_test::inline_config();
        config.projectPath = loaded.root_directory();
        config.editor = editor;
        loaded.apply_to(config);
        if (nullRendering) {
            engine_test::enable_null_rendering(config);
        }
        application_desc desc = engine_test::make_desc(config);
        desc.project = std::move(loaded);
        return desc;
    }

    /// <summary>
    /// How many messages of a level the capture holds that contain 'text'.
    /// </summary>
    [[nodiscard]] usize count_containing(const log_capture &logs, core::log_level level, std::string_view text) {
        const std::vector<std::string> messages = logs.messages(level);
        return static_cast<usize>(std::count_if(messages.begin(), messages.end(), [text](const std::string &message) {
            return message.find(text) != std::string::npos;
        }));
    }

    /// <summary>
    /// A root entity of the active scene with a fixed scene guid (so the tie-break order is known) and a
    /// render_settings component.
    /// </summary>
    [[nodiscard]] ecs::entity create_settings_entity(
      application &app,
      const core::uuid &guid,
      const renderer::render_settings_component &settings
    ) {
        scene::scene &active = app.context().scenes->active();
        const core::result<ecs::entity> entity = active.create_entity(core::string_id("render_settings"));
        CONJURE_REQUIRE_OK(entity);
        CONJURE_REQUIRE_OK(active.set_guid(entity.value(), guid));
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::render_settings_component>(entity.value(), settings));
        return entity.value();
    }

    // The project defaults of the settings tests: one leaf of each group, all away from the engine defaults.
    constexpr std::string_view PROJECT_DEFAULTS = R"({"defaults": {"post_process": {"tonemap": "agx",
      "bloom_intensity": 0.5}, "shadows": {"distance": 60.0}, "ssao": {"radius": 0.75}}})";

    /// <summary>
    /// The engine defaults with PROJECT_DEFAULTS applied.
    /// </summary>
    [[nodiscard]] renderer::render_settings project_defaults() {
        renderer::render_settings settings = {};
        settings.postProcess.tonemap = renderer::tonemap_operator::AGX;
        settings.postProcess.bloomIntensity = 0.5f;
        settings.shadows.distance = 60.0f;
        settings.ssao.radius = 0.75f;
        return settings;
    }

    /// <summary>
    /// A renderer_subsystem started by itself for a headless runtime, as the application starts it but without
    /// engine_config::validate: on the null device, which reports 'deviceLimit' as its largest texture side
    /// (rhi::device_desc::nullMaxTextureDimension2d) and never refuses a larger texture, with an off-screen size
    /// and debug view that validate allows only on a real backend. That way the target's creation, its refusal and
    /// the extraction into it run on every platform without a GPU. With 'textureFaultSkip' the device refuses the
    /// texture after that many created ones (null_fault::TEXTURE), armed just before startup. There is no swapchain
    /// and no window. The result of startup is kept in 'started'; the subsystem is shut down on destruction, also
    /// after a failed startup (as the application does).
    /// </summary>
    class direct_offscreen_startup {
        public:
            engine_services services = {};
            engine_config config = engine_test::inline_config();
            engine_context context = {};
            std::unique_ptr<renderer_subsystem> subsystem = nullptr;
            core::result<void> started = core::result<void>::success();

        public:
            direct_offscreen_startup(
              const math::uvec2 &offscreenSize,
              u32 deviceLimit,
              offscreen_debug_view debugView = offscreen_debug_view::NONE,
              std::optional<u32> textureFaultSkip = std::nullopt
            ) {
                engine_test::enable_null_rendering(config);
                config.rendering.offscreenWidth = offscreenSize.x;
                config.rendering.offscreenHeight = offscreenSize.y;
                config.rendering.offscreenDebugView = debugView;
                services.components = std::make_unique<ecs::component_registry>();
                CONJURE_REQUIRE_OK(scene::register_components(*services.components));
                assets::asset_manager_desc assetDesc = {};
                assetDesc.jobs = &services.jobs;
                assetDesc.source = std::make_unique<assets::memory_asset_source>();
                services.assetManager = std::make_unique<assets::asset_manager>(std::move(assetDesc));

                rhi::device_desc deviceDesc = {};
                deviceDesc.backend = rhi::graphics_backend::NULL_DEVICE;
                deviceDesc.nullMaxTextureDimension2d = deviceLimit;
                core::result<std::unique_ptr<rhi::device>> device = rhi::device::create(deviceDesc);
                CONJURE_REQUIRE_OK(device);
                services.device = std::move(device).value();

                context.config = &config;
                context.components = services.components.get();
                context.assets = services.assetManager.get();
                context.device = services.device.get();
                subsystem = std::make_unique<renderer_subsystem>(services);
                if (textureFaultSkip.has_value()) {
                    services.device->inject_null_fault(rhi::null_fault::TEXTURE, *textureFaultSkip);
                }
                started = subsystem->startup(context);
            }

            ~direct_offscreen_startup() {
                if (subsystem != nullptr) {
                    subsystem->shutdown(context);
                }
            }

            direct_offscreen_startup(const direct_offscreen_startup &) = delete;
            direct_offscreen_startup &operator=(const direct_offscreen_startup &) = delete;

        public:
            /// <summary>
            /// One run of engine.render_extract over 'world' (built on services.components) into 'target'.
            /// </summary>
            void extract(ecs::world &world, renderer::render_scene &target) {
                ecs::scheduler_desc schedulerDesc = {};
                schedulerDesc.parallelSystems = false;
                schedulerDesc.parallelChunks = false;
                ecs::scheduler scheduler(world, nullptr, schedulerDesc);
                CONJURE_REQUIRE_OK(subsystem->register_systems(scheduler, context));
                CONJURE_REQUIRE_OK(scheduler.finalise());
                services.extractTarget = &target;
                scheduler.run_phase(ecs::system_phase::EXTRACT, ecs::frame_info{});
                services.extractTarget = nullptr;
            }
    };

    /// <summary>
    /// An entity of 'world' with a camera (main or not) at the origin looking down -Z.
    /// </summary>
    void add_world_camera(ecs::world &world, bool isMain) {
        const core::result<ecs::entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        renderer::camera_component camera = {};
        camera.isMain = isMain;
        CONJURE_REQUIRE_OK(world.add<renderer::camera_component>(created.value(), camera));
        CONJURE_REQUIRE_OK(world.add<scene::render_world_transform>(created.value()));
    }

    /// <summary>
    /// The height in world units of the overlay lines debug text was expanded into (the highest vertex minus the
    /// lowest); 0 without any.
    /// </summary>
    [[nodiscard]] f32 overlay_height(const renderer::debug_draw_buffer &buffer) {
        if (buffer.overlay().empty()) {
            return 0.0f;
        }
        f32 lowest = buffer.overlay().front().position.y;
        f32 highest = lowest;
        for (const renderer::debug_vertex &vertex : buffer.overlay()) {
            lowest = std::min(lowest, vertex.position.y);
            highest = std::max(highest, vertex.position.y);
        }
        return highest - lowest;
    }
}

TEST_SUITE("engine/renderer_subsystem") {

    TEST_CASE("renderer_subsystem - the renderer components are registered even without rendering") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        const ecs::component_registry &registry = *app.context().components;
        CHECK(registry.find(core::string_id(renderer::MESH_RENDERER_COMPONENT_TYPE_NAME)).is_valid());
        CHECK(registry.find(core::string_id(renderer::SPRITE_COMPONENT_TYPE_NAME)).is_valid());
        CHECK(registry.find(core::string_id(renderer::CAMERA_COMPONENT_TYPE_NAME)).is_valid());
        CHECK(registry.find(core::string_id(renderer::LIGHT_COMPONENT_TYPE_NAME)).is_valid());
        CHECK(registry.find(core::string_id(renderer::ENVIRONMENT_COMPONENT_TYPE_NAME)).is_valid());
        CHECK(registry.find(core::string_id(renderer::RENDER_SETTINGS_COMPONENT_TYPE_NAME)).is_valid());
        CHECK(registry.find(core::string_id(renderer::POST_PROCESS_COMPONENT_TYPE_NAME)).is_valid());
        CHECK(registry.find(core::string_id(renderer::PARTICLE_EMITTER_COMPONENT_TYPE_NAME)).is_valid());
        CHECK(registry.find(core::string_id(renderer::POST_PROCESS_VOLUME_TYPE_NAME)).is_valid());
        CHECK(registry.find(core::string_id(renderer::SKYLIGHT_COMPONENT_TYPE_NAME)).is_valid());
        CHECK(registry.find(core::string_id("conjure.renderer.line")).is_valid());
        CHECK(registry.find(core::string_id("conjure.renderer.trail")).is_valid());
        CHECK(app.context().assets->types().find(renderer::MESH_ASSET_TYPE_NAME) != nullptr);
        CHECK(app.context().renderer == nullptr);
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - each renderer component can be switched off") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        const ecs::component_registry &registry = *app.context().components;
        constexpr std::array<std::string_view, 13> TYPES = {
            renderer::MESH_RENDERER_COMPONENT_TYPE_NAME,
            renderer::SPRITE_COMPONENT_TYPE_NAME,
            renderer::CAMERA_COMPONENT_TYPE_NAME,
            renderer::LIGHT_COMPONENT_TYPE_NAME,
            renderer::ENVIRONMENT_COMPONENT_TYPE_NAME,
            renderer::RENDER_SETTINGS_COMPONENT_TYPE_NAME,
            renderer::POST_PROCESS_COMPONENT_TYPE_NAME,
            renderer::SPRITE_ANIMATION_COMPONENT_TYPE_NAME,
            renderer::PARTICLE_EMITTER_COMPONENT_TYPE_NAME,
            renderer::POST_PROCESS_VOLUME_TYPE_NAME,
            renderer::SKYLIGHT_COMPONENT_TYPE_NAME,
            "conjure.renderer.line",
            "conjure.renderer.trail"
        };
        for (const std::string_view type : TYPES) {
            CAPTURE(type);
            const ecs::component_id id = registry.find(core::string_id(type));
            REQUIRE(id.is_valid());
            CHECK(registry.info(id).is_switchable());
        }
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - shader_directory prefers the configured path") {
        engine_config config = engine_config::defaults();
        config.rendering.shaderDirectory.clear();
        const std::filesystem::path expected = std::filesystem::path("C:/engine") / "shaders";
        CHECK(renderer_subsystem::shader_directory(config, "C:/engine") == expected);
        config.rendering.shaderDirectory = "D:/custom";
        CHECK(renderer_subsystem::shader_directory(config, "C:/engine") == std::filesystem::path("D:/custom"));
    }

    TEST_CASE("regression - code sweep F027 the shader index is built beside the executable") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        const engine_config config = engine_config::defaults();
        REQUIRE(config.rendering.shaderDirectory.empty());
        const std::filesystem::path beside = renderer_subsystem::shader_directory(config, core::executable_directory());
        CHECK(std::filesystem::is_regular_file(beside / "index.json"));
        // The directory conjure_shaders builds into is the one the engine opens by default.
        std::error_code ignored = {};
        CHECK(std::filesystem::equivalent(beside, engine_test::shader_directory(), ignored));
    }

    TEST_CASE("regression - code sweep F027 a renderer starts with no shader directory configured") {
        // What conjure_editor and conjure_runtime do on a windowed start: no rendering.shaderDirectory, so the
        // library is opened next to the executable.
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        config.rendering.shaderDirectory.clear();
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.context().renderer != nullptr);
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - a loaded mesh is uploaded and extracted with the camera view") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().renderer != nullptr);
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);

        // Extraction must add nothing to the empty frame. Measure this executable's baseline here.
        // test_hierarchy_propagation.cpp separately enforces zero even with MSVC debug iterators.
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        u64 emptyFrame = 0;
        for (u32 frame = 0; frame < BASELINE_FRAMES; ++frame) {
            allocation_scope scope = {};
            CONJURE_REQUIRE_OK(app.step_frame());
            emptyFrame = std::max(emptyFrame, scope.allocation_count());
        }

        // A cube from a memory source added next to the project's cache source.
        const assets::asset_id meshId = core::uuid::generate();
        std::unique_ptr<assets::memory_asset_source> source = std::make_unique<assets::memory_asset_source>();
        source->add(mesh_blob(meshId), "assets://meshes/cube.mesh");
        app.context().assets->add_source(std::move(source));
        assets::asset_handle handle = app.context().assets->load(meshId);

        CONJURE_UNUSED(create_camera(app));
        scene::scene &active = app.context().scenes->active();
        const core::result<ecs::entity> cube = active.create_entity(core::string_id("cube"));
        CONJURE_REQUIRE_OK(cube);
        renderer::mesh_renderer_component meshRenderer = {};
        meshRenderer.mesh = app.context().assets->bind<renderer::mesh_asset>(meshId);
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::mesh_renderer_component>(cube.value(), meshRenderer));
        const core::result<ecs::entity> lamp = active.create_entity(core::string_id("lamp"));
        CONJURE_REQUIRE_OK(lamp);
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::light_component>(lamp.value()));
        const core::result<ecs::entity> hidden = active.create_entity(core::string_id("hidden"));
        CONJURE_REQUIRE_OK(hidden);
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::light_component>(hidden.value()));
        CONJURE_REQUIRE_OK(app.context().world->add<scene::disabled>(hidden.value()));

        CONJURE_REQUIRE_OK(engine_test::step_until(app, [&handle] {
            return handle.is_terminal();
        }));
        REQUIRE(handle.state() == assets::asset_state::LOADED);
        CONJURE_REQUIRE_OK(app.step_frame());

        CHECK(subsystem->stats().uploads >= 1);
        CHECK(app.context().renderer->find_mesh(meshId).is_valid());
        CHECK(subsystem->stats().views == 1);
        CHECK(subsystem->stats().meshes == 1);
        CHECK(subsystem->stats().meshesSkipped == 0);
        CHECK(subsystem->stats().lights == 1);
        CHECK_FALSE(subsystem->stats().environmentSeen);
        CHECK(app.context().renderer->frame_count() >= 1);

        // In steady state a frame with a camera, a mesh and a light costs no more than the empty frame
        // (08_testing.md 7.1, engine.full_frame_10k_transform_render).
        for (u32 frame = 0; frame < 3; ++frame) {
            CAPTURE(frame);
            allocation_scope scope = {};
            CONJURE_REQUIRE_OK(app.step_frame());
            const u64 allocations = scope.allocation_count();
            CHECK_MESSAGE(
              allocations <= emptyFrame,
              "a warmed-up extraction frame allocated " << allocations << " block(s); the empty frame " << emptyFrame
            );
        }
        CHECK(subsystem->stats().views == 1);
        CHECK(subsystem->stats().meshes == 1);

        // The test's own reference goes before shutdown: the manager asserts on live handles.
        CONJURE_REQUIRE_OK(app.context().world->destroy_entity(cube.value()));
        handle = assets::asset_handle{};
        app.shutdown();
    }

    TEST_CASE("regression - code sweep F104 a submitted view is drawn into its own target by the engine frame") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer::renderer *instance = app.context().renderer;
        REQUIRE(instance != nullptr);
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        CONJURE_UNUSED(create_camera(app));

        renderer::render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(96, 64);
        const core::result<renderer::render_target_id> target = instance->create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(target);
        renderer::render_view view = {};
        view.viewFromWorld = glm::lookAt(math::vec3(0.0f, 2.0f, 8.0f), math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f));
        view.cameraPosition = math::vec3(0.0f, 2.0f, 8.0f);
        view.target = target.value();

        // Headless there is no swapchain, so the scene camera is counted but draws nowhere; the submitted view
        // has its target and is what the frame renders. This is how the editor's viewport and screenshots get
        // their picture of the scene.
        instance->submit_view(view);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem->stats().views == 1);
        CHECK(instance->stats().viewsRendered == 1);
        CHECK(instance->submitted_view_count() == 0);
        REQUIRE(instance->get_render_target(target.value()) != nullptr);
        CHECK(instance->get_render_target(target.value())->frames_rendered() == 1);

        // Not submitted again: the next frame leaves the target alone.
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(instance->stats().viewsRendered == 0);
        CHECK(instance->get_render_target(target.value())->frames_rendered() == 1);
        CHECK(logs.count(core::log_level::WARN) == 0);
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - only a runtime with a swapchain presents its cameras") {
        // 04_editor.md 3.10: in the editor a scene camera drawn into the back buffer would only show through
        // the gaps between the panels, so the editor's cameras are drawn into its own targets instead.
        engine_config runtime = engine_config::defaults();
        runtime.editor = false;
        engine_config editor = engine_config::defaults();
        editor.editor = true;
        CHECK(renderer_subsystem::presents_cameras(runtime, true));
        CHECK_FALSE(renderer_subsystem::presents_cameras(runtime, false));
        CHECK_FALSE(renderer_subsystem::presents_cameras(editor, true));
        CHECK_FALSE(renderer_subsystem::presents_cameras(editor, false));
    }

    TEST_CASE("renderer_subsystem - the editor's renderer starts with a back-buffer clear and the runtime's without") {
        engine_config runtime = engine_config::defaults();
        runtime.editor = false;
        CHECK_FALSE(renderer_subsystem::default_back_buffer_clear(runtime).has_value());
        engine_config editor = engine_config::defaults();
        editor.editor = true;
        const std::optional<math::vec4> editorClear = renderer_subsystem::default_back_buffer_clear(editor);
        REQUIRE(editorClear.has_value());
        CHECK(*editorClear == renderer_subsystem::EDITOR_BACK_BUFFER_CLEAR);
        CHECK(editorClear->w == doctest::Approx(1.0f));   // opaque: nothing behind the window shows through

        REQUIRE_FALSE(engine_test::shader_directory().empty());
        for (const bool asEditor : {false, true}) {
            CAPTURE(asEditor);
            engine_config config = engine_test::inline_config();
            engine_test::enable_null_rendering(config);
            config.editor = asEditor;
            application app(engine_test::make_desc(config));
            CONJURE_REQUIRE_OK(app.initialise());
            REQUIRE(app.context().renderer != nullptr);
            CHECK(app.context().renderer->back_buffer_clear() == renderer_subsystem::default_back_buffer_clear(config));
            app.shutdown();
        }
    }

    TEST_CASE("renderer_subsystem - a preview shows its own light or a soft fill for one frame") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        config.editor = true;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        auto &subsystem = CONJURE_REQUIRE_NOT_NULL(renderer_subsystem::find(app.subsystems()));
        CONJURE_UNUSED(create_camera(app));
        auto isolated = std::make_shared<ecs::world>(*app.context().components);
        app.preview_world(isolated);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem.stats().views == 0);
        CHECK(subsystem.stats().lights == 1);
        for (u32 index = 0; index < 2; ++index) {
            const auto lamp = isolated->create_entity();
            CONJURE_REQUIRE_OK(lamp);
            CONJURE_REQUIRE_OK(isolated->add<scene::render_world_transform>(lamp.value()));
            CONJURE_REQUIRE_OK(isolated->add<renderer::light_component>(lamp.value()));
        }
        app.preview_world(isolated);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem.stats().lights == 2);
        CHECK(isolated.use_count() == 1);
        isolated.reset();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem.stats().views == 1);
        CHECK(subsystem.stats().lights == 0);
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - a model preview cannot rearm the scene warning about a second sun") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        config.editor = true;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_UNUSED(create_camera(app));
        auto &active = app.context().scenes->active();
        auto &world = *app.context().world;
        const auto sky = active.create_entity(core::string_id("Sky"));
        const auto lamp = active.create_entity(core::string_id("Sun"));
        CONJURE_REQUIRE_OK(sky);
        CONJURE_REQUIRE_OK(lamp);
        CONJURE_REQUIRE_OK(world.add<renderer::skylight_component>(sky.value()));
        renderer::light_component sun = {};
        sun.lightData.type = renderer::light_type::DIRECTIONAL;
        CONJURE_REQUIRE_OK(world.add(lamp.value(), sun));
        auto isolated = std::make_shared<ecs::world>(*app.context().components);
        const auto light = isolated->create_entity();
        CONJURE_REQUIRE_OK(light);
        CONJURE_REQUIRE_OK(isolated->add<scene::render_world_transform>(light.value()));
        CONJURE_REQUIRE_OK(isolated->add(light.value(), sun));
        constexpr std::string_view EXTRA_SUN_WARNING = "both light this scene";
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(count_warnings(logs, EXTRA_SUN_WARNING) == 1);
        app.preview_world(isolated);
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(count_warnings(logs, EXTRA_SUN_WARNING) == 1);
        // Removing the extra light in the actual scene still resets the warning.
        CONJURE_REQUIRE_OK(world.remove<renderer::light_component>(lamp.value()));
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(world.add(lamp.value(), sun));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(count_warnings(logs, EXTRA_SUN_WARNING) == 2);
        isolated.reset();
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - the editor's extraction counts its cameras and submits none") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        config.editor = true;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer::renderer *instance = app.context().renderer;
        REQUIRE(instance != nullptr);
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        CONJURE_UNUSED(create_camera(app));
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem->stats().views == 1);
        // Nothing reached the renderer: no view rendered, none skipped for want of a swapchain, no WARN.
        CHECK(instance->stats().viewsRendered == 0);
        CHECK(instance->stats().viewsSkipped == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - each off-screen debug view maps onto the renderer's view debug mode") {
        CHECK(renderer_subsystem::to_view_debug_mode(offscreen_debug_view::NONE) == renderer::view_debug_mode::NONE);
        CHECK(
          renderer_subsystem::to_view_debug_mode(offscreen_debug_view::AMBIENT_OCCLUSION)
          == renderer::view_debug_mode::AMBIENT_OCCLUSION
        );
    }

    TEST_CASE("renderer_subsystem - without a swapchain or an off-screen target the cameras are counted and dropped") {
        // The null device validates no off-screen size, so a headless runtime there has no target: its camera is
        // counted, nothing is drawn or skipped, and there is nothing to read back.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer::renderer *instance = app.context().renderer;
        REQUIRE(instance != nullptr);
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        CHECK_FALSE(subsystem->has_offscreen_target());
        CHECK_FALSE(subsystem->game_picture_target().is_valid());
        CHECK(subsystem->game_picture_size() == math::uvec2(0, 0));
        CONJURE_UNUSED(create_camera(app));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem->stats().views == 1);
        CHECK(instance->stats().viewsRendered == 0);
        CHECK(instance->stats().viewsSkipped == 0);
        CONJURE_CHECK_ERROR(subsystem->read_back_offscreen(), engine_error::NOT_AVAILABLE);
        CHECK(logs.count(core::log_level::WARN) == 0);
        app.shutdown();
    }

    TEST_CASE("regression - code sweep W5-GOLDEN-NIGHTLY-B an off-screen side above the device's limit fails startup") {
        // validate() bounds each side by MAX_OFFSCREEN_EXTENT only; a device with a lower limit (a Vulkan device
        // may report less) must refuse the target at startup instead of creating an image the API does not allow.
        // The null device reports the limit it is given and would create the larger texture regardless.
        constexpr u32 DEVICE_LIMIT = 32;
        math::uvec2 size = math::uvec2(0, 0);
        bool fits = false;
        SUBCASE("the width above the limit") {
            size = math::uvec2(DEVICE_LIMIT + 1, 16);
        }
        SUBCASE("the height above the limit") {
            size = math::uvec2(16, DEVICE_LIMIT + 1);
        }
        SUBCASE("both sides at the limit") {
            size = math::uvec2(DEVICE_LIMIT, DEVICE_LIMIT);
            fits = true;
        }
        CAPTURE(size.x);
        CAPTURE(size.y);
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        direct_offscreen_startup fixture(size, DEVICE_LIMIT);
        if (fits) {
            CONJURE_CHECK_OK(fixture.started);
            CHECK(fixture.subsystem->has_offscreen_target());
            CHECK(fixture.services.renderer != nullptr);
            CHECK(fixture.subsystem->game_picture_target().is_valid());
            CHECK(fixture.subsystem->game_picture_size() == size);
            return;
        }
        CONJURE_CHECK_ERROR(fixture.started, engine_error::RENDERER_INIT_FAILED);
        if (!fixture.started.has_value()) {
            const std::string message = fixture.started.get_error().to_string();
            CAPTURE(message);
            const std::string what = std::format("creating the {} x {} off-screen target", size.x, size.y);
            CHECK(message.find(what) != std::string::npos);
            CHECK(message.find("the device's largest texture side is 32") != std::string::npos);
        }
        // The failed step leaves nothing half-built: no renderer, no shader library, no target.
        CHECK(fixture.services.renderer == nullptr);
        CHECK(fixture.services.shaders == nullptr);
        CHECK_FALSE(fixture.subsystem->has_offscreen_target());
        CHECK_FALSE(fixture.subsystem->game_picture_target().is_valid());
        CHECK(fixture.subsystem->game_picture_size() == math::uvec2(0, 0));
        CONJURE_CHECK_ERROR(fixture.subsystem->read_back_offscreen(), engine_error::NOT_AVAILABLE);
    }

    TEST_CASE("regression - code sweep W5-GOLDEN-NIGHTLY-B the renderer refusing the off-screen target fails startup") {
        // A device within its texture limit can still refuse the target's textures (out of memory): startup fails
        // with RENDERER_INIT_FAILED naming the target, and leaves no renderer, shader library or target behind.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        const u32 deviceLimit = rhi::device_desc{}.nullMaxTextureDimension2d;
        u32 rendererTextures = 0;
        {
            // The textures renderer::create makes; the next one created is the target's first.
            direct_offscreen_startup withoutTarget(math::uvec2(0, 0), deviceLimit);
            CONJURE_REQUIRE_OK(withoutTarget.started);
            const std::optional<rhi::null_device_stats> stats = withoutTarget.services.device->null_stats();
            REQUIRE(stats.has_value());
            rendererTextures = stats->texturesCreated;
        }
        CAPTURE(rendererTextures);
        log_capture logs = {};
        logs.allow_errors();    // the device reports the refused texture as an ERROR
        direct_offscreen_startup fixture(
          math::uvec2(48, 24),
          deviceLimit,
          offscreen_debug_view::NONE,
          rendererTextures
        );
        CONJURE_CHECK_ERROR(fixture.started, engine_error::RENDERER_INIT_FAILED);
        if (!fixture.started.has_value()) {
            const std::string message = fixture.started.get_error().to_string();
            CAPTURE(message);
            CHECK(message.find("creating the 48 x 24 off-screen target") != std::string::npos);
        }
        // The injected fault fired: the device refused the texture, and the message above says it was the target's.
        CHECK(logs.contains(core::log_level::ERR, "refused by the injected null_fault::TEXTURE"));
        CHECK(fixture.services.renderer == nullptr);
        CHECK(fixture.services.shaders == nullptr);
        CHECK_FALSE(fixture.subsystem->has_offscreen_target());
        CONJURE_CHECK_ERROR(fixture.subsystem->read_back_offscreen(), engine_error::NOT_AVAILABLE);
    }

    TEST_CASE("renderer_subsystem - the main camera goes into the off-screen target with its debug view") {
        // The null device lets every platform check the submission. Both main cameras count as candidates.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        offscreen_debug_view debugView = offscreen_debug_view::NONE;
        SUBCASE("no debug view") {
            debugView = offscreen_debug_view::NONE;
        }
        SUBCASE("the ambient-occlusion debug view") {
            debugView = offscreen_debug_view::AMBIENT_OCCLUSION;
        }
        CAPTURE(static_cast<u32>(debugView));
        direct_offscreen_startup fixture(math::uvec2(48, 24), rhi::device_desc{}.nullMaxTextureDimension2d, debugView);
        CONJURE_REQUIRE_OK(fixture.started);
        REQUIRE(fixture.subsystem->has_offscreen_target());
        CONJURE_CHECK_ERROR(fixture.subsystem->read_back_offscreen(), core::error_code::INVALID_STATE);

        ecs::world world(*fixture.services.components);
        add_world_camera(world, true);
        add_world_camera(world, true);
        add_world_camera(world, false);
        renderer::render_scene target = {};
        fixture.extract(world, target);
        CHECK(fixture.subsystem->stats().views == 2);
        REQUIRE(target.views.size() == 1);
        const renderer::render_view &view = target.views.front();
        REQUIRE(view.target.is_valid());
        const renderer::render_target *drawnInto = fixture.services.renderer->get_render_target(view.target);
        REQUIRE(drawnInto != nullptr);
        CHECK(drawnInto->size() == math::uvec2(48, 24));
        CHECK(view.viewport.width == 0);
        CHECK(view.viewport.height == 0);
        CHECK(view.debugMode == renderer_subsystem::to_view_debug_mode(debugView));
    }

    TEST_CASE("renderer_subsystem - only the authored animation changes the world hash and saved data") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        ecs::world &world = *app.context().world;
        const auto id = world.registry().id_of<renderer::sprite_animation_component>();
        REQUIRE(id.is_valid());
        const auto entity = world.create_entity();
        CONJURE_REQUIRE_OK(entity);
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_animation_component>(entity.value()));
        auto &animation = CONJURE_REQUIRE_NOT_NULL(world.get<renderer::sprite_animation_component>(entity.value()));
        const auto empty = ecs::world_hash(world);
        animation.clip = core::string_id::intern("Fly");
        const auto before = ecs::world_hash(world);
        CHECK(empty != before);
        auto &clocks = CONJURE_REQUIRE_NOT_NULL(app.context().spritePlaybacks).entries;
        clocks[entity.value().to_u64()].stop(animation);
        REQUIRE(clocks[entity.value().to_u64()].stopped);
        CHECK(ecs::world_hash(world) == before);
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(ecs::component_to_json(world, entity.value(), id, out));
        const auto saved = core::json::document::parse(out.finish());
        CONJURE_REQUIRE_OK(saved);
        CHECK(saved.value().root().size() == 4);
        const auto copy = world.create_entity();
        CONJURE_REQUIRE_OK(copy);
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_animation_component>(copy.value()));
        CONJURE_REQUIRE_OK(ecs::component_from_json(world, copy.value(), id, saved.value().root()));
        const auto &loaded = CONJURE_REQUIRE_NOT_NULL(world.get<renderer::sprite_animation_component>(copy.value()));
        CHECK(loaded.clip == core::string_id::intern("Fly"));
        CHECK_FALSE(clocks[copy.value().to_u64()].stopped);
    }

    TEST_CASE("renderer_subsystem - sprite clocks survive switches and end with the component or object") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        auto &world = *app.context().world;
        auto &clocks = CONJURE_REQUIRE_NOT_NULL(app.context().spritePlaybacks).entries;
        const auto id = world.registry().id_of<renderer::sprite_animation_component>();
        const auto initial = world.create_entity();
        CONJURE_REQUIRE_OK(initial);
        const auto actor = initial.value();
        const renderer::sprite_animation_component authored = {.clip = core::string_id::intern("Fly")};
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_animation_component>(actor, authored));
        clocks[actor.to_u64()].stop(authored);
        CONJURE_REQUIRE_OK(world.set_component_enabled(actor, id, false));
        CONJURE_REQUIRE_OK(world.set_component_enabled(actor, id, true));
        CHECK(clocks[actor.to_u64()].stopped);
        CONJURE_REQUIRE_OK(world.remove<renderer::sprite_animation_component>(actor));
        CHECK(clocks.find(actor.to_u64()) == clocks.end());
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_animation_component>(actor, authored));
        CHECK(clocks[actor.to_u64()].is_playing(authored));
        clocks[actor.to_u64()].stop(authored);
        CONJURE_REQUIRE_OK(world.set_component_enabled(actor, id, false));
        CONJURE_REQUIRE_OK(world.destroy_entity(actor));
        CHECK(clocks.find(actor.to_u64()) == clocks.end());
        const auto reused = world.create_entity();
        CONJURE_REQUIRE_OK(reused);
        REQUIRE(reused.value().index == actor.index);
        CHECK(reused.value().generation != actor.generation);
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_animation_component>(reused.value(), authored));
        CHECK(clocks[reused.value().to_u64()].is_playing(authored));
        world.clear();
        CHECK(clocks.empty());
    }

    TEST_CASE("renderer_subsystem - duplicating a finished effect starts a new animation") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        auto &scene = app.context().scenes->active();
        auto &world = scene.world();
        auto &clocks = CONJURE_REQUIRE_NOT_NULL(app.context().spritePlaybacks).entries;
        const auto source = scene.create_entity(core::string_id::intern("Flash"));
        CONJURE_REQUIRE_OK(source);
        auto bytes = renderer::texture_asset::solid_colour({}, renderer::texture_colour_space::SRGB, 4, 2).write_blob();
        bytes[4] = std::byte{2};
        constexpr std::string_view SHEET = R"({"x":2,"clips":[{"name":"Pop","first":1,"last":2}]})";
        bytes.push_back(static_cast<std::byte>(SHEET.size()));
        bytes.insert(bytes.end(), 3, std::byte{0});
        for (const auto letter : SHEET) {
            bytes.push_back(static_cast<std::byte>(letter));
        }
        auto texture = renderer::texture_asset::parse_blob(bytes);
        CONJURE_REQUIRE_OK(texture);
        texture.value().set_filter(renderer::sampler_filter::POINT);
        assets::asset_slot slot = {};
        slot.id = core::uuid(3, 89);
        slot.state = assets::asset_state::LOADED;
        slot.object = &texture.value();
        renderer::sprite_component sprite = {};
        sprite.texture = assets::asset_ref<renderer::texture_asset>(slot.id, &slot);
        const renderer::sprite_animation_component data = {.clip = core::string_id::intern("Pop"), .loop = false};
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_component>(source.value(), sprite));
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_animation_component>(source.value(), data));
        auto &old = clocks[source.value().to_u64()];
        CHECK(old.advance(data, &sprite, 0.0f).empty());
        CHECK(old.advance(data, &sprite, 1.0f).empty());
        CHECK_FALSE(old.is_playing(data));
        const auto twin = scene.duplicate_subtree(source.value());
        CONJURE_REQUIRE_OK(twin);
        const auto &copy = CONJURE_REQUIRE_NOT_NULL(world.get<renderer::sprite_animation_component>(twin.value()));
        auto &fresh = clocks[twin.value().to_u64()];
        CHECK(fresh.is_playing(copy));
        CHECK(fresh.advance(copy, &sprite, 1.0f).empty());
        CHECK(fresh.is_playing(copy));
        CHECK(fresh.uv(sprite) == math::vec4(0.0f, 0.0f, 0.5f, 1.0f));
        CHECK_FALSE(clocks[source.value().to_u64()].is_playing(data));
    }

    TEST_CASE("renderer_subsystem - reporting a sprite warning leaves the name and sprite unchanged") {
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        auto &scene = app.context().scenes->active();
        auto &world = scene.world();
        const auto object = scene.create_entity(core::string_id::intern("Ship"));
        CONJURE_REQUIRE_OK(object);
        // Let the initial transform update finish moving the entity before watching its columns.
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        renderer::sprite_animation_component data = {};
        data.clip = core::string_id::intern("Run");
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_component>(object.value()));
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_animation_component>(object.value(), data));
        const auto before = world.version();
        world.bump_version();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(count_warnings(logs, "Choose a picture with a sprite sheet.") == 1);
        CHECK(world.view<const scene::name>().changed<scene::name>(before).entity_count() == 0);
        using sprite = renderer::sprite_component;
        CHECK(world.view<const sprite>().changed<sprite>(before).entity_count() == 0);
    }

    TEST_CASE("renderer_subsystem - sprite warnings keep the kind and the cause separate for the same name") {
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        auto &scene = app.context().scenes->active();
        const auto run = core::string_id::intern("Run");
        // One picture id (null) and name, but three different problems. Two instances of the
        // same problem should still share a warning.
        for (const auto name : {"No Sprite", "No Texture", "No Texture Either", "Still"}) {
            const auto object = scene.create_entity(core::string_id::intern(name));
            CONJURE_REQUIRE_OK(object);
            const std::string_view label = name;
            renderer::sprite_animation_component data = {};
            if (label == "Still") {
                data.frame = run;
            } else {
                data.clip = run;
            }
            if (label != "No Sprite") {
                CONJURE_REQUIRE_OK(scene.world().add<renderer::sprite_component>(object.value()));
            }
            CONJURE_REQUIRE_OK(scene.world().add<renderer::sprite_animation_component>(object.value(), data));
        }
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(count_warnings(logs, "frame 'Run'") == 1);
        CHECK(count_warnings(logs, "clip 'Run'") == 2);
        CHECK(count_warnings(logs, "Add a Sprite to this object.") == 1);
        CHECK(count_warnings(logs, "Choose a picture with a sprite sheet.") == 2);
        CHECK(count_warnings(logs, "2 objects") == 1);
    }

    TEST_CASE("renderer_subsystem - missing poses report the picture and an example object once per name") {
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        auto &scene = app.context().scenes->active();
        auto image = renderer::texture_asset::solid_colour({}, renderer::texture_colour_space::SRGB);
        image.set_name("actors.png");
        assets::asset_slot slot = {};
        slot.id = core::uuid(8, 25);
        slot.state = assets::asset_state::LOADED;
        slot.object = &image;
        renderer::sprite_component sprite = {};
        sprite.texture = assets::asset_ref<renderer::texture_asset>(slot.id, &slot);
        for (const auto name : {"Rocket One", "Rocket Two", "Rocket Three"}) {
            const auto object = scene.create_entity(core::string_id::intern(name));
            CONJURE_REQUIRE_OK(object);
            renderer::sprite_animation_component data = {};
            data.clip = core::string_id::intern(name == std::string_view("Rocket Three") ? "Launch" : "Fly");
            CONJURE_REQUIRE_OK(scene.world().add<renderer::sprite_component>(object.value(), sprite));
            CONJURE_REQUIRE_OK(scene.world().add<renderer::sprite_animation_component>(object.value(), data));
        }
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(count_warnings(logs, "actors.png") == 2);
        CHECK(count_warnings(logs, "2 objects") == 1);
        CHECK(count_warnings(logs, "'Fly'") == 1);
        CHECK(count_warnings(logs, "'Launch'") == 1);
        CHECK(count_warnings(logs, "Rocket") == 2);
    }

    TEST_CASE("renderer_subsystem - a sheet advances once in sync and honours both component switches") {
        log_capture logs = {};
        direct_offscreen_startup fixture(math::uvec2(48, 24), rhi::device_desc{}.nullMaxTextureDimension2d);
        CONJURE_REQUIRE_OK(fixture.started);
        engine_time clock = {};
        fixture.context.time = &clock;
        auto bytes = renderer::texture_asset::solid_colour({}, renderer::texture_colour_space::SRGB, 4, 2).write_blob();
        bytes[4] = std::byte{2};
        constexpr std::string_view SHEET = R"({"x":2,"clips":[{"name":"Run","first":1,"last":2,"fps":4}]})";
        bytes.push_back(static_cast<std::byte>(SHEET.size()));
        bytes.insert(bytes.end(), 3, std::byte{0});
        for (const auto letter : SHEET) {
            bytes.push_back(static_cast<std::byte>(letter));
        }
        auto texture = renderer::texture_asset::parse_blob(bytes);
        CONJURE_REQUIRE_OK(texture);
        texture.value().set_filter(renderer::sampler_filter::POINT);
        assets::asset_slot slot = {};
        slot.id = core::uuid(3, 88);
        slot.type = assets::asset_type_traits<renderer::texture_asset>::id();
        slot.state = assets::asset_state::LOADED;
        slot.object = &texture.value();
        ecs::world world(*fixture.services.components);
        const auto entity = world.create_entity();
        CONJURE_REQUIRE_OK(entity);
        renderer::sprite_component sprite = {};
        sprite.texture = assets::asset_ref<renderer::texture_asset>(slot.id, &slot);
        renderer::sprite_animation_component animation = {};
        animation.clip = core::string_id::intern("Run");
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_component>(entity.value(), sprite));
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_animation_component>(entity.value(), animation));
        CONJURE_REQUIRE_OK(world.add<scene::render_world_transform>(entity.value()));

        ecs::scheduler scheduler(world, nullptr, ecs::scheduler_desc{});
        CONJURE_REQUIRE_OK(fixture.subsystem->register_systems(scheduler, fixture.context));
        CONJURE_REQUIRE_OK(scheduler.finalise());
        ecs::frame_info info = {};
        info.deltaTime = 0.25f;
        const auto sync = [&](bool simulated) {
            clock.simulatedThisFrame = simulated;
            scheduler.run_phase(ecs::system_phase::SYNC, info);
        };
        const auto extract = [&]() {
            renderer::render_scene target = {};
            fixture.services.extractTarget = &target;
            scheduler.run_phase(ecs::system_phase::EXTRACT, info);
            fixture.services.extractTarget = nullptr;
            REQUIRE(target.sprites.size() == 1);
            return target.sprites[0].uvRect;
        };
        const auto spriteId = world.registry().id_of<renderer::sprite_component>();
        const auto animationId = world.registry().id_of<renderer::sprite_animation_component>();
        const math::vec4 first(0.0f, 0.0f, 0.5f, 1.0f);
        const math::vec4 last(0.5f, 0.0f, 1.0f, 1.0f);
        sync(false);
        const auto &playbacks = CONJURE_REQUIRE_NOT_NULL(fixture.context.spritePlaybacks);
        const auto shown = [&]() -> const renderer::sprite_playback & {
            const auto found = playbacks.entries.find(entity.value().to_u64());
            REQUIRE(found != playbacks.entries.end());
            return found->second;
        };
        CHECK(playbacks.syncNumber == 1);
        CHECK(shown().shownName.view() == "Frame 1");
        CHECK(shown().entries == 1);
        CHECK(extract() == first);
        sync(true);
        CHECK(extract() == last);
        CHECK(extract() == last);
        CHECK(playbacks.syncNumber == 2);
        CHECK(shown().lastSync == playbacks.syncNumber);
        CHECK(shown().shownName.view() == "Frame 2");
        CHECK(shown().entries == 2);
        sync(false);
        CHECK(extract() == last);
        CHECK(shown().enteredThisSync == 0);
        CHECK(shown().position() == 0.25);
        CONJURE_REQUIRE_OK(world.set_component_enabled(entity.value(), animationId, false));
        sync(true);
        CHECK(shown().lastSync != playbacks.syncNumber);
        CHECK(extract() == sprite.uvRect);
        CONJURE_REQUIRE_OK(world.set_component_enabled(entity.value(), animationId, true));
        CONJURE_REQUIRE_OK(world.set_component_enabled(entity.value(), spriteId, false));
        sync(true);
        CHECK(shown().lastSync != playbacks.syncNumber);
        CONJURE_REQUIRE_OK(world.set_component_enabled(entity.value(), spriteId, true));
        sync(false);
        CHECK(shown().lastSync == playbacks.syncNumber);
        CHECK(shown().entries == 2);
        CHECK(extract() == last);
        sync(true);
        CHECK(shown().entries == 3);
        CHECK(extract() == first);
    }

    TEST_CASE("renderer_subsystem - a sprite retains its entity slot and generation for Scene selection") {
        log_capture logs = {};
        direct_offscreen_startup fixture(math::uvec2(48, 24), rhi::device_desc{}.nullMaxTextureDimension2d);
        CONJURE_REQUIRE_OK(fixture.started);
        ecs::world world(*fixture.services.components);
        const core::result<ecs::entity> created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_component>(created.value()));
        CONJURE_REQUIRE_OK(world.add<scene::render_world_transform>(created.value()));
        renderer::render_scene target = {};
        fixture.extract(world, target);
        REQUIRE(target.sprites.size() == 1);
        CHECK(target.sprites[0].entityId == created.value().index);
        CHECK(target.sprites[0].entityGeneration == created.value().generation);
    }

    TEST_CASE("regression - code sweep L-perf-2 sprite sorting uses asset identity even before its upload") {
        log_capture logs = {};
        direct_offscreen_startup fixture(math::uvec2(48, 24), rhi::device_desc{}.nullMaxTextureDimension2d);
        CONJURE_REQUIRE_OK(fixture.started);
        ecs::world world(*fixture.services.components);
        for (const u64 high : {u64{1}, u64{2}}) {
            const core::result<ecs::entity> created = world.create_entity();
            CONJURE_REQUIRE_OK(created);
            renderer::sprite_component sprite = {};
            sprite.texture = assets::asset_ref<renderer::texture_asset>(core::uuid(high, 0));
            CONJURE_REQUIRE_OK(world.add<renderer::sprite_component>(created.value(), sprite));
            CONJURE_REQUIRE_OK(world.add<scene::render_world_transform>(created.value()));
        }
        renderer::render_scene target = {};
        fixture.extract(world, target);
        REQUIRE(target.sprites.size() == 2);
        REQUIRE(target.sprites[0].texture == target.sprites[1].texture);
        CHECK(renderer::sprite_batcher::sort_key(target.sprites[0]) !=
              renderer::sprite_batcher::sort_key(target.sprites[1]));
    }

    TEST_CASE("renderer_subsystem - the headless off-screen target is RGBA8_UNORM, drawn by tonemap then blit") {
        // docs/design/19_ui_system.md 13.3: the target stands in for the runtime's swapchain, so it has the swapchain's
        // display-referred format and the scene reaches it as it reaches a window: tonemapped into the renderer's
        // RGBA8_SRGB intermediate, then encoded into the target by the blit, the view's last pass. On the null device,
        // so every platform runs it.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        direct_offscreen_startup fixture(math::uvec2(48, 24), rhi::device_desc{}.nullMaxTextureDimension2d);
        CONJURE_REQUIRE_OK(fixture.started);
        REQUIRE(fixture.config.headless);
        REQUIRE_FALSE(fixture.config.editor);
        REQUIRE(fixture.subsystem->has_offscreen_target());

        ecs::world world(*fixture.services.components);
        add_world_camera(world, true);
        renderer::render_scene scene = {};
        fixture.extract(world, scene);
        REQUIRE(scene.views.size() == 1);
        const renderer::render_target *target = fixture.services.renderer->get_render_target(scene.views[0].target);
        REQUIRE(target != nullptr);
        CHECK(target->desc().colourFormat == rhi::texture_format::RGBA8_UNORM);
        CHECK(target->desc().colourFormat == rhi_subsystem::swapchain_format());

        CONJURE_REQUIRE_OK(fixture.services.renderer->render(scene));
        const renderer::render_stats &stats = fixture.services.renderer->stats();
        CHECK(stats.viewsRendered == 1);
        const std::vector<std::string_view> passes(stats.passNames.begin(), stats.passNames.end());
        std::string stream = "";
        for (const std::string_view pass : passes) {
            stream += std::format("{} ", pass);
        }
        CAPTURE(stream);
        REQUIRE(passes.size() >= 2);
        CHECK(passes[passes.size() - 2] == "tonemap");
        CHECK(passes.back() == "blit");
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("renderer_subsystem - a glyph pool page keeps its texture across uploads until shutdown") {
        // The game UI's DYNAMIC pages (docs/design/19_ui_system.md 13.2): each page goes up whole, under an asset id
        // of its own, and a draw command names it by its page.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        direct_offscreen_startup fixture(math::uvec2(48, 24), rhi::device_desc{}.nullMaxTextureDimension2d);
        CONJURE_REQUIRE_OK(fixture.started);
        renderer_subsystem &subsystem = *fixture.subsystem;
        const std::vector<u8> pixels(usize{text::GLYPH_POOL_PAGE_SIZE} * text::GLYPH_POOL_PAGE_SIZE, u8{0x80});

        CHECK_FALSE(subsystem.ui_glyph_page(2).is_valid());
        const renderer::gpu_texture_id page = subsystem.upload_ui_glyph_page(2, pixels);
        REQUIRE(page.is_valid());
        CHECK(subsystem.ui_glyph_page(2) == page);
        CHECK_FALSE(subsystem.ui_glyph_page(0).is_valid());
        CHECK_FALSE(subsystem.ui_glyph_page(3).is_valid());
        CHECK(subsystem.upload_ui_glyph_page(2, pixels) == page);
        const renderer::gpu_texture_id first = subsystem.upload_ui_glyph_page(0, pixels);
        CHECK(first.is_valid());
        CHECK(first != page);

        // Pages the pool gave back go, and one that opens again is uploaded anew.
        subsystem.release_ui_glyph_pages(1);
        CHECK(subsystem.ui_glyph_page(0) == first);
        CHECK_FALSE(subsystem.ui_glyph_page(2).is_valid());
        CHECK(subsystem.upload_ui_glyph_page(2, pixels).is_valid());
        subsystem.release_ui_glyph_pages(3);
        CHECK(subsystem.ui_glyph_page(2).is_valid());

        // A pool grown to its limit numbers pages past its largest page count.
        const u16 grown = static_cast<u16>(text::GLYPH_POOL_MAX_PAGES);
        CHECK(subsystem.upload_ui_glyph_page(grown, pixels).is_valid());
        subsystem.release_ui_glyph_pages(3);

        // Past that limit nothing is uploaded.
        const u16 beyond = static_cast<u16>(text::GLYPH_POOL_MAX_PAGES * text::GLYPH_POOL_MAX_GROWTH);
        CHECK_FALSE(subsystem.upload_ui_glyph_page(beyond, pixels).is_valid());
        CHECK_FALSE(subsystem.ui_glyph_page(beyond).is_valid());
        CHECK(logs.count(core::log_level::WARN) == 0);

        subsystem.shutdown(fixture.context);
        CHECK_FALSE(subsystem.ui_glyph_page(2).is_valid());
        CHECK_FALSE(subsystem.ui_glyph_page(0).is_valid());
        fixture.subsystem.reset();
    }

    TEST_CASE("renderer_subsystem - the off-screen target reads back after a frame that drew only the game UI") {
        // A headless runtime's scene with no camera (docs/design/19_ui_system.md 13.18): the game UI's list on the game
        // picture takes the renderer's UI-only view, which counts as a frame drawn into the target. On the null
        // device, so every platform runs it.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        direct_offscreen_startup fixture(math::uvec2(48, 24), rhi::device_desc{}.nullMaxTextureDimension2d);
        CONJURE_REQUIRE_OK(fixture.started);
        const core::result<core::image> beforeFrame = fixture.subsystem->read_back_offscreen();
        CONJURE_CHECK_ERROR(beforeFrame, core::error_code::INVALID_STATE);
        if (!beforeFrame.has_value()) {
            const std::string message = beforeFrame.get_error().to_string();
            CAPTURE(message);
            CHECK(message.find("camera") == std::string::npos);
        }

        renderer::render_scene scene = {};
        renderer::ui_draw_list &list = scene.add_ui_list();
        list.target = fixture.subsystem->game_picture_target();
        list.gamePicture = true;
        list.vertices.push_back({math::vec2(0.0f, 0.0f), math::vec2(0.0f), 0xFFFFFFFFu, 0});
        list.vertices.push_back({math::vec2(8.0f, 0.0f), math::vec2(0.0f), 0xFFFFFFFFu, 0});
        list.vertices.push_back({math::vec2(0.0f, 8.0f), math::vec2(0.0f), 0xFFFFFFFFu, 0});
        list.indices = {0, 1, 2};
        renderer::ui_draw_command command = {};
        command.clip = math::rect{math::vec2(0.0f), math::vec2(48.0f, 24.0f)};
        command.indexCount = 3;
        list.commands.push_back(command);
        CONJURE_REQUIRE_OK(fixture.services.renderer->render(scene));
        const renderer::render_stats &stats = fixture.services.renderer->stats();
        CHECK(stats.viewsRendered == 0);
        CHECK(stats.uiOnlyViews == 1);
        CHECK(stats.uiListsDrawn == 1);
        const core::result<core::image> readBack = fixture.subsystem->read_back_offscreen();
        CONJURE_REQUIRE_OK(readBack);
        CHECK(readBack.value().width() == 48);
        CHECK(readBack.value().height() == 24);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("renderer_subsystem - debug text is sized against the off-screen target's height, not the window's") {
        // The text is DEBUG_TEXT_PIXEL_HEIGHT pixels of the picture its camera fills. A headless runtime has no
        // window, so without a target it is sized against FALLBACK_TEXT_VIEW_HEIGHT (720); its cameras draw only
        // into the target, 24 pixels high here, where the same text is 720 / 24 = 30 times taller in the world.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        const u32 deviceLimit = rhi::device_desc{}.nullMaxTextureDimension2d;
        direct_offscreen_startup withTarget(math::uvec2(48, 24), deviceLimit);
        direct_offscreen_startup withoutTarget(math::uvec2(0, 0), deviceLimit);
        CONJURE_REQUIRE_OK(withTarget.started);
        CONJURE_REQUIRE_OK(withoutTarget.started);
        REQUIRE(withTarget.subsystem->has_offscreen_target());
        REQUIRE_FALSE(withoutTarget.subsystem->has_offscreen_target());

        std::array<f32, 2> heights = {0.0f, 0.0f};
        const std::array<direct_offscreen_startup *, 2> fixtures = {&withTarget, &withoutTarget};
        for (usize index = 0; index < fixtures.size(); ++index) {
            CAPTURE(index);
            direct_offscreen_startup &fixture = *fixtures[index];
            ecs::world world(*fixture.services.components);
            add_world_camera(world, true);
            REQUIRE(fixture.services.debugDraw != nullptr);
            fixture.services.debugDraw->text(math::vec3(0.0f, 0.0f, -5.0f), "H", math::vec4(1.0f));
            renderer::render_scene target = {};
            fixture.extract(world, target);
            heights[index] = overlay_height(target.debugDraw);
            CHECK(heights[index] > 0.0f);
        }
        CAPTURE(heights[0]);
        CAPTURE(heights[1]);
        CHECK(heights[0] == doctest::Approx(heights[1] * 30.0f).epsilon(0.001));
    }

    TEST_CASE("renderer_subsystem - a headless runtime draws its main camera into the off-screen target [gpu]") {
        // The target is the configured size, with the whole target as the main camera's viewport.
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        application app(engine_test::make_desc(engine_test::software_offscreen_config(48, 24)));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer::renderer *instance = app.context().renderer;
        REQUIRE(instance != nullptr);
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        CHECK(subsystem->has_offscreen_target());
        CHECK(instance->desc().swapchain == nullptr);
        CONJURE_CHECK_ERROR(subsystem->read_back_offscreen(), core::error_code::INVALID_STATE);

        // The two main cameras tie. Only the first draws into the target, as for the swapchain.
        scene::scene &active = app.context().scenes->active();
        struct camera_entry {
            const char *name = "";
            bool isMain = true;
        };
        const std::initializer_list<camera_entry> cameras = {{"left", true}, {"right", true}, {"aside", false}};
        for (const camera_entry &entry : cameras) {
            CAPTURE(entry.name);
            const core::result<ecs::entity> entity = active.create_entity(core::string_id(entry.name));
            CONJURE_REQUIRE_OK(entity);
            renderer::camera_component camera = {};
            camera.isMain = entry.isMain;
            CONJURE_REQUIRE_OK(app.context().world->add<renderer::camera_component>(entity.value(), camera));
        }
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem->stats().views == 2);
        CHECK(instance->stats().viewsRendered == 1);
        CHECK(instance->stats().viewsSkipped == 0);
        const core::result<core::image> readBack = subsystem->read_back_offscreen();
        CONJURE_REQUIRE_OK(readBack);
        CHECK(readBack.value().width() == 48);
        CHECK(readBack.value().height() == 24);
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - the project's aspect ratio places every camera's view between black bars [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        // In the ambient-occlusion debug view a scene with nothing in it is white, so the picture shows where it lies.
        engine_config config =
          engine_test::software_offscreen_config(96, 101, offscreen_debug_view::AMBIENT_OCCLUSION);
        config.window.aspectRatio = aspect_ratio{16, 9};
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_UNUSED(create_camera(app));
        CONJURE_UNUSED(create_camera(app));
        CONJURE_REQUIRE_OK(app.step_frame());
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        CHECK(subsystem->stats().views == 2);
        const math::urect place = app.current_game_screen().place();
        CHECK(place == math::urect{0, 23, 96, 54});

        const core::result<core::image> readBack = subsystem->read_back_offscreen();
        CONJURE_REQUIRE_OK(readBack);
        REQUIRE(readBack.value().width() == 96);
        REQUIRE(readBack.value().height() == 101);
        u32 wrong = 0;
        for (u32 y = 0; y < 101; ++y) {
            const u8 shade = y >= place.y && y < place.y + place.height ? 255 : 0;
            for (u32 x = 0; x < 96; ++x) {
                wrong += readBack.value().pixel(x, y) != core::rgba8{shade, shade, shade, 255} ? 1u : 0u;
            }
        }
        CHECK(wrong == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - a mesh renderer without a GPU mesh is skipped and counted") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        CONJURE_UNUSED(create_camera(app));
        scene::scene &active = app.context().scenes->active();
        const core::result<ecs::entity> ghost = active.create_entity(core::string_id("ghost"));
        CONJURE_REQUIRE_OK(ghost);
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::mesh_renderer_component>(ghost.value()));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem->stats().meshes == 0);
        CHECK(subsystem->stats().meshesSkipped == 1);
        CHECK(subsystem->stats().views == 1);
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - extraction keeps independent colours on copies of a mesh") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        bounds_fixture fixture(true);
        application &app = fixture.app;
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        CONJURE_UNUSED(create_camera(app));
        const ecs::entity tinted = fixture.create_mesh_entity("Tinted", fixture.cubeId);
        const ecs::entity plain = fixture.create_mesh_entity("Plain", fixture.cubeId);
        const math::vec4 colour(0.125f, 0.75f, 0.25f, 0.5f);
        auto *mesh = app.context().world->get<renderer::mesh_renderer_component>(tinted);
        REQUIRE(mesh != nullptr);
        mesh->colour = colour;
        CONJURE_REQUIRE_OK(app.step_frame());
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        REQUIRE(extracted.meshes.size() == 2);
        for (const renderer::mesh_instance &item : extracted.meshes) {
            CHECK(item.colour == (item.entityId == plain.index ? math::vec4(1.0f) : colour));
        }
    }

    TEST_CASE("renderer_subsystem - alternating loaded and unknown meshes are each extracted or skipped") {
        // The extraction remembers the last mesh lookup; an unknown mesh between two uses of the same loaded one
        // must neither reuse the loaded mirror nor hide it from the second cube.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);

        const assets::asset_id meshId = core::uuid::generate();
        std::unique_ptr<assets::memory_asset_source> source = std::make_unique<assets::memory_asset_source>();
        source->add(mesh_blob(meshId), "assets://meshes/cube.mesh");
        app.context().assets->add_source(std::move(source));
        assets::asset_handle handle = app.context().assets->load(meshId);

        CONJURE_UNUSED(create_camera(app));
        scene::scene &active = app.context().scenes->active();
        std::vector<ecs::entity> cubes = {};
        for (const std::string_view name : {"cube_a", "ghost", "cube_b"}) {
            const core::result<ecs::entity> entity = active.create_entity(core::string_id::intern(name));
            CONJURE_REQUIRE_OK(entity);
            renderer::mesh_renderer_component meshRenderer = {};
            if (name != "ghost") {
                meshRenderer.mesh = app.context().assets->bind<renderer::mesh_asset>(meshId);
                cubes.push_back(entity.value());
            }
            CONJURE_REQUIRE_OK(
              app.context().world->add<renderer::mesh_renderer_component>(entity.value(), meshRenderer)
            );
        }

        CONJURE_REQUIRE_OK(engine_test::step_until(app, [&handle] {
            return handle.is_terminal();
        }));
        REQUIRE(handle.state() == assets::asset_state::LOADED);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem->stats().meshes == 2);
        CHECK(subsystem->stats().meshesSkipped == 1);

        for (const ecs::entity cube : cubes) {
            CONJURE_REQUIRE_OK(app.context().world->destroy_entity(cube));
        }
        handle = assets::asset_handle{};
        app.shutdown();
    }

    TEST_CASE("regression - #261 an empty or loading material slot draws the default, a broken material magenta") {
        // Owner ruling on #261: an empty slot draws the renderer's default grey (the null gpu id) with no WARN and
        // is no fallback; so does a material still on its way. A material that failed to load, one nothing loaded,
        // one the asset database does not know and a uuid of another asset type (a loaded mesh, never uploaded as a
        // material) are broken references: failed_material_id(), the magenta fallback, counted, with one WARN each
        // time a material fails to load.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        logs.allow_errors();   // the asset manager logs an ERROR for the uuid no source knows (NOT_FOUND)
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer::renderer *instance = app.context().renderer;
        REQUIRE(instance != nullptr);
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        assets::asset_manager &manager = *app.context().assets;

        const assets::asset_id meshId = core::uuid::generate();
        const assets::asset_id goodId = core::uuid::generate();
        const assets::asset_id brokenId = core::uuid::generate();
        const assets::asset_id unloadedId = core::uuid::generate();
        const assets::asset_id unknownId = core::uuid::generate();   // in no source: a deleted .cmat
        std::unique_ptr<assets::memory_asset_source> source = std::make_unique<assets::memory_asset_source>();
        source->add(mesh_blob(meshId), "assets://meshes/cube.mesh");
        renderer::material_desc red = {};
        red.baseColourFactor = math::vec4(0.8f, 0.2f, 0.2f, 1.0f);
        source->add(material_blob(goodId, renderer::material_asset(red, "red").write_blob()), "assets://red.cmat");
        const std::vector<std::byte> garbage(16, std::byte{0x5A});
        source->add(material_blob(brokenId, garbage), "assets://broken.cmat");
        source->add(material_blob(unloadedId, renderer::material_asset().write_blob()), "assets://unused.cmat");
        manager.add_source(std::move(source));

        CONJURE_UNUSED(create_camera(app));
        scene::scene &active = app.context().scenes->active();
        struct slot_case {
            std::string_view name;
            assets::asset_id material;
            ecs::entity entity;
        };
        std::array<slot_case, 6> cases = {
          slot_case{"empty", assets::asset_id(), ecs::entity()},
          slot_case{"good", goodId, ecs::entity()},
          slot_case{"broken", brokenId, ecs::entity()},
          slot_case{"unloaded", unloadedId, ecs::entity()},
          slot_case{"unknown", unknownId, ecs::entity()},
          slot_case{"not a material", meshId, ecs::entity()},
        };
        for (slot_case &each : cases) {
            const core::result<ecs::entity> entity = active.create_entity(core::string_id::intern(each.name));
            CONJURE_REQUIRE_OK(entity);
            each.entity = entity.value();
            renderer::mesh_renderer_component meshRenderer = {};
            meshRenderer.mesh = manager.bind<renderer::mesh_asset>(meshId);
            if (each.material == meshId) {
                // As a hand-edited scene or component.set leaves it: the uuid without a typed bind.
                meshRenderer.materials[0] = assets::asset_ref<renderer::material_asset>(each.material);
            } else if (!each.material.is_null()) {
                meshRenderer.materials[0] = manager.bind<renderer::material_asset>(each.material);
            }
            CONJURE_REQUIRE_OK(
              app.context().world->add<renderer::mesh_renderer_component>(entity.value(), meshRenderer)
            );
        }
        assets::asset_handle mesh = manager.load(meshId);
        CONJURE_REQUIRE_OK(engine_test::step_until(app, [&mesh] {
            return mesh.is_terminal();
        }));
        REQUIRE(mesh.state() == assets::asset_state::LOADED);
        CONJURE_REQUIRE_OK(app.step_frame());   // the mesh's upload; the materials are not asked for yet

        const auto slot_material = [&cases](const renderer::render_scene &scene, std::string_view name) {
            const auto found = std::find_if(cases.begin(), cases.end(), [name](const slot_case &each) {
                return each.name == name;
            });
            REQUIRE(found != cases.end());
            for (const renderer::mesh_instance &item : scene.meshes) {
                if (item.entityId == found->entity.index) {
                    CHECK(item.entityGeneration == found->entity.generation);
                    return item.materials[0];
                }
            }
            FAIL_CHECK("the mesh renderer '" << name << "' was not extracted");
            return renderer::gpu_material_id();
        };

        assets::asset_handle good = manager.load(goodId);
        assets::asset_handle broken = manager.load(brokenId);
        assets::asset_handle unknown = manager.load(unknownId);
        REQUIRE(good.state() == assets::asset_state::QUEUED);
        REQUIRE(manager.state_of(unloadedId) == assets::asset_state::UNLOADED);
        {
            // A material on its way is not broken: it draws the default grey, like the empty slot.
            render_extract_runner extraction(app.context(), *subsystem);
            renderer::render_scene extracted = {};
            extraction.run(extracted);
            CHECK(extracted.meshes.size() == cases.size());
            CHECK_FALSE(slot_material(extracted, "empty").is_valid());
            CHECK_FALSE(slot_material(extracted, "good").is_valid());
            CHECK(slot_material(extracted, "unloaded") == renderer::failed_material_id());
            CHECK(slot_material(extracted, "not a material") == renderer::failed_material_id());
        }

        CONJURE_REQUIRE_OK(engine_test::step_until(app, [&] {
            return good.is_terminal() && broken.is_terminal() && unknown.is_terminal();
        }));
        CHECK(good.state() == assets::asset_state::LOADED);
        CHECK(broken.state() == assets::asset_state::FAILED);
        CHECK(unknown.state() == assets::asset_state::FAILED);
        CHECK(manager.state_of(unloadedId) == assets::asset_state::UNLOADED);
        CONJURE_REQUIRE_OK(app.step_frame());

        {
            render_extract_runner extraction(app.context(), *subsystem);
            renderer::render_scene extracted = {};
            extraction.run(extracted);
            CHECK(extracted.meshes.size() == cases.size());
            CHECK_FALSE(slot_material(extracted, "empty").is_valid());
            CHECK(slot_material(extracted, "good") == instance->find_material(goodId));
            CHECK(slot_material(extracted, "good").is_valid());
            CHECK(slot_material(extracted, "good") != renderer::failed_material_id());
            CHECK(slot_material(extracted, "broken") == renderer::failed_material_id());
            CHECK(slot_material(extracted, "unloaded") == renderer::failed_material_id());
            CHECK(slot_material(extracted, "unknown") == renderer::failed_material_id());
            CHECK(slot_material(extracted, "not a material") == renderer::failed_material_id());
        }
        // One renderer WARN names the material that failed to load; none for the empty slot, which is no stale id.
        const std::string brokenWarning = std::format("material {} failed to load", brokenId);
        CHECK(count_warnings(logs, brokenWarning) == 1);
        CHECK_FALSE(logs.contains(core::log_level::WARN, "stale or unknown"));

        // Drawn through a submitted view: the four broken slots draw the magenta fallback and count, the empty
        // and the good one do not; the cache's one line covers every broken slot.
        renderer::render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(64, 64);
        const core::result<renderer::render_target_id> target = instance->create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(target);
        renderer::render_view view = {};
        view.viewFromWorld = glm::lookAt(math::vec3(0.0f, 2.0f, 8.0f), math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f));
        view.cameraPosition = math::vec3(0.0f, 2.0f, 8.0f);
        view.target = target.value();
        instance->submit_view(view);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(instance->stats().viewsRendered == 1);
        CHECK(instance->stats().fallbacksUsed >= 4);
        CHECK(count_warnings(logs, "or is not a material; drawing the magenta fallback") == 1);

        // A retry that fails again warns again.
        manager.retry_failed(brokenId);
        CONJURE_REQUIRE_OK(engine_test::step_until(app, [&manager, &brokenId] {
            return manager.state_of(brokenId) == assets::asset_state::FAILED;
        }));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(count_warnings(logs, brokenWarning) == 2);

        for (const slot_case &each : cases) {
            CONJURE_REQUIRE_OK(app.context().world->destroy_entity(each.entity));
        }
        mesh = assets::asset_handle{};
        good = assets::asset_handle{};
        broken = assets::asset_handle{};
        unknown = assets::asset_handle{};
        app.shutdown();
    }

    TEST_CASE("regression - code sweep W5-FEATURE-TEST-H an entity with a loaded mesh gets the asset's bounds") {
        // Nothing added the TRANSIENT local_bounds before: scene::world_bounds was nullopt for every mesh entity and
        // the feature_test scene gate found the type on no entity.
        bool nullRendering = false;
        SUBCASE("rendering on the null device") {
            nullRendering = true;
        }
        SUBCASE("rendering disabled: the bounds come from the asset, not the GPU") {
            nullRendering = false;
        }
        CAPTURE(nullRendering);
        log_capture logs = {};
        bounds_fixture fixture(nullRendering);
        const ecs::entity cube = fixture.create_mesh_entity("cube", fixture.cubeId);
        const ecs::entity ghost = fixture.create_mesh_entity("ghost", assets::asset_id{});
        const core::result<ecs::entity> plain =
          fixture.app.context().scenes->active().create_entity(core::string_id("plain"));
        CONJURE_REQUIRE_OK(plain);
        CHECK_FALSE(fixture.bounds_of(cube).has_value());

        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const std::optional<math::aabb> bounds = fixture.bounds_of(cube);
        REQUIRE(bounds.has_value());
        CHECK(*bounds == fixture.asset_bounds(fixture.cubeId));
        CONJURE_CHECK_APPROX(*bounds, (math::aabb{math::vec3(-0.5f), math::vec3(0.5f)}));
        CHECK_FALSE(fixture.bounds_of(ghost).has_value());          // a null mesh reference has no bounds
        CHECK_FALSE(fixture.bounds_of(plain.value()).has_value());  // nor has an entity without a mesh renderer
        const std::optional<math::aabb> world = fixture.app.context().scenes->active().world_bounds(cube);
        REQUIRE(world.has_value());
        CONJURE_CHECK_APPROX(*world, *bounds);                      // at the origin, unscaled

        // A disabled entity keeps its bounds up to date too (the picker and the scripts filter activity themselves).
        const ecs::entity hidden = fixture.create_mesh_entity("hidden", fixture.sphereId);
        CONJURE_REQUIRE_OK(fixture.app.context().world->add<scene::disabled>(hidden));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        REQUIRE(fixture.bounds_of(hidden).has_value());
        CHECK(*fixture.bounds_of(hidden) == fixture.asset_bounds(fixture.sphereId));
    }

    TEST_CASE("regression - code sweep A14-4 queued mesh bounds survive pruning and leave with the renderer") {
        log_capture logs = {};
        bounds_fixture fixture(true);
        ecs::world &world = *fixture.app.context().world;
        scene::scene &active = fixture.app.context().scenes->active();
        const core::result<ecs::entity> manual = active.create_entity(core::string_id("manual"));
        CONJURE_REQUIRE_OK(manual);
        scene::local_bounds authored = {};
        authored.box = fixture.asset_bounds(fixture.sphereId);
        CONJURE_REQUIRE_OK(world.add<scene::local_bounds>(manual.value(), authored));

        // Cross the initial sweep threshold in one stage. The queued adds are visible only after the stage.
        constexpr usize MESH_COUNT = 64;
        for (usize index = 0; index < MESH_COUNT; ++index) {
            (void) fixture.create_mesh_entity("cube", fixture.cubeId);
        }
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const ecs::entity first = fixture.meshEntities.front();
        const ecs::entity last = fixture.meshEntities.back();
        REQUIRE(active.world_bounds(first).has_value());
        REQUIRE(active.world_bounds(last).has_value());

        CONJURE_REQUIRE_OK(world.remove<renderer::mesh_renderer_component>(first));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(fixture.bounds_of(first).has_value());
        CHECK_FALSE(active.world_bounds(first).has_value());
        CHECK(fixture.bounds_of(last) == fixture.asset_bounds(fixture.cubeId));
        CHECK(fixture.bounds_of(manual.value()) == authored.box);

        CONJURE_REQUIRE_OK(world.remove<renderer::mesh_renderer_component>(last));
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(fixture.bounds_of(last).has_value());
        CHECK(fixture.bounds_of(manual.value()) == authored.box);
    }

    TEST_CASE("renderer_subsystem - local_bounds follows the mesh reference, a hot reload and the mesh renderer") {
        // Each mutation needs a separate pass in each mode. Sibling SUBCASEs never combine their setups.
        const auto checkBounds = [](bool nullRendering) {
            CAPTURE(nullRendering);
            log_capture logs = {};
            bounds_fixture fixture(nullRendering);
            ecs::world &world = *fixture.app.context().world;
            const ecs::entity cube = fixture.create_mesh_entity("cube", fixture.cubeId);
            CONJURE_REQUIRE_OK(fixture.app.step_frame());
            REQUIRE(fixture.bounds_of(cube).has_value());
            const math::aabb sphereBounds = fixture.asset_bounds(fixture.sphereId);
            REQUIRE(sphereBounds != fixture.asset_bounds(fixture.cubeId));

            SUBCASE("a new mesh reference rewrites the bounds in place") {
                renderer::mesh_renderer_component *meshRenderer = world.get<renderer::mesh_renderer_component>(cube);
                REQUIRE(meshRenderer != nullptr);
                meshRenderer->mesh = fixture.app.context().assets->bind<renderer::mesh_asset>(fixture.sphereId);
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                REQUIRE(fixture.bounds_of(cube).has_value());
                CHECK(*fixture.bounds_of(cube) == sphereBounds);
            }

            SUBCASE("a hot reload of the mesh asset rewrites the bounds") {
                fixture.source->add(mesh_blob(fixture.cubeId, renderer::mesh_asset::uv_sphere(3.0f)));
                fixture.app.context().assets->reload(fixture.cubeId);
                CONJURE_REQUIRE_OK(engine_test::step_until(fixture.app, [&fixture, cube] {
                    return fixture.cube.state() == assets::asset_state::LOADED
                      && fixture.bounds_of(cube) == fixture.asset_bounds(fixture.cubeId);
                }));
                const std::optional<math::aabb> reloaded = fixture.bounds_of(cube);
                REQUIRE(reloaded.has_value());
                CHECK(reloaded->max.y > 2.5f);                          // the radius-3 sphere, not the unit cube
            }

            SUBCASE("a null mesh reference removes the bounds") {
                renderer::mesh_renderer_component *meshRenderer = world.get<renderer::mesh_renderer_component>(cube);
                REQUIRE(meshRenderer != nullptr);
                meshRenderer->mesh = {};
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                CHECK_FALSE(fixture.bounds_of(cube).has_value());
                CHECK_FALSE(fixture.app.context().scenes->active().world_bounds(cube).has_value());
            }

            SUBCASE("removing the mesh renderer removes the bounds") {
                CONJURE_REQUIRE_OK(world.remove<renderer::mesh_renderer_component>(cube));
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                CHECK_FALSE(fixture.bounds_of(cube).has_value());
            }

            SUBCASE("a reference to a mesh not loaded yet has no bounds until the mesh loads") {
                const assets::asset_id lateId = core::uuid::generate();
                fixture.source->add(
                  mesh_blob(lateId, renderer::mesh_asset::uv_sphere(4.0f)), "assets://meshes/late.mesh"
                );
                renderer::mesh_renderer_component *meshRenderer = world.get<renderer::mesh_renderer_component>(cube);
                REQUIRE(meshRenderer != nullptr);
                meshRenderer->mesh = fixture.app.context().assets->bind<renderer::mesh_asset>(lateId);
                REQUIRE(meshRenderer->mesh.state() != assets::asset_state::LOADED);
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                CHECK_FALSE(fixture.bounds_of(cube).has_value());
                assets::asset_handle late = fixture.app.context().assets->load(lateId);
                CONJURE_REQUIRE_OK(engine_test::step_until(fixture.app, [&fixture, &late, cube] {
                    return late.is_terminal() && fixture.bounds_of(cube).has_value();
                }));
                REQUIRE(late.state() == assets::asset_state::LOADED);
                CHECK(*fixture.bounds_of(cube) == fixture.asset_bounds(lateId));
                late = assets::asset_handle{};
            }

            SUBCASE("a mesh unloaded under its reference removes the bounds") {
                fixture.cube = assets::asset_handle{};
                static_cast<void>(fixture.app.context().assets->collect());
                REQUIRE(fixture.app.context().assets->state_of(fixture.cubeId) != assets::asset_state::LOADED);
                REQUIRE(world.get<renderer::mesh_renderer_component>(cube) != nullptr);
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                CHECK_FALSE(fixture.bounds_of(cube).has_value());
                CHECK_FALSE(fixture.app.context().scenes->active().world_bounds(cube).has_value());
            }

            SUBCASE("bounds another writer put on an entity without a mesh renderer stay") {
                // Only the bounds the system wrote leave with the mesh renderer: a script's component_add, an editor
                // command or another subsystem may give any entity local_bounds.
                const core::result<ecs::entity> plain =
                  fixture.app.context().scenes->active().create_entity(core::string_id("plain"));
                CONJURE_REQUIRE_OK(plain);
                scene::local_bounds manual = {};
                manual.box = math::aabb{math::vec3(-1.0f), math::vec3(1.0f)};
                CONJURE_REQUIRE_OK(world.add<scene::local_bounds>(plain.value(), manual));
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                REQUIRE(fixture.bounds_of(plain.value()).has_value());
                CHECK(*fixture.bounds_of(plain.value()) == manual.box);
                CHECK(fixture.bounds_of(cube).has_value());
            }

            SUBCASE("the system's bounds leave with the mesh renderer, another writer's on the same entity "
                    "later stay") {
                CONJURE_REQUIRE_OK(world.remove<renderer::mesh_renderer_component>(cube));
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                REQUIRE_FALSE(fixture.bounds_of(cube).has_value());
                scene::local_bounds manual = {};
                manual.box = math::aabb{math::vec3(-3.0f), math::vec3(3.0f)};
                CONJURE_REQUIRE_OK(world.add<scene::local_bounds>(cube, manual));
                CONJURE_REQUIRE_OK(fixture.app.step_frame());
                REQUIRE(fixture.bounds_of(cube).has_value());
                CHECK(*fixture.bounds_of(cube) == manual.box);
            }
        };
        SUBCASE("rendering on the null device") {
            checkBounds(true);
        }
        SUBCASE("rendering disabled") {
            checkBounds(false);
        }
    }

    TEST_CASE("renderer_subsystem - a mesh renderer that is switched off keeps the bounds of its mesh up to date") {
        // The mesh is drawn with its local_bounds, so a mesh changed while it is off must not be culled by the bounds
        // of the old one in the picture after it is switched on.
        log_capture logs = {};
        bounds_fixture fixture(true);
        ecs::world &world = *fixture.app.context().world;
        const ecs::entity cube = fixture.create_mesh_entity("cube", fixture.cubeId);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        const math::aabb cubeBounds = fixture.asset_bounds(fixture.cubeId);
        const math::aabb sphereBounds = fixture.asset_bounds(fixture.sphereId);
        REQUIRE(fixture.bounds_of(cube) == cubeBounds);

        enable_component<renderer::mesh_renderer_component>(world, cube, false);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.bounds_of(cube) == cubeBounds);

        renderer::mesh_renderer_component *meshRenderer = world.get<renderer::mesh_renderer_component>(cube);
        REQUIRE(meshRenderer != nullptr);
        meshRenderer->mesh = fixture.app.context().assets->bind<renderer::mesh_asset>(fixture.sphereId);
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK(fixture.bounds_of(cube) == sphereBounds);

        // Switched on, the very next extraction draws it with those.
        enable_component<renderer::mesh_renderer_component>(world, cube, true);
        renderer_subsystem *subsystem = renderer_subsystem::find(fixture.app.subsystems());
        REQUIRE(subsystem != nullptr);
        {
            render_extract_runner extraction(fixture.app.context(), *subsystem);
            renderer::render_scene extracted = {};
            extraction.run(extracted);
            REQUIRE(extracted.meshes.size() == 1);
            const math::aabb &drawn = extracted.meshes.front().worldBounds;
            CONJURE_CHECK_APPROX(drawn.max - drawn.min, sphereBounds.max - sphereBounds.min);
        }

        // A mesh taken away while it is off takes the bounds along.
        enable_component<renderer::mesh_renderer_component>(world, cube, false);
        meshRenderer = world.get<renderer::mesh_renderer_component>(cube);
        REQUIRE(meshRenderer != nullptr);
        meshRenderer->mesh = {};
        CONJURE_REQUIRE_OK(fixture.app.step_frame());
        CHECK_FALSE(fixture.bounds_of(cube).has_value());
    }

    TEST_CASE("renderer_subsystem - particle textures follow the component into the picture") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        auto &app = fixture.app;
        auto &instance = *app.context().renderer;
        auto *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        const auto made = app.context().scenes->active().create_entity(core::string_id("Embers"));
        CONJURE_REQUIRE_OK(made);
        const core::uuid id(4, 37);
        const auto texture = instance.upload_texture(
          id, renderer::texture_asset::checker(core::rgba8{}, core::rgba8{255, 255, 255, 255}, 8, 2)
        );
        REQUIRE(texture.is_valid());
        renderer::particle_emitter_component effect = {};
        effect.texture = assets::asset_ref<renderer::texture_asset>(id);
        effect.burstCount = 1;
        effect.rate = 0.0f;
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::particle_emitter_component>(made.value(), effect));
        app.step_fixed(1);
        CONJURE_REQUIRE_OK(app.step_frame());
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 1);
        CHECK(extracted.particles.front().texture == texture);
        CHECK(extracted.particles.front().textureKey != 0);
        REQUIRE(extracted.particleGroups.size() == 1);
        CHECK(extracted.particleGroups.front().end == 1);
        const auto &box = extracted.particleGroups.front().bounds;
        CHECK(box.is_valid());
        CHECK(box.extents().x >= effect.startSize * 0.707f);
    }

    TEST_CASE("renderer_subsystem - every active Skylight clock continues local turns in scaled Play time") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        bounds_fixture fixture(true);
        auto &app = fixture.app;
        auto &world = *app.context().world;
        auto &active = app.context().scenes->active();
        using sky = renderer::skylight_component;
        const auto parent = active.create_entity(core::string_id("Orbit"));
        CONJURE_REQUIRE_OK(parent);
        const auto sun = active.create_entity(core::string_id("Sun"), parent.value());
        const auto other = active.create_entity(core::string_id("Other"));
        CONJURE_REQUIRE_OK(sun);
        CONJURE_REQUIRE_OK(other);
        const auto tilted = glm::angleAxis(0.7f, math::vec3(0.0f, 0.0f, 1.0f));
        const auto facing = glm::angleAxis(0.4f, math::vec3(0.0f, 1.0f, 0.0f));
        world.get<scene::local_transform>(parent.value())->rotation = tilted;
        world.get<scene::local_transform>(sun.value())->rotation = facing;
        sky settings = {};
        CHECK_FALSE(settings.dayClock);
        CHECK(settings.dayLength == 10.0f);
        CONJURE_REQUIRE_OK(world.add<sky>(sun.value(), settings));
        settings.dayClock = true;
        settings.dayLength = 0.1f;
        CONJURE_REQUIRE_OK(world.add<sky>(other.value(), settings));
        const auto rotation = [&](ecs::entity entity) {
            return world.get<const scene::local_transform>(entity)->rotation;
        };
        const auto turn = glm::angleAxis(math::PI / 60.0f, math::vec3(1.0f, 0.0f, 0.0f));
        const auto tick = [&] { CONJURE_REQUIRE_OK(app.step_frame(0.1)); };
        app.set_time_scale(0.5f);
        app.set_simulation_mode(simulation_mode::RUNNING);
        tick();
        CHECK(rotation(sun.value()) == facing);
        CHECK(glm::length(rotation(other.value()) - turn) < 1.0e-5f);
        *world.get<sky>(sun.value()) = settings;
        tick();
        const auto after = rotation(sun.value());
        CHECK(glm::length(after - facing * turn) < 1.0e-5f);
        CHECK(glm::length(rotation(other.value()) - turn * turn) < 1.0e-5f);
        app.set_simulation_mode(simulation_mode::PAUSED);
        tick();
        CHECK(rotation(sun.value()) == after);
        app.set_simulation_mode(simulation_mode::RUNNING);
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), false));
        enable_component<sky>(world, other.value(), false);
        tick();
        CHECK(rotation(sun.value()) == after);
        CHECK(glm::length(rotation(other.value()) - turn * turn) < 1.0e-5f);

        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), true));
        world.get<scene::local_transform>(sun.value())->rotation = turn;
        tick();
        CHECK(glm::length(rotation(sun.value()) - turn * turn) < 1.0e-5f);
        auto *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene frame = {};
        extraction.run(frame);
        REQUIRE(frame.lights.size() == 1);
        const auto expected = tilted * turn * turn * math::vec3(0.0f, -1.0f, 0.0f);
        CHECK(glm::length(frame.lights.front().direction - expected) < 1.0e-5f);
    }

    TEST_CASE("renderer_subsystem - a 1440 minute day advances at 1000 Hz from each sun's actual rotation") {
        bounds_fixture fixture(false);
        auto &context = fixture.app.context();
        auto &world = *context.world;
        auto &scheduler = CONJURE_REQUIRE_NOT_NULL(context.scheduler);
        using sky = renderer::skylight_component;
        sky settings = {};
        settings.dayClock = true;
        settings.dayLength = 1440.0f;
        std::array<ecs::entity, 3> suns = {};
        for (auto &sun : suns) {
            const auto made = context.scenes->active().create_entity(core::string_id("Sun"));
            CONJURE_REQUIRE_OK(made);
            sun = made.value();
            CONJURE_REQUIRE_OK(world.add<sky>(sun, settings));
        }

        ecs::frame_info frame = {};
        frame.deltaTime = 0.001f;
        const auto update = [&] {
            ++frame.frameIndex;
            scheduler.run_phase(ecs::system_phase::UPDATE, frame);
        };
        const auto check_turns = [&](const std::array<f32, 3> &angles) {
            std::array<math::quat, 3> start = {};
            for (usize index = 0; index < suns.size(); ++index) {
                start[index] = glm::angleAxis(angles[index], math::vec3(1.0f, 0.0f, 0.0f));
                world.get<scene::local_transform>(suns[index])->rotation = start[index];
            }
            // Measure the small relative angle directly. acos of the dot in singles can report zero.
            constexpr u32 STEPS = 4000;
            update();
            CONJURE_CHECK_NO_ALLOCATIONS(update());
            for (u32 tick = 2; tick < STEPS; ++tick) {
                update();
            }
            constexpr f64 EXPECTED = 2.0 * std::numbers::pi * 4.0 / 86400.0;
            for (usize index = 0; index < suns.size(); ++index) {
                CAPTURE(angles[index]);
                const auto end = world.get<const scene::local_transform>(suns[index])->rotation;
                const auto turn = glm::conjugate(glm::dquat(start[index])) * glm::dquat(end);
                const f64 angle = 2.0 * std::atan2(turn.x, turn.w);
                CHECK(std::abs(angle - EXPECTED) <= EXPECTED * 0.001);
            }
        };
        check_turns({0.0f, math::PI * 0.5f, 2.4f});
        // An external turn between frames replaces the old high-precision starting point.
        check_turns({1.2f, -0.8f, 0.3f});
    }

    TEST_CASE("renderer_subsystem - a Skylight without locals rejects a non-finite pose and bounds its inputs") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        direct_offscreen_startup fixture(math::uvec2(48, 24), rhi::device_desc{}.nullMaxTextureDimension2d);
        CONJURE_REQUIRE_OK(fixture.started);
        ecs::world world(*fixture.services.components);
        add_world_camera(world, true);
        const auto sun = world.create_entity();
        CONJURE_REQUIRE_OK(sun);
        const auto invalid = std::numeric_limits<f32>::quiet_NaN();
        auto pose = scene::render_world_transform{};
        pose.matrix[1][1] = invalid;
        CONJURE_REQUIRE_OK(world.add<scene::render_world_transform>(sun.value(), pose));
        renderer::skylight_component sky = {};
        sky.glow = 100.0f;
        sky.colour = math::vec3(-0.5f, invalid, 0.25f);
        sky.dayLength = invalid;
        CONJURE_REQUIRE_OK(world.add<renderer::skylight_component>(sun.value(), sky));
        renderer::render_scene frame = {};
        fixture.extract(world, frame);
        REQUIRE(frame.skylight.has_value());
        CHECK(frame.skylight->glow == 10.0f);
        CHECK(frame.skylight->colour == math::vec3(0.0f, 1.0f, 0.25f));
        CHECK(frame.skylight->dayLength == 10.0f);
        REQUIRE(frame.lights.size() == 1);
        CHECK(frame.lights.front().direction == math::vec3(0.0f, -1.0f, 0.0f));
    }

    TEST_CASE("renderer_subsystem - particles respect Pause Step component removal and an off parent") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        const auto parent = active.create_entity(core::string_id("parent"));
        CONJURE_REQUIRE_OK(parent);
        const auto child = active.create_entity(core::string_id("spray"), parent.value());
        CONJURE_REQUIRE_OK(child);
        const ecs::entity emitter = child.value();
        world.get<scene::local_transform>(parent.value())->position.x = 3.0f;
        renderer::particle_emitter_component settings = {};
        settings.rate = 0.0f;
        settings.burstCount = 2;
        settings.speedVariation = 0.0f;
        settings.spreadRadians = 0.0f;
        settings.gravity = math::vec3(0.0f);
        CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(emitter, settings));
        const auto picture = [&] {
            render_extract_runner extraction(app.context(), *subsystem);
            renderer::render_scene extracted = {};
            extraction.run(extracted);
            return extracted.particles;
        };
        const auto tick = [&] {
            app.step_fixed(1);
            CONJURE_REQUIRE_OK(app.step_frame());
        };
        app.set_simulation_mode(simulation_mode::PAUSED);
        tick();
        const auto first = picture();
        REQUIRE(first.size() == 2);
        CHECK(first.front().position == math::vec3(3.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(app.step_frame(0.125));
        CHECK(picture() == first);
        tick();
        const auto later = picture();
        REQUIRE(later.size() == 2);
        CHECK(later.front().position.y > first.front().position.y);
        SUBCASE("component") {
            const auto id = world.registry().id_of<renderer::particle_emitter_component>();
            CONJURE_REQUIRE_OK(world.set_component_enabled(emitter, id, false));
            CHECK(picture().empty());
            CONJURE_REQUIRE_OK(world.set_component_enabled(emitter, id, true));
        }
        SUBCASE("ancestor") {
            CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), false));
            tick();
            CHECK(picture().empty());
            CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), true));
        }
        SUBCASE("object") {
            CONJURE_REQUIRE_OK(active.set_enabled(emitter, false));
            CONJURE_REQUIRE_OK(active.set_enabled(emitter, true));
        }
        SUBCASE("removed and replaced before another step") {
            CONJURE_REQUIRE_OK(world.remove<renderer::particle_emitter_component>(emitter));
            CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(emitter, settings));
        }
        SUBCASE("paused look changes without restarting or ageing the burst") {
            auto &live = CONJURE_REQUIRE_NOT_NULL(world.get<renderer::particle_emitter_component>(emitter));
            live.startColour = math::vec4(0.2f);
            live.endColour = math::vec4(0.2f);
            live.startSize = 3.0f;
            live.endSize = 3.0f;
            live.additive = false;
            live.seed += 1;
            live.burstCount = 7;
            const auto edited = picture();
            REQUIRE(edited.size() == 2);
            CHECK(edited.front().position == later.front().position);
            CHECK(edited.front().size == doctest::Approx(3.0f));
            CONJURE_CHECK_APPROX(edited.front().colour, math::vec4(0.2f));
            CHECK_FALSE(edited.front().additive);
            tick();
            CHECK(picture().size() == 7);
            return;
        }
        CHECK(picture().empty());
        tick();
        CHECK(picture() == first);
    }

    TEST_CASE("renderer_subsystem - explicit bursts accumulate until one tick and never outlive a switch") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        const auto object = active.create_entity(core::string_id("sparks"));
        CONJURE_REQUIRE_OK(object);
        const auto owner = object.value();
        CONJURE_CHECK_ERROR(app.emit_particles(owner, 1), ecs::ecs_error::COMPONENT_NOT_PRESENT);
        renderer::particle_emitter_component settings = {};
        settings.rate = 0.0f;
        CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(owner, settings));
        CONJURE_CHECK_ERROR(app.emit_particles(owner, 0), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(app.emit_particles(owner, 4097), core::error_code::INVALID_ARGUMENT);
        const auto count = [&] {
            render_extract_runner runner(app.context(), *subsystem);
            renderer::render_scene target = {};
            runner.run(target);
            return target.particles.size();
        };
        const auto tick = [&] {
            app.step_fixed(1);
            CONJURE_REQUIRE_OK(app.step_frame());
        };
        app.set_simulation_mode(simulation_mode::PAUSED);
        CONJURE_REQUIRE_OK(app.emit_particles(owner, 5));
        CONJURE_REQUIRE_OK(app.emit_particles(owner, 7));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(count() == 0);
        tick();
        CHECK(count() == 12);
        tick();
        CHECK(count() == 12);
        CONJURE_REQUIRE_OK(app.emit_particles(owner, 1));
        CONJURE_REQUIRE_OK(active.set_enabled(owner, false));
        CONJURE_REQUIRE_OK(app.emit_particles(owner, 2));
        CONJURE_REQUIRE_OK(active.set_enabled(owner, true));
        tick();
        CHECK(count() == 0);
        const auto id = world.registry().id_of<renderer::particle_emitter_component>();
        CONJURE_REQUIRE_OK(world.set_component_enabled(owner, id, false));
        CONJURE_REQUIRE_OK(app.emit_particles(owner, 3));
        CONJURE_REQUIRE_OK(world.set_component_enabled(owner, id, true));
        tick();
        CHECK(count() == 0);
        CONJURE_REQUIRE_OK(world.destroy_entity(owner));
        CONJURE_CHECK_ERROR(app.emit_particles(owner, 1), ecs::ecs_error::ENTITY_NOT_ALIVE);
    }

    TEST_CASE("renderer_subsystem - calls remember their world poses and ignore time scale zero") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        const auto object = active.create_entity(core::string_id("sparks"));
        CONJURE_REQUIRE_OK(object);
        const auto owner = object.value();
        renderer::particle_emitter_component settings = {};
        settings.spreadRadians = 0.0f;
        settings.speedVariation = 0.0f;
        settings.gravity = math::vec3(0.0f);
        settings.rate = 0.0f;
        CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(owner, settings));
        app.set_time_scale(0.0f);
        CONJURE_REQUIRE_OK(app.emit_particles(owner, 100));
        app.set_time_scale(1.0f);
        for (int i = 0; i < 8; ++i) {
            auto &pose = CONJURE_REQUIRE_NOT_NULL(world.get<scene::local_transform>(owner));
            pose.position.x = static_cast<f32>(i);
            pose.rotation = i % 2 == 0 ? math::quat(1.0f, 0.0f, 0.0f, 0.0f) : math::quat(0.0f, 0.0f, 0.0f, 1.0f);
            CONJURE_REQUIRE_OK(app.emit_particles(owner, 10));
        }
        world.get<scene::local_transform>(owner)->position.x = 99.0f;
        app.step_fixed(2);
        CONJURE_REQUIRE_OK(app.step_frame());
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 80);
        for (usize i = 0; i < 80; ++i) {
            const auto &position = extracted.particles[i].position;
            CHECK(position.x == static_cast<f32>(i / 10));
            CHECK((position.y > 0.0f) == ((i / 10) % 2 == 0));
        }
    }

    TEST_CASE("renderer_subsystem - a burst and Emit shorter than a fixed step both show in Play") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        app.step_fixed(0);
        CONJURE_REQUIRE_OK(app.step_frame());
        app.set_simulation_mode(simulation_mode::RUNNING);
        app.context().scenes->transforms().set_interpolation_enabled(true);
        const auto object = active.create_entity(core::string_id("sparks"));
        CONJURE_REQUIRE_OK(object);
        const auto owner = object.value();
        renderer::particle_emitter_component settings = {};
        settings.rate = 0.0f;
        settings.maxParticles = 2;
        settings.burstCount = 1;
        settings.lifetime = 0.015f;
        settings.lifetimeVariation = 0.0f;
        CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(owner, settings));
        CONJURE_REQUIRE_OK(app.emit_particles(owner, 1));

        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        const f64 step = static_cast<f64>(app.context().time->fixedDeltaTime);
        REQUIRE(step > static_cast<f64>(settings.lifetime));
        CONJURE_REQUIRE_OK(app.step_frame(step));
        extraction.run(extracted);
        CHECK(extracted.particles.empty());
        CONJURE_REQUIRE_OK(app.step_frame(step));
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 2);
        CHECK(extracted.particles.front().size == settings.startSize);
        CONJURE_REQUIRE_OK(app.step_frame(step));
        extraction.run(extracted);
        CHECK(extracted.particles.empty());
    }

    TEST_CASE("renderer_subsystem - only unseen bursts get one picture across a gap in Play") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        app.step_fixed(0);
        CONJURE_REQUIRE_OK(app.step_frame());
        app.set_simulation_mode(simulation_mode::RUNNING);
        app.context().scenes->transforms().set_interpolation_enabled(true);
        const auto object = active.create_entity(core::string_id("sparks"));
        CONJURE_REQUIRE_OK(object);
        const auto owner = object.value();
        renderer::particle_emitter_component settings = {};
        settings.rate = 60.0f;
        settings.burstCount = 1;
        settings.lifetime = 0.01f;
        settings.lifetimeVariation = 0.0f;
        settings.speed = 0.0f;
        settings.gravity = math::vec3(0.0f);
        CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(owner, settings));
        CONJURE_REQUIRE_OK(app.emit_particles(owner, 1));

        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        const f64 step = static_cast<f64>(app.context().time->fixedDeltaTime);
        SUBCASE("first eligible sample after death keeps the burst and Emit but not rate births") {
            CONJURE_REQUIRE_OK(app.step_frame(1.75 * step));
            extraction.run(extracted);
            CHECK(extracted.particles.empty());
            CONJURE_REQUIRE_OK(app.step_frame(step));
            extraction.run(extracted);
            CHECK(extracted.particles.size() == 2);
            CONJURE_REQUIRE_OK(app.step_frame(0.125 * step));
            extraction.run(extracted);
            CHECK(extracted.particles.empty());
        }
        SUBCASE("several fixed updates before one picture") {
            CONJURE_REQUIRE_OK(app.step_frame(3.75 * step));
            extraction.run(extracted);
            REQUIRE(extracted.particles.size() == 2);
            CHECK(extracted.particles.front().size == settings.startSize);
            CONJURE_REQUIRE_OK(app.step_frame(step));
            extraction.run(extracted);
            CHECK(extracted.particles.empty());
        }
        SUBCASE("a forced Step has no catch-up flashes") {
            app.step_fixed(4);
            CONJURE_REQUIRE_OK(app.step_frame());
            extraction.run(extracted);
            // Only the last rate birth survives at the end of the forced step.
            CHECK(extracted.particles.size() == 1);
            app.set_simulation_mode(simulation_mode::RUNNING);
            CONJURE_REQUIRE_OK(app.step_frame(1.75 * step));
            extraction.run(extracted);
            CHECK(extracted.particles.empty());
        }
    }

    TEST_CASE("renderer_subsystem - Emit reads a time scale request in the calling frame") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        const auto object = active.create_entity(core::string_id("sparks"));
        CONJURE_REQUIRE_OK(object);
        const auto owner = object.value();
        renderer::particle_emitter_component settings = {};
        settings.rate = 0.0f;
        CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(owner, settings));

        SUBCASE("hit stop ends before the burst") {
            app.set_time_scale(0.0f);
            CONJURE_REQUIRE_OK(app.request_time_scale(1.0f));
            CONJURE_REQUIRE_OK(app.emit_particles(owner, 3));
        }
        SUBCASE("hit stop starts before a discarded burst") {
            CONJURE_REQUIRE_OK(app.request_time_scale(0.0f));
            CONJURE_REQUIRE_OK(app.emit_particles(owner, 4));
            CONJURE_REQUIRE_OK(app.request_time_scale(1.0f));
            CONJURE_REQUIRE_OK(app.emit_particles(owner, 3));
        }

        app.step_fixed(1);
        CONJURE_REQUIRE_OK(app.step_frame());
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 3);
    }

    TEST_CASE("renderer_subsystem - a frozen clock keeps spray lag and disabling interpolation removes it") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        const auto object = active.create_entity(core::string_id("sparks"));
        CONJURE_REQUIRE_OK(object);
        const auto owner = object.value();
        renderer::particle_emitter_component settings = {};
        settings.burstCount = 1;
        settings.rate = 0.0f;
        settings.speedVariation = 0.0f;
        settings.spreadRadians = 0.0f;
        settings.gravity = math::vec3(0.0f);
        CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(owner, settings));
        app.context().scenes->transforms().set_interpolation_enabled(true);
        app.step_fixed(2);
        CONJURE_REQUIRE_OK(app.step_frame());
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 1);
        const f32 height = extracted.particles.front().position.y;
        REQUIRE(height > 0.0f);
        app.set_simulation_mode(simulation_mode::RUNNING);
        CONJURE_REQUIRE_OK(app.step_frame(1.0 / 120.0));
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 1);
        CHECK(extracted.particles.front().position.y == doctest::Approx(0.5f * height));
        const auto moving = extracted.particles;
        app.set_time_scale(0.0f);
        CONJURE_REQUIRE_OK(app.step_frame(1.0 / 60.0));
        REQUIRE(app.current_simulation_mode() == simulation_mode::RUNNING);
        extraction.run(extracted);
        CHECK(extracted.particles == moving);
        app.set_time_scale(1.0f);
        CONJURE_REQUIRE_OK(app.step_frame(0.0));
        extraction.run(extracted);
        CHECK(extracted.particles == moving);

        app.context().scenes->transforms().set_interpolation_enabled(false);
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 1);
        CHECK(extracted.particles.front().position.y == height);
    }

    TEST_CASE("renderer_subsystem - a drawing frame lags the particle step except while paused") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        const auto object = active.create_entity(core::string_id("sparks"));
        CONJURE_REQUIRE_OK(object);
        const auto owner = object.value();
        renderer::particle_emitter_component settings = {};
        settings.burstCount = 1;
        settings.rate = 0.0f;
        settings.speedVariation = 0.0f;
        settings.spreadRadians = 0.0f;
        settings.gravity = math::vec3(0.0f);
        CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(owner, settings));
        app.context().scenes->transforms().set_interpolation_enabled(true);
        app.step_fixed(2);
        CONJURE_REQUIRE_OK(app.step_frame());
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 1);
        const f32 height = extracted.particles.front().position.y;
        REQUIRE(height > 0.0f);
        app.set_simulation_mode(simulation_mode::RUNNING);
        CONJURE_REQUIRE_OK(app.step_frame(1.0 / 120.0));
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 1);
        CHECK(extracted.particles.front().position.y == doctest::Approx(0.5f * height));
        app.set_simulation_mode(simulation_mode::PAUSED);
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 1);
        CHECK(extracted.particles.front().position.y == height);
    }

    TEST_CASE("renderer_subsystem - equal birth times share a world cap in emitter creation order") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        renderer::particle_emitter_component settings = {};
        settings.burstCount = 4096;
        settings.maxParticles = 4096;
        settings.rate = 0.0f;
        for (u32 i = 5; i > 0; --i) {
            const auto created = active.create_entity(core::string_id("sparks"));
            CONJURE_REQUIRE_OK(created);
            CONJURE_REQUIRE_OK(active.set_guid(created.value(), core::uuid(0, i)));
            world.get<scene::local_transform>(created.value())->position.x = static_cast<f32>(i);
            CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(created.value(), settings));
        }
        app.step_fixed(1);
        CONJURE_REQUIRE_OK(app.step_frame());
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 16384);
        CHECK(extracted.particles.front().position.x == 5.0f);
        CHECK(extracted.particles.back().position.x == 1.0f);
        for (u32 i = 1; i <= 5; ++i) {
            const auto amount = std::ranges::count_if(extracted.particles, [i](const auto &point) {
                return point.position.x == static_cast<f32>(i);
            });
            CHECK(amount == (i == 1 ? 3276 : 3277));
        }
        const auto warnings = logs.messages(core::log_level::WARN);
        CHECK(std::ranges::count_if(warnings, [](const auto &line) {
            return line.find("sparks") != std::string::npos && line.find("world limit") != std::string::npos;
        }) == 5);
        extracted.clear();
        CHECK(extracted.particles.empty());
    }

    TEST_CASE("renderer_subsystem - a quiet tick in a full world does not restart the emitter warning") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer::particle_emitter_component effect = {};
        effect.maxParticles = 4096;
        effect.rate = 0.0f;
        effect.lifetime = 10.0f;
        std::array<ecs::entity, 5> owners = {};
        for (usize i = 0; i < owners.size(); ++i) {
            const auto made = active.create_entity(core::string_id("Flare"));
            CONJURE_REQUIRE_OK(made);
            owners[i] = made.value();
            effect.burstCount = i < 4 ? 4096u : 0u;
            CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(owners[i], effect));
        }
        const auto tick = [&] {
            app.step_fixed(1);
            CONJURE_REQUIRE_OK(app.step_frame());
        };
        tick();
        CONJURE_REQUIRE_OK(app.emit_particles(owners.back(), 1));
        tick();
        tick();
        CONJURE_REQUIRE_OK(app.emit_particles(owners.back(), 1));
        tick();
        CHECK(count_warnings(logs, "on Flare reached the world limit") == 1);
        CONJURE_REQUIRE_OK(world.destroy_entity(owners[0]));
        tick();
        // Freeing the pool for two ticks falls well short of the emitter's ten-second lifetime.
        CONJURE_REQUIRE_OK(app.emit_particles(owners.back(), 4096));
        tick();
        CONJURE_REQUIRE_OK(app.emit_particles(owners.back(), 1));
        tick();
        CHECK(count_warnings(logs, "on Flare reached the") == 1);
    }

    TEST_CASE("renderer_subsystem - four free slots rotate through eight steady sprays under pressure") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        // Four long-lived bursts leave four slots per tick. Each of the eight sprays wants one.
        renderer::particle_emitter_component settings = {};
        settings.speed = 0.0f;
        settings.gravity = math::vec3(0.0f);
        settings.lifetimeVariation = 0.0f;
        settings.maxParticles = 4096;
        for (int i = 0; i < 12; ++i) {
            const auto made = active.create_entity(core::string_id("torch"));
            CONJURE_REQUIRE_OK(made);
            world.get<scene::local_transform>(made.value())->position.x = static_cast<f32>(i);
            settings.burstCount = i < 4 ? 4095u : 0u;
            settings.rate = i < 4 ? 0.0f : 60.0f;
            settings.lifetime = i < 4 ? 10.0f : 0.01f;
            CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(made.value(), settings));
        }

        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        std::array<int, 8> seen = {};
        for (usize step = 0; step < 120; ++step) {
            app.step_fixed(1);
            CONJURE_REQUIRE_OK(app.step_frame());
            extraction.run(extracted);
            REQUIRE(extracted.particles.size() == 16384);
            for (usize i = 16380; i < 16384; ++i) {
                const f32 x = extracted.particles[i].position.x;
                REQUIRE(x >= 4.0f);
                REQUIRE(x < 12.0f);
                const usize recipient = static_cast<usize>(x) - 4;
                const usize first = std::max<usize>(4, step % 12) - 4;
                CHECK((recipient + 8 - first) % 8 < 4);
                ++seen[recipient];
            }
        }
        for (const int ticks : seen) {
            CHECK(ticks > 0);
        }
    }

    TEST_CASE("renderer_subsystem - script and burst demand takes precedence over continuous rate") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        renderer::particle_emitter_component settings = {};
        settings.maxParticles = 4096;
        settings.burstCount = 4095;
        settings.rate = 0.0f;
        settings.speed = 0.0f;
        settings.gravity = math::vec3(0.0f);
        std::array<ecs::entity, 6> owners = {};
        for (usize i = 0; i < owners.size(); ++i) {
            const auto made = active.create_entity(core::string_id("Smoke"));
            CONJURE_REQUIRE_OK(made);
            owners[i] = made.value();
            world.get<scene::local_transform>(owners[i])->position.x = static_cast<f32>(i);
            auto effect = settings;
            effect.burstCount = i < 4 ? 4095u : 0u;
            CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(owners[i], effect));
        }
        app.step_fixed(1);
        CONJURE_REQUIRE_OK(app.step_frame());
        for (usize i = 0; i < 4; ++i) {
            world.get<renderer::particle_emitter_component>(owners[i])->rate = 120.0f;
        }
        world.get<renderer::particle_emitter_component>(owners[4])->burstCount = 1;
        CONJURE_REQUIRE_OK(app.emit_particles(owners[5], 10));
        app.step_fixed(1);
        CONJURE_REQUIRE_OK(app.step_frame());
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        REQUIRE(extracted.particles.size() == 16384);
        CHECK(extracted.particles[16380].position.x == 4.0f);
        CHECK(extracted.particles[16381].position.x == 5.0f);
        CHECK(extracted.particles.back().position.x == 5.0f);
    }

    TEST_CASE("renderer_subsystem - a component that is switched off puts nothing into the picture") {
        // One entity of each kind, all of them drawn; each type is switched off and on again by itself, and every
        // other one stays in the picture meanwhile.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        bounds_fixture fixture(true);
        application &app = fixture.app;
        ecs::world &world = *app.context().world;
        scene::scene &active = app.context().scenes->active();
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);

        const ecs::entity camera = create_camera(app);
        renderer::post_process_component look = {};
        look.overridePostProcess = true;
        look.postProcess.exposure = renderer::exposure_mode::MANUAL;
        CONJURE_REQUIRE_OK(world.add<renderer::post_process_component>(camera, look));
        const ecs::entity mesh = fixture.create_mesh_entity("cube", fixture.cubeId);
        const core::result<ecs::entity> lamp = active.create_entity(core::string_id("lamp"));
        CONJURE_REQUIRE_OK(lamp);
        CONJURE_REQUIRE_OK(world.add<renderer::light_component>(lamp.value()));
        const core::result<ecs::entity> sprite = active.create_entity(core::string_id("sprite"));
        CONJURE_REQUIRE_OK(sprite);
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_component>(sprite.value()));
        const core::result<ecs::entity> sky = active.create_entity(core::string_id("sky"));
        CONJURE_REQUIRE_OK(sky);
        renderer::environment_component environment = {};
        environment.intensity = 3.0f;
        CONJURE_REQUIRE_OK(world.add<renderer::environment_component>(sky.value(), environment));
        renderer::render_settings_component settings = {};
        settings.overrideShadows = true;
        settings.shadows.distance = 40.0f;
        const ecs::entity settingsEntity = create_settings_entity(app, core::uuid(0, 1), settings);
        // The render world transforms are written by the frame's transform phase.
        CONJURE_REQUIRE_OK(app.step_frame());

        // What one extraction put into the picture.
        struct picture {
            usize views = 0;
            usize meshes = 0;
            usize lights = 0;
            usize sprites = 0;
            bool sky = false;
            bool shadows = false;               // the render_settings component's group
            bool look = false;                  // the camera's post_process group
            bool operator==(const picture &) const = default;
        };
        constexpr picture EVERYTHING = {1, 1, 1, 1, true, true, true};
        const auto take = [&] {
            render_extract_runner extraction(app.context(), *subsystem);
            renderer::render_scene extracted = {};
            extraction.run(extracted);
            picture taken = {};
            taken.views = subsystem->stats().views;
            taken.meshes = extracted.meshes.size();
            taken.lights = extracted.lights.size();
            taken.sprites = extracted.sprites.size();
            taken.sky = extracted.environment.intensity == environment.intensity;
            taken.shadows = extracted.shadows == settings.shadows;
            taken.look = subsystem->stats().viewsWithSettingsOverride == 1;
            CHECK(subsystem->stats().meshesSkipped == 0);
            CHECK(subsystem->stats().environmentSeen == taken.sky);
            CHECK(subsystem->stats().settingsCandidates == (taken.shadows ? 1u : 0u));
            // An off post_process belongs to its camera, and so does one whose camera is off: neither is an orphan.
            CHECK(subsystem->stats().orphanPostProcess == 0);
            return taken;
        };
        REQUIRE(take() == EVERYTHING);

        const ecs::component_registry &registry = *app.context().components;
        picture expected = EVERYTHING;
        ecs::entity target = {};
        ecs::component_id type = {};
        SUBCASE("mesh renderer") {
            target = mesh;
            type = registry.id_of<renderer::mesh_renderer_component>();
            expected.meshes = 0;
        }
        SUBCASE("sprite") {
            target = sprite.value();
            type = registry.id_of<renderer::sprite_component>();
            expected.sprites = 0;
        }
        SUBCASE("light") {
            target = lamp.value();
            type = registry.id_of<renderer::light_component>();
            expected.lights = 0;
        }
        SUBCASE("camera") {
            target = camera;
            type = registry.id_of<renderer::camera_component>();
            expected.views = 0;
            expected.look = false;
        }
        SUBCASE("environment") {
            target = sky.value();
            type = registry.id_of<renderer::environment_component>();
            expected.sky = false;
        }
        SUBCASE("render settings") {
            target = settingsEntity;
            type = registry.id_of<renderer::render_settings_component>();
            expected.shadows = false;
        }
        SUBCASE("post process: its camera stays in the picture") {
            target = camera;
            type = registry.id_of<renderer::post_process_component>();
            expected.look = false;
        }
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, type, false));
        CHECK(take() == expected);
        CONJURE_REQUIRE_OK(world.set_component_enabled(target, type, true));
        CHECK(take() == EVERYTHING);
        CHECK(count_warnings(logs, "without a camera component") == 0);
    }

    TEST_CASE("renderer_subsystem - world_bounds of a scaled and rotated mesh entity transforms the mesh bounds") {
        log_capture logs = {};
        bounds_fixture fixture(false);
        scene::scene &active = fixture.app.context().scenes->active();
        // The unit cube scaled 2x along its own x, turned 90 degrees about y (its x becomes world -z) and moved.
        scene::local_transform turned = {};
        turned.position = math::vec3(1.0f, 2.0f, 3.0f);
        turned.rotation = glm::angleAxis(glm::radians(90.0f), math::vec3(0.0f, 1.0f, 0.0f));
        turned.scale = math::vec3(2.0f, 1.0f, 1.0f);
        const ecs::entity cube = fixture.create_mesh_entity("turned", fixture.cubeId, turned);
        // A child cube one unit above a parent scaled by 2: it sits at y = 2, twice its size.
        scene::local_transform scaled = {};
        scaled.scale = math::vec3(2.0f);
        const core::result<ecs::entity> parent = active.create_entity(core::string_id("parent"));
        CONJURE_REQUIRE_OK(parent);
        CONJURE_REQUIRE_OK(active.set_local_transform(parent.value(), scaled));
        scene::local_transform above = {};
        above.position = math::vec3(0.0f, 1.0f, 0.0f);
        const ecs::entity child = fixture.create_mesh_entity("child", fixture.cubeId, above, parent.value());
        CONJURE_REQUIRE_OK(fixture.app.step_frame());

        const std::optional<math::aabb> turnedBounds = active.world_bounds(cube);
        REQUIRE(turnedBounds.has_value());
        CONJURE_CHECK_APPROX(*turnedBounds, (math::aabb{math::vec3(0.5f, 1.5f, 2.0f), math::vec3(1.5f, 2.5f, 4.0f)}));
        const std::optional<math::aabb> childBounds = active.world_bounds(child);
        REQUIRE(childBounds.has_value());
        CONJURE_CHECK_APPROX(*childBounds, (math::aabb{math::vec3(-1.0f, 1.0f, -1.0f), math::vec3(1.0f, 3.0f, 1.0f)}));
        // The parent has no mesh renderer and no bounds of its own; its subtree's bounds are the child's.
        CHECK_FALSE(active.world_bounds(parent.value()).has_value());
        const std::optional<math::aabb> subtree = active.subtree_bounds(parent.value());
        REQUIRE(subtree.has_value());
        CONJURE_CHECK_APPROX(*subtree, *childBounds);
    }

    TEST_CASE("regression - code sweep W3-RS-L2 a runtime refuses to start on invalid rendering defaults") {
        // The shipped game must not run with a look its author did not write: the runtime reads the defaults
        // strictly, before the rendering early-out, so a headless server fails the same way.
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_renderer_strict_defaults");
        bool nullRendering = false;
        SUBCASE("headless, rendering disabled") {
            nullRendering = false;
        }
        SUBCASE("rendering on the null device") {
            nullRendering = true;
        }
        CAPTURE(nullRendering);
        constexpr std::string_view RENDERING =
          R"({"defaults": {"post_process": {"bloom_intensity": 0.5}, "ssao": {"radius": -1.0}}})";
        application app(rendering_project_desc(directory, RENDERING, false, nullRendering));
        const core::result<void> started = app.initialise();
        CONJURE_CHECK_ERROR(started, engine_error::RENDERER_INIT_FAILED);
        REQUIRE_FALSE(started.has_value());
        CHECK(started.get_error().message().find("reading the rendering defaults") != std::string::npos);
        CHECK(started.get_error().message().find("rendering/defaults/ssao/radius") != std::string::npos);
        CHECK(app.state() == application_state::CREATED);
        CHECK(app.context().renderDefaults == nullptr);
        CHECK(app.context().renderer == nullptr);
    }

    TEST_CASE("renderer_subsystem - the editor starts on invalid rendering defaults, each bad leaf at its default") {
        // The editor must open the project so its settings can be repaired: one ERR per problem, and only the bad
        // leaves fall back; a valid leaf next to them still applies. Unknown keys are one WARN each on both hosts.
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_renderer_lenient_defaults");
        constexpr std::string_view RENDERING = R"({"defaults": {"post_process": {"bloom_intensity": 5.0,
          "tonemap": "reinhard_extended", "vignette": 0.2}, "ssao": {"radius": "wide"}, "fog": {}}})";
        application app(rendering_project_desc(directory, RENDERING, true, false));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().renderDefaults != nullptr);
        const renderer::render_settings &defaults = app.context().renderDefaults->get();
        const renderer::render_settings engineDefaults = {};
        CHECK(defaults.postProcess.bloomIntensity == engineDefaults.postProcess.bloomIntensity);
        CHECK(defaults.postProcess.tonemap == renderer::tonemap_operator::REINHARD_EXTENDED);
        CHECK(defaults.ssao.radius == engineDefaults.ssao.radius);
        CHECK(defaults.shadows == engineDefaults.shadows);
        CHECK(logs.count(core::log_level::ERR) == 2);
        CHECK(count_containing(logs, core::log_level::ERR, "rendering/defaults/post_process/bloom_intensity") == 1);
        CHECK(count_containing(logs, core::log_level::ERR, "rendering/defaults/ssao/radius") == 1);
        CHECK(count_containing(logs, core::log_level::WARN, "rendering/defaults/post_process/vignette") == 1);
        CHECK(count_containing(logs, core::log_level::WARN, "rendering/defaults/fog") == 1);
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - the renderer is created with the anti-aliasing group of the rendering defaults") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        temp_directory directory("engine_renderer_anti_aliasing_defaults");
        renderer::anti_aliasing_settings expected = {};
        std::string_view rendering = {};
        SUBCASE("a project naming the group") {
            rendering = R"({"defaults": {"anti_aliasing": {"msaa_sample_count": 2, "post": "FXAA"}}})";
            expected.msaaSampleCount = 2;
            expected.post = renderer::post_anti_aliasing::FXAA;
        }
        SUBCASE("a project without it: the engine defaults, one sample and no filter") {
            rendering = R"({"defaults": {"ssao": {"radius": 0.75}}})";
        }
        CAPTURE(rendering);
        application app(rendering_project_desc(directory, rendering, false, true));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().renderer != nullptr);
        REQUIRE(app.context().renderDefaults != nullptr);
        CHECK(app.context().renderDefaults->get().antiAliasing == expected);
        CHECK(app.context().renderer->desc().antiAliasing == expected);
        CHECK(app.context().renderer->anti_aliasing() == expected);
        CHECK(logs.count(core::log_level::WARN) == 0);
        app.shutdown();
    }

    TEST_CASE(
      "renderer_subsystem - the extracted anti-aliasing group reaches the renderer from the next frame, below a "
      "set_anti_aliasing override"
    ) {
        // Anti-aliasing design 2.5 (W3-AA-L8): render_defaults::set (the push that replaced
        // application::apply_anti_aliasing) and a render_settings component that overrides the group both reach the
        // picture through the extraction, and the renderer's run-time override wins over them until it is cleared.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        temp_directory directory("engine_renderer_anti_aliasing_live");
        constexpr std::string_view RENDERING = R"({"defaults": {"anti_aliasing": {"msaa_sample_count": 2}}})";
        application app(rendering_project_desc(directory, RENDERING, false, true));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().renderer != nullptr);
        REQUIRE(app.context().renderDefaults != nullptr);
        renderer::renderer &instance = *app.context().renderer;
        renderer::render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(32, 32);
        const core::result<renderer::render_target_id> target = instance.create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(target);
        // One frame that renders a view into the target (headless, a scene camera draws nowhere): its sample count.
        const auto step = [&]() {
            renderer::render_view view = {};
            view.target = target.value();
            instance.submit_view(view);
            CONJURE_REQUIRE_OK(app.step_frame());
            REQUIRE(instance.stats().viewsRendered == 1);
            return instance.stats().msaaSampleCount;
        };
        CHECK(step() == 2);

        renderer::render_settings changed = app.context().renderDefaults->get();
        changed.antiAliasing.msaaSampleCount = 4;
        app.context().renderDefaults->set(changed);
        CHECK(instance.anti_aliasing().msaaSampleCount == 2);   // the frame that extracts it brings it
        CHECK(step() == 4);
        CHECK(instance.anti_aliasing() == changed.antiAliasing);

        renderer::render_settings_component menu = {};
        menu.overrideAntiAliasing = true;
        menu.antiAliasing.msaaSampleCount = 8;
        menu.antiAliasing.post = renderer::post_anti_aliasing::FXAA;
        CONJURE_UNUSED(create_settings_entity(app, core::uuid(0, 1), menu));
        CHECK(step() == 8);
        CHECK(instance.stats().executed("fxaa"));
        CHECK(instance.anti_aliasing() == menu.antiAliasing);

        instance.set_anti_aliasing(renderer::anti_aliasing_settings{});
        CHECK(step() == 1);
        CHECK_FALSE(instance.stats().executed("fxaa"));
        instance.clear_anti_aliasing_override();
        CHECK(step() == 8);
        CHECK(instance.anti_aliasing() == menu.antiAliasing);
        CHECK(logs.count(core::log_level::WARN) == 0);
        instance.destroy_render_target(target.value());
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - an anti-aliasing default outside its set fails a runtime, the editor falls back") {
        // The sample count is checked with the other defaults: strictly by a runtime, leniently by the editor, which
        // keeps the engine default for that leaf only. A project saved with the legacy key fails the same way, at the
        // path it is read from (project::parse moved it there and said so with a WARN).
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_renderer_anti_aliasing_invalid");
        constexpr std::string_view PATH = "rendering/defaults/anti_aliasing/msaa_sample_count";
        const auto check_both_hosts = [&](std::string_view rendering) {
            CAPTURE(rendering);
            SUBCASE("runtime") {
                application app(rendering_project_desc(directory, rendering, false, false));
                const core::result<void> started = app.initialise();
                CONJURE_CHECK_ERROR(started, engine_error::RENDERER_INIT_FAILED);
                REQUIRE_FALSE(started.has_value());
                CHECK(started.get_error().message().find(PATH) != std::string::npos);
                CHECK(started.get_error().message().find("expected 1, 2, 4 or 8, got 3") != std::string::npos);
            }
            SUBCASE("editor") {
                application app(rendering_project_desc(directory, rendering, true, false));
                CONJURE_REQUIRE_OK(app.initialise());
                REQUIRE(app.context().renderDefaults != nullptr);
                const renderer::anti_aliasing_settings &antiAliasing =
                  app.context().renderDefaults->get().antiAliasing;
                CHECK(antiAliasing.msaaSampleCount == 1);
                CHECK(antiAliasing.fxaaSubpixel == 0.25f);
                CHECK(logs.count(core::log_level::ERR) == 1);
                CHECK(count_containing(logs, core::log_level::ERR, PATH) == 1);
                app.shutdown();
            }
        };
        SUBCASE("in rendering.defaults.anti_aliasing") {
            check_both_hosts(R"({"defaults": {"anti_aliasing": {"msaa_sample_count": 3, "fxaa_subpixel": 0.25}}})");
        }
        SUBCASE("in the legacy rendering.anti_aliasing") {
            check_both_hosts(R"({"anti_aliasing": {"msaa": 3, "fxaa_subpixel": 0.25}})");
            CHECK(count_containing(logs, core::log_level::WARN, "rendering.anti_aliasing is read as") == 1);
        }
    }

    TEST_CASE("renderer_subsystem - renderDefaults is published also headless and is null after shutdown") {
        log_capture logs = {};
        temp_directory directory("engine_renderer_published_defaults");
        bool editor = false;
        SUBCASE("runtime") {
            editor = false;
        }
        SUBCASE("editor") {
            editor = true;
        }
        CAPTURE(editor);
        // An unknown key is not an error on either host: one WARN, and the project starts.
        constexpr std::string_view RENDERING = R"({"defaults": {"post_process": {"tonemap": "agx",
          "bloom_intensity": 0.5}, "shadows": {"distance": 60.0}, "ssao": {"radius": 0.75, "samples": 16}}})";
        application app(rendering_project_desc(directory, RENDERING, editor, false));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.context().renderer == nullptr);
        REQUIRE(app.context().renderDefaults != nullptr);
        CHECK(app.context().renderDefaults->get() == project_defaults());
        CHECK(app.context().renderDefaults->revision() >= 1);
        CHECK(count_containing(logs, core::log_level::WARN, "rendering/defaults/ssao/samples") == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.shutdown();
        CHECK(app.context().renderDefaults == nullptr);
    }

    TEST_CASE("renderer_subsystem - without a project or without defaults the rendering defaults are the engine's") {
        log_capture logs = {};
        temp_directory directory("engine_renderer_no_defaults");
        application_desc desc = {};
        SUBCASE("no project") {
            desc = engine_test::make_desc(engine_test::inline_config());
        }
        SUBCASE("a rendering section without defaults") {
            desc = rendering_project_desc(directory, R"({"enabled": false})", false, false);
        }
        SUBCASE("null defaults") {
            desc = rendering_project_desc(directory, R"({"defaults": null})", false, false);
        }
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().renderDefaults != nullptr);
        CHECK(app.context().renderDefaults->get() == renderer::render_settings{});
        CHECK(logs.count(core::log_level::WARN) == 0);
        app.shutdown();
    }

    TEST_CASE("regression - code sweep W3-RS-L2 the extracted settings are the project defaults and group winners") {
        // Extraction used to leave render_scene's settings at their defaults, so neither the project nor a
        // render_settings component changed the picture.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        temp_directory directory("engine_renderer_extract_settings");
        application app(rendering_project_desc(directory, PROJECT_DEFAULTS, false, true));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        const renderer::render_settings defaults = project_defaults();

        // Two components of the same priority over disjoint groups (a base scene's mood and an additively loaded
        // level's shadows): both apply, and the group neither overrides keeps the project's values.
        renderer::render_settings_component mood = {};
        mood.overridePostProcess = true;
        mood.postProcess.tonemap = renderer::tonemap_operator::NONE;
        mood.postProcess.bloomEnabled = false;
        mood.shadows.distance = 15.0f;          // not overridden: never applies
        const ecs::entity moodEntity = create_settings_entity(app, core::uuid(0, 1), mood);
        renderer::render_settings_component level = {};
        level.overrideShadows = true;
        level.shadows.distance = 40.0f;
        level.shadows.cascadeCount = 2;
        CONJURE_UNUSED(create_settings_entity(app, core::uuid(0, 2), level));
        renderer::render_settings_component inert = {};
        inert.priority = 100;
        inert.ssao.enabled = false;             // no flag set: takes part in no group
        CONJURE_UNUSED(create_settings_entity(app, core::uuid(0, 3), inert));

        extraction.run(extracted);
        CHECK(subsystem->stats().settingsCandidates == 3);
        CHECK(extracted.postProcess == mood.postProcess);
        CHECK(extracted.shadows == level.shadows);
        CHECK(extracted.ssao == defaults.ssao);

        SUBCASE("a higher priority wins only the groups it overrides") {
            renderer::render_settings_component boss = {};
            boss.priority = 5;
            boss.overridePostProcess = true;
            boss.overrideSsao = true;
            boss.postProcess.exposure = renderer::exposure_mode::MANUAL;
            boss.ssao.intensity = 2.0f;
            const ecs::entity bossEntity = create_settings_entity(app, core::uuid(0, 9), boss);
            extraction.run(extracted);
            CHECK(extracted.postProcess == boss.postProcess);
            CHECK(extracted.ssao == boss.ssao);
            CHECK(extracted.shadows == level.shadows);

            // A winner that is disabled, inactive or gone leaves its groups to the next candidate or the project.
            SUBCASE("disabled") {
                CONJURE_REQUIRE_OK(app.context().world->add<scene::disabled>(bossEntity));
            }
            SUBCASE("inactive") {
                CONJURE_REQUIRE_OK(app.context().world->add<scene::inactive>(bossEntity));
            }
            SUBCASE("destroyed") {
                CONJURE_REQUIRE_OK(app.context().world->destroy_entity(bossEntity));
            }
            extraction.run(extracted);
            CHECK(extracted.postProcess == mood.postProcess);
            CHECK(extracted.ssao == defaults.ssao);
            CHECK(extracted.shadows == level.shadows);
        }
        SUBCASE("a group without a candidate is the project's") {
            CONJURE_REQUIRE_OK(app.context().world->remove<renderer::render_settings_component>(moodEntity));
            extraction.run(extracted);
            CHECK(subsystem->stats().settingsCandidates == 2);
            CHECK(extracted.postProcess == defaults.postProcess);
            CHECK(extracted.shadows == level.shadows);
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
        // No app.shutdown() here: the application shuts down when it goes out of scope, after the runner
        // that reads its world.
    }

    TEST_CASE("renderer_subsystem - tied render_settings components log one WARN per group until the tie ends") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};

        renderer::render_settings_component first = {};
        first.priority = 3;
        first.overridePostProcess = true;
        first.overrideSsao = true;
        first.overrideAntiAliasing = true;
        first.postProcess.bloomIntensity = 0.1f;
        renderer::render_settings_component second = first;
        second.postProcess.bloomIntensity = 0.2f;
        const core::uuid lowGuid(0, 0xA1);
        ecs::entity secondEntity = ecs::NULL_ENTITY;
        std::string secondName = {};
        // The second candidate is created first in both variants, so it would win if the first one found or the
        // lower entity index won.
        SUBCASE("both have a scene guid: the lowest guid wins") {
            const core::uuid highGuid(0, 0xB2);
            secondEntity = create_settings_entity(app, highGuid, second);
            secondName = highGuid.to_string();
        }
        SUBCASE("one has no scene guid: it comes after the one with a guid despite its lower index") {
            // A scene entity always gets a guid, so this one is a bare world entity, as a system may spawn it.
            const core::result<ecs::entity> unnamed = app.context().world->create_entity();
            CONJURE_REQUIRE_OK(unnamed);
            secondEntity = unnamed.value();
            CONJURE_REQUIRE_OK(app.context().world->add<renderer::render_settings_component>(secondEntity, second));
            REQUIRE(app.context().world->get<scene::guid>(secondEntity) == nullptr);
            secondName = std::format("entity {}", secondEntity.index);
        }
        CAPTURE(secondName);
        const ecs::entity firstEntity = create_settings_entity(app, lowGuid, first);
        // Without the guid rule the lower entity index would win the tie.
        CHECK(secondEntity.index < firstEntity.index);
        constexpr std::string_view TIE = "tie at priority";

        extraction.run(extracted);
        CHECK(extracted.postProcess == first.postProcess);
        CHECK(count_containing(logs, core::log_level::WARN, TIE) == 3);
        CHECK(count_containing(logs, core::log_level::WARN, "post_process group") == 1);
        CHECK(count_containing(logs, core::log_level::WARN, "ssao group") == 1);
        CHECK(count_containing(logs, core::log_level::WARN, "anti_aliasing group") == 1);
        CHECK(count_containing(logs, core::log_level::WARN, "shadows group") == 0);
        CHECK(count_containing(logs, core::log_level::WARN, lowGuid.to_string()) == 3);
        CHECK(count_containing(logs, core::log_level::WARN, secondName) == 3);
        // The WARN names the winner, so it is right also where the guid order is not the rule.
        CHECK(count_containing(logs, core::log_level::WARN, std::format("); {} wins", lowGuid.to_string())) == 3);

        // While the tie lasts nothing more is logged.
        extraction.run(extracted);
        CHECK(count_containing(logs, core::log_level::WARN, TIE) == 3);

        // An extraction without the tie re-arms the latch; the next tie is logged again.
        renderer::render_settings_component *raised =
          app.context().world->get<renderer::render_settings_component>(secondEntity);
        REQUIRE(raised != nullptr);
        raised->priority = 4;
        extraction.run(extracted);
        CHECK(extracted.postProcess == second.postProcess);
        CHECK(count_containing(logs, core::log_level::WARN, TIE) == 3);
        raised->priority = 3;
        extraction.run(extracted);
        CHECK(count_containing(logs, core::log_level::WARN, TIE) == 6);
        // No app.shutdown() here: the application shuts down when it goes out of scope, after the runner
        // that reads its world.
    }

    TEST_CASE("renderer_subsystem - a post_process component without a camera is counted and logs one WARN") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        constexpr std::string_view ORPHAN = "without a camera component";

        scene::scene &active = app.context().scenes->active();
        const core::result<ecs::entity> stray = active.create_entity(core::string_id("stray"));
        CONJURE_REQUIRE_OK(stray);
        renderer::post_process_component overrides = {};
        overrides.overridePostProcess = true;
        overrides.postProcess.tonemap = renderer::tonemap_operator::NONE;
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::post_process_component>(stray.value(), overrides));
        const core::result<ecs::entity> hidden = active.create_entity(core::string_id("hidden"));
        CONJURE_REQUIRE_OK(hidden);
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::post_process_component>(hidden.value(), overrides));
        CONJURE_REQUIRE_OK(app.context().world->add<scene::disabled>(hidden.value()));

        extraction.run(extracted);
        CHECK(subsystem->stats().orphanPostProcess == 1);
        CHECK(count_containing(logs, core::log_level::WARN, ORPHAN) == 1);
        // It changes nothing: the scene keeps the project's (here the engine's) post-process group.
        CHECK(extracted.postProcess == renderer::post_process_settings{});
        extraction.run(extracted);
        CHECK(count_containing(logs, core::log_level::WARN, ORPHAN) == 1);

        // On a camera's entity it is no orphan; taken off again, the next orphan frame logs again.
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::camera_component>(stray.value()));
        extraction.run(extracted);
        CHECK(subsystem->stats().orphanPostProcess == 0);
        CONJURE_REQUIRE_OK(app.context().world->remove<renderer::camera_component>(stray.value()));
        extraction.run(extracted);
        CHECK(subsystem->stats().orphanPostProcess == 1);
        CHECK(count_containing(logs, core::log_level::WARN, ORPHAN) == 2);
        // No app.shutdown() here: the application shuts down when it goes out of scope, after the runner
        // that reads its world.
    }

    TEST_CASE("regression - code sweep W3-RS-L2 a camera's post_process component reaches its view") {
        // The camera view used to be built without the camera's overrides, so a per-camera look never rendered.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        CONJURE_UNUSED(create_camera(app));
        const ecs::entity scoped = create_camera(app);
        renderer::post_process_component overrides = {};
        SUBCASE("post-process group") {
            overrides.overridePostProcess = true;
            overrides.postProcess.exposure = renderer::exposure_mode::MANUAL;
        }
        SUBCASE("SSAO group") {
            overrides.overrideSsao = true;
            overrides.ssao.enabled = false;
        }
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::post_process_component>(scoped, overrides));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem->stats().views == 2);
        CHECK(subsystem->stats().viewsWithSettingsOverride == 1);
        CHECK(subsystem->stats().orphanPostProcess == 0);

        // A component that overrides no group carries nothing into the view.
        renderer::post_process_component *current = app.context().world->get<renderer::post_process_component>(scoped);
        REQUIRE(current != nullptr);
        current->overridePostProcess = false;
        current->overrideSsao = false;
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem->stats().viewsWithSettingsOverride == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - volume priority and stable ties blend from the running result") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        auto &world = *app.context().world;
        auto &active = app.context().scenes->active();
        using volume = renderer::post_process_volume_component;
        const auto add = [&](const core::uuid &id, f32 ev) {
            const auto entity = active.create_entity(core::string_id("Light"));
            CONJURE_REQUIRE_OK(entity);
            CONJURE_REQUIRE_OK(active.set_guid(entity.value(), id));
            volume effect = {};
            effect.overrideExposureCompensation = true;
            effect.exposureCompensation = ev;
            CONJURE_REQUIRE_OK(world.add<volume>(entity.value(), effect));
            return entity.value();
        };
        const auto first = add(core::uuid(0, 20), 2.0f);
        const auto second = add(core::uuid(0, 10), 4.0f);
        REQUIRE(first.index < second.index);
        CONJURE_REQUIRE_OK(app.step_frame());
        auto &subsystem = CONJURE_REQUIRE_NOT_NULL(renderer_subsystem::find(app.subsystems()));
        render_extract_runner extraction(app.context(), subsystem);
        renderer::render_scene extracted = {};
        renderer::render_view camera = {};
        camera.cameraPosition.x = 1.5f;
        const auto sample = [&] {
            extraction.run(extracted);
            REQUIRE(extracted.regions.size() == 2);
            return renderer::effective_view_settings(
              extracted.postProcess, extracted.ssao, camera, extracted.regions
            ).postProcess.exposureCompensation;
        };
        CHECK(sample() == 2.5f); // half towards 2 then half towards 4, lower GUID last
        world.get<volume>(first)->priority = 1;
        CHECK(sample() == 2.0f);
        world.get<volume>(first)->priority = -1;
        CHECK(sample() == 2.5f);

        // A running scene can have entities created directly by a system with no scene GUID.
        CONJURE_REQUIRE_OK(world.remove<volume>(first));
        CONJURE_REQUIRE_OK(world.remove<volume>(second));
        const auto bare = [&](f32 ev) {
            const auto entity = world.create_entity();
            CONJURE_REQUIRE_OK(entity);
            CONJURE_REQUIRE_OK(world.add<scene::render_world_transform>(entity.value()));
            volume effect = {};
            effect.overrideExposureCompensation = true;
            effect.exposureCompensation = ev;
            CONJURE_REQUIRE_OK(world.add<volume>(entity.value(), effect));
            return entity.value();
        };
        const auto low = bare(4.0f);
        const auto high = bare(2.0f);
        REQUIRE(low.index < high.index);
        CHECK(sample() == 2.5f);
    }

    TEST_CASE("renderer_subsystem - a volume follows its parent and either switch removes its effect") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        auto &world = *app.context().world;
        auto &active = app.context().scenes->active();
        const auto parent = active.create_entity(core::string_id("Cave"));
        CONJURE_REQUIRE_OK(parent);
        scene::local_transform pose = {};
        pose.position = math::vec3(7.0f, 1.0f, 5.0f);
        pose.rotation = glm::angleAxis(math::HALF_PI, math::vec3(0.0f, 1.0f, 0.0f));
        pose.scale = math::vec3(4.0f, 1.0f, 1.0f);
        CONJURE_REQUIRE_OK(active.set_local_transform(parent.value(), pose));
        const auto child = active.create_entity(core::string_id("Shade"), parent.value());
        CONJURE_REQUIRE_OK(child);
        using volume = renderer::post_process_volume_component;
        volume effect = {};
        effect.overrideExposureCompensation = true;
        effect.exposureCompensation = 4.0f;
        CONJURE_REQUIRE_OK(world.add<volume>(child.value(), effect));
        auto &subsystem = CONJURE_REQUIRE_NOT_NULL(renderer_subsystem::find(app.subsystems()));
        render_extract_runner extraction(app.context(), subsystem);
        renderer::render_scene extracted = {};
        renderer::render_view camera = {};
        camera.cameraPosition = math::vec3(7.0f, 1.0f, 1.5f);
        const auto sample = [&] {
            CONJURE_REQUIRE_OK(app.step_frame());
            extraction.run(extracted);
            return renderer::effective_view_settings(
              extracted.postProcess, extracted.ssao, camera, extracted.regions
            ).postProcess.exposureCompensation;
        };
        CHECK(sample() == 4.0f);
        pose.position.x += 1.5f;
        CONJURE_REQUIRE_OK(active.set_local_transform(parent.value(), pose));
        CONJURE_CHECK_APPROX(sample(), 2.0f);
        const auto id = world.registry().id_of<volume>();
        CONJURE_REQUIRE_OK(world.set_component_enabled(child.value(), id, false));
        CHECK(sample() == 0.0f);
        CHECK(extracted.regions.empty());
        CONJURE_REQUIRE_OK(world.set_component_enabled(child.value(), id, true));
        CONJURE_CHECK_APPROX(sample(), 2.0f);
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), false));
        CHECK(sample() == 0.0f);
        CHECK(extracted.regions.empty());
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), true));
        CONJURE_CHECK_APPROX(sample(), 2.0f);
        CONJURE_REQUIRE_OK(world.remove<volume>(child.value()));
        CHECK(sample() == 0.0f);
        CHECK(extracted.regions.empty());
    }

    TEST_CASE("renderer_subsystem - a presented view names the camera that owns its history") {
        direct_offscreen_startup fixture(math::uvec2(48, 24), rhi::device_desc{}.nullMaxTextureDimension2d);
        CONJURE_REQUIRE_OK(fixture.started);
        ecs::world world(*fixture.services.components);
        const auto created = world.create_entity();
        CONJURE_REQUIRE_OK(created);
        CONJURE_REQUIRE_OK(world.add<renderer::camera_component>(created.value()));
        CONJURE_REQUIRE_OK(world.add<scene::render_world_transform>(created.value()));
        renderer::render_scene target = {};
        fixture.extract(world, target);
        REQUIRE(target.views.size() == 1);
        CHECK(target.views[0].exposureCamera == created.value().to_u64());
    }

    TEST_CASE("renderer_subsystem - reattaching a camera to the same entity resets only its adaptation") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        const auto camera = create_camera(app);
        const auto other = create_camera(app);
        auto &instance = CONJURE_REQUIRE_NOT_NULL(app.context().renderer);
        renderer::render_target_desc desc = {};
        desc.size = math::uvec2(64, 64);
        const auto target = instance.create_render_target(desc);
        CONJURE_REQUIRE_OK(target);
        renderer::render_scene scene = {};
        auto &mesh = scene.meshes.emplace_back();
        const auto cube = renderer::mesh_asset::unit_cube();
        mesh.mesh = instance.upload_mesh(core::uuid::generate(), cube);
        mesh.worldBounds = cube.bounds();
        renderer::render_view view = {};
        view.target = target.value();
        view.cameraPosition.z = 4.0f;
        view.viewFromWorld = glm::lookAt(view.cameraPosition, math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f));
        scene.views = {view, view};
        scene.views[0].poseCamera = camera.to_u64();
        scene.views[1].poseCamera = other.to_u64();
        auto &region = scene.regions.emplace_back();
        region.radius = 5.0f;
        region.exposure = renderer::exposure_mode::AUTOMATIC;
        const auto writes = [&] {
            instance.device().reset_null_stats();
            CONJURE_REQUIRE_OK(instance.render(scene));
            const auto stats = instance.device().null_stats();
            REQUIRE(stats.has_value());
            return stats->bufferWrites;
        };
        (void) writes();
        (void) writes();
        const u32 steady = writes();
        REQUIRE(instance.stats().count("exposure_adapt") == 2);
        CONJURE_REQUIRE_OK(app.context().world->remove<renderer::camera_component>(camera));
        CONJURE_REQUIRE_OK(app.context().world->add<renderer::camera_component>(camera));
        // One write to initialise just that camera's GPU state, then back to normal.
        CHECK(writes() == steady + 1);
        CHECK(writes() == steady);
        app.shutdown();
    }

    TEST_CASE("renderer_subsystem - camera captures and Scene sample separate positions and match only exposure") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        auto &instance = CONJURE_REQUIRE_NOT_NULL(app.context().renderer);
        const auto camera = create_camera(app); // (0, 1, 5), well outside the local volume
        auto &world = *app.context().world;
        renderer::render_settings_component level = {};
        level.overridePostProcess = true;
        level.postProcess.exposureCompensation = 1.0f;
        const auto owner = create_settings_entity(app, core::uuid(0, 1), level);
        renderer::post_process_volume_component effect = {};
        effect.overrideExposureCompensation = true;
        effect.exposureCompensation = 5.0f;
        effect.overrideBloomIntensity = true;
        effect.bloomIntensity = 0.75f;
        effect.overrideSsaoIntensity = true;
        effect.ssaoIntensity = 3.0f;
        CONJURE_REQUIRE_OK(world.add<renderer::post_process_volume_component>(owner, effect));
        CONJURE_REQUIRE_OK(app.step_frame());

        // A queued camera has a stale position inside the volume. Extraction refreshes its pose.
        renderer::render_view capture = {};
        capture.poseCamera = camera.to_u64();
        instance.submit_view(capture);
        renderer::render_view local = {};
        local.cameraPosition.x = 1.5f;
        instance.submit_view(local);
        local.matchGameExposure = true;
        instance.submit_view(local);

        auto &subsystem = CONJURE_REQUIRE_NOT_NULL(renderer_subsystem::find(app.subsystems()));
        render_extract_runner extraction(app.context(), subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        const auto views = instance.submitted_views();
        REQUIRE(views.size() == 3);
        const auto settings = [&](usize index) {
            return renderer::effective_view_settings(
              extracted.postProcess, extracted.ssao, views[index], extracted.regions
            );
        };
        CHECK(settings(0).postProcess.exposureCompensation == 1.0f);
        CHECK(settings(1).postProcess.exposureCompensation == 3.0f);
        CHECK(settings(1).ssao.intensity == 2.0f);
        CHECK(settings(2).postProcess.exposureCompensation == 1.0f);
        CHECK(settings(2).postProcess.bloomIntensity == settings(1).postProcess.bloomIntensity);
        CHECK(settings(2).ssao == settings(1).ssao);
        world.get<renderer::camera_component>(camera)->postProcess = false;
        extraction.run(extracted);
        CHECK(has_flag(views[2].flags, renderer::view_flags::NO_POST_PROCESS));
        CHECK_FALSE(has_flag(views[1].flags, renderer::view_flags::NO_POST_PROCESS));
    }

    TEST_CASE("renderer_subsystem - matching exposure applies stronger volumes once at each position") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        auto &world = *app.context().world;
        const auto camera = create_camera(app);
        renderer::post_process_component look = {};
        look.overridePostProcess = true;
        look.priority = 3;
        look.postProcess.exposureCompensation = 2.0f;
        CONJURE_REQUIRE_OK(world.add<renderer::post_process_component>(camera, look));
        renderer::render_settings_component level = {};
        level.overridePostProcess = true;
        level.postProcess.bloomIntensity = 0.25f;
        const auto owner = create_settings_entity(app, core::uuid(0, 1), level);
        renderer::post_process_volume_component cave = {};
        cave.priority = 4;
        cave.overrideExposureCompensation = true;
        cave.exposureCompensation = 6.0f;
        cave.overrideBloomIntensity = true;
        cave.bloomIntensity = 0.75f;
        cave.overrideSsaoIntensity = true;
        cave.ssaoIntensity = 3.0f;
        CONJURE_REQUIRE_OK(world.add<renderer::post_process_volume_component>(owner, cave));
        CONJURE_REQUIRE_OK(app.step_frame());
        auto &instance = CONJURE_REQUIRE_NOT_NULL(app.context().renderer);
        renderer::render_view local = {};
        local.matchGameExposure = true;
        local.cameraPosition.x = 1.5f;
        instance.submit_view(local);
        auto &subsystem = CONJURE_REQUIRE_NOT_NULL(renderer_subsystem::find(app.subsystems()));
        render_extract_runner extraction(app.context(), subsystem);
        renderer::render_scene extracted = {};
        const auto check = [&](f32 exposure, f32 bloom, f32 ao) {
            extraction.run(extracted);
            const auto views = instance.submitted_views();
            REQUIRE(views.size() == 1);
            const auto settings = renderer::effective_view_settings(
              extracted.postProcess, extracted.ssao, views[0], extracted.regions
            );
            CHECK(settings.postProcess.exposureCompensation == exposure);
            CHECK(settings.postProcess.bloomIntensity == bloom);
            CHECK(settings.ssao.intensity == ao);
        };
        check(2.0f, 0.5f, 2.0f); // Scene halfway through the fade, game camera outside.
        world.get<renderer::post_process_volume_component>(owner)->offset = math::vec3(0.0f, 1.0f, 5.0f);
        check(6.0f, 0.25f, 1.0f); // Only the game camera inside.
        world.get<renderer::post_process_component>(camera)->priority = 4;
        check(2.0f, 0.25f, 1.0f);
    }

    TEST_CASE("renderer_subsystem - no volumes leave warmed extraction and sampling allocation free") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_UNUSED(create_camera(app));
        CONJURE_REQUIRE_OK(app.step_frame());
        auto &subsystem = CONJURE_REQUIRE_NOT_NULL(renderer_subsystem::find(app.subsystems()));
        render_extract_runner extraction(app.context(), subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        renderer::render_view view = {};
        view.settingsOverride = renderer::view_settings_override_flags::POST_PROCESS;
        view.postProcess.manualEv100 = 6.0f;
        for (u32 frame = 0; frame < 3; ++frame) {
            allocation_scope scope = {};
            extraction.run(extracted);
            const auto sampled = renderer::effective_view_settings(
              extracted.postProcess, extracted.ssao, view, extracted.regions
            );
            CHECK(scope.allocation_count() == 0);
            CHECK(extracted.regions.empty());
            CHECK(extracted.regions.capacity() == 0);
            CHECK(sampled.postProcess == view.postProcess);
            CHECK(sampled.ssao == extracted.ssao);
        }
    }

    TEST_CASE("renderer_subsystem - a steady-state extraction with settings components allocates nothing") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        temp_directory directory("engine_renderer_extract_allocations");
        application app(rendering_project_desc(directory, PROJECT_DEFAULTS, false, true));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        for (u32 index = 0; index < 4; ++index) {
            CAPTURE(index);
            const ecs::entity camera = create_camera(app);
            if (index % 2 == 0) {
                renderer::post_process_component overrides = {};
                overrides.overridePostProcess = true;
                CONJURE_REQUIRE_OK(app.context().world->add<renderer::post_process_component>(camera, overrides));
            }
        }
        renderer::render_settings_component settings = {};
        settings.overrideShadows = true;
        CONJURE_UNUSED(create_settings_entity(app, core::uuid(0, 1), settings));
        settings.overrideShadows = false;
        settings.overrideSsao = true;
        CONJURE_UNUSED(create_settings_entity(app, core::uuid(0, 2), settings));
        // The cameras need their render_world_transform, which the frame's transform phase writes.
        CONJURE_REQUIRE_OK(app.step_frame());

        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        CHECK(subsystem->stats().views == 4);
        CHECK(subsystem->stats().viewsWithSettingsOverride == 2);
        CHECK(subsystem->stats().settingsCandidates == 2);
        for (u32 frame = 0; frame < 3; ++frame) {
            CAPTURE(frame);
            allocation_scope scope = {};
            extraction.run(extracted);
            CHECK(scope.allocation_count() == 0);
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
        // No app.shutdown() here: the application shuts down when it goes out of scope, after the runner
        // that reads its world.
    }

    TEST_CASE("renderer_subsystem - archetypes of switched off components cost the extraction no allocation") {
        // A view keeps the first 16 archetypes it matches without allocating. Entities whose component is off sit in
        // archetypes of their own, which must not count.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer_subsystem *subsystem = renderer_subsystem::find(app.subsystems());
        REQUIRE(subsystem != nullptr);
        ecs::world &world = *app.context().world;
        const ecs::component_registry &registry = world.registry();
        CONJURE_UNUSED(create_camera(app));

        // Every mix of five more components gives 32 archetypes of an off camera and as many of an off light.
        constexpr u32 MIXES = 32;
        const std::array<ecs::component_id, 5> extras = {
            registry.id_of<renderer::sprite_component>(),
            registry.id_of<renderer::environment_component>(),
            registry.id_of<renderer::render_settings_component>(),
            registry.id_of<renderer::post_process_component>(),
            registry.id_of<scene::local_bounds>()
        };
        // In one buffer, as a scene that loads them: added first and switched off afterwards, each would leave the
        // archetype of its components that are on behind, empty, and a view does match those.
        ecs::command_buffer commands(world);
        const auto add_switched_off = [&](ecs::entity entity, ecs::component_id id) {
            commands.add_raw(entity, id);
            if (registry.info(id).is_switchable()) {
                commands.set_component_enabled(entity, id, false);
            }
        };
        const ecs::component_id camera = registry.id_of<renderer::camera_component>();
        const ecs::component_id light = registry.id_of<renderer::light_component>();
        for (u32 mix = 0; mix < MIXES * 2; ++mix) {
            CAPTURE(mix);
            const core::result<ecs::entity> entity = world.create_entity();
            CONJURE_REQUIRE_OK(entity);
            commands.add<scene::render_world_transform>(entity.value());
            for (usize extra = 0; extra < extras.size(); ++extra) {
                if (((mix >> extra) & 1u) != 0) {
                    add_switched_off(entity.value(), extras[extra]);
                }
            }
            add_switched_off(entity.value(), mix < MIXES ? camera : light);
        }
        REQUIRE(world.flush(commands).skipped == 0);
        CONJURE_REQUIRE_OK(app.step_frame());

        render_extract_runner extraction(app.context(), *subsystem);
        renderer::render_scene extracted = {};
        extraction.run(extracted);
        CHECK(subsystem->stats().views == 1);
        CHECK(subsystem->stats().lights == 0);
        CHECK(subsystem->stats().sprites == 0);
        CHECK(subsystem->stats().settingsCandidates == 0);
        CHECK(subsystem->stats().orphanPostProcess == 0);
        for (u32 frame = 0; frame < 3; ++frame) {
            CAPTURE(frame);
            allocation_scope scope = {};
            extraction.run(extracted);
            CHECK(scope.allocation_count() == 0);
        }
        // No app.shutdown() here: the application shuts down when it goes out of scope, after the runner
        // that reads its world.
    }

    TEST_CASE("model_prefab_converter - the hierarchy keeps every parent, name and signed local transform") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer::model_asset model = {};
        model.set_name("Forest");
        renderer::model_node tree = {};
        tree.name = "Pine";
        tree.localTransform.position = math::vec3(1.0f, 2.0f, 3.0f);
        tree.localTransform.scale = math::vec3(2.0f, -3.0f, 4.0f);
        renderer::model_node leaf = {};
        leaf.name = "Needles";
        leaf.localTransform.position = math::vec3(0.0f, 1.0f, 0.0f);
        leaf.localTransform.rotation = math::quat(0.0f, 1.0f, 0.0f, 0.0f);
        leaf.localTransform.scale = math::vec3(-1.0f, 0.5f, 1.0f);
        bool several = false;
        SUBCASE("the two roots become siblings under a named identity root") {
            several = true;
            leaf.parent = model.add_node(tree);
            model.add_node(leaf);
            renderer::model_node rock = {};
            rock.name = "Rock";
            model.add_node(rock);
        }
        SUBCASE("a child precedes its parent") {
            model.add_node(leaf);
            model.add_node(tree);
            // Parsing and add_node enforce parent-first order. Exercise the converter directly by changing
            // the test's own mutable model after construction. Only its public view is const.
            const_cast<renderer::model_node &>(model.nodes().front()).parent = 1;
        }

        model_prefab_converter converter(*app.context().components);
        const auto document = converter.convert(model);
        CONJURE_REQUIRE_OK(document);
        CHECK(converter.stats().nodes == (several ? 4u : 2u));
        scene::prefab_asset asset = {};
        asset.archive = document.value().archive;
        asset.name = document.value().name;
        asset.id = core::uuid::generate();
        scene::scene &target = app.context().scenes->active();
        const auto instance = scene::prefab::instantiate(target, asset);
        CONJURE_REQUIRE_OK(instance);
        ecs::entity pine = instance.value();
        if (several) {
            CHECK(target.name_of(pine).view() == "Forest");
            CHECK(target.local_transform_of(pine) == math::transform{});
            const auto roots = target.tree().children_of(pine);
            REQUIRE(roots.size() == 2);
            CHECK(target.name_of(roots[1]).view() == "Rock");
            pine = roots[0];
        }
        CHECK(target.name_of(pine).view() == tree.name);
        CHECK(target.local_transform_of(pine) == tree.localTransform);
        const auto children = target.tree().children_of(pine);
        REQUIRE(children.size() == 1);
        CHECK(target.name_of(children[0]).view() == leaf.name);
        CHECK(target.local_transform_of(children[0]) == leaf.localTransform);
    }

    TEST_CASE("model_prefab_converter - a single unnamed root takes the model name") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer::model_asset model = {};
        model.set_name("Cedar");
        model.add_node(renderer::model_node{});
        model_prefab_converter converter(*app.context().components);
        const auto document = converter.convert(model);
        CONJURE_REQUIRE_OK(document);
        scene::prefab_asset asset = {};
        asset.archive = document.value().archive;
        asset.id = core::uuid::generate();
        auto &target = app.context().scenes->active();
        const auto instance = scene::prefab::instantiate(target, asset);
        CONJURE_REQUIRE_OK(instance);
        CHECK(target.name_of(instance.value()).view() == "Cedar");
    }

    TEST_CASE("model_prefab_converter - an unnamed node stays distinct from a sibling named node_1") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer::model_asset model = {};
        renderer::model_node root = {};
        root.name = "Tree";
        renderer::model_node child = {};
        child.parent = model.add_node(root);
        model.add_node(child);
        child.name = "node_1";
        model.add_node(child);

        model_prefab_converter converter(*app.context().components);
        const auto document = converter.convert(model);
        CONJURE_REQUIRE_OK(document);
        scene::prefab_asset asset = {};
        asset.archive = document.value().archive;
        asset.id = core::uuid::generate();
        scene::scene &target = app.context().scenes->active();
        const auto instance = scene::prefab::instantiate(target, asset);
        CONJURE_REQUIRE_OK(instance);
        const auto children = target.tree().children_of(instance.value());
        REQUIRE(children.size() == 2);
        CHECK(target.name_of(children[0]) == core::string_id(""));
        CHECK(target.name_of(children[1]).view() == "node_1");
    }

    TEST_CASE("model_prefab_converter - the common root counts towards the scene depth limit") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer::model_asset model = {};
        renderer::model_node node = {};
        for (u32 index = 0; index < scene::MAX_HIERARCHY_DEPTH; ++index) {
            node.parent = model.add_node(node);
        }
        model_prefab_converter converter(*app.context().components);
        CONJURE_REQUIRE_OK(converter.convert(model));
        model.add_node(renderer::model_node{});
        CONJURE_CHECK_ERROR(converter.convert(model), scene::scene_error::HIERARCHY_TOO_DEEP);
    }

    TEST_CASE("model_prefab_converter - cycles and invalid indices fail before producing a prefab") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        renderer::model_asset model = {};
        renderer::model_node node = {};
        SUBCASE("a parent cycle") {
            node.parent = model.add_node(node);
            model.add_node(node);
            // As in the forward-parent case, the underlying nodes belong to a mutable local model.
            const_cast<renderer::model_node &>(model.nodes().front()).parent = 1;
        }
        SUBCASE("a missing parent") {
            model.add_node(node);
            const_cast<renderer::model_node &>(model.nodes().front()).parent = 7;
        }
        SUBCASE("a missing mesh") {
            node.mesh = 0;
            model.add_node(node);
        }
        SUBCASE("a missing material") {
            node.mesh = model.add_mesh(core::uuid::generate());
            node.materials[0] = 0;
            model.add_node(node);
        }
        model_prefab_converter converter(*app.context().components);
        CONJURE_CHECK_ERROR(converter.convert(model), scene::scene_error::BUILDER_INVALID);
    }

    TEST_CASE("model_prefab_converter - nodes become prefab nodes with renderer components") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());

        renderer::model_asset model = {};
        model.set_name("lamp_post");
        const u32 mesh = model.add_mesh(core::uuid::generate());
        const u32 material = model.add_material(core::uuid::generate());
        renderer::model_node root = {};
        root.name = "root";
        root.localTransform.position = math::vec3(1.0f, 2.0f, 3.0f);
        const u32 rootIndex = model.add_node(root);
        renderer::model_node post = {};
        post.name = "post";
        post.parent = rootIndex;
        post.mesh = mesh;
        post.materials[0] = material;
        model.add_node(post);
        renderer::model_node bulb = {};
        bulb.name = "bulb";
        bulb.parent = rootIndex;
        bulb.hasLight = true;
        bulb.lightData.intensity = 42.0f;
        bulb.hasCamera = true;
        model.add_node(bulb);

        {
            model_prefab_converter converter(*app.context().components);
            const core::result<scene::prefab_document> document = converter.convert(model);
            CONJURE_REQUIRE_OK(document);
            CHECK(document.value().name == "lamp_post");
            REQUIRE(document.value().archive != nullptr);
            CHECK(document.value().archive->entity_count() == 3);
            CHECK(converter.stats().nodes == 3);
            CHECK(converter.stats().meshRenderers == 1);
            CHECK(converter.stats().lights == 1);
            CHECK(converter.stats().cameras == 0);

            model_prefab_options options = {};
            options.importCameras = true;
            CONJURE_REQUIRE_OK(converter.convert(model, {}, options));
            CHECK(converter.stats().cameras == 1);

            // An empty model still yields a usable one-node prefab.
            renderer::model_asset empty = {};
            const core::result<scene::prefab_document> single = converter.convert(empty, "placeholder");
            CONJURE_REQUIRE_OK(single);
            CHECK(single.value().name == "placeholder");
            CHECK(converter.stats().nodes == 1);
        }
        // The archives reference the registry: they died before the application shuts down.
        app.shutdown();
    }
}
