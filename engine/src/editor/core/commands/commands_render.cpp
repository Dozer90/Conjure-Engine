#include "editor/core/commands/command_support.h"

#include "conjure/editor/editor_context.h"

#include "conjure/engine/engine_context.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "editor/core/scene_view.h"
    #include "engine/volume_settings.h"

    #include "conjure/core/assert.h"
    #include "conjure/core/reflect/json_conversion.h"
    #include "conjure/core/string_id.h"
    #include "conjure/ecs/query.h"
    #include "conjure/ecs/world.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/scene/components.h"
    #include "conjure/scene/scene.h"

    #include <array>
    #include <format>
    #include <span>
    #include <vector>
#endif

#include <optional>
#include <string>
#include <string_view>
#include <utility>

// render.* (render-settings design 3.6, anti-aliasing design 2.5): the rendering settings a view resolves from its
// layers (engine defaults, the project's rendering.defaults, scene winners, local volumes, and camera overrides),
// with where each group came from; and the value component.add, entity.create and
// entity.create_many seed a new render_settings, post_process or post_process_volume component with. Both read
// engine_context::renderDefaults, which the renderer subsystem publishes also when rendering is disabled, so they
// work in a headless editor; a build without the renderer answers NOT_AVAILABLE and seeds nothing.

namespace conjure::editor::support {

    namespace {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        constexpr core::string_id RENDER_SETTINGS_COMPONENT_ID(renderer::RENDER_SETTINGS_COMPONENT_TYPE_NAME);
        constexpr core::string_id POST_PROCESS_COMPONENT_ID(renderer::POST_PROCESS_COMPONENT_TYPE_NAME);
        constexpr core::string_id CAMERA_COMPONENT_ID(renderer::CAMERA_COMPONENT_TYPE_NAME);

        // The members of each group in the result, indexed by render_settings_group: render_settings' reflected
        // member names, so "settings", "sources", "sceneEntities" and "ambiguous" share their keys.
        constexpr auto GROUP_KEYS = std::to_array<std::string_view>({"postProcess", "shadows", "ssao", "antiAliasing"});
        static_assert(
          GROUP_KEYS.size() == renderer::SETTINGS_GROUP_COUNT,
          "name the new settings group's key: its member name in render_settings"
        );

        /// <summary>
        /// The result's name of a layer.
        /// </summary>
        [[nodiscard]] std::string_view source_name(renderer::render_settings_source source) noexcept {
            switch (source) {
                case renderer::render_settings_source::SCENE: {
                    return "scene";
                }
                case renderer::render_settings_source::CAMERA: {
                    return "camera";
                }
                case renderer::render_settings_source::VOLUME: {
                    return "volume";
                }
                case renderer::render_settings_source::PROJECT: {
                    return "project";
                }
            }
            return "project";
        }

        /// <summary>
        /// Every enabled, active entity of the open scene's world with a render_settings component that is on, with
        /// its scene guid (null when it has none) and entity index, as the engine's extraction and the bindings
        /// gather them. Nothing without a scene or when the component type is not registered. The candidates point
        /// into the world's chunks: they are valid until the world changes.
        /// </summary>
        [[nodiscard]] std::vector<renderer::scene_settings_candidate> gather_candidates(editor_context &context) {
            std::vector<renderer::scene_settings_candidate> candidates = {};
            if (!context.has_scene()) {
                return candidates;
            }
            const ecs::component_id settingsId = context.components().find(RENDER_SETTINGS_COMPONENT_ID);
            if (!settingsId.is_valid()) {
                return candidates;
            }
            const scene::scene_component_ids &ids = context.scene().ids();
            const ecs::component_id guidId = ids.guid;
            ecs::query_desc desc = {};
            desc.with.set(settingsId);
            if (ids.disabled.is_valid()) {
                desc.without.set(ids.disabled);
            }
            if (ids.inactive.is_valid()) {
                desc.without.set(ids.inactive);
            }
            context.world().create_query(desc).for_each_chunk([&](ecs::chunk_view &view) {
                // Read through the const view: a write access would stamp the columns as changed.
                const ecs::chunk_view &readOnly = view;
                const auto *settings =
                  static_cast<const renderer::render_settings_component *>(readOnly.column_data(settingsId));
                const auto *guids =
                  guidId.is_valid() ? static_cast<const scene::guid *>(readOnly.column_data(guidId)) : nullptr;
                const std::span<const ecs::entity> entities = view.entities();
                for (u32 row = 0; row < view.count(); ++row) {
                    renderer::scene_settings_candidate candidate = {};
                    candidate.component = &settings[row];
                    candidate.guid = guids != nullptr ? guids[row].value : core::uuid{};
                    candidate.entityIndex = entities[row].index;
                    candidates.push_back(candidate);
                }
            });
            return candidates;
        }

        /// <summary>
        /// A component of an entity by registered id, or nullptr when the entity has none or the type is not
        /// registered ('id' invalid).
        /// </summary>
        [[nodiscard]] const void *component_of(const ecs::world &world, ecs::entity entity, ecs::component_id id) {
            if (!id.is_valid() || !world.has_raw(entity, id)) {
                return nullptr;
            }
            return world.get_raw(entity, id);
        }

        /// <summary>
        /// A camera args.camera named: its camera component, on or off, and its post_process component (nullptr
        /// without one, and for one that is switched off, which overrides nothing).
        /// </summary>
        struct named_camera {
            ecs::entity entity = {};
            const renderer::camera_component *camera = nullptr;
            const renderer::post_process_component *overrides = nullptr;
        };

        /// <summary>
        /// The camera args.camera names when it is neither omitted nor "editor": "game" is the camera resolve_camera
        /// chooses (COMPONENT_NOT_FOUND when the scene has no enabled camera), anything else an entity by guid, path
        /// or name, resolved as view.screenshot resolves it (ENTITY_NOT_FOUND, with candidates for an ambiguous path)
        /// that must carry a camera (COMPONENT_NOT_FOUND). SCENE_NOT_OPEN without a scene.
        /// </summary>
        [[nodiscard]] core::result<named_camera> resolve_named_camera(
          command_invocation &invocation,
          std::string_view camera
        ) {
            editor_context &context = invocation.context;
            if (!context.has_scene()) {
                return core::make_error(
                  protocol_error_code::SCENE_NOT_OPEN,
                  "args.camera: no scene is open, so only the editor camera resolves"
                );
            }
            ecs::entity entity = {};
            if (camera == "game") {
                CONJURE_TRY_ASSIGN(const resolved_camera chosen, resolve_camera(context, "game", {}));
                entity = chosen.entity;
            } else {
                CONJURE_TRY_ASSIGN(entity, resolve_entity(invocation, invocation.args["camera"]));
            }
            const ecs::world &world = context.world();
            named_camera named = {};
            named.entity = entity;
            named.camera = static_cast<const renderer::camera_component *>(
              component_of(world, entity, context.components().find(CAMERA_COMPONENT_ID))
            );
            if (named.camera == nullptr) {
                return core::make_error(
                  protocol_error_code::COMPONENT_NOT_FOUND,
                  "args.camera: the entity has no camera component"
                );
            }
            const ecs::component_id overridesId = context.components().find(POST_PROCESS_COMPONENT_ID);
            if (world.is_component_enabled(entity, overridesId)) {
                named.overrides =
                  static_cast<const renderer::post_process_component *>(component_of(world, entity, overridesId));
            }
            return named;
        }

        // Both cameras start at the scene layer, before either set of volumes. Match just the
        // exposure fields, leaving the editor's group sources, bloom, tone mapping, and SSAO alone.
        void resolve_editor_view(editor_context &context, renderer::resolved_render_settings &resolved) {
            resolved.postProcessDisabled = context.current_view_mode() == editor_context::view_mode::TWO_D;
            if (!context.has_scene()) {
                return;
            }
            auto game = resolved;
            const bool hasVolumes =
              engine::apply_volume_settings(context.world(), context.camera().position(), resolved);
            const auto camera = scene_exposure_camera(context, {}, context.current_shading_mode());
            if (!camera) {
                return;
            }
            const auto &view = camera->view;
            if (has_flag(view.flags, renderer::view_flags::NO_POST_PROCESS)) {
                resolved.postProcessDisabled = true;
                return;
            }
            if (has_flag(view.settingsOverride, renderer::view_settings_override_flags::POST_PROCESS)) {
                game.settings.postProcess = view.postProcess;
                game.source[static_cast<usize>(renderer::render_settings_group::POST_PROCESS)] =
                  renderer::render_settings_source::CAMERA;
                game.postProcessPriority = view.postProcessPriority;
            }
            if (hasVolumes) {
                engine::apply_volume_settings(context.world(), camera->entity, game);
            }
            renderer::match_exposure(resolved.settings.postProcess, game.settings.postProcess);
        }

        /// <summary>
        /// The result of render.resolved_settings for a resolution over 'candidates'.
        /// </summary>
        [[nodiscard]] core::result<core::json::document> describe_resolution(
          const renderer::resolved_render_settings &resolved,
          std::span<const renderer::scene_settings_candidate> candidates
        ) {
            core::result<core::json::document> settings = core::reflect::to_json_document(resolved.settings);
            if (!settings.has_value()) {
                return internal(
                  std::format("the rendering settings have no JSON form: {}", settings.get_error().message())
                );
            }
            core::json::document sources = core::json::document::object();
            core::json::document sceneEntities = core::json::document::object();
            core::json::document ambiguous = core::json::document::object();
            for (usize group = 0; group < renderer::SETTINGS_GROUP_COUNT; ++group) {
                const std::string_view key = GROUP_KEYS[group];
                sources.set(key, source_name(resolved.source[group]));
                // The scene layer's winner, also when the camera replaced the group; never the camera entity.
                const u32 winner = resolved.sceneWinner[group];
                if (winner < candidates.size() && !candidates[winner].guid.is_null()) {
                    const std::string guid = candidates[winner].guid.to_string();
                    sceneEntities.set(key, std::string_view(guid));
                } else {
                    sceneEntities.set_null(key);
                }
                ambiguous.set(key, resolved.ambiguous[group]);
            }
            core::json::document result = core::json::document::object();
            result.set("settings", settings.value());
            result.set("sources", sources);
            result.set("sceneEntities", sceneEntities);
            result.set("ambiguous", ambiguous);
            result.set("postProcessDisabled", resolved.postProcessDisabled);
            return result;
        }
#endif

        core::result<command_outcome> render_resolved_settings(command_invocation &invocation) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            editor_context &context = invocation.context;
            const renderer::render_defaults *defaults = context.engine_context().renderDefaults;
            if (defaults == nullptr) {
                return not_available("render.resolved_settings: the engine has published no rendering defaults");
            }
            std::string_view camera = "editor";
            const core::json::value cameraArgument = invocation.args["camera"];
            if (cameraArgument.is_valid()) {
                if (!cameraArgument.is_string() || cameraArgument.as_string().empty()) {
                    return invalid_args("args.camera: expected \"editor\", \"game\" or an entity (guid, path or name)");
                }
                camera = cameraArgument.as_string();
            }
            const std::vector<renderer::scene_settings_candidate> candidates = gather_candidates(context);
            const renderer::scene_settings_choice choice = renderer::choose_scene_settings(candidates);
            renderer::resolved_render_settings resolved =
              renderer::resolve_scene_settings(defaults->get(), candidates, choice);
            if (camera != "editor") {
                CONJURE_TRY_ASSIGN(const named_camera named, resolve_named_camera(invocation, camera));
                resolved = renderer::resolve_camera_settings(resolved, *named.camera, named.overrides);
                engine::apply_volume_settings(context.world(), named.entity, resolved);
            } else {
                resolve_editor_view(context, resolved);
            }
            CONJURE_TRY_ASSIGN(core::json::document result, describe_resolution(resolved, candidates));
            command_outcome outcome = {};
            outcome.result = std::move(result);
            return outcome;
#else
            (void) invocation;
            return not_available("render.resolved_settings: this build has no renderer");
#endif
        }
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    renderer::post_process_settings scene_post_process(
      editor_context &context,
      const renderer::render_settings &defaults
    ) {
        const auto candidates = gather_candidates(context);
        const auto choice = renderer::choose_scene_settings(candidates);
        return renderer::resolve_scene_settings(defaults, candidates, choice).settings.postProcess;
    }
#endif

    std::optional<core::json::document> seed_render_settings_value(
      editor_context &context,
      std::string_view registeredName
    ) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const bool settingsComponent = registeredName == renderer::RENDER_SETTINGS_COMPONENT_TYPE_NAME;
        const bool cameraComponent = registeredName == renderer::POST_PROCESS_COMPONENT_TYPE_NAME;
        const bool volumeComponent = registeredName == renderer::POST_PROCESS_VOLUME_TYPE_NAME;
        if (!settingsComponent && !cameraComponent && !volumeComponent) {
            return std::nullopt;
        }
        const renderer::render_defaults *defaults = context.engine_context().renderDefaults;
        if (defaults == nullptr) {
            return std::nullopt;
        }
        const std::vector<renderer::scene_settings_candidate> candidates = gather_candidates(context);
        const renderer::resolved_render_settings resolved =
          renderer::resolve_scene_settings(defaults->get(), candidates, renderer::choose_scene_settings(candidates));
        core::result<core::json::document> value = core::json::document{};
        if (settingsComponent) {
            renderer::render_settings_component component = {};
            component.postProcess = resolved.settings.postProcess;
            component.shadows = resolved.settings.shadows;
            component.ssao = resolved.settings.ssao;
            component.antiAliasing = resolved.settings.antiAliasing;
            value = core::reflect::to_json_document(component);
        } else if (cameraComponent) {
            renderer::post_process_component component = {};
            component.postProcess = resolved.settings.postProcess;
            component.ssao = resolved.settings.ssao;
            value = core::reflect::to_json_document(component);
        } else {
            renderer::post_process_volume_component component = {};
            component.exposure = resolved.settings.postProcess.exposure;
            component.tonemap = resolved.settings.postProcess.tonemap;
            component.agxLook = resolved.settings.postProcess.agxLook;
            component.bloomEnabled = resolved.settings.postProcess.bloomEnabled;
            component.ssaoEnabled = resolved.settings.ssao.enabled;
            component.manualEv100 = resolved.settings.postProcess.manualEv100;
            component.exposureCompensation = resolved.settings.postProcess.exposureCompensation;
            component.adaptationSpeedUp = resolved.settings.postProcess.adaptationSpeedUp;
            component.adaptationSpeedDown = resolved.settings.postProcess.adaptationSpeedDown;
            component.minEv100 = resolved.settings.postProcess.minEv100;
            component.maxEv100 = resolved.settings.postProcess.maxEv100;
            component.bloomIntensity = resolved.settings.postProcess.bloomIntensity;
            component.reinhardWhitePoint = resolved.settings.postProcess.reinhardWhitePoint;
            component.ssaoRadius = resolved.settings.ssao.radius;
            component.ssaoIntensity = resolved.settings.ssao.intensity;
            component.ssaoThickness = resolved.settings.ssao.thickness;
            value = core::reflect::to_json_document(component);
        }
        // All three types are reflected by the renderer's own header.
        CONJURE_ASSERT(value.has_value(), "the rendering settings components have a JSON form");
        if (!value.has_value()) {
            return std::nullopt;
        }
        return std::move(value).value();
#else
        (void) context;
        (void) registeredName;
        return std::nullopt;
#endif
    }

    void register_render_commands(command_registry &registry) {
        add_command(
          registry,
          make_command(
            "render.resolved_settings",
            "Get Resolved Render Settings",
            "Returns the rendering settings and source of each group, including anti-aliasing. Omitting camera or "
            "using \"editor\" gives the Scene panel's settings from engine defaults, the project's rendering.defaults "
            "and each group's winning render_settings component. For every view, local Post Process Volumes blend "
            "at the current camera position. With Match Game Exposure on, the lit 3D Scene takes the game "
            "camera's exposure or skips post-processing if the camera does. Group sources still describe "
            "the editor's own layers. In 2D the Scene panel skips post-processing, so "
            "postProcessDisabled is true for the editor camera. For \"game\" or a camera entity (guid, path or name), "
            "higher post_process or volume priorities apply later. The camera wins ties. Its switch determines "
            "postProcessDisabled. The settings retain their configured values in both cases. "
            "sources name each group's layer (\"project\", \"scene\", \"volume\", or \"camera\"). Only postProcess and "
            "ssao can change through volumes or camera overrides. sceneEntities gives the scene winner per group "
            "(null if absent or without a guid). ambiguous flags ties at a group's top priority. The antiAliasing "
            "group is the layers' value: a script's run-time override (renderer::set_anti_aliasing) is not reflected "
            "here. The MSAA sample count actually in use, after a script override and the device's fallback, shows "
            "as profiler.frame_stats renderer.msaaSampleCount. Without a scene the omitted or editor camera gives the "
            "project level, any other SCENE_NOT_OPEN; NOT_AVAILABLE without the renderer or before the engine has "
            "published its rendering defaults.",
            R"({"type":"object","properties":{"camera":{"type":"string",)"
            R"("description":"\"editor\" (default), \"game\" or a camera entity by guid, hierarchy path or name"}}})",
            R"({"type":"object","properties":{"settings":{"type":"object"},"sources":{"type":"object"},)"
            R"("sceneEntities":{"type":"object"},"ambiguous":{"type":"object"},)"
            R"("postProcessDisabled":{"type":"boolean"}}})",
            command_flags::READ_ONLY,
            &render_resolved_settings
          )
        );
    }
}
