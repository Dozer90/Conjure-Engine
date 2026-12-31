#pragma once

#include "conjure/renderer/camera.h"
#include "conjure/renderer/debug_draw.h"
#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/light.h"
#include "conjure/renderer/limits.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/sprite_batch.h"
#include "conjure/renderer/ui_draw_list.h"

#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/image.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

// The extraction contract (docs/design/02_renderer.md 2.3, R4, R8): the engine's EXTRACT systems
// fill a render_scene, the renderer renders it. The renderer owns a render_scene_pair; begin_extract
// clears and returns the write slot, end_extract swaps, render_frame renders the read slot. The pair
// is not internally synchronised: the engine loop guarantees extraction of frame N and rendering of
// frame N-1 never touch the same slot (asserted by owner thread in Debug).

namespace conjure::renderer {

    /// <summary>Position in metres and progress along a path, from zero to one.</summary>
    struct ribbon_point {
        math::vec3 position = math::vec3(0.0f);
        f32 progress = 0.0f;

        [[nodiscard]] bool operator==(const ribbon_point &other) const noexcept = default;
    };

    /// <summary>A strip over a range in render_scene::ribbonPoints, expanded for each camera.</summary>
    struct ribbon {
        gpu_texture_id texture = {};
        math::vec4 startColour = math::vec4(1.0f);
        math::vec4 endColour = math::vec4(1.0f);
        f32 startWidth = 0.0f;
        f32 endWidth = 0.0f;
        i16 layer = 0;
        i16 order = 0;
        bool flat = false;
        bool roundStart = false;
        bool roundEnd = false;
        bool closed = false;
        u32 first = 0;
        u32 count = 0;

        [[nodiscard]] bool operator==(const ribbon &other) const noexcept = default;
    };

    /// <summary>
    /// A world-space centre and full width. Each camera builds its own billboard and alpha order.
    /// </summary>
    struct particle {
        math::vec3 position = math::vec3(0.0f);
        f32 size = 0.0f;
        math::vec4 colour = math::vec4(1.0f);
        gpu_texture_id texture = {};
        u32 textureKey = 0;
        bool additive = true;

        [[nodiscard]] bool operator==(const particle &other) const noexcept = default;
    };

    /// <summary>Conservative world bounds covering the particles from the previous end up to this end.</summary>
    struct particle_group {
        math::aabb bounds = {};
        u32 end = 0;
    };

    struct mesh_instance {
        gpu_mesh_id mesh = {};
        std::array<gpu_material_id, MAX_MATERIAL_SLOTS> materials = {};
        math::mat4 worldFromLocal = math::mat4(1.0f);
        math::aabb worldBounds = {};                    // computed by extraction from the mesh bounds
        u32 entityId = 0;                               // debug visualisation and blended depth ties
        u32 layerMask = 1;
        bool castsShadows = true;
        bool receivesShadows = true;
        u32 entityGeneration = 0;                       // distinguishes a replacement in the same entity slot
        math::vec4 colour = math::vec4(1.0f);
    };

    enum class view_flags : u8 {
        NONE = 0,
        DRAW_DEBUG = 1 << 0,
        NO_POST_PROCESS = 1 << 1,
        SKIP_SHADOWS = 1 << 2,
        // Local-light (atlas) shadows use only casters on this view's layerMask, as its cascades do, instead of
        // the union of the masks of the shadowing views that are not isolated; this view's mask stays out of that
        // union. Each change of caster set along the view order re-renders the atlas once. SKIP_SHADOWS wins.
        ISOLATED_SHADOWS = 1 << 3,
        // The view's final image keeps the coverage the HDR frame carries as its alpha (0 where nothing drew, 1 under
        // a solid surface or the sky) and render_view::background is not composited: for a picture shown over a
        // backdrop of its own (the editor's Scene panel, whose themed backdrop and grid show where the scene drew
        // nothing). Every other view's image is opaque.
        KEEP_COVERAGE_ALPHA = 1 << 4,
        // The pixels of the target outside this view's viewport are cleared to opaque black, whatever they held,
        // before the view is drawn: the bars around a framed picture. For the first view into a target; it clears
        // what an earlier view of the frame drew. Nothing to do for a view that fills its target.
        CLEAR_TARGET = 1 << 5,
        // Submit before the game's UI update in SYNC to preview the HUD on another display-referred target.
        // The engine lays out the current game screens for this viewport without changing the player's surface.
        GAME_UI = 1 << 6,
        // Keep the Skylight for lighting and reflections, leaving the backdrop clear for the 2D Scene grid.
        HIDE_SKYLIGHT_BACKGROUND = 1 << 7
    };
    CONJURE_ENUM_FLAGS(view_flags);

    /// <summary>
    /// A debug visualisation that replaces a view's output. A property of the view only (editor views,
    /// screenshots and tests), never stored in a scene or project.
    /// </summary>
    enum class view_debug_mode : u8 {
        NONE = 0,
        AMBIENT_OCCLUSION                               // the SSAO term as grey, white = unoccluded
    };

    /// <summary>
    /// One entity in a view's silhouette mask. Give the members of a hierarchy the same nonzero group
    /// (numbered consecutively from one) to outline its union. An entity slot reused since selection
    /// has a different generation and does not join the group.
    /// </summary>
    struct outline_member {
        u32 entityId = 0;
        u32 group = 0;
        u32 entityGeneration = 0;

        [[nodiscard]] bool operator==(const outline_member &other) const noexcept = default;
    };

    /// <summary>
    /// World-space bounds of a Post Process Volume. A positive radius
    /// denotes a sphere, otherwise halfSize gives the box extents along the three rotated axes.
    /// </summary>
    struct post_process_shape {
        math::vec3 centre = math::vec3(0.0f);
        math::mat3 worldToBox = math::mat3(1.0f);
        math::vec3 halfSize = math::vec3(0.0f);
        f32 radius = 0.0f;
        f32 fadeDistance = 0.0f;

        [[nodiscard]] bool operator==(const post_process_shape &other) const noexcept = default;
    };

    /// <summary>
    /// Blend strength at a world point, including the rounded transition along box edges.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 region_weight(const post_process_shape &region, const math::vec3 &point) noexcept;

    /// <summary>
    /// An optional selection overlay for an individual view. Members are unique and ordered by entityId.
    /// Colour is straight-alpha display sRGB and width is measured in pixels of the view's target.
    /// </summary>
    struct selection_outline {
        std::vector<outline_member> members = {};
        core::rgba8 colour = {};
        f32 width = 2.0f;
        std::vector<post_process_shape> volumes = {};
        // Tint a volume around the camera too: a flat view looks at the scene from outside, wherever its camera stands.
        bool tintFromInside = false;
    };

    struct render_view {
        camera cameraData = {};
        math::mat4 viewFromWorld = math::mat4(1.0f);
        // Where viewFromWorld looks from. A perspective view's far limit is a distance from here.
        math::vec3 cameraPosition = math::vec3(0.0f);
        // Pixels inside the target; empty = whole target. The view renders at this size and is then placed in the
        // target: it shows what it shows alone in a target of that size, and pixels outside it are left alone unless
        // view_flags::CLEAR_TARGET says otherwise.
        math::urect viewport = {};
        render_target_id target = {};                   // invalid = swapchain
        view_flags flags = view_flags::NONE;
        u32 layerMask = 0xFFFFFFFFu;
        // The groups of the two members below that replace the scene's for this view
        // (effective_view_settings); a group not named here is ignored.
        view_settings_override_flags settingsOverride = view_settings_override_flags::NONE;
        // Not NONE: the renderer also draws the view without shadows and leaves it out of the shadow atlas
        // casters, as SKIP_SHADOWS does (whatever ISOLATED_SHADOWS says).
        view_debug_mode debugMode = view_debug_mode::NONE;
        i32 postProcessPriority = 0;                    // independent of the priority that selects this camera
        post_process_settings postProcess = {};
        ssao_settings ssao = {};
        // What the view's final image shows where nothing drew (no geometry, sprite or debug line and no sky):
        // a display colour, sRGB-encoded 8 bits per channel like a UI colour, so a value taken from the editor's
        // theme reads back as the same bytes from an sRGB target. Its alpha is not used: the image is opaque.
        // The tonemap pass composites it over the tonemapped picture by the coverage the HDR frame carries
        // (its alpha: 0 where nothing drew, 1 under a solid surface or the sky), as
        // final = tonemapped + linear(background) * (1 - coverage), after exposure, bloom and the tonemap curve,
        // so it is never exposed, bloomed or tonemapped itself. It is converted to linear because the pass
        // writes linear values that the RGBA8_SRGB image encodes; an RGBA8_UNORM target stores display values
        // (its blit encodes sRGB in the shader, code sweep F400 option B), so the background reads back as the
        // same bytes there too. A scene with an environment covers it with the sky, and the ambient-occlusion
        // debug mode with its white. Opaque black, the default, leaves the image exactly as it is without a
        // background. Ignored with view_flags::KEEP_COVERAGE_ALPHA, whose image is transparent where nothing drew.
        core::rgba8 background = {};
        // Kept alive through extraction and rendering. Null or empty submits no mask or edge pass.
        std::shared_ptr<const selection_outline> outline = {};
        // A Scene preview replaces this view's particles only, leaving Game and other cameras untouched.
        std::shared_ptr<const std::vector<particle>> particlePreview = {};
        math::aabb particlePreviewBounds = {};
        // For a view submitted before transforms run, the engine can take the pose from a scene camera
        // at extraction (packed entity index and generation). Zero or a gone camera keeps the supplied pose.
        u64 poseCamera = 0;
        // The lit Scene panel may borrow the game's exposure at its camera, keeping its own bloom and AO.
        bool matchGameExposure = false;
        // Stable camera identity for adaptation, paired with target. The engine uses the packed entity,
        // including its generation. Zero uses poseCamera or, for a free camera, the destination alone.
        u64 exposureCamera = 0;
    };

    /// <summary>
    /// The post-process and SSAO groups one view renders with.
    /// </summary>
    struct view_render_settings {
        post_process_settings postProcess = {};
        ssao_settings ssao = {};

        [[nodiscard]] bool operator==(const view_render_settings &other) const noexcept = default;
    };

    /// <summary>
    /// A placed volume with the enabled settings shared by all views of one extracted scene.
    /// </summary>
    struct post_process_region : post_process_shape {
        i32 priority = 0;
        std::optional<f32> manualEv100 = std::nullopt;
        std::optional<f32> exposureCompensation = std::nullopt;
        std::optional<f32> adaptationSpeedUp = std::nullopt;
        std::optional<f32> adaptationSpeedDown = std::nullopt;
        std::optional<f32> minEv100 = std::nullopt;
        std::optional<f32> maxEv100 = std::nullopt;
        std::optional<f32> bloomIntensity = std::nullopt;
        std::optional<f32> reinhardWhitePoint = std::nullopt;
        std::optional<f32> ssaoRadius = std::nullopt;
        std::optional<f32> ssaoIntensity = std::nullopt;
        std::optional<f32> ssaoThickness = std::nullopt;
        std::optional<exposure_mode> exposure = std::nullopt;
        std::optional<tonemap_operator> tonemap = std::nullopt;
        std::optional<agx_look> agxLook = std::nullopt;
        std::optional<bool> bloomEnabled = std::nullopt;
        std::optional<bool> ssaoEnabled = std::nullopt;

        /// <summary>
        /// Visit exactly the fields sampled by the renderer at a positive region weight. Each callback gets
        /// the volume field name, destination member, target value and effective strength (one for a switch).
        /// </summary>
        template <typename Visitor>
        void visit_settings(f32 weight, Visitor visit) const {
            const auto number = [&](std::string_view name, auto member, const std::optional<f32> &target) {
                if (target) {
                    visit(name, member, *target, weight);
                }
            };
            number("manualEv100", &post_process_settings::manualEv100, manualEv100);
            number("exposureCompensation", &post_process_settings::exposureCompensation, exposureCompensation);
            number("adaptationSpeedUp", &post_process_settings::adaptationSpeedUp, adaptationSpeedUp);
            number("adaptationSpeedDown", &post_process_settings::adaptationSpeedDown, adaptationSpeedDown);
            number("minEv100", &post_process_settings::minEv100, minEv100);
            number("maxEv100", &post_process_settings::maxEv100, maxEv100);
            number("bloomIntensity", &post_process_settings::bloomIntensity, bloomIntensity);
            number("reinhardWhitePoint", &post_process_settings::reinhardWhitePoint, reinhardWhitePoint);
            number("ssaoRadius", &ssao_settings::radius, ssaoRadius);
            number("ssaoIntensity", &ssao_settings::intensity, ssaoIntensity);
            number("ssaoThickness", &ssao_settings::thickness, ssaoThickness);
            if (weight >= 0.5f) {
                const auto choice = [&](std::string_view name, auto member, const auto &target) {
                    if (target) {
                        visit(name, member, *target, 1.0f);
                    }
                };
                choice("exposure", &post_process_settings::exposure, exposure);
                choice("tonemap", &post_process_settings::tonemap, tonemap);
                choice("agxLook", &post_process_settings::agxLook, agxLook);
                choice("bloomEnabled", &post_process_settings::bloomEnabled, bloomEnabled);
                choice("ssaoEnabled", &ssao_settings::enabled, ssaoEnabled);
            }
        }
    };

    /// <summary>
    /// The camera's slot among regions in ascending priority order. All equal priorities go before it.
    /// </summary>
    [[nodiscard]] CONJURE_API usize camera_layer_index(
      std::span<const post_process_region> regions,
      i32 priority
    ) noexcept;

    /// <summary>
    /// Copies only the exposure controls, leaving the destination's bloom and tone mapping intact.
    /// </summary>
    CONJURE_API void match_exposure(post_process_settings &destination, const post_process_settings &source) noexcept;

    /// <summary>
    /// Blend the regions in ascending priority order at the view position. At postProcessPriority,
    /// replace each group named in settingsOverride by the view's own unsanitised group, winning ties.
    /// Turning post-processing off (view_flags::NO_POST_PROCESS) and debugMode are not applied
    /// here: the result is the configured values.
    /// </summary>
    [[nodiscard]] CONJURE_API view_render_settings effective_view_settings(
      const post_process_settings &scenePostProcess,
      const ssao_settings &sceneSsao,
      const render_view &view,
      std::span<const post_process_region> regions = {}
    ) noexcept;

    struct CONJURE_API render_scene {
        u64 frameIndex = 0;
        f32 deltaSeconds = 0.0f;
        std::vector<render_view> views = {};
        std::vector<mesh_instance> meshes = {};
        std::vector<light> lights = {};
        std::vector<sprite> sprites = {};
        std::vector<ribbon> ribbons = {};
        std::vector<ribbon_point> ribbonPoints = {};
        std::vector<particle> particles = {};
        std::vector<particle_group> particleGroups = {};
        environment_settings environment = {};
        /// <summary>
        /// One sky shared by every view. Its sun is first in lights, ahead of ordinary directionals.
        /// </summary>
        std::optional<skylight_component> skylight = std::nullopt;
        // The scene-wide post-process, shadow, SSAO and anti-aliasing groups, shared by every view
        // (engine.render_extract writes them every frame: project.json rendering.defaults with each group that a
        // render_settings component overrides replaced by that group's winner, renderer::resolve_scene_settings; a
        // hand-built scene sets them). A view's settingsOverride groups replace postProcess and ssao for that view;
        // antiAliasing has no view layer, and renderer::set_anti_aliasing overrides it until
        // renderer::clear_anti_aliasing_override. The renderer clamps them into their ranges (sanitise) on its own
        // copy, so values out of range render clamped and never abort a frame.
        post_process_settings postProcess = {};
        shadow_settings shadows = {};
        ssao_settings ssao = {};
        anti_aliasing_settings antiAliasing = {};
        // Low priority first. Ties end with the lowest scene GUID, then the lowest entity index.
        std::vector<post_process_region> regions = {};
        debug_draw_buffer debugDraw = {};
        // The game UI's draw lists (docs/design/19_ui_system.md 13.2), drawn by ui_pass after the blit of the last
        // view of the frame into each list's target, or after the clear of the UI-only view a game-picture list's
        // target gets (ui_draw_list::gamePicture). Every element made so far is kept, so its arrays keep their
        // capacity from frame to frame: the first uiListCount are this frame's, the rest wait cleared for a later
        // one. Fill them through add_ui_list and read them through ui_lists.
        std::vector<ui_draw_list> uiLists = {};
        u32 uiListCount = 0;

        /// <summary>
        /// Resizes the mesh array once and returns the whole span so jobs can fill disjoint ranges.
        /// Every element is default-initialised.
        /// </summary>
        [[nodiscard]] std::span<mesh_instance> allocate_meshes(u32 count);

        /// <summary>
        /// The next UI list of this frame, empty and for the swapchain: a kept element of uiLists when one is
        /// left (its arrays keep their capacity), otherwise a new one. uiListCount counts it.
        /// </summary>
        [[nodiscard]] ui_draw_list &add_ui_list();

        /// <summary>
        /// This frame's UI lists: the first uiListCount elements of uiLists, in the order they were added.
        /// </summary>
        [[nodiscard]] std::span<const ui_draw_list> ui_lists() const noexcept;

        /// <summary>
        /// Clears every array but keeps capacity so steady-state frames do not allocate. Settings
        /// return to their defaults. The UI lists are not destroyed: uiListCount returns to 0 and each kept
        /// list is cleared (ui_draw_list::clear), so its own arrays keep their capacity too.
        /// </summary>
        void clear() noexcept;
    };

    /// <summary>
    /// Two scenes: one being written by extraction, one being read by the renderer.
    /// </summary>
    class CONJURE_API render_scene_pair {
        private:
            std::array<render_scene, 2> mScenes = {};
            u32 mWriteIndex = 0;
            bool mExtracting = false;
            std::thread::id mOwner = {};

        public:
            render_scene_pair();
            ~render_scene_pair();

            render_scene_pair(const render_scene_pair &) = delete;
            render_scene_pair &operator=(const render_scene_pair &) = delete;

        public:
            /// <summary>
            /// Clears the write slot and returns it. Asserts when extraction is already open.
            /// </summary>
            [[nodiscard]] render_scene &begin_extract();

            /// <summary>
            /// Swaps the slots; what was written becomes read(). Asserts without a matching
            /// begin_extract.
            /// </summary>
            void end_extract();

            /// <summary>
            /// The slot the renderer reads. Stable between end_extract calls.
            /// </summary>
            [[nodiscard]] const render_scene &read() const noexcept;

            /// <summary>
            /// The slot extraction writes (valid between begin_extract and end_extract).
            /// </summary>
            [[nodiscard]] render_scene &write() noexcept;

            [[nodiscard]] bool is_extracting() const noexcept {
                return mExtracting;
            }

            /// <summary>
            /// Index of the write slot (0 or 1); flips on every end_extract.
            /// </summary>
            [[nodiscard]] u32 write_index() const noexcept {
                return mWriteIndex;
            }
    };
}
