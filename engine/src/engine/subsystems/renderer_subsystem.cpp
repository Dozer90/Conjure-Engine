#include "engine/subsystems/renderer_subsystem.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "engine/subsystems/renderer_components.h"
#include "renderer/render_order.h"
#include "engine/subsystems/rhi_subsystem.h"
#include "engine/volume_settings.h"

#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/game_screen.h"
#include "conjure/engine/log_category.h"
#include "conjure/engine/main_camera.h"
#include "conjure/engine/project.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/collision_mesh_asset.h"
    #include "conjure/physics/physics_error.h"
#endif

#include "conjure/assets/asset_database.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/reflect/type_registry.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/observer.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/world.h"
#include "conjure/ecs/view.h"
#include "conjure/renderer/debug_draw.h"
#include "conjure/renderer/environment_asset.h"
#include "conjure/renderer/gltf_importer.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/render_target.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/renderer_error.h"
#include "conjure/renderer/texture_asset.h"
#include "conjure/rhi/backend.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/texture_format.h"
#include "conjure/scene/components.h"
#include "conjure/text/glyph_pool.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::engine;

namespace {

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    // Work on welded, non-degenerate triangles. As in Jolt, cyclic permutations are one face, but
    // opposite winding supplies a different colliding side. Only count when a cook appears to lose faces.
    [[nodiscard]] u32 distinct_collision_faces(std::span<const u32> indices) {
        std::vector<std::array<u32, 3>> faces = {};
        faces.reserve(indices.size() / 3);
        for (usize at = 0; at + 2 < indices.size(); at += 3) {
            auto &face = faces.emplace_back(std::array{indices[at], indices[at + 1], indices[at + 2]});
            std::rotate(face.begin(), std::ranges::min_element(face), face.end());
        }
        std::ranges::sort(faces);
        return static_cast<u32>(std::unique(faces.begin(), faces.end()) - faces.begin());
    }

    // A hull uses every position, including any vertices left behind by discarded triangles.
    // Only carry vertices used by sound triangles into the shared triangle and hull payload.
    [[nodiscard]] core::result<assets::imported_asset> cook_model_collision(
      renderer::cpu_geometry_view geometry,
      u32 &retained,
      u32 *distinct
    ) {
        using physics::collision_mesh_asset;
        CONJURE_TRY_ASSIGN(const auto mesh, collision_mesh_asset::from_geometry(geometry.positions, geometry.indices));
        std::vector<u32> remap(mesh.positions().size(), renderer::INVALID_INDEX);
        std::map<std::array<f32, 3>, u32> welded = {};
        std::vector<math::vec3> points = {};
        std::vector<u32> triangles = {};
        triangles.reserve(mesh.indices().size());
        for (const u32 index : mesh.indices()) {
            if (remap[index] == renderer::INVALID_INDEX) {
                // Render seams split vertices for UVs and normals. Physics needs the shared edge indices.
                const auto &point = mesh.positions()[index];
                const auto [it, added] = welded.try_emplace(
                  std::array{point.x, point.y, point.z}, static_cast<u32>(points.size())
                );
                remap[index] = it->second;
                if (added) {
                    points.push_back(point);
                }
            }
            triangles.push_back(remap[index]);
        }
        CONJURE_TRY_ASSIGN(const auto compact, collision_mesh_asset::from_geometry(points, triangles));
        retained = compact.retained_triangle_count();
        if (retained == 0) {
            return core::make_error(physics::physics_error::GEOMETRY_INVALID, "no usable collision triangles remain");
        }
        if (distinct != nullptr) {
            *distinct = retained < compact.triangle_count() ? distinct_collision_faces(compact.indices()) : retained;
        }
        return assets::imported_asset{
            .type = assets::asset_type_traits<collision_mesh_asset>::id(),
            .payload = compact.to_payload()
        };
    }
#endif

    // The bounds system (docs/design/13_scene.md 2.1 and 6, code sweep W5-FEATURE-TEST-H). It is added whether or not
    // a renderer exists: the bounds come from the mesh asset, not the GPU, so a headless run on the null device (or
    // with rendering disabled) has them too. A build without the renderer compiles this file out and has none.
    constexpr std::string_view SYSTEM_BOUNDS = "engine.render_bounds";

    // The asset id a glyph pool page is uploaded under: this high word with the page in the low one. Its version
    // nibble is 0, so no generated (version 4) asset uuid is ever one of them.
    constexpr u64 UI_GLYPH_PAGE_ID_HIGH = 0x434F4E4A55490000ull;

    // The owned set is swept of entries whose entity died (or lost its bounds) once it doubles past its size after
    // the last sweep, so spawning and destroying mesh entities keeps it bounded at an amortised constant cost.
    constexpr usize BOUNDS_PRUNE_MINIMUM = 64;

    /// <summary>
    /// What engine.render_bounds remembers between frames: the entities whose local_bounds it wrote, so that it
    /// removes only its own bounds once the mesh renderer is gone and leaves those another writer (a script's
    /// component_add, an editor command, a future collider-bounds writer) put on an entity without one.
    /// </summary>
    struct mesh_bounds_state {
        core::flat_hash_set<ecs::entity> owned = {};
        usize pruneAt = BOUNDS_PRUNE_MINIMUM;               // owned.size() that triggers the next dead-entry sweep
    };

    /// <summary>
    /// The body of engine.render_bounds (SYNC, main thread). Every entity with a mesh_renderer_component whose mesh
    /// is loaded with valid bounds gets local_bounds equal to the mesh asset's bounds (model space): added through
    /// the system's command buffer (flushed at the end of the stage, so EXTRACT and the next frame see it), and
    /// rewritten in place when the mesh reference or the asset (a hot reload) changed them; either way the entity's
    /// bounds become the system's own. A mesh reference that is null, not loaded (yet, or any more) or whose mesh
    /// has no valid bounds removes the component, whoever wrote it. On an entity without a mesh renderer only the
    /// bounds the system wrote are removed (the mesh renderer went away); bounds another writer put there stay.
    /// Disabled and inactive entities are kept up to date as well, and so is a mesh renderer that is switched off:
    /// it keeps its bounds, and a mesh changed meanwhile has the right ones when it is on again. A steady state
    /// changes nothing, stamps no column (the in-place rewrite goes through world().get, only on a change) and
    /// allocates nothing but the owned set's growth.
    /// </summary>
    void sync_mesh_bounds(ecs::system_context &context, mesh_bounds_state &state) {
        ecs::world &world = context.world();
        ecs::command_buffer &commands = context.commands();
        // Sweep last frame's entries before queuing any new bounds. An add is invisible to world.has
        // until the stage ends, so pruning after the view would forget the bounds it just took ownership of.
        if (state.owned.size() >= state.pruneAt) {
            for (auto entry = state.owned.begin(); entry != state.owned.end();) {
                if (world.is_alive(*entry) && world.has<scene::local_bounds>(*entry)) {
                    ++entry;
                } else {
                    entry = state.owned.erase(entry);
                }
            }
            state.pruneAt = std::max(BOUNDS_PRUNE_MINIMUM, state.owned.size() * 2);
        }
        context.view<const renderer::mesh_renderer_component, ecs::maybe<const scene::local_bounds>>()
          .including_off()
          .for_each([&](
            ecs::entity entity,
            const renderer::mesh_renderer_component &meshRenderer,
            const scene::local_bounds *bounds
          ) {
              const renderer::mesh_asset *mesh = meshRenderer.mesh.get();
              if (mesh == nullptr || !mesh->bounds().is_valid()) {
                  if (bounds != nullptr) {
                      commands.remove<scene::local_bounds>(entity);
                      state.owned.erase(entity);
                  }
                  return;
              }
              const math::aabb &box = mesh->bounds();
              if (bounds == nullptr) {
                  scene::local_bounds added = {};
                  added.box = box;
                  commands.add<scene::local_bounds>(entity, added);
                  state.owned.insert(entity);
                  return;
              }
              if (bounds->box == box) {
                  return;
              }
              scene::local_bounds *written = world.get<scene::local_bounds>(entity);
              if (written != nullptr) {
                  written->box = box;
                  state.owned.insert(entity);
              }
          });
        if (state.owned.empty()) {
            return;
        }
        context.view<const scene::local_bounds>()
          .without<renderer::mesh_renderer_component>()
          .for_each([&](ecs::entity entity, const scene::local_bounds &) {
              if (state.owned.erase(entity)) {
                  commands.remove<scene::local_bounds>(entity);
              }
          });
    }

    [[nodiscard]] core::error renderer_error(std::string_view what, const core::error &cause) {
        return core::make_error(engine_error::RENDERER_INIT_FAILED, std::format("{}: {}", what, cause.to_string()));
    }

    // The picture height debug text is sized against while the window reports no framebuffer (minimised).
    constexpr f32 FALLBACK_TEXT_VIEW_HEIGHT = 720.0f;

    /// <summary>
    /// The camera debug text faces this frame: the main camera's view (the first one extraction selects, which
    /// is the camera engine::find_main_camera names), sized against the game's 'screen' (the picture's height,
    /// FALLBACK_TEXT_VIEW_HEIGHT while that is 0) and its monitor's UI scale. Without a camera it is the empty view,
    /// so the frame's text is dropped and counted. Every view that draws debug lines (the editor's Scene view too)
    /// shows the text facing this camera, at the size it has in the game's picture.
    /// </summary>
    [[nodiscard]] renderer::debug_text_view text_view_of(
      const renderer::render_view *mainView,
      const game_screen &screen
    ) noexcept {
        renderer::debug_text_view result = {};
        if (mainView == nullptr) {
            return result;
        }
        result.worldFromView = glm::inverse(mainView->viewFromWorld);
        result.cameraData = mainView->cameraData;
        result.viewportHeightPixels =
          screen.pixels.y > 0 ? static_cast<f32>(screen.pixels.y) : FALLBACK_TEXT_VIEW_HEIGHT;
        result.uiScale = screen.uiScale;
        return result;
    }

    [[nodiscard]] math::vec3 rotate_direction(const math::mat4 &matrix, const math::vec3 &local) noexcept {
        const math::vec3 rotated = math::vec3(matrix * math::vec4(local, 0.0f));
        const f32 length = glm::length(rotated);
        return length > 1.0e-6f ? rotated / length : local;
    }

    /// <summary>
    /// Reads project.json "rendering.defaults" (render-settings design 2.3 step 1, 2.4): engine defaults without a
    /// project or without the key. Both hosts log one WARN per unknown key. A runtime (not 'editor') fails with
    /// RENDERER_INIT_FAILED naming the first problem's path, as physics fails on its section, so a game never runs
    /// with settings its author did not write; the editor logs one ERR per problem and keeps the engine default for
    /// each bad leaf only, so the project still opens and its settings can be repaired.
    /// </summary>
    [[nodiscard]] core::result<renderer::render_settings> read_project_defaults(const project *loaded, bool editor) {
        core::json::value defaults = {};
        if (loaded != nullptr) {
            defaults = loaded->description().renderingSection.root()["defaults"];
        }
        const renderer::render_settings_reading reading = renderer::read_render_settings(defaults);
        for (const std::string &path : reading.unknownKeys) {
            CONJURE_LOG_WARN(LOG_ENGINE, "renderer: project.json {} is not a rendering setting; it is ignored", path);
        }
        if (reading.errors.empty()) {
            return reading.settings;
        }
        if (!editor) {
            const renderer::render_settings_problem &first = reading.errors.front();
            const core::error cause =
              core::make_error(renderer::renderer_error::INVALID_SETTINGS, "{}: {}", first.path, first.reason);
            return renderer_error("reading the rendering defaults", cause);
        }
        for (const renderer::render_settings_problem &problem : reading.errors) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "renderer: project.json {}: {}; the engine default is used",
              problem.path,
              problem.reason
            );
        }
        return reading.settings;
    }

    /// <summary>
    /// How the tie WARN names a candidate: its scene guid, or "entity 12" (its index) when it has none.
    /// </summary>
    [[nodiscard]] std::string candidate_name(const renderer::scene_settings_candidate &candidate) {
        if (candidate.guid.is_null()) {
            return std::format("entity {}", candidate.entityIndex);
        }
        return candidate.guid.to_string();
    }

    /// <summary>
    /// The candidates of a group tied with its winner at the top priority, as "guid, guid, entity 12". Whether a
    /// candidate takes part in the group is asked of renderer::choose_scene_settings over that candidate alone, so
    /// the group membership rule lives in the renderer only. Runs on the WARN path only.
    /// </summary>
    [[nodiscard]] std::string tied_candidates(
      std::span<const renderer::scene_settings_candidate> candidates,
      usize group,
      u32 winner
    ) {
        std::string names = {};
        const i32 topPriority = candidates[winner].component->priority;
        for (const renderer::scene_settings_candidate &candidate : candidates) {
            if (candidate.component == nullptr || candidate.component->priority != topPriority) {
                continue;
            }
            const renderer::scene_settings_choice alone = renderer::choose_scene_settings(std::span(&candidate, 1));
            if (alone.winner[group] == renderer::NO_SETTINGS_CANDIDATE) {
                continue;
            }
            if (!names.empty()) {
                names += ", ";
            }
            names += candidate_name(candidate);
        }
        return names;
    }

    /// <summary>
    /// The gpu material a non-null material slot draws with (#261, docs/design/02_renderer.md 2.2): the uploaded
    /// material when the renderer has it; the null id, which draws the default grey material without a WARN, while
    /// the asset is on its way (QUEUED, LOADING, FINALISING, RELOADING, or LOADED with its upload not queued yet:
    /// a loading material is not broken); failed_material_id(), which draws the magenta fallback, when the asset
    /// failed to load (FAILED), is not loaded at all (UNLOADED: nothing loaded it, or the asset database does not
    /// know it, as with a deleted .cmat or a dangling uuid in a scene) or is not a material (a texture or mesh uuid
    /// in the slot, which is never uploaded as a material).
    /// </summary>
    [[nodiscard]] renderer::gpu_material_id renderer_subsystem_slot_material(
      const renderer::renderer &instance,
      const assets::asset_manager &assets,
      const assets::asset_id &material
    ) {
        const renderer::gpu_material_id uploaded = instance.find_material(material);
        if (uploaded.is_valid()) {
            return uploaded;
        }
        const std::optional<assets::asset_type_id> type = assets.type_of(material);
        if (type.has_value() && *type != assets::asset_type_traits<renderer::material_asset>::id()) {
            return renderer::failed_material_id();
        }
        switch (assets.state_of(material)) {
            case assets::asset_state::QUEUED:
            case assets::asset_state::LOADING:
            case assets::asset_state::FINALISING:
            case assets::asset_state::LOADED:
            case assets::asset_state::RELOADING:
                return renderer::gpu_material_id();
            case assets::asset_state::UNLOADED:
            case assets::asset_state::FAILED:
                return renderer::failed_material_id();
        }
        return renderer::failed_material_id();
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

renderer_subsystem::renderer_subsystem(engine_services &services) :
    mServices(&services) {}

renderer_subsystem::~renderer_subsystem() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

std::string_view renderer_subsystem::name() const noexcept {
    return "renderer";
}

core::result<void> renderer_subsystem::startup(engine_context &context) {
    const engine_config &config = *context.config;
    mStats = {};
    mAmbiguousLatch = {};
    mOrphanPostProcessLatch = false;

    // The project defaults come first, before the rendering early-out: a headless server fails on bad settings as
    // the shipped game would, and renderDefaults is published without a renderer too.
    CONJURE_TRY_ASSIGN(const renderer::render_settings defaults, read_project_defaults(context.project, config.editor));
    mDefaults.set(defaults);
    context.renderDefaults = &mDefaults;
    context.spritePlaybacks = &mPlaybacks;

    // The component types exist whatever the rendering flag says: a headless server still loads the scene.
    CONJURE_TRY(renderer::register_components(core::reflect::registry()));
    // Each of them does something in the game, so each can be switched off on its entity.
    constexpr ecs::component_flags SWITCHABLE = ecs::component_flags::SWITCHABLE;
    ecs::component_registry &components = *mServices->components;
    CONJURE_TRY(components.register_component<renderer::mesh_renderer_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::sprite_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::camera_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::light_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::environment_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::render_settings_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::post_process_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::sprite_animation_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::particle_emitter_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::post_process_volume_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::line_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::trail_component>(SWITCHABLE, "Rendering"));
    CONJURE_TRY(components.register_component<renderer::skylight_component>(SWITCHABLE, "Rendering"));
    renderer::gltf_collision_cooker cooker = nullptr;
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    cooker = &cook_model_collision;
#endif
    CONJURE_TRY(renderer::renderer::register_asset_types(
      mServices->assetManager->types(),
      mServices->importers,
      &mServices->jobs,
      cooker
    ));

    if (!config.rendering.enabled || mServices->device == nullptr) {
        CONJURE_LOG_INFO(LOG_ENGINE, "renderer: rendering disabled, no renderer created");
        return core::result<void>::success();
    }

    const std::filesystem::path shaderDir = shader_directory(config, mServices->engineDirectory);
    core::result<std::unique_ptr<rhi::shader_library>> shaders =
      rhi::shader_library::open(*mServices->device, shaderDir);
    if (!shaders.has_value()) {
        const std::string what = std::format("opening the shader library at '{}'", shaderDir.generic_string());
        return renderer_error(what, shaders.get_error());
    }
    mServices->shaders = std::move(shaders).value();

    renderer::renderer_desc desc = {};
    desc.device = mServices->device.get();
    desc.swapchain = mServices->swapchain.get();
    desc.shaders = mServices->shaders.get();
    desc.jobs = &mServices->jobs;
    desc.enableImGui = config.editor;
    // The project's anti-aliasing (rendering.defaults.anti_aliasing, engine defaults without it): its MSAA sample
    // count's pipelines are created with the renderer instead of on the first frame (R7).
    desc.antiAliasing = mDefaults.get().antiAliasing;
    core::result<std::unique_ptr<renderer::renderer>> created = renderer::renderer::create(desc);
    if (!created.has_value()) {
        mServices->shaders.reset();
        return renderer_error("creating the renderer", created.get_error());
    }
    mServices->renderer = std::move(created).value();

    // The headless runtime's off-screen target (engine_config::validate allows a size nowhere else): its cameras draw
    // into it, and application::read_back_offscreen reads it. It stands in for the runtime's swapchain, so it has the
    // swapchain's format (rhi_subsystem::swapchain_format, RGBA8_UNORM): the scene reaches it through the same tonemap
    // and blit, a game's UI can draw into it, and the read-back holds the sRGB-encoded bytes the blit wrote, as an
    // RGBA8_SRGB target's would. validate() bounds each side by MAX_OFFSCREEN_EXTENT only; the device's own limit is
    // checked here, because a Vulkan image above maxImageDimension2D is invalid usage the driver need not refuse.
    const math::uvec2 offscreenSize = math::uvec2(config.rendering.offscreenWidth, config.rendering.offscreenHeight);
    if (config.headless && !config.editor && offscreenSize.x != 0 && offscreenSize.y != 0) {
        const std::string what =
          std::format("creating the {} x {} off-screen target", offscreenSize.x, offscreenSize.y);
        const u32 deviceLimit = mServices->device->capabilities().maxTextureDimension2d;
        if (offscreenSize.x > deviceLimit || offscreenSize.y > deviceLimit) {
            mServices->renderer.reset();
            mServices->shaders.reset();
            const core::error cause = core::make_error(
              core::error_code::OUT_OF_RANGE,
              std::format("the device's largest texture side is {}", deviceLimit)
            );
            return renderer_error(what, cause);
        }
        renderer::render_target_desc targetDesc = {};
        targetDesc.size = offscreenSize;
        targetDesc.colourFormat = rhi_subsystem::swapchain_format();
        targetDesc.withDepth = true;
        core::result<renderer::render_target_id> target = mServices->renderer->create_render_target(targetDesc);
        if (!target.has_value()) {
            const core::error cause = target.get_error();
            mServices->renderer.reset();
            mServices->shaders.reset();
            return renderer_error(what, cause);
        }
        mOffscreenTarget = target.value();
        mOffscreenSize = offscreenSize;
        mOffscreenDebugMode = to_view_debug_mode(config.rendering.offscreenDebugView);
    }
    mServices->renderer->set_back_buffer_clear(default_back_buffer_clear(config));
    mServices->debugDraw = std::make_unique<renderer::debug_draw>();
#if !CONJURE_DISTRIBUTION
    // Distribution never publishes the drawer: every Diagnostics.Draw call stays a silent no-op there (15 B14).
    context.debugDraw = mServices->debugDraw.get();
#endif
    mPresentCameras = presents_cameras(config, mServices->swapchain != nullptr);

    mSubscription = mServices->assetManager->subscribe([this](const assets::asset_event &event) {
        this->handle_asset_event(event);
    });

    context.renderer = mServices->renderer.get();
    CONJURE_LOG_INFO(LOG_ENGINE, "renderer: ready (shaders from '{}')", shaderDir.generic_string());
    return core::result<void>::success();
}

core::result<void> renderer_subsystem::register_systems(ecs::scheduler &scheduler, engine_context &context) {
    mApplication = context.app;
    ecs::system_desc bounds = ecs::make_system<const renderer::mesh_renderer_component, scene::local_bounds>(
      core::string_id::intern(SYSTEM_BOUNDS),
      ecs::system_phase::SYNC,
      [state = std::make_shared<mesh_bounds_state>()](ecs::system_context &systemContext) {
          sync_mesh_bounds(systemContext, *state);
      }
    );
    bounds.flags = ecs::system_flags::MAIN_THREAD | ecs::system_flags::RUNS_WHILE_PAUSED;
    CONJURE_TRY(scheduler.add_system(std::move(bounds)));

    if (mObservers.empty() && mServices->world != nullptr) {
        auto &world = *mServices->world;
        mObservers.reserve(15);
        mLines.connect(world, mObservers);
        mTrails.connect(world, mObservers);
        // ADDED and REMOVED include the component switch. Count independently of parent activity
        // so re-enabling a parent needs neither a rescan nor an observer on every entity.
        using volume = renderer::post_process_volume_component;
        const auto volumeId = world.registry().id_of<volume>();
        if (world.instance_count(volumeId) != 0) {
            world.view<const volume>().for_each([this](ecs::entity, const volume &) { ++mVolumeCount; });
        }
        mObservers.push_back(world.observe(
          volumeId, ecs::component_event::ADDED,
          [this](ecs::world &, ecs::entity, ecs::component_id, ecs::command_buffer &) { ++mVolumeCount; }
        ));
        mObservers.push_back(world.observe(
          volumeId, ecs::component_event::REMOVED,
          [this](ecs::world &, ecs::entity, ecs::component_id, ecs::command_buffer &) { --mVolumeCount; }
        ));
        using sky = renderer::skylight_component;
        const auto skyId = world.registry().id_of<sky>();
        if (world.instance_count(skyId) != 0) {
            world.view<const sky>().for_each([this](ecs::entity, const sky &) { ++mSkylightCount; });
        }
        mObservers.push_back(world.observe(
          skyId, ecs::component_event::ADDED,
          [this](ecs::world &, ecs::entity, ecs::component_id, ecs::command_buffer &) { ++mSkylightCount; }
        ));
        mObservers.push_back(world.observe(
          skyId, ecs::component_event::REMOVED,
          [this](ecs::world &, ecs::entity entity, ecs::component_id, ecs::command_buffer &) {
              --mSkylightCount;
              mDayTurns.erase(entity);
          }
        ));
        // Removing and re-adding the camera component need not change the entity generation.
        if (mServices->renderer != nullptr) {
            mObservers.push_back(world.observe(
              world.registry().id_of<renderer::camera_component>(), ecs::component_event::REMOVED,
              [this](ecs::world &, ecs::entity entity, ecs::component_id, ecs::command_buffer &) {
                  mServices->renderer->forget_camera_exposure(entity.to_u64());
              }
            ));
        }
        // A switch swaps the component and its off tag in one structural move. Transfer the clock
        // only across that move. Removing either column for good, including a scene unload, clears it.
        const auto animation = world.registry().id_of<renderer::sprite_animation_component>();
        const auto off = world.registry().info(animation).offTag;
        for (const auto id : {animation, off}) {
            mObservers.push_back(world.observe(
              id, ecs::component_event::REMOVED,
              [this](ecs::world &owner, ecs::entity target, ecs::component_id column, ecs::command_buffer &) {
                  const auto found = mPlaybacks.entries.find(target.to_u64());
                  if (found != mPlaybacks.entries.end()) {
                      mSwitch = {target, column, owner.version(), found->second};
                      mPlaybacks.entries.erase(found);
                  }
              }
            ));
            mObservers.push_back(world.observe(
              id, ecs::component_event::ADDED,
              [this](ecs::world &owner, ecs::entity target, ecs::component_id column, ecs::command_buffer &) {
                  if (target == mSwitch.target && column != mSwitch.column && owner.version() == mSwitch.version) {
                      mPlaybacks.entries[target.to_u64()] = mSwitch.clock;
                      mSwitch = {};
                  }
              }
            ));
        }
    }

    // Turn even the secondary suns, so switching one on screen never resets the day. UPDATE uses
    // scaled game seconds. Script edits change the same transform and become the next starting point.
    ecs::system_desc dayClock = ecs::make_system<const renderer::skylight_component, scene::local_transform>(
      core::string_id::intern("engine.day_clock"),
      ecs::system_phase::UPDATE,
      [this](ecs::system_context &step) {
          const f64 delta = static_cast<f64>(step.delta_time());
          if (mSkylightCount == 0) {
              return;
          }
          step.view<const renderer::skylight_component, const scene::local_transform>()
            .without<scene::disabled>()
            .without<scene::inactive>()
            .for_each([&](ecs::entity entity, const renderer::skylight_component &sun,
                          const scene::local_transform &local) {
                if (!sun.dayClock) {
                    return;
                }
                const f32 length = glm::length(local.rotation);
                if (!std::isfinite(length) || length <= 1.0e-6f) {
                    return;
                }
                const f32 minutes = std::isfinite(sun.dayLength) ? std::clamp(sun.dayLength, 0.1f, 1440.0f) :
                  renderer::skylight_component{}.dayLength;
                auto &clock = mDayTurns[entity];
                clock.active = true;
                if (!std::isfinite(delta) || delta <= 0.0) {
                    return;
                }
                // At 1,000 Hz a turn can be smaller than the gap between adjacent f32 values.
                // Continue at full precision unless a script or the Inspector moved the sun.
                if (local.rotation != clock.written) {
                    clock.precise = glm::normalize(glm::dquat(local.rotation));
                }
                const f64 cycle = static_cast<f64>(minutes) * 60.0;
                const f64 angle = (std::fmod(delta, cycle) / cycle) * (2.0 * std::numbers::pi);
                const auto turn = glm::angleAxis(angle, glm::dvec3(1.0, 0.0, 0.0));
                clock.precise = glm::normalize(clock.precise * turn);
                clock.written = math::quat(clock.precise);
                step.world().get<scene::local_transform>(entity)->rotation = clock.written;
            });

          // The component observer covers removal. Unticking the clock or disabling a parent
          // needs no structural change to the Skylight, so forget those entries here.
          for (auto it = mDayTurns.begin(); it != mDayTurns.end();) {
              if (!it->second.active) {
                  it = mDayTurns.erase(it);
              } else {
                  it->second.active = false;
                  ++it;
              }
          }
      }
    );
    dayClock.flags = ecs::system_flags::MAIN_THREAD;
    CONJURE_TRY(scheduler.add_system(std::move(dayClock)));

    // Resolve stills even in Edit and headless games. Every view shares the one simulated advance.
    ecs::system_desc sprites = ecs::make_system<
      const renderer::sprite_animation_component, const renderer::sprite_component, const scene::name
    >(
      core::string_id::intern("engine.sprite_animation"),
      ecs::system_phase::SYNC,
      [this, time = context.time](ecs::system_context &sync) {
          const f32 delta = time != nullptr && time->simulatedThisFrame ? sync.delta_time() : 0.0f;
          struct warning {
              ecs::entity example = {};
              usize count = 0;
          };
          // One example per picture, selected name, kind, and cause. The causes are static strings.
          using warning_key = std::tuple<core::uuid, u64, bool, std::string_view>;
          std::optional<std::map<warning_key, warning>> issues = std::nullopt;
          ++mPlaybacks.syncNumber;
          sync.view<const renderer::sprite_animation_component, ecs::maybe<const renderer::sprite_component>>()
            .without<scene::disabled>()
            .without<scene::inactive>()
            .for_each([&](
              ecs::entity entity,
              const renderer::sprite_animation_component &animation,
              const renderer::sprite_component *sprite
            ) {
                if (sprite == nullptr && sync.world().has<renderer::sprite_component>(entity)) {
                    return;
                }
                auto &clock = mPlaybacks.entries[entity.to_u64()];
                const std::string_view problem = clock.advance(animation, sprite, delta, mPlaybacks.syncNumber);
                if (!problem.empty()) {
                    const auto picture = sprite != nullptr ? sprite->texture.id() : core::uuid{};
                    if (!issues) {
                        issues.emplace();
                    }
                    auto &issue = (*issues)[{picture, clock.selected, clock.usingClip, problem}];
                    if (issue.count == 0) {
                        issue.example = entity;
                    }
                    ++issue.count;
                }
            });
          if (!issues) {
              return;
          }
          for (const auto &[key, issue] : *issues) {
              const auto &[pictureId, selected, usingClip, problem] = key;
              const auto *name = sync.world().get<const scene::name>(issue.example);
              const auto *sprite = sync.world().get<const renderer::sprite_component>(issue.example);
              const auto *texture = sprite != nullptr ? sprite->texture.get() : nullptr;
              const auto path = mServices->assetDatabase != nullptr && !pictureId.is_null() ?
                mServices->assetDatabase->asset_path_of(pictureId) : std::optional<std::string>{};
              const auto picture = path ? *path : texture != nullptr && !texture->name().empty() ?
                std::string(texture->name()) : pictureId.is_null() ? "no picture" : pictureId.to_string();
              const auto object = name != nullptr && !name->value.is_null() ?
                name->value.to_string() : std::format("entity {}", issue.example.index);
              const auto choice = selected == 0 ? "Frame 1" : core::string_id::from_hash(selected).to_string();
              CONJURE_LOG_WARN(
                LOG_ENGINE, "Sprite Animation on {} ({} {}), {} '{}' in '{}': {}",
                object, issue.count, issue.count == 1 ? "object" : "objects", usingClip ? "clip" : "frame",
                choice, picture, problem
              );
          }
      }
    );
    sprites.flags = ecs::system_flags::MAIN_THREAD | ecs::system_flags::RUNS_WHILE_PAUSED;
    CONJURE_TRY(scheduler.add_system(std::move(sprites)));
    ecs::system_desc particles = ecs::make_system<
      const renderer::particle_emitter_component,
      const scene::local_transform,
      const renderer::trail_component,
      const scene::interpolated_transform,
      const scene::parent,
      const scene::name,
      const scene::disabled,
      const scene::inactive>(
      core::string_id::intern("engine.particles"),
      ecs::system_phase::FIXED_END,
      [this](ecs::system_context &step) {
          const bool presenting = mServices->renderer != nullptr && !mServices->forcedFixedSteps &&
            mApplication != nullptr && mApplication->current_simulation_mode() == simulation_mode::RUNNING;
          mParticles.step(step, mServices->scenes->active(), presenting);
          mTrails.step(step);
      }
    );
    particles.flags = ecs::system_flags::MAIN_THREAD;
    CONJURE_TRY(scheduler.add_system(std::move(particles)));
    // Like the clocks above: without the engine's world there are no sprays to follow.
    if (mServices->world != nullptr) {
        mParticles.connect(*mServices->world);
    }
    if (mServices->renderer == nullptr) {
        return core::result<void>::success();
    }

    ecs::system_desc sync = ecs::make_system<const renderer::mesh_renderer_component>(
      core::string_id::intern(SYSTEM_SYNC),
      ecs::system_phase::SYNC,
      [this](ecs::system_context &systemContext) {
          this->sync(systemContext);
      }
    );
    sync.flags = ecs::system_flags::MAIN_THREAD | ecs::system_flags::RUNS_WHILE_PAUSED;
    CONJURE_TRY(scheduler.add_system(std::move(sync)));
    CONJURE_TRY(scheduler.add_system(describe_extract()));
    return core::result<void>::success();
}

void renderer_subsystem::begin_frame(engine_context &context) {
    mLastDeltaSeconds = context.time != nullptr ? context.time->deltaTime : 0.0f;
}

void renderer_subsystem::shutdown(engine_context &context) {
    for (const auto observer : mObservers) {
        mServices->world->unobserve(observer);
    }
    mObservers.clear();
    mLines.reset();
    mTrails.reset();
    mVolumeCount = 0;
    mSkylightCount = 0;
    mDayTurns.clear();
    mSkies.clear();
    mWarnedSkies.clear();
    mExtraSun = {};
    mPreviewExtraSun = {};
    mVolumes.clear();
    mVolumeOrder.clear();
    mPlaybacks.entries.clear();
    mSwitch = {};
    context.spritePlaybacks = nullptr;
    if (mServices->world != nullptr) {
        mParticles.disconnect(*mServices->world);
    }
    context.renderer = nullptr;
    context.renderDefaults = nullptr;
    context.debugDraw = nullptr;
    if (mSubscription.is_valid() && mServices->assetManager != nullptr) {
        mServices->assetManager->unsubscribe(mSubscription);
    }
    mSubscription = {};
    mServices->extractTarget = nullptr;
    mApplication = nullptr;
    mSettingsCandidates.clear();
    mSettingsCandidates.shrink_to_fit();
    mAmbiguousLatch = {};
    mOrphanPostProcessLatch = false;
    mPresentCameras = false;
    // A preview submitted in the last frame, and never drawn, still holds meshes of this renderer.
    mServices->previewWorld.reset();
    mServices->debugDraw.reset();
    if (mOffscreenTarget.is_valid() && mServices->renderer != nullptr) {
        mServices->renderer->destroy_render_target(mOffscreenTarget);
    }
    mOffscreenTarget = {};
    mOffscreenSize = math::uvec2(0, 0);
    mOffscreenDebugMode = renderer::view_debug_mode::NONE;
    release_ui_glyph_pages(0);
    mUiGlyphPages.shrink_to_fit();
    mServices->renderer.reset();
    mServices->shaders.reset();
}

bool renderer_subsystem::has_volumes(const ecs::world &world) const noexcept {
    if (mServices != nullptr && mServices->world.get() == &world) {
        return mVolumeCount != 0;
    }
    return world.instance_count(world.registry().id_of<renderer::post_process_volume_component>()) != 0;
}

renderer_subsystem *renderer_subsystem::find(std::span<const std::unique_ptr<engine_subsystem>> subsystems) noexcept {
    for (const std::unique_ptr<engine_subsystem> &subsystem : subsystems) {
        renderer_subsystem *found = dynamic_cast<renderer_subsystem *>(subsystem.get());
        if (found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

std::filesystem::path renderer_subsystem::shader_directory(
  const engine_config &config,
  const std::filesystem::path &engineDirectory
) {
    if (!config.rendering.shaderDirectory.empty()) {
        return config.rendering.shaderDirectory;
    }
    return engineDirectory / "shaders";
}

ecs::system_desc renderer_subsystem::describe_extract() {
    ecs::system_desc extract = ecs::make_system<
      const renderer::mesh_renderer_component,
      const renderer::sprite_component,
      const renderer::sprite_animation_component,
      const renderer::camera_component,
      const renderer::light_component,
      const renderer::environment_component,
      const renderer::render_settings_component,
      const renderer::post_process_component,
      const renderer::post_process_volume_component,
      const renderer::skylight_component,
      const scene::parent,
      const scene::local_transform,
      const scene::name,
      const renderer::particle_emitter_component,
      const renderer::line_component,
      const renderer::trail_component,
      const scene::disabled,
      const scene::inactive,
      const scene::render_world_transform,
      const scene::local_bounds,
      const scene::guid>(
      core::string_id::intern(SYSTEM_EXTRACT),
      ecs::system_phase::EXTRACT,
      [this](ecs::system_context &systemContext) {
          if (mServices->extractTarget != nullptr) {
              auto preview = std::move(mServices->previewWorld);
              if (preview == nullptr) {
                  this->extract(systemContext, *mServices->extractTarget);
                  return;
              }
              // The panel supplied an independent read-only document for this frame. Its entity
              // handles may coincide with the game's. Even the scratch queries belong to this world.
              ecs::command_buffer commands(*preview);
              ecs::system_scratch scratch = {};
              ecs::system_context isolated(
                *preview, systemContext.frame(), 0, preview->bump_version(), commands, nullptr,
                systemContext.desc(), scratch, false, 1024
              );
              auto &target = *mServices->extractTarget;
              this->extract(isolated, target, true);
              if (target.lights.empty()) {
                  renderer::light fill = {};
                  fill.type = renderer::light_type::DIRECTIONAL;
                  fill.direction = glm::normalize(math::vec3(-1.0f, -2.0f, -1.0f));
                  fill.intensity = 3.0f;
                  target.lights.push_back(fill);
                  ++mStats.lights;
              }
          }
      }
    );
    extract.flags = ecs::system_flags::MAIN_THREAD | ecs::system_flags::RUNS_WHILE_PAUSED;
    return extract;
}

bool renderer_subsystem::presents_cameras(const engine_config &config, bool hasSwapchain) noexcept {
    return hasSwapchain && !config.editor;
}

renderer::view_debug_mode renderer_subsystem::to_view_debug_mode(offscreen_debug_view view) noexcept {
    switch (view) {
        case offscreen_debug_view::NONE:
            return renderer::view_debug_mode::NONE;
        case offscreen_debug_view::AMBIENT_OCCLUSION:
            return renderer::view_debug_mode::AMBIENT_OCCLUSION;
    }
    return renderer::view_debug_mode::NONE;
}

bool renderer_subsystem::has_offscreen_target() const noexcept {
    return mOffscreenTarget.is_valid();
}

renderer::gpu_texture_id renderer_subsystem::upload_ui_glyph_page(u16 page, std::span<const u8> pixels) {
    if (mServices->renderer == nullptr || page >= text::GLYPH_POOL_MAX_PAGES * text::GLYPH_POOL_MAX_GROWTH) {
        return renderer::gpu_texture_id();
    }
    const renderer::gpu_texture_id texture = mServices->renderer->upload_glyph_page(
      assets::asset_id(UI_GLYPH_PAGE_ID_HIGH, page),
      text::GLYPH_POOL_PAGE_SIZE,
      text::GLYPH_POOL_PAGE_SIZE,
      std::as_bytes(pixels)
    );
    if (page >= mUiGlyphPages.size()) {
        mUiGlyphPages.resize(usize{page} + 1);
    }
    mUiGlyphPages[page] = texture;
    return texture;
}

void renderer_subsystem::release_ui_glyph_pages(u32 pageCount) {
    while (mUiGlyphPages.size() > pageCount) {
        const renderer::gpu_texture_id page = mUiGlyphPages.back();
        mUiGlyphPages.pop_back();
        if (page.is_valid() && mServices->renderer != nullptr) {
            mServices->renderer->release_texture(page);
        }
    }
}

renderer::gpu_texture_id renderer_subsystem::ui_glyph_page(u16 page) const noexcept {
    return page < mUiGlyphPages.size() ? mUiGlyphPages[page] : renderer::gpu_texture_id();
}

core::result<core::image> renderer_subsystem::read_back_offscreen() {
    if (!mOffscreenTarget.is_valid() || mServices->renderer == nullptr) {
        return core::make_error(
          engine_error::NOT_AVAILABLE,
          "no off-screen target: it needs a headless runtime rendering on a real backend with an off-screen size"
        );
    }
    renderer::renderer &instance = *mServices->renderer;
    const renderer::render_target *target = instance.get_render_target(mOffscreenTarget);
    if (target == nullptr) {
        return core::make_error(engine_error::NOT_AVAILABLE, "the off-screen target no longer exists");
    }
    if (target->frames_rendered() == 0) {
        return core::make_error(
          core::error_code::INVALID_STATE,
          "no frame has drawn into the off-screen target yet"
        );
    }
    return instance.read_back(mOffscreenTarget);
}

std::optional<math::vec4> renderer_subsystem::default_back_buffer_clear(const engine_config &config) noexcept {
    if (!config.editor) {
        return std::nullopt;
    }
    return EDITOR_BACK_BUFFER_CLEAR;
}

void renderer_subsystem::extract(ecs::system_context &context, renderer::render_scene &target, bool preview) {
    using render_transform = scene::render_world_transform;
    using post_process = renderer::post_process_component;
    renderer::renderer &instance = *mServices->renderer;
    mStats.views = 0;
    mStats.meshes = 0;
    mStats.meshesSkipped = 0;
    mStats.lights = 0;
    mStats.sprites = 0;
    mStats.environmentSeen = false;
    mStats.viewsWithSettingsOverride = 0;

    target.frameIndex = context.frame().frameIndex;
    target.deltaSeconds = context.frame().deltaTime;
    extract_scene_settings(context, target);
    // A stand-alone extraction over a different world has no observers attached to it.
    const ecs::world &world = context.world();
    if (has_volumes(world)) {
        extract_volumes(context, target);
    }

    // A second view through a camera can be queued before SYNC for its HUD. Sample its pose alongside the
    // objects it sees, including the interpolation of any ancestor. Keep the submitted lens and framing.
    for (renderer::render_view &view : instance.submitted_views()) {
        const ecs::entity source = ecs::entity::from_u64(view.poseCamera);
        if (source.is_null() || !world.is_alive(source)) {
            continue;
        }
        const auto *camera = world.get<renderer::camera_component>(source);
        const auto *transform = world.get<render_transform>(source);
        if (camera != nullptr && transform != nullptr) {
            const auto posed = renderer::make_camera_view(*camera, transform->matrix);
            view.viewFromWorld = posed.viewFromWorld;
            view.cameraPosition = posed.cameraPosition;
        }
    }

    // Each camera covers the same game picture. Submitting another would paint over the view the Game panel
    // and Camera.Main chose, while the first view would still decide which lights get shadow tiles.
    const ecs::entity chosen = find_main_camera(world);
    const platform::window *window = mServices->window.get();
    const game_screen screen = mApplication != nullptr ? mApplication->current_game_screen()
      : game_screen_of(window, game_picture::over(window, game_picture_size()));
    std::optional<renderer::render_view> mainView = {};
    if (!chosen.is_null()) {
        const bool anyMain = world.get<renderer::camera_component>(chosen)->isMain;
        context.view<const renderer::camera_component, const render_transform, ecs::maybe<const post_process>>()
          .without<scene::disabled>()
          .without<scene::inactive>()
          .for_each([&](
            ecs::entity entity,
            const renderer::camera_component &camera,
            const render_transform &transform,
            const post_process *overrides
          ) {
              // Extraction statistics count all eligible cameras, even without a destination.
              if (anyMain && !camera.isMain) {
                  return;
              }
              ++mStats.views;
              if (overrides != nullptr && (overrides->overridePostProcess || overrides->overrideSsao)) {
                  ++mStats.viewsWithSettingsOverride;
              }
              if (entity == chosen) {
                  mainView = renderer::make_camera_view(camera, transform.matrix, {}, overrides);
                  mainView->exposureCamera = entity.to_u64();
              }
          });
    }
    // Matching a different camera borrows only exposure. Sample both positions after interpolation.
    if (mainView && !target.regions.empty()) {
        for (renderer::render_view &view : instance.submitted_views()) {
            if (!view.matchGameExposure) {
                continue;
            }
            if (has_flag(mainView->flags, renderer::view_flags::NO_POST_PROCESS)) {
                view.flags |= renderer::view_flags::NO_POST_PROCESS;
                continue;
            }
            const auto game = renderer::effective_view_settings(
              target.postProcess, target.ssao, *mainView, target.regions
            );
            // Ignore the earlier whole-group exposure match while looking up the local bloom and white point.
            constexpr auto POST = renderer::view_settings_override_flags::POST_PROCESS;
            view.settingsOverride &= ~POST;
            view.postProcess = renderer::effective_view_settings(
              target.postProcess, target.ssao, view, target.regions
            ).postProcess;
            renderer::match_exposure(view.postProcess, game.postProcess);
            // Both positions have already been sampled. Do not fade local bloom or exposure a second time.
            view.postProcessPriority = std::numeric_limits<i32>::max();
            view.settingsOverride |= POST;
        }
    }
    // The editor submits its own panel views. Debug text still faces the main camera in every mode.
    if (mainView && (mPresentCameras || mOffscreenTarget.is_valid())) {
        if (mServices->debugDraw != nullptr) {
            mainView->flags |= renderer::view_flags::DRAW_DEBUG;
        }
        if (!mPresentCameras) {
            mainView->target = mOffscreenTarget;
            mainView->debugMode = mOffscreenDebugMode;
        }
        if (screen.framed) {
            mainView->viewport = screen.place();
            if (target.views.empty()) {
                mainView->flags |= renderer::view_flags::CLEAR_TARGET;
            }
        }
        target.views.push_back(*mainView);
    }

    // Mesh instances from render_world_transform (R3): one fixed step of visual latency, never simulation truth.
    // Entities that share a mesh or a material in a row reuse the previous lookup instead of taking the resource
    // cache's lock again (the last-asset memo of 17_demo_games.md gap 9); one extract sees no upload or release,
    // so the memo cannot go stale.
    assets::asset_id lastMeshAsset = {};
    renderer::gpu_mesh_id lastMesh = {};
    bool haveMesh = false;
    assets::asset_id lastMaterialAsset = {};
    renderer::gpu_material_id lastMaterial = {};
    bool haveMaterial = false;
    context.view<
        const renderer::mesh_renderer_component,
        const scene::render_world_transform,
        ecs::maybe<const scene::local_bounds>>()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](
        ecs::entity entity,
        const renderer::mesh_renderer_component &meshRenderer,
        const scene::render_world_transform &transform,
        const scene::local_bounds *bounds
      ) {
          const assets::asset_id &meshAsset = meshRenderer.mesh.id();
          if (!haveMesh || meshAsset != lastMeshAsset) {
              lastMesh = instance.find_mesh(meshAsset);
              lastMeshAsset = meshAsset;
              haveMesh = true;
          }
          const renderer::gpu_mesh_id mesh = lastMesh;
          if (!mesh.is_valid()) {
              ++mStats.meshesSkipped;
              return;
          }
          renderer::mesh_instance item = {};
          item.mesh = mesh;
          // An empty slot keeps the null id and draws the default grey material (#261).
          for (u32 slot = 0; slot < renderer::MAX_MATERIAL_SLOTS; ++slot) {
              const assets::asset_id &material = meshRenderer.materials[slot].id();
              if (material.is_null()) {
                  continue;
              }
              if (!haveMaterial || material != lastMaterialAsset) {
                  lastMaterial = renderer_subsystem_slot_material(instance, *mServices->assetManager, material);
                  lastMaterialAsset = material;
                  haveMaterial = true;
              }
              item.materials[slot] = lastMaterial;
          }
          item.worldFromLocal = transform.matrix;
          math::aabb local = {};
          if (bounds != nullptr) {
              local = bounds->box;
          } else if (const renderer::mesh_asset *cpu = meshRenderer.mesh.get(); cpu != nullptr) {
              local = cpu->bounds();
          } else {
              local = math::aabb{math::vec3(-0.5f), math::vec3(0.5f)};
          }
          item.worldBounds = local.transformed(transform.matrix);
          item.entityId = entity.index;
          item.entityGeneration = entity.generation;
          item.layerMask = meshRenderer.layerMask;
          item.castsShadows = meshRenderer.castsShadows;
          item.receivesShadows = meshRenderer.receivesShadows;
          item.colour = meshRenderer.colour;
          target.meshes.push_back(item);
          ++mStats.meshes;
      });

    // The first shadow-casting directional owns the cascades. Insert just the winning sun first.
    const bool hasSky = mServices->world.get() == &world ? mSkylightCount != 0 :
      world.instance_count(world.registry().id_of<renderer::skylight_component>()) != 0;
    if (hasSky || !mSkies.empty()) {
        extract_skylight(context, target);
    }
    ecs::entity extraSun = {};
    // Lights: position and direction in world space, the entity as the stable shadow identity (02 R11).
    context.view<const renderer::light_component, const scene::render_world_transform>()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](ecs::entity entity, const renderer::light_component &light, const render_transform &transform) {
          renderer::light item = light.lightData;
          item.position = math::vec3(transform.matrix[3]);
          item.direction = rotate_direction(transform.matrix, light.lightData.direction);
          if (target.skylight && item.type == renderer::light_type::DIRECTIONAL && extraSun.is_null()) {
              extraSun = entity;
          }
          item.entityId = entity.index;
          target.lights.push_back(item);
          ++mStats.lights;
      });

    // A model can take every other frame. Its light must not rearm the
    // level's warning, even when the two worlds reuse entity handles.
    auto &warnedSun = preview ? mPreviewExtraSun : mExtraSun;
    if (extraSun != warnedSun) {
        warnedSun = extraSun;
        if (!extraSun.is_null()) {
            const auto *name = world.get<const scene::name>(extraSun);
            CONJURE_LOG_WARN(
              LOG_ENGINE, "Skylight and '{}' both light this scene. Disable the extra light for a single sun.",
              name && !name->value.is_null() ? name->value.to_string() : std::format("entity {}", extraSun.index)
            );
        }
    }

    // Sprites.
    context.view<
      const renderer::sprite_component,
      const scene::render_world_transform,
      ecs::maybe<const renderer::sprite_animation_component>
    >()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](
        ecs::entity entity,
        const renderer::sprite_component &sprite,
        const render_transform &transform,
        const renderer::sprite_animation_component *animation
      ) {
          renderer::sprite item = {};
          item.entityId = entity.index;
          item.entityGeneration = entity.generation;
          item.texture = instance.find_texture(sprite.texture.id());
          const u64 hash = sprite.texture.id().hash();
          item.textureKey = renderer::sprite_texture_key(hash);
          item.worldFromLocal = transform.matrix;
          item.uvRect = sprite.uvRect;
          if (animation != nullptr) {
              const auto found = mPlaybacks.entries.find(entity.to_u64());
              // A UI action can install the object or clear its clock after SYNC.
              item.uvRect = !preview && found != mPlaybacks.entries.end() ?
                found->second.uv(sprite) : animation->authored_uv(sprite);
          }
          item.colour = sprite.colour;
          item.size = sprite.size;
          item.space = sprite.space;
          item.layer = sprite.layer;
          item.order = sprite.order;
          target.sprites.push_back(item);
          ++mStats.sprites;
      });

    const auto *time = mApplication != nullptr ? mApplication->context().time : nullptr;
    const bool interpolate = time != nullptr && mServices->scenes != nullptr &&
      mApplication->current_simulation_mode() == simulation_mode::RUNNING &&
      mServices->scenes->transforms().interpolation_enabled(time->fixedStepIndex);
    const f32 lag = interpolate ? (1.0f - time->interpolationAlpha) * time->fixedDeltaTime : 0.0f;
    mLines.extract(context, instance, target, mServices->world.get() == &world);
    if (mServices->world.get() == &world) {
        mTrails.extract(context, instance, target, lag);
    }
    if (!preview) {
        mParticles.extract(world, instance, target, lag);
    }

    // Environment: the first enabled component wins.
    context.view<const renderer::environment_component>()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](ecs::entity, const renderer::environment_component &environment) {
          if (mStats.environmentSeen) {
              return;
          }
          target.environment.environment = instance.find_environment(environment.environment.id());
          target.environment.intensity = environment.intensity;
          target.environment.rotationRadians = environment.rotationRadians;
          mStats.environmentSeen = true;
      });

    if (!preview && mServices->debugDraw != nullptr) {
        const renderer::debug_text_view textView = text_view_of(mainView ? &*mainView : nullptr, screen);
        mServices->debugDraw->append_to(target.debugDraw, textView);
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

namespace {
    // The reflected ranges guide authors. Clamp the extracted copy as well: scripted and loaded
    // values must leave the light list, table coordinates and half-float render targets finite.
    [[nodiscard]] renderer::skylight_component sky_settings(renderer::skylight_component value) noexcept {
        const renderer::skylight_component fallback = {};
        const auto limit = [](f32 input, f32 low, f32 high, f32 initial) {
            return std::isfinite(input) ? std::clamp(input, low, high) : initial;
        };
        const auto colour = [&](math::vec3 input, math::vec3 initial) {
            return math::vec3(
              limit(input.x, 0.0f, 1.0f, initial.x),
              limit(input.y, 0.0f, 1.0f, initial.y),
              limit(input.z, 0.0f, 1.0f, initial.z)
            );
        };
        value.sunSize = limit(value.sunSize, 0.01f, 90.0f, fallback.sunSize);
        value.glow = limit(value.glow, 0.0f, 10.0f, fallback.glow);
        value.dayLength = limit(value.dayLength, 0.1f, 1440.0f, fallback.dayLength);
        value.colour = colour(value.colour, fallback.colour);
        value.strength = limit(value.strength, 0.0f, 100000.0f, fallback.strength);
        value.air = limit(value.air, 0.0f, 16.0f, fallback.air);
        value.haze = limit(value.haze, 0.0f, 16.0f, fallback.haze);
        value.ozone = limit(value.ozone, 0.0f, 16.0f, fallback.ozone);
        value.groundColour = colour(value.groundColour, fallback.groundColour);
        value.horizonOffset = limit(value.horizonOffset, -90.0f, 90.0f, fallback.horizonOffset);
        value.planetRadius = limit(value.planetRadius, 1.0f, 1.0e6f, fallback.planetRadius);
        value.nightColour = colour(value.nightColour, fallback.nightColour);
        value.nightStrength = limit(value.nightStrength, 0.0f, 1000.0f, fallback.nightStrength);
        return value;
    }

    // Follow rotations only. A mirrored or collapsed parent must not flip the sky or
    // change the sun's elevation. A bare renderer entity may have only the extracted pose.
    [[nodiscard]] math::vec3 sun_direction(const ecs::world &world, ecs::entity source) noexcept {
        math::vec3 direction(0.0f, -1.0f, 0.0f);
        auto current = source;
        for (u32 depth = 0; depth < scene::MAX_HIERARCHY_DEPTH && !current.is_null(); ++depth) {
            const auto *local = world.get<const scene::local_transform>(current);
            if (!local) {
                const auto *pose = world.get<const scene::render_world_transform>(source);
                // Apply the same finite direction check to a pose supplied without local transforms.
                direction = -math::transform::from_matrix(pose->matrix).up();
                break;
            }
            direction = local->rotation * direction;
            const auto *link = world.get<const scene::parent>(current);
            current = link ? link->value : ecs::NULL_ENTITY;
        }
        const f32 length = glm::length(direction);
        return length > 1.0e-6f && std::isfinite(length) ? direction / length : math::vec3(0.0f, -1.0f, 0.0f);
    }
}

void renderer_subsystem::extract_skylight(ecs::system_context &context, renderer::render_scene &target) {
    using sky = renderer::skylight_component;
    using pose = scene::render_world_transform;
    mSkies.clear();
    context.view<const sky, const pose, ecs::maybe<const scene::guid>>()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](ecs::entity entity, const sky &, const pose &, const scene::guid *id) {
          mSkies.push_back({entity, id ? id->value : core::uuid{}});
      });
    if (mSkies.empty()) {
        mWarnedSkies.clear();
        return;
    }
    // Prefer stable, saved identities. Unsaved runtime objects follow in entity order.
    std::sort(mSkies.begin(), mSkies.end(), [](const sky_source &a, const sky_source &b) {
        if (a.guid.is_null() != b.guid.is_null()) {
            return !a.guid.is_null();
        }
        return a.guid != b.guid ? a.guid < b.guid : a.entity.index < b.entity.index;
    });
    const auto &world = context.world();
    const auto chosen = mSkies.front().entity;
    if (mSkies.size() == 1) {
        mWarnedSkies.clear();
    } else if (mSkies != mWarnedSkies) {
        const auto label = [&world](ecs::entity entity) {
            const auto *name = world.get<const scene::name>(entity);
            return name && !name->value.is_null() ? std::format("{} ({})", name->value.to_string(), entity.index) :
              std::format("entity {}", entity.index);
        };
        for (usize i = 1; i < mSkies.size(); ++i) {
            CONJURE_LOG_WARN(
              LOG_ENGINE, "Using Skylight '{}'. Ignoring '{}' because only one Skylight can light the scene.",
              label(chosen), label(mSkies[i].entity)
            );
        }
        mWarnedSkies = mSkies;
    }
    const auto settings = sky_settings(*world.get<const sky>(chosen));
    target.skylight = settings;
    renderer::light sun = {};
    sun.type = renderer::light_type::DIRECTIONAL;
    sun.direction = sun_direction(world, chosen);
    sun.entityId = chosen.index;
    sun.castsShadows = settings.shadows;
    sun.sourceRadius = math::radians(settings.sunSize * 0.5f);
    const f32 elevation = std::asin(std::clamp(-sun.direction.y, -1.0f, 1.0f));
    const f32 altitude = elevation - math::radians(settings.horizonOffset);
    sun.colour = renderer::skylight_sun_colour(settings, altitude);
    sun.intensity = settings.strength * glm::smoothstep(-sun.sourceRadius, sun.sourceRadius, altitude);
    target.lights.push_back(sun);
    ++mStats.lights;
}

void renderer_subsystem::extract_volumes(ecs::system_context &context, renderer::render_scene &target) {
    using volume = renderer::post_process_volume_component;
    using pose = scene::render_world_transform;
    context.view<const volume, const pose, ecs::maybe<const scene::guid>>()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](ecs::entity entity, const volume &local, const pose &transform, const scene::guid *id) {
          mVolumes.push_back({&local, &transform.matrix, id != nullptr ? id->value : core::uuid{}, entity});
      });
    // The strongest wins last, including the same GUID and entity tie-break as scene settings.
    // Recheck the previous permutation in linear time. Moving a volume never requires sorting.
    if (mVolumeOrder.size() != mVolumes.size()) {
        mVolumeOrder.resize(mVolumes.size());
        std::iota(mVolumeOrder.begin(), mVolumeOrder.end(), usize{0});
    }
    const auto before = [this](usize left, usize right) {
        return volume_precedes(mVolumes[left], mVolumes[right]);
    };
    if (!std::is_sorted(mVolumeOrder.begin(), mVolumeOrder.end(), before)) {
        std::sort(mVolumeOrder.begin(), mVolumeOrder.end(), before);
    }
    for (const auto index : mVolumeOrder) {
        const auto &item = mVolumes[index];
        if (const auto region = renderer::make_post_process_region(*item.component, *item.pose)) {
            target.regions.push_back(*region);
        }
    }
    mVolumes.clear();
}

void renderer_subsystem::extract_scene_settings(ecs::system_context &context, renderer::render_scene &target) {
    // Scene layer (render-settings design 2.2): every enabled render_settings component is a candidate, and per
    // group the highest priority among those that override it replaces the project defaults.
    std::vector<renderer::scene_settings_candidate> &candidates = mSettingsCandidates;
    candidates.clear();
    context.view<const renderer::render_settings_component, ecs::maybe<const scene::guid>>()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](ecs::entity entity, const renderer::render_settings_component &settings, const scene::guid *id) {
          renderer::scene_settings_candidate candidate = {};
          candidate.component = &settings;
          candidate.guid = id != nullptr ? id->value : core::uuid{};
          candidate.entityIndex = entity.index;
          candidates.push_back(candidate);
      });
    mStats.settingsCandidates = static_cast<u32>(candidates.size());

    const renderer::scene_settings_choice choice = renderer::choose_scene_settings(candidates);
    warn_ambiguous_groups(choice);
    const renderer::resolved_render_settings resolved =
      renderer::resolve_scene_settings(mDefaults.get(), candidates, choice);
    target.postProcess = resolved.settings.postProcess;
    target.shadows = resolved.settings.shadows;
    target.ssao = resolved.settings.ssao;
    target.antiAliasing = resolved.settings.antiAliasing;
    // The pointers lead into chunk storage, which the next frame's structural changes may move.
    candidates.clear();

    // Camera layer: a post_process component is read only on a camera's entity; anywhere else it does nothing.
    u32 orphans = 0;
    context.view<const renderer::post_process_component>()
      .without<renderer::camera_component>()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](ecs::entity, const renderer::post_process_component &) {
          ++orphans;
      });
    mStats.orphanPostProcess = orphans;
    const bool orphaned = orphans > 0;
    if (orphaned && !mOrphanPostProcessLatch) {
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "renderer: {} post_process component(s) on entities without a camera component are ignored; a "
          "post_process component overrides the settings of its own entity's camera only",
          orphans
        );
    }
    mOrphanPostProcessLatch = orphaned;
}

void renderer_subsystem::warn_ambiguous_groups(const renderer::scene_settings_choice &choice) {
    for (usize group = 0; group < renderer::SETTINGS_GROUP_COUNT; ++group) {
        const bool ambiguous = choice.ambiguous[group];
        if (ambiguous && !mAmbiguousLatch[group]) {
            const u32 winner = choice.winner[group];
            // The winner is named because the tie-break is not always the guid order: candidates without a scene
            // guid come after those with one, by entity index (renderer::choose_scene_settings).
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "renderer: render_settings components tie at priority {} for the {} group ({}); {} wins (the lowest "
              "guid, entities without a guid after, by index), give one of them a higher priority",
              mSettingsCandidates[winner].component->priority,
              renderer::to_string(static_cast<renderer::render_settings_group>(group)),
              tied_candidates(mSettingsCandidates, group, winner),
              candidate_name(mSettingsCandidates[winner])
            );
        }
        mAmbiguousLatch[group] = ambiguous;
    }
}

void renderer_subsystem::handle_asset_event(const assets::asset_event &event) {
    renderer::renderer &instance = *mServices->renderer;
    assets::asset_manager &assets = *mServices->assetManager;

    const bool isMaterial = event.type == assets::asset_type_traits<renderer::material_asset>::id();
    if (isMaterial && event.kind == assets::asset_event_kind::FAILED) {
        // One WARN each time a material fails to load (a retry that fails again warns again): the asset manager
        // has logged why; this names what the game shows for it (#261).
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "renderer: material {} failed to load; the mesh renderers that use it draw the magenta fallback",
          event.id
        );
        return;
    }
    const bool upload =
      event.kind == assets::asset_event_kind::LOADED || event.kind == assets::asset_event_kind::RELOADED;
    const bool release = event.kind == assets::asset_event_kind::UNLOADED;
    if (!upload && !release) {
        return;
    }

    if (event.type == assets::asset_type_traits<renderer::mesh_asset>::id()) {
        if (upload) {
            if (const renderer::mesh_asset *mesh = assets.bind<renderer::mesh_asset>(event.id).get(); mesh != nullptr) {
                CONJURE_UNUSED(instance.upload_mesh(event.id, *mesh));
                ++mStats.uploads;
            }
        } else if (const renderer::gpu_mesh_id id = instance.find_mesh(event.id); id.is_valid()) {
            instance.release_mesh(id);
            ++mStats.releases;
        }
    } else if (event.type == assets::asset_type_traits<renderer::texture_asset>::id()) {
        if (upload) {
            if (const renderer::texture_asset *texture = assets.bind<renderer::texture_asset>(event.id).get();
                texture != nullptr) {
                CONJURE_UNUSED(instance.upload_texture(event.id, *texture));
                ++mStats.uploads;
            }
        } else if (const renderer::gpu_texture_id id = instance.find_texture(event.id); id.is_valid()) {
            instance.release_texture(id);
            ++mStats.releases;
        }
    } else if (isMaterial) {
        if (upload) {
            if (const renderer::material_asset *material = assets.bind<renderer::material_asset>(event.id).get();
                material != nullptr) {
                CONJURE_UNUSED(instance.upload_material(event.id, *material));
                ++mStats.uploads;
            }
        } else if (const renderer::gpu_material_id id = instance.find_material(event.id); id.is_valid()) {
            instance.release_material(id);
            ++mStats.releases;
        }
    } else if (event.type == assets::asset_type_traits<renderer::environment_asset>::id()) {
        if (upload) {
            const renderer::environment_asset *environment = assets.bind<renderer::environment_asset>(event.id).get();
            if (environment != nullptr) {
                CONJURE_UNUSED(instance.upload_environment(event.id, *environment));
                ++mStats.uploads;
            }
        } else if (const renderer::gpu_environment_id id = instance.find_environment(event.id); id.is_valid()) {
            instance.release_environment(id);
            ++mStats.releases;
        }
    }
}

void renderer_subsystem::sync(ecs::system_context &context) {
    CONJURE_UNUSED(context);
    if (mServices->debugDraw != nullptr) {
        mServices->debugDraw->tick(mLastDeltaSeconds);
    }
}


/*===========================================================================*/
/*===========================================================================*/
// render_extract_runner

render_extract_runner::render_extract_runner(engine_context &context, renderer_subsystem &subsystem) :
    mWorld(context.world),
    mSubsystem(&subsystem),
    mDesc(subsystem.describe_extract()),
    mCommands(*context.world) {
    mDesc.resolveAccess(*context.components, mDesc.reads, mDesc.writes);
}

render_extract_runner::~render_extract_runner() {}

void render_extract_runner::run(renderer::render_scene &target) {
    ++mFrame.frameIndex;
    const u64 runVersion = mWorld->bump_version();
    // No job system and no chunk parallelism: engine.render_extract is a MAIN_THREAD system.
    ecs::system_context context(
      *mWorld,
      mFrame,
      mSinceVersion,
      runVersion,
      mCommands,
      nullptr,
      mDesc,
      mScratch,
      false,
      1024
    );
    target.clear();
    mSubsystem->extract(context, target);
    mSinceVersion = runVersion;
}

#endif
