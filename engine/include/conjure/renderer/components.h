#pragma once

#include "conjure/renderer/camera.h"
#include "conjure/renderer/environment_asset.h"
#include "conjure/renderer/light.h"
#include "conjure/renderer/limits.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/sprite_batch.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/core/api.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/math.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/reflect/type_registry.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

// Component data for the ECS (docs/design/02_renderer.md 4.2, R7). Plain reflected structs; this module
// never includes ecs. The engine's renderer_subsystem registers the mesh renderer, sprite, camera, light,
// environment, render_settings, post_process, sprite_animation, particle_emitter, post_process_volume, line, trail, and
// skylight.
// It maps the first five onto the render_scene structs, resolving asset references through renderer::find_*,
// and resolves scene settings, local volumes, and camera overrides through the pure functions below.

namespace conjure::renderer {

    struct mesh_renderer_component {
        assets::asset_ref<mesh_asset> mesh = {};
        std::array<assets::asset_ref<material_asset>, MAX_MATERIAL_SLOTS> materials = {};
        u32 layerMask = 1;
        bool castsShadows = true;
        bool receivesShadows = true;
        math::vec4 colour = math::vec4(1.0f);   // linear RGBA multiplier for every slot on this object

        [[nodiscard]] bool operator==(const mesh_renderer_component &other) const noexcept = default;
    };

    struct sprite_component {
        assets::asset_ref<texture_asset> texture = {};
        math::vec4 uvRect = math::vec4(0.0f, 0.0f, 1.0f, 1.0f);
        math::vec4 colour = math::vec4(1.0f);
        math::vec2 size = math::vec2(1.0f);
        sprite_space space = sprite_space::WORLD;
        i16 layer = 0;
        i16 order = 0;

        [[nodiscard]] bool operator==(const sprite_component &other) const noexcept = default;
    };

    struct camera_component {
        camera cameraData = {};
        u32 layerMask = 0xFFFFFFFFu;
        i32 priority = 0;
        bool isMain = true;
        bool postProcess = true;

        [[nodiscard]] bool operator==(const camera_component &other) const noexcept = default;
    };

    struct light_component {
        light lightData = {};

        [[nodiscard]] bool operator==(const light_component &other) const noexcept = default;
    };

    struct environment_component {
        assets::asset_ref<environment_asset> environment = {};
        f32 intensity = 1.0f;
        f32 rotationRadians = 0.0f;

        [[nodiscard]] bool operator==(const environment_component &other) const noexcept = default;
    };

    /// <summary>
    /// The scene layer of the rendering settings, for any entity (100 bytes). Each override flag makes this
    /// component a candidate for that whole group, all three anti-aliasing fields included under the one
    /// overrideAntiAliasing; per group, the highest priority among the candidates wins (choose_scene_settings). A
    /// component with no flag set takes part in no group. The anti-aliasing group's winner renders every view
    /// (render_scene::antiAliasing) unless renderer::set_anti_aliasing holds an override (render_settings.h).
    /// </summary>
    struct render_settings_component {
        i32 priority = 0;                               // per group; a tie goes to the lowest scene guid, entities
                                                        // without one after (choose_scene_settings)
        bool overridePostProcess = false;
        bool overrideShadows = false;
        bool overrideSsao = false;
        bool overrideAntiAliasing = false;              // offset 7, the last byte before the groups
        post_process_settings postProcess = {};
        shadow_settings shadows = {};
        ssao_settings ssao = {};
        anti_aliasing_settings antiAliasing = {};

        [[nodiscard]] bool operator==(const render_settings_component &other) const noexcept = default;
    };

    /// <summary>
    /// The camera layer of the rendering settings, for the entity of a camera_component (60 bytes). Each
    /// override replaces a group after volumes of equal priority and before volumes of higher priority.
    /// This priority does not choose which camera renders.
    /// Shadows are shared by every view and are not overridable here.
    /// </summary>
    struct post_process_component {
        bool overridePostProcess = false;
        bool overrideSsao = false;                      // bytes 2 and 3 are padding
        i32 priority = 0;
        post_process_settings postProcess = {};
        ssao_settings ssao = {};

        [[nodiscard]] bool operator==(const post_process_component &other) const noexcept = default;
    };

    /// <summary>
    /// The boundary where a volume reaches full strength, centred on its entity.
    /// </summary>
    enum class volume_shape : u8 {
        BOX,
        SPHERE
    };

    /// <summary>
    /// Local changes to the picture, sampled at the camera. Only checked fields contribute.
    /// Numbers fade continuously. Modes, looks and on/off controls switch at half weight.
    /// Larger priorities blend later. The camera's own group overrides win ties.
    /// Dimensions are local metres. The transition outside the boundary is in world metres.
    /// </summary>
    struct post_process_volume_component {
        volume_shape shape = volume_shape::BOX;
        math::vec3 size = math::vec3(2.0f);
        f32 radius = 1.0f;
        math::vec3 offset = math::vec3(0.0f);
        i32 priority = 0;
        f32 fadeDistance = 1.0f;
        bool overrideManualEv100 = false;
        f32 manualEv100 = post_process_settings{}.manualEv100;
        bool overrideExposureCompensation = false;
        f32 exposureCompensation = post_process_settings{}.exposureCompensation;
        bool overrideAdaptationSpeedUp = false;
        f32 adaptationSpeedUp = post_process_settings{}.adaptationSpeedUp;
        bool overrideAdaptationSpeedDown = false;
        f32 adaptationSpeedDown = post_process_settings{}.adaptationSpeedDown;
        bool overrideMinEv100 = false;
        f32 minEv100 = post_process_settings{}.minEv100;
        bool overrideMaxEv100 = false;
        f32 maxEv100 = post_process_settings{}.maxEv100;
        bool overrideBloomIntensity = false;
        f32 bloomIntensity = post_process_settings{}.bloomIntensity;
        bool overrideReinhardWhitePoint = false;
        f32 reinhardWhitePoint = post_process_settings{}.reinhardWhitePoint;
        bool overrideSsaoRadius = false;
        f32 ssaoRadius = ssao_settings{}.radius;
        bool overrideSsaoIntensity = false;
        f32 ssaoIntensity = ssao_settings{}.intensity;
        bool overrideSsaoThickness = false;
        f32 ssaoThickness = ssao_settings{}.thickness;
        bool overrideExposure = false;
        exposure_mode exposure = post_process_settings{}.exposure;
        bool overrideTonemap = false;
        tonemap_operator tonemap = post_process_settings{}.tonemap;
        bool overrideAgxLook = false;
        agx_look agxLook = post_process_settings{}.agxLook;
        bool overrideBloomEnabled = false;
        bool bloomEnabled = post_process_settings{}.bloomEnabled;
        bool overrideSsaoEnabled = false;
        bool ssaoEnabled = ssao_settings{}.enabled;

        [[nodiscard]] bool operator==(const post_process_volume_component &other) const noexcept = default;
    };

    /// <summary>
    /// Places the shape independently of its settings, so a volume can be edited before its first override.
    /// </summary>
    [[nodiscard]] CONJURE_API post_process_shape make_post_process_shape(
      const post_process_volume_component &volume,
      const math::transform &pose
    ) noexcept;

    /// <summary>
    /// Converts the enabled values and interpolated pose once for all views. A collapsed or empty
    /// volume has no region.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<post_process_region> make_post_process_region(
      const post_process_volume_component &volume,
      const math::mat4 &world
    ) noexcept;

    /// <summary>
    /// A named pose or clip from the Sprite's own sheet. Contains only the four authored fields.
    /// </summary>
    struct CONJURE_API sprite_animation_component {
        core::string_id frame = {};
        core::string_id clip = {};
        f32 speed = 1.0f;
        bool loop = true;

        /// <summary>
        /// First cell of the authored clip, or the named still, before the first sync.
        /// </summary>
        [[nodiscard]] math::vec4 authored_uv(const sprite_component &sprite) const noexcept;

        [[nodiscard]] bool operator==(const sprite_animation_component &other) const noexcept = default;
    };

    /// <summary>
    /// Runtime clock owned by one world and entity. Never part of an authored value or entity archive.
    /// No pointer into the picture survives a publication.
    /// </summary>
    struct CONJURE_API sprite_playback {
        u64 authored = 0;
        u64 requested = 0;
        u64 selected = 0;
        u64 textureKey = 0;
        f64 cursor = 0.0;
        u32 version = 0;
        u32 index = 0;
        u32 first = 0;
        u32 last = 0;
        bool playing = false;
        bool stopped = false;
        bool usingClip = false;
        bool restartRequested = false;
        // The pose at the last sync. Play and Stop may change the pending request (even clear index)
        // between two script callbacks, but cannot change the picture those callbacks see.
        u32 fps = 0;
        u64 lastSync = 0;
        u64 runStart = 0;
        u64 entries = 0;
        u64 enteredThisSync = 0;
        core::string_id shownName = {};

        /// <summary>
        /// Empty on success. An invalid request leaves the previous choice alone.
        /// </summary>
        [[nodiscard]] std::string_view play(
          const sprite_animation_component &data, const sprite_component &sprite, core::string_id name, bool restart
        ) noexcept;

        /// <summary>
        /// Returns to the authored frame at the next sync.
        /// </summary>
        void stop(const sprite_animation_component &data) noexcept;

        /// <summary>
        /// Includes clips awaiting their first sync or texture.
        /// </summary>
        [[nodiscard]] bool is_playing(const sprite_animation_component &data) const noexcept;

        /// <summary>
        /// Resolves changes and advances by simulated seconds. A diagnostic is returned once per invalid choice.
        /// Pass the world's sync number, or zero for an independent clock that counts its own syncs.
        /// </summary>
        [[nodiscard]] std::string_view advance(
          const sprite_animation_component &data, const sprite_component *sprite, f32 delta, u64 syncNumber = 0
        ) noexcept;

        /// <summary>
        /// Seconds into the shown clip, including a fractional pose. A finished clip holds its full duration.
        /// </summary>
        [[nodiscard]] f64 position() const noexcept;

        /// <summary>
        /// Gets the current pose for drawing, or the Sprite's original UVs when the sheet is unavailable.
        /// </summary>
        [[nodiscard]] math::vec4 uv(const sprite_component &sprite) const noexcept;
    };

    /// <summary>
    /// One entry per animated object, keyed by the complete entity handle. Main thread only.
    /// </summary>
    struct sprite_playbacks {
        core::flat_hash_map<u64, sprite_playback> entries = {};
        u64 syncNumber = 0;
    };

    static_assert(std::is_trivially_copyable_v<sprite_animation_component>);
    static_assert(sizeof(sprite_animation_component) == 24);

    /// <summary>
    /// Settings for a spray of camera-facing particles. Only these settings travel with a scene or prefab.
    /// </summary>
    struct particle_emitter_component {
        assets::asset_ref<texture_asset> texture = {};
        math::vec4 startColour = math::vec4(1.0f);
        math::vec4 endColour = math::vec4(1.0f, 1.0f, 1.0f, 0.0f);
        math::vec3 gravity = math::vec3(0.0f, -3.0f, 0.0f);
        f32 rate = 20.0f;
        u32 burstCount = 0;
        f32 burstInterval = 0.0f;
        f32 lifetime = 1.0f;
        f32 lifetimeVariation = 0.25f;
        f32 speed = 2.0f;
        f32 speedVariation = 0.25f;
        f32 spreadRadians = 0.5235988f;
        f32 startSize = 0.15f;
        f32 endSize = 0.0f;
        u32 seed = 1;
        u32 maxParticles = 256;
        bool additive = true;

        [[nodiscard]] bool operator==(const particle_emitter_component &other) const noexcept = default;
    };

    inline constexpr u32 SAVED_LINE_POINTS = 64;
    inline constexpr u32 MAX_LINE_POINTS = 1024;

    /// <summary>Local points kept in the scene. A script can temporarily replace the whole path.</summary>
    struct line_component {
        assets::asset_ref<material_asset> material = {};
        math::vec4 startColour = math::vec4(1.0f);
        math::vec4 endColour = math::vec4(1.0f);
        f32 startWidth = 0.05f;
        f32 endWidth = 0.05f;
        i16 layer = 0;
        i16 order = 0;
        bool flat = false;
        bool roundStart = false;
        bool roundEnd = false;
        bool closed = false;
        u32 pointCount = 2;
        std::array<math::vec3, SAVED_LINE_POINTS> points = {math::vec3(0.0f), math::vec3(1.0f, 0.0f, 0.0f)};

        [[nodiscard]] bool operator==(const line_component &other) const noexcept = default;
    };
    static_assert(std::is_trivially_copyable_v<line_component>);

    /// <summary>Authored trail settings. History belongs to the running world.</summary>
    struct trail_component {
        assets::asset_ref<material_asset> material = {};
        math::vec4 startColour = math::vec4(1.0f);
        math::vec4 endColour = math::vec4(1.0f, 1.0f, 1.0f, 0.0f);
        f32 startWidth = 0.05f;
        f32 endWidth = 0.0f;
        i16 layer = 0;
        i16 order = 0;
        bool flat = false;
        bool roundStart = false;
        bool roundEnd = false;
        bool emitting = true;
        f32 lifetime = 1.0f;
        f32 minDistance = 0.05f;

        [[nodiscard]] bool operator==(const trail_component &other) const noexcept = default;
    };
    static_assert(std::is_trivially_copyable_v<trail_component>);

    static_assert(std::is_trivially_copyable_v<mesh_renderer_component>, "components are memcpy relocated");
    static_assert(std::is_trivially_copyable_v<sprite_component>, "components are memcpy relocated");
    static_assert(std::is_trivially_copyable_v<camera_component>, "components are memcpy relocated");
    static_assert(std::is_trivially_copyable_v<skylight_component>, "components are memcpy relocated");
    static_assert(std::is_trivially_copyable_v<light_component>, "components are memcpy relocated");
    static_assert(std::is_trivially_copyable_v<environment_component>, "components are memcpy relocated");
    static_assert(std::is_trivially_copyable_v<render_settings_component>, "components are memcpy relocated");
    static_assert(std::is_trivially_copyable_v<post_process_component>, "components are memcpy relocated");
    static_assert(std::is_trivially_copyable_v<particle_emitter_component>, "components are memcpy relocated");
    static_assert(std::is_trivially_copyable_v<post_process_volume_component>, "components are memcpy relocated");

    inline constexpr std::string_view MESH_RENDERER_COMPONENT_TYPE_NAME = "conjure.renderer.mesh_renderer";
    inline constexpr std::string_view SPRITE_COMPONENT_TYPE_NAME = "conjure.renderer.sprite";
    inline constexpr std::string_view CAMERA_COMPONENT_TYPE_NAME = "conjure.renderer.camera";
    inline constexpr std::string_view SKYLIGHT_COMPONENT_TYPE_NAME = "conjure.renderer.skylight";
    inline constexpr std::string_view LIGHT_COMPONENT_TYPE_NAME = "conjure.renderer.light";
    inline constexpr std::string_view ENVIRONMENT_COMPONENT_TYPE_NAME = "conjure.renderer.environment";
    inline constexpr std::string_view RENDER_SETTINGS_COMPONENT_TYPE_NAME = "conjure.renderer.render_settings";
    inline constexpr std::string_view POST_PROCESS_COMPONENT_TYPE_NAME = "conjure.renderer.post_process";
    inline constexpr std::string_view SPRITE_ANIMATION_COMPONENT_TYPE_NAME = "conjure.renderer.sprite_animation";
    inline constexpr std::string_view PARTICLE_EMITTER_COMPONENT_TYPE_NAME = "conjure.renderer.particle_emitter";
    inline constexpr std::string_view POST_PROCESS_VOLUME_TYPE_NAME = "conjure.renderer.post_process_volume";

    /// <summary>
    /// The layer a resolved group came from.
    /// </summary>
    enum class render_settings_source : u8 {
        PROJECT = 0,
        SCENE = 1,
        CAMERA = 2,
        VOLUME = 3
    };

    inline constexpr u32 NO_SETTINGS_CANDIDATE = 0xFFFFFFFFu;
    inline constexpr usize SETTINGS_GROUP_COUNT = static_cast<usize>(render_settings_group::COUNT);
    // A new group needs one more NO_SETTINGS_CANDIDATE in scene_settings_choice::winner and
    // resolved_render_settings::sceneWinner: an element left out would start as 0, a valid candidate index.
    static_assert(SETTINGS_GROUP_COUNT == 4, "add a NO_SETTINGS_CANDIDATE initialiser for the new settings group");

    /// <summary>
    /// One entity carrying a render_settings_component, as the caller gathered it. The caller leaves out
    /// disabled and inactive entities.
    /// </summary>
    struct scene_settings_candidate {
        const render_settings_component *component = nullptr;   // a null component takes part in no group
        core::uuid guid = {};                           // the entity's scene guid; null = it has none
        u32 entityIndex = 0;
    };

    /// <summary>
    /// The winner of every group, indexed by render_settings_group.
    /// </summary>
    struct scene_settings_choice {
        std::array<u32, SETTINGS_GROUP_COUNT> winner = {
          NO_SETTINGS_CANDIDATE,
          NO_SETTINGS_CANDIDATE,
          NO_SETTINGS_CANDIDATE,
          NO_SETTINGS_CANDIDATE
        };
        std::array<bool, SETTINGS_GROUP_COUNT> ambiguous = {};   // two or more candidates share the top priority
    };

    /// <summary>
    /// Rendering settings with where each group came from, indexed by render_settings_group.
    /// </summary>
    struct resolved_render_settings {
        render_settings settings = {};                  // the configured values, also under postProcessDisabled
        std::array<render_settings_source, SETTINGS_GROUP_COUNT> source = {};   // PROJECT by default
        // The scene layer's winner and ambiguity per group, also for a group the camera replaced.
        std::array<u32, SETTINGS_GROUP_COUNT> sceneWinner = {
          NO_SETTINGS_CANDIDATE,
          NO_SETTINGS_CANDIDATE,
          NO_SETTINGS_CANDIDATE,
          NO_SETTINGS_CANDIDATE
        };
        std::array<bool, SETTINGS_GROUP_COUNT> ambiguous = {};
        // camera_component::postProcess is false: settings.postProcess and settings.ssao are what is configured,
        // but the view renders without post-processing and SSAO.
        bool postProcessDisabled = false;
        i32 postProcessPriority = 0;                    // where to insert any camera groups among local volumes
    };

    /// <summary>
    /// The scene winner rule, in one pass over the candidates for every group: per group only the candidates
    /// whose override flag for it is set compete, the highest priority wins, a tie goes to the lowest guid, with
    /// candidates without a guid after every candidate that has one, and then to the lowest entity index. A
    /// group is ambiguous when two or more of its candidates share its top priority. A group without
    /// candidates has no winner (NO_SETTINGS_CANDIDATE). Winners are indices into 'candidates'.
    /// </summary>
    [[nodiscard]] CONJURE_API scene_settings_choice choose_scene_settings(
      std::span<const scene_settings_candidate> candidates
    ) noexcept;

    /// <summary>
    /// The project defaults with each group that has a winner replaced by the winner's group (source SCENE),
    /// with the winners and the ambiguity copied from 'choice'. A winner that is not a candidate with a
    /// component asserts and the group keeps the project's values. The values are not sanitised.
    /// </summary>
    [[nodiscard]] CONJURE_API resolved_render_settings resolve_scene_settings(
      const render_settings &projectDefaults,
      std::span<const scene_settings_candidate> candidates,
      const scene_settings_choice &choice
    ) noexcept;

    /// <summary>
    /// The scene resolution with the camera's override groups applied (source CAMERA; 'overrides' may be null)
    /// and postProcessDisabled set when the camera turns post-processing off. The settings stay the configured
    /// values in that case, so a script can edit the look it would get. The shadows and anti-aliasing groups have
    /// no camera layer and stay the scene's (a camera without post-processing still renders with MSAA, never with
    /// FXAA). sceneWinner and ambiguous stay the scene layer's.
    /// </summary>
    [[nodiscard]] CONJURE_API resolved_render_settings resolve_camera_settings(
      const resolved_render_settings &scene,
      const camera_component &camera,
      const post_process_component *overrides
    ) noexcept;

    /// <summary>
    /// The view a camera component at a world matrix renders: the view matrix is the rigid inverse of
    /// the matrix (its scale is dropped, so a scaled parent does not warp the projection), with the
    /// camera's position, camera data and layer mask, NO_POST_PROCESS unless postProcess, into 'target'
    /// (invalid = the swapchain). With 'overrides' (the camera entity's post_process_component), each group
    /// whose override flag is set is copied into the view and named in settingsOverride; the other groups keep
    /// their defaults and are not named. The engine's extraction builds the scene cameras' views with it and
    /// the editor's screenshots through a scene camera do too.
    /// </summary>
    [[nodiscard]] CONJURE_API render_view make_camera_view(
      const camera_component &camera,
      const math::mat4 &worldFromCamera,
      render_target_id target = {},
      const post_process_component *overrides = nullptr
    ) noexcept;

    /// <summary>
    /// Registers the enums, the nested camera, light and settings structs (the four groups, and render_settings as
    /// conjure.renderer.render_settings_data) and the eight components with a reflection registry, nested
    /// types first. Registering twice is harmless (ALREADY_EXISTS is skipped); any other registry error is
    /// returned.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> register_components(core::reflect::type_registry &registry);
}

CONJURE_REFLECT_ENUM(conjure::renderer::projection_type, "conjure.renderer.projection_type", PERSPECTIVE, ORTHOGRAPHIC);
CONJURE_REFLECT_ENUM(conjure::renderer::light_type, "conjure.renderer.light_type", DIRECTIONAL, POINT, SPOT);
CONJURE_REFLECT_ENUM(conjure::renderer::light_attenuation, "conjure.renderer.light_attenuation", NATURAL, SMOOTH);
CONJURE_REFLECT_ENUM(conjure::renderer::sprite_space, "conjure.renderer.sprite_space", WORLD, SCREEN);
CONJURE_REFLECT_STRUCT(conjure::renderer::camera, "conjure.renderer.camera_data",
    CONJURE_FIELD(projection),
    CONJURE_FIELD(verticalFovRadians, .min = 0.01, .max = 3.1, .unit = conjure::core::reflect::field_unit::RADIANS),
    CONJURE_FIELD(orthographicHeight, .min = 0.001), CONJURE_FIELD(nearPlane, .min = 0.0001),
    CONJURE_FIELD(farPlane, .min = 0.001));
CONJURE_REFLECT_STRUCT(conjure::renderer::light, "conjure.renderer.light_data",
    CONJURE_FIELD(type), CONJURE_FIELD(position), CONJURE_FIELD(direction), CONJURE_FIELD(colour),
    CONJURE_FIELD(intensity, .min = 0.0), CONJURE_FIELD(range, .min = 0.0), CONJURE_FIELD(innerRange, .min = 0.0),
    CONJURE_FIELD(attenuation), CONJURE_FIELD(falloff, .min = 0.1, .max = 8.0),
    CONJURE_FIELD(innerConeRadians, .min = 0.0, .max = 1.5708, .unit = conjure::core::reflect::field_unit::RADIANS),
    CONJURE_FIELD(outerConeRadians, .min = 0.0, .max = 1.5708, .unit = conjure::core::reflect::field_unit::RADIANS),
    CONJURE_FIELD(sourceRadius, .min = 0.0), CONJURE_FIELD(castsShadows), CONJURE_FIELD(filter),
    CONJURE_FIELD(shadowResolution, .min = 256.0, .max = 1024.0));
CONJURE_REFLECT_STRUCT(conjure::renderer::mesh_renderer_component, "conjure.renderer.mesh_renderer",
    CONJURE_FIELD(mesh), CONJURE_FIELD(materials), CONJURE_FIELD(layerMask), CONJURE_FIELD(castsShadows),
    CONJURE_FIELD(receivesShadows), CONJURE_FIELD(colour));
CONJURE_REFLECT_STRUCT(conjure::renderer::sprite_component, "conjure.renderer.sprite",
    CONJURE_FIELD(texture), CONJURE_FIELD(uvRect), CONJURE_FIELD(colour), CONJURE_FIELD(size), CONJURE_FIELD(space),
    CONJURE_FIELD(layer), CONJURE_FIELD(order));
CONJURE_REFLECT_STRUCT(conjure::renderer::camera_component, "conjure.renderer.camera",
    CONJURE_FIELD(cameraData), CONJURE_FIELD(layerMask), CONJURE_FIELD(priority), CONJURE_FIELD(isMain),
    CONJURE_FIELD(postProcess));
CONJURE_REFLECT_STRUCT(conjure::renderer::light_component, "conjure.renderer.light", CONJURE_FIELD(lightData));
CONJURE_REFLECT_STRUCT(conjure::renderer::skylight_component, "conjure.renderer.skylight",
    CONJURE_FIELD(sunSize, .min = 0.01, .max = 90.0, .unit = conjure::core::reflect::field_unit::DEGREES),
    CONJURE_FIELD(glow, .min = 0.0, .max = 10.0),
    CONJURE_FIELD(colour),
    CONJURE_FIELD(strength, .min = 0.0),
    CONJURE_FIELD(shadows),
    CONJURE_FIELD(air, .min = 0.0),
    CONJURE_FIELD(haze, .min = 0.0),
    CONJURE_FIELD(ozone, .min = 0.0),
    CONJURE_FIELD(groundColour),
    CONJURE_FIELD(horizonOffset, .min = -90.0, .max = 90.0, .unit = conjure::core::reflect::field_unit::DEGREES),
    CONJURE_FIELD(planetRadius, .min = 1.0),
    CONJURE_FIELD(nightColour),
    CONJURE_FIELD(nightStrength, .min = 0.0),
    CONJURE_FIELD(dayClock),
    CONJURE_FIELD(dayLength, .min = 0.1, .max = 1440.0));
CONJURE_REFLECT_STRUCT(conjure::renderer::environment_component, "conjure.renderer.environment",
    CONJURE_FIELD(environment), CONJURE_FIELD(intensity, .min = 0.0),
    CONJURE_FIELD(rotationRadians, .unit = conjure::core::reflect::field_unit::RADIANS));
CONJURE_REFLECT_STRUCT(conjure::renderer::render_settings_component, "conjure.renderer.render_settings",
    CONJURE_FIELD(priority),
    CONJURE_FIELD(overridePostProcess),
    CONJURE_FIELD(overrideShadows),
    CONJURE_FIELD(overrideSsao),
    CONJURE_FIELD(overrideAntiAliasing),
    CONJURE_FIELD(postProcess), CONJURE_FIELD(shadows), CONJURE_FIELD(ssao), CONJURE_FIELD(antiAliasing));
CONJURE_REFLECT_STRUCT(conjure::renderer::post_process_component, "conjure.renderer.post_process",
    CONJURE_FIELD(overridePostProcess),
    CONJURE_FIELD(overrideSsao),
    CONJURE_FIELD(priority),
    CONJURE_FIELD(postProcess), CONJURE_FIELD(ssao));
CONJURE_REFLECT_ENUM(conjure::renderer::volume_shape, "conjure.renderer.volume_shape", BOX, SPHERE);
CONJURE_REFLECT_STRUCT(conjure::renderer::post_process_volume_component, "conjure.renderer.post_process_volume",
    CONJURE_FIELD(shape),
    CONJURE_FIELD(size, .min = 0.0),
    CONJURE_FIELD(radius, .min = 0.0),
    CONJURE_FIELD(offset),
    CONJURE_FIELD(priority),
    CONJURE_FIELD(fadeDistance, .min = 0.0),
    CONJURE_FIELD(overrideManualEv100),
    CONJURE_FIELD(manualEv100, .min = conjure::renderer::MIN_EV100, .max = conjure::renderer::MAX_EV100),
    CONJURE_FIELD(overrideExposureCompensation),
    CONJURE_FIELD(exposureCompensation, .min = -conjure::renderer::MAX_EXPOSURE_COMPENSATION,
      .max = conjure::renderer::MAX_EXPOSURE_COMPENSATION),
    CONJURE_FIELD(overrideAdaptationSpeedUp),
    CONJURE_FIELD(adaptationSpeedUp, .min = 0.0, .max = conjure::renderer::MAX_ADAPTATION_SPEED),
    CONJURE_FIELD(overrideAdaptationSpeedDown),
    CONJURE_FIELD(adaptationSpeedDown, .min = 0.0, .max = conjure::renderer::MAX_ADAPTATION_SPEED),
    CONJURE_FIELD(overrideMinEv100),
    CONJURE_FIELD(minEv100, .min = conjure::renderer::MIN_EV100, .max = conjure::renderer::MAX_EV100),
    CONJURE_FIELD(overrideMaxEv100),
    CONJURE_FIELD(maxEv100, .min = conjure::renderer::MIN_EV100, .max = conjure::renderer::MAX_EV100),
    CONJURE_FIELD(overrideBloomIntensity),
    CONJURE_FIELD(bloomIntensity, .min = 0.0, .max = conjure::renderer::MAX_BLOOM_INTENSITY),
    CONJURE_FIELD(overrideReinhardWhitePoint),
    CONJURE_FIELD(reinhardWhitePoint, .min = conjure::renderer::MIN_REINHARD_WHITE_POINT,
      .max = conjure::renderer::MAX_REINHARD_WHITE_POINT),
    CONJURE_FIELD(overrideSsaoRadius),
    CONJURE_FIELD(ssaoRadius, .min = conjure::renderer::MIN_SSAO_RADIUS, .max = conjure::renderer::MAX_SSAO_RADIUS),
    CONJURE_FIELD(overrideSsaoIntensity),
    CONJURE_FIELD(ssaoIntensity, .min = 0.0, .max = conjure::renderer::MAX_SSAO_INTENSITY),
    CONJURE_FIELD(overrideSsaoThickness),
    CONJURE_FIELD(ssaoThickness, .min = 0.0, .max = 1.0),
    CONJURE_FIELD(overrideExposure),
    CONJURE_FIELD(exposure),
    CONJURE_FIELD(overrideTonemap),
    CONJURE_FIELD(tonemap),
    CONJURE_FIELD(overrideAgxLook),
    CONJURE_FIELD(agxLook),
    CONJURE_FIELD(overrideBloomEnabled),
    CONJURE_FIELD(bloomEnabled),
    CONJURE_FIELD(overrideSsaoEnabled),
    CONJURE_FIELD(ssaoEnabled));
CONJURE_REFLECT_STRUCT(conjure::renderer::sprite_animation_component, "conjure.renderer.sprite_animation",
    CONJURE_FIELD(frame), CONJURE_FIELD(clip), CONJURE_FIELD(speed, .min = 0.0, .max = 16.0), CONJURE_FIELD(loop));
CONJURE_REFLECT_STRUCT(conjure::renderer::line_component, "conjure.renderer.line",
    CONJURE_FIELD(material),
    CONJURE_FIELD(startColour, .min = 0.0, .max = 1.0),
    CONJURE_FIELD(endColour, .min = 0.0, .max = 1.0),
    CONJURE_FIELD(startWidth, .min = 0.0),
    CONJURE_FIELD(endWidth, .min = 0.0),
    CONJURE_FIELD(layer), CONJURE_FIELD(order),
    CONJURE_FIELD(flat),
    CONJURE_FIELD(roundStart), CONJURE_FIELD(roundEnd),
    CONJURE_FIELD(closed),
    CONJURE_FIELD(pointCount, .min = 0.0, .max = 64.0),
    CONJURE_FIELD(points));
CONJURE_REFLECT_STRUCT(conjure::renderer::trail_component, "conjure.renderer.trail",
    CONJURE_FIELD(material),
    CONJURE_FIELD(startColour, .min = 0.0, .max = 1.0),
    CONJURE_FIELD(endColour, .min = 0.0, .max = 1.0),
    CONJURE_FIELD(startWidth, .min = 0.0),
    CONJURE_FIELD(endWidth, .min = 0.0),
    CONJURE_FIELD(layer), CONJURE_FIELD(order),
    CONJURE_FIELD(flat),
    CONJURE_FIELD(roundStart), CONJURE_FIELD(roundEnd),
    CONJURE_FIELD(emitting),
    CONJURE_FIELD(lifetime, .min = 0.0),
    CONJURE_FIELD(minDistance, .min = 0.0));
CONJURE_REFLECT_STRUCT(conjure::renderer::particle_emitter_component, "conjure.renderer.particle_emitter",
    CONJURE_FIELD(texture),
    CONJURE_FIELD(startColour, .min = 0.0, .max = 1.0),
    CONJURE_FIELD(endColour, .min = 0.0, .max = 1.0),
    CONJURE_FIELD(gravity, .min = -1000.0, .max = 1000.0),
    CONJURE_FIELD(rate, .min = 0.0, .max = 10000.0),
    CONJURE_FIELD(burstCount, .min = 0.0, .max = 4096.0),
    CONJURE_FIELD(burstInterval, .min = 0.0, .max = 600.0),
    CONJURE_FIELD(lifetime, .min = 0.01, .max = 600.0),
    CONJURE_FIELD(lifetimeVariation, .min = 0.0, .max = 1.0),
    CONJURE_FIELD(speed, .min = 0.0, .max = 1000.0),
    CONJURE_FIELD(speedVariation, .min = 0.0, .max = 1.0),
    CONJURE_FIELD(spreadRadians, .min = 0.0, .max = 3.141592653589793,
      .unit = conjure::core::reflect::field_unit::RADIANS),
    CONJURE_FIELD(startSize, .min = 0.0, .max = 100.0),
    CONJURE_FIELD(endSize, .min = 0.0, .max = 100.0),
    CONJURE_FIELD(seed, .min = 0.0, .max = 4294967295.0),
    CONJURE_FIELD(maxParticles, .min = 1.0, .max = 4096.0),
    CONJURE_FIELD(additive));
