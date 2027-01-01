#pragma once

#include "engine/engine_services.h"

#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_subsystem.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "engine/subsystems/line_system.h"
#include "engine/subsystems/particle_system.h"
#include "engine/subsystems/trail_system.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/image.h"
#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/observer.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_settings.h"

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// Startup step 13 (docs/design/06_engine_loop.md 3.4, 09 R7/R8/R10 and section 3): the project's rendering
// defaults (project.json "rendering.defaults", read before anything else and published as
// engine_context::renderDefaults, also when rendering is disabled), the renderer over the device, swapchain and
// shader library (RENDERER_INIT_FAILED), renderer::register_asset_types, the renderer component types registered
// into the ECS (even when rendering is disabled, so scenes with cameras still load) and the asset event
// subscription that drives upload_* (LOADED / RELOADED) and release_* (UNLOADED), and the debug drawer, published
// as engine_context::debugDraw (not in Distribution builds; cleared at shutdown).
// Owns the systems the renderer cannot own because it has no ecs dependency:
//   engine.render_bounds (SYNC, MAIN_THREAD | RUNS_WHILE_PAUSED), added with or without a renderer (the bounds come
//     from the mesh asset, not the GPU): gives each entity whose mesh renderer's mesh is loaded with valid bounds
//     local_bounds equal to them, removes local_bounds while the mesh has none, and removes only the bounds it
//     wrote once the mesh renderer is gone;
// and, only when a renderer exists:
//   engine.render_sync (SYNC, MAIN_THREAD | RUNS_WHILE_PAUSED): ticks the timed debug draw;
//   engine.render_extract (EXTRACT, MAIN_THREAD | RUNS_WHILE_PAUSED): main camera (with its post_process
//     overrides) -> game view, the project defaults with the per-group winners of the render_settings components ->
//     the scene's settings groups, mesh renderers -> instances (render_world_transform, R3), lights, sprites,
//     the environment and the debug draw buffer (debug text expanded against the main camera's view: the height
//     of the game's screen, 720 pixels while that is 0, and its monitor's UI scale) into the write render_scene the
//     frame loop obtained from begin_extract().
// The renderer is created with the anti-aliasing group of the project defaults (renderer_desc::antiAliasing), so the
// pipelines of its MSAA sample count exist from the first frame. From then on the extraction hands it the group as it
// does the others (render_scene::antiAliasing: the project defaults, live through renderDefaults, or a
// render_settings component's override of the group), and renderer::set_anti_aliasing, from a script among others,
// overrides that until renderer::clear_anti_aliasing_override.
// The editor (engine_config::editor) owns its window: no scene camera is presented to the swapchain, where its
// picture would sit behind the panels (04_editor.md 3.10), and the back buffer is cleared every frame
// (04_editor.md 3.14, code sweep F374). The runtime presents its main camera and clears any bars around the picture.
// A headless runtime on a real device with rendering.offscreenWidth x offscreenHeight (W5-GOLDEN-NIGHTLY-B) owns an
// off-screen target instead: created after the renderer (colour in the swapchain's RGBA8_UNORM, so the scene goes
// through the same tonemap and blit as on a window, with depth; a side above the device's maxTextureDimension2d or a
// refusal by the renderer fails startup with RENDERER_INIT_FAILED), its main camera draws into it with the configured
// debug view, read_back_offscreen reads it (application::read_back_offscreen) and shutdown destroys it before the
// renderer. Without a swapchain and without a target the cameras are counted and drawn nowhere.

namespace conjure::engine {

    class application;

    struct render_extract_stats {
        u32 views = 0;              // eligible main cameras, or all eligible cameras if none are marked main
        u32 meshes = 0;
        u32 meshesSkipped = 0;      // mesh renderer without a GPU mesh (asset not loaded yet)
        u32 lights = 0;
        u32 sprites = 0;
        bool environmentSeen = false;
        u32 settingsCandidates = 0;         // enabled render_settings components, whether they override a group or not
        u32 viewsWithSettingsOverride = 0;  // counted cameras whose post_process overrides a group
        u32 orphanPostProcess = 0;          // enabled post_process components on entities without a camera
        u32 uploads = 0;            // asset events turned into upload_* calls so far
        u32 releases = 0;           // asset events turned into release_* calls so far
    };

    class renderer_subsystem final : public engine_subsystem {
        public:
            static constexpr std::string_view SYSTEM_SYNC = "engine.render_sync";
            static constexpr std::string_view SYSTEM_EXTRACT = "engine.render_extract";

            // ImGui's dark window background, display-referred: the editor's back buffer until its theme sets
            // the panel colour through renderer::set_back_buffer_clear.
            static constexpr math::vec4 EDITOR_BACK_BUFFER_CLEAR = math::vec4(0.06f, 0.06f, 0.06f, 1.0f);

        private:
            engine_services *mServices = nullptr;
            const application *mApplication = nullptr;      // whose game screen sizes debug text; set with the systems
            assets::asset_subscription mSubscription = {};
            struct clock_transfer {
                ecs::entity target = {};
                ecs::component_id column = {};
                u64 version = 0;
                renderer::sprite_playback clock = {};
            };
            renderer::sprite_playbacks mPlaybacks = {};
            std::vector<ecs::observer_id> mObservers = {};
            u32 mVolumeCount = 0;                  // switched on, including under inactive parents
            u32 mSkylightCount = 0;
            // The transform is authoritative. Retain only the fraction a single cannot represent
            // between turns of a running clock. A new entity generation always starts fresh.
            struct day_turn {
                glm::dquat precise = glm::dquat(1.0, 0.0, 0.0, 0.0);
                math::quat written = math::quat(0.0f, 0.0f, 0.0f, 0.0f);
                bool active = false;
            };
            core::flat_hash_map<ecs::entity, day_turn> mDayTurns = {};
            struct sky_source {
                ecs::entity entity = {};
                core::uuid guid = {};

                [[nodiscard]] bool operator==(const sky_source &) const noexcept = default;
            };
            std::vector<sky_source> mSkies = {};
            std::vector<sky_source> mWarnedSkies = {};
            ecs::entity mExtraSun = {};
            ecs::entity mPreviewExtraSun = {};
            clock_transfer mSwitch = {};
            render_extract_stats mStats = {};
            particle_system mParticles = {};
            line_system mLines = {};
            trail_system mTrails = {};
            renderer::render_defaults mDefaults = {};       // project.json "rendering.defaults" (renderDefaults)
            // Emptied after every extraction so it never holds a component pointer across frames.
            std::vector<renderer::scene_settings_candidate> mSettingsCandidates = {};
            struct volume_candidate {
                const renderer::post_process_volume_component *component = nullptr;
                const math::mat4 *pose = nullptr;
                core::uuid guid = {};
                ecs::entity entity = {};
            };
            std::vector<volume_candidate> mVolumes = {};
            std::vector<usize> mVolumeOrder = {};    // permutation only, never a pointer into the world
            // Per settings group: two or more candidates tied at the top priority in the last extraction.
            std::array<bool, renderer::SETTINGS_GROUP_COUNT> mAmbiguousLatch = {};
            bool mOrphanPostProcessLatch = false;           // the last extraction saw a post_process without a camera
            f32 mLastDeltaSeconds = 0.0f;
            bool mPresentCameras = false;                   // presents_cameras() at startup
            renderer::render_target_id mOffscreenTarget = {};   // the headless runtime's target; invalid = none
            math::uvec2 mOffscreenSize = math::uvec2(0, 0);
            renderer::view_debug_mode mOffscreenDebugMode = renderer::view_debug_mode::NONE;
            std::vector<renderer::gpu_texture_id> mUiGlyphPages = {};    // by glyph pool page

        public:
            explicit renderer_subsystem(engine_services &services);
            ~renderer_subsystem() override;

        public:
            [[nodiscard]] std::string_view name() const noexcept override;
            [[nodiscard]] core::result<void> startup(engine_context &context) override;
            [[nodiscard]] core::result<void> register_systems(
              ecs::scheduler &scheduler,
              engine_context &context
            ) override;
            void begin_frame(engine_context &context) override;
            void shutdown(engine_context &context) override;

            /// <summary>Replace a live line without writing script points into its scene.</summary>
            [[nodiscard]] core::result<void> set_line_points(ecs::entity owner, std::span<const math::vec3> points) {
                return mLines.set_points(*mServices->world, owner, points);
            }

            /// <summary>Start the next trail at the object's new position.</summary>
            [[nodiscard]] core::result<void> clear_trail(ecs::entity owner) {
                return mTrails.clear(*mServices->world, owner);
            }

            /// <summary>Keep the old stroke fading when a script stops emission between samples.</summary>
            void stop_trail_emission(ecs::entity owner) {
                mTrails.stop_emitting(owner);
            }

            /// <summary>Queue the game's explicit burst without editing the emitter component.</summary>
            [[nodiscard]] core::result<void> emit_particles(ecs::entity owner, u32 count, bool running) {
                return mParticles.request(mServices->scenes->active(), owner, count, running);
            }

            /// <summary>
            /// Counters of the last extraction and of the asset events handled so far.
            /// </summary>
            [[nodiscard]] const render_extract_stats &stats() const noexcept {
                return mStats;
            }

            /// <summary>Can a volume affect this world's cameras? Includes volumes under inactive parents.</summary>
            [[nodiscard]] bool has_volumes(const ecs::world &world) const noexcept;

            /// <summary>
            /// The renderer subsystem among an application's subsystems (application::subsystems()), or nullptr
            /// when there is none.
            /// </summary>
            [[nodiscard]] static renderer_subsystem *find(
              std::span<const std::unique_ptr<engine_subsystem>> subsystems
            ) noexcept;

            /// <summary>
            /// Where the shader index is read from: rendering.shaderDirectory, else &lt;engine&gt;/shaders.
            /// </summary>
            [[nodiscard]] static std::filesystem::path shader_directory(
              const engine_config &config,
              const std::filesystem::path &engineDirectory
            );

            /// <summary>
            /// The description of engine.render_extract: the components it reads (resolved against a registry
            /// through resolveAccess) and a run that extracts into the frame loop's write scene. Public so
            /// render_extract_runner can run extract() outside the scheduler with the same access.
            /// </summary>
            [[nodiscard]] ecs::system_desc describe_extract();

            /// <summary>
            /// True when the extraction submits the main camera's view to the swapchain. A swapchain exists
            /// and the engine is not the editor. The editor's panels cover its window, so a camera drawn there would
            /// only show through gaps; the editor draws the scene into render targets of its own
            /// (renderer::submit_view). The off-screen target of a headless runtime is not the swapchain and does not
            /// count here (has_offscreen_target).
            /// </summary>
            [[nodiscard]] static bool presents_cameras(const engine_config &config, bool hasSwapchain) noexcept;

            /// <summary>
            /// The renderer's view debug mode an engine off-screen debug view stands for (offscreen_debug_view lives
            /// in engine_config.h, which names no renderer type).
            /// </summary>
            [[nodiscard]] static renderer::view_debug_mode to_view_debug_mode(offscreen_debug_view view) noexcept;

            /// <summary>
            /// True between a startup that created the headless runtime's off-screen target
            /// (rendering.offscreenWidth x offscreenHeight) and shutdown.
            /// </summary>
            [[nodiscard]] bool has_offscreen_target() const noexcept;

            /// <summary>
            /// The render target that holds the game's whole picture when no host shows it elsewhere: the headless
            /// runtime's off-screen target, which the game UI draws onto (docs/design/19_ui_system.md 6.5). Invalid,
            /// the window's swapchain, when there is none (has_offscreen_target).
            /// </summary>
            [[nodiscard]] renderer::render_target_id game_picture_target() const noexcept {
                return mOffscreenTarget;
            }

            /// <summary>
            /// The size of game_picture_target() in pixels (rendering.offscreenWidth x offscreenHeight); 0 x 0 when
            /// there is no off-screen target.
            /// </summary>
            [[nodiscard]] math::uvec2 game_picture_size() const noexcept {
                return mOffscreenTarget.is_valid() ? mOffscreenSize : math::uvec2(0, 0);
            }

            /// <summary>
            /// Uploads one page of the game UI's DYNAMIC glyph pool (docs/design/19_ui_system.md 13.2): 'pixels' is
            /// the whole GLYPH_POOL_PAGE_SIZE square R8 page, rows top to bottom. The page keeps its texture across
            /// uploads, so a draw command names it by ui_glyph_page(page). An invalid id without a renderer or for a
            /// page no pool has, from GLYPH_POOL_MAX_PAGES times GLYPH_POOL_MAX_GROWTH on. Main thread.
            /// </summary>
            renderer::gpu_texture_id upload_ui_glyph_page(u16 page, std::span<const u8> pixels);

            /// <summary>
            /// Releases the textures of the pages from number 'pageCount' on, which the pool gave back. A page that
            /// opens again is uploaded to a new one. Main thread.
            /// </summary>
            void release_ui_glyph_pages(u32 pageCount);

            /// <summary>
            /// The texture of a glyph pool page upload_ui_glyph_page uploaded, or an invalid id.
            /// </summary>
            [[nodiscard]] renderer::gpu_texture_id ui_glyph_page(u16 page) const noexcept;

            /// <summary>
            /// Reads the off-screen target back as an RGBA8 image of the configured size (waits for the GPU; main
            /// thread): what the latest frame that drew into it left there, a frame that drew a camera view or the
            /// game UI with no camera (the renderer's UI-only view); a frame with neither leaves the target as it
            /// was. engine_error::NOT_AVAILABLE when startup created no target (no renderer, the editor, not
            /// headless, a 0 x 0 size; engine_config::validate also refuses a size on the null device) or the
            /// renderer no longer holds it, core INVALID_STATE while no frame has drawn into it yet; otherwise what
            /// renderer::read_back returns, its errors included.
            /// </summary>
            [[nodiscard]] core::result<core::image> read_back_offscreen();

            /// <summary>
            /// The back-buffer clear the renderer starts with: EDITOR_BACK_BUFFER_CLEAR for the editor, nothing
            /// for the runtime, whose main camera covers the window.
            /// </summary>
            [[nodiscard]] static std::optional<math::vec4> default_back_buffer_clear(
              const engine_config &config
            ) noexcept;

            /// <summary>
            /// Fills a render_scene from the world (the body of engine.render_extract), public so tests can run
            /// it against a scene of their own: the view of the main camera with its post_process
            /// override groups; the scene's post-process, shadow, SSAO and anti-aliasing groups, which are the
            /// project defaults with each group that a render_settings component overrides replaced by that group's
            /// winner (renderer::choose_scene_settings); the instances, lights, sprites, environment and debug draw.
            /// Every eligible camera counts in stats().views. Only the main view goes to the swapchain when
            /// presents_cameras held at startup, else into the off-screen target with its debug mode when there is
            /// one (the whole target as its viewport), else nowhere. Debug text faces the main camera, sized against
            /// the off-screen target's height when there is one and the window's otherwise. Logs one WARN per group
            /// when two or more candidates start to tie at its top priority, and one when post_process components on
            /// entities without a camera start to be seen; each WARN comes again only after an extraction without its
            /// condition. Needs the renderer (register_systems adds the system only then); a steady state allocates
            /// nothing.
            /// </summary>
            void extract(ecs::system_context &context, renderer::render_scene &target, bool preview = false);

        private:
            void extract_scene_settings(ecs::system_context &context, renderer::render_scene &target);
            void extract_skylight(ecs::system_context &context, renderer::render_scene &target);
            void extract_volumes(ecs::system_context &context, renderer::render_scene &target);
            void warn_ambiguous_groups(const renderer::scene_settings_choice &choice);
            void handle_asset_event(const assets::asset_event &event);
            void sync(ecs::system_context &context);
    };

    /// <summary>
    /// Runs the body of engine.render_extract outside the scheduler, into a render_scene of the caller's, through a
    /// system_context with the access the system declares (describe_extract, resolved against the context's
    /// component registry), so the views extract() opens are validated as the scheduler's would be. For tests and
    /// benchmarks: a renderer without a swapchain never hands back the scene the frame loop extracts. The scratch,
    /// the command buffer and the frame counter are kept across runs, so a steady state allocates nothing. The
    /// context's world and registry and the subsystem must outlive the runner: application::shutdown() destroys
    /// them, so a runner goes out of scope before its application shuts down.
    /// </summary>
    class render_extract_runner {
        private:
            ecs::world *mWorld = nullptr;
            renderer_subsystem *mSubsystem = nullptr;
            ecs::system_desc mDesc = {};
            ecs::system_scratch mScratch = {};
            ecs::command_buffer mCommands;      // bound to the world by the constructor: it has no default
            ecs::frame_info mFrame = {};
            u64 mSinceVersion = 0;

        public:
            render_extract_runner(engine_context &context, renderer_subsystem &subsystem);
            ~render_extract_runner();

            render_extract_runner(const render_extract_runner &) = delete;
            render_extract_runner &operator=(const render_extract_runner &) = delete;
            render_extract_runner(render_extract_runner &&) = delete;
            render_extract_runner &operator=(render_extract_runner &&) = delete;

        public:
            /// <summary>
            /// Clears 'target' (keeping its capacity), advances the frame index and the world version, and
            /// extracts the world into it.
            /// </summary>
            void run(renderer::render_scene &target);
    };
}

#endif
