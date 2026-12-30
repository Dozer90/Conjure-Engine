#include "bindings/entry_support.h"

#include "conjure/bindings/marshal.h"

#include "conjure/core/platform_detect.h"
#include "conjure/engine/application.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "engine/volume_settings.h"

    #include "conjure/core/error.h"
    #include "conjure/core/math.h"
    #include "conjure/core/reflect/type_info.h"
    #include "conjure/core/reflect/type_registry.h"
    #include "conjure/core/string_id.h"
    #include "conjure/core/uuid.h"
    #include "conjure/ecs/chunk_view.h"
    #include "conjure/ecs/query.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/scene/components.h"

    #include <array>
    #include <cstring>
    #include <span>
    #include <vector>
#endif

#include "conjure/core/types.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

// render_* (wave 3 GAP-RENDER-SETTINGS 3.5): the rendering settings in effect, resolved the way the engine's
// extraction resolves them. The project defaults (engine_context::renderDefaults), then per group the winner among
// the enabled render_settings components that override it (renderer::choose_scene_settings over the entities
// without the disabled and inactive tags), then for a camera the local volumes, its groups and its postProcess switch
// (renderer::resolve_camera_settings). The result is written as one render_settings_component image whose
// override flags are all set and whose padding bytes are 0, with each group's source and the scene layer's
// ambiguity in outSources. The anti-aliasing group is the project and scene layers' value, the one the extraction
// hands the renderer: the renderer's run-time override (rendering_set_anti_aliasing below) is not a layer of it, so
// while one is set the picture renders the override instead. Built in every
// configuration: without CONJURE_WITH_RENDERER the entry answers -NOT_SUPPORTED itself. No configuration
// compiles that branch today: CONJURE_WITH_RENDERER OFF also drops rhi, and with it the engine and the bindings
// (engine/src/rhi/CMakeLists.txt, engine/src/engine/CMakeLists.txt).
//
// rendering_* (wave 3 anti-aliasing 3.6, decision 14, 2.5): the renderer's anti-aliasing, one value for every view.
// get reads the value in effect (renderer::anti_aliasing: the override while one is set, else the scene's group of
// the last frame, project.json rendering.defaults.anti_aliasing before the first); set makes its value the override
// (renderer::set_anti_aliasing), which outlives scene changes and has no clear entry. Without a renderer
// instance (rendering disabled, or a build without the renderer) the entries still answer:
// supported_msaa_sample_counts gives 1 (one sample is all there is, which is no failure), get the engine defaults
// (anti_aliasing_settings' initialisers, DEFAULT_* below) and set validates its value and succeeds with no effect.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::bindings::detail;

namespace {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    constexpr std::string_view CAMERA = "camera";

    // The outSources layout (render-settings design 3.5, anti-aliasing design 2.5): two bits of render_settings_source
    // per group from bit 0 in render_settings_group order (the anti-aliasing group's at bits 6-7), the
    // postProcessDisabled flag at bit 8 and one ambiguity bit per group from bit 9 (the anti-aliasing group's at 12).
    constexpr u32 SOURCE_BITS = 2;
    constexpr u32 POST_PROCESS_DISABLED_BIT = 1u << 8;
    constexpr u32 FIRST_AMBIGUOUS_BIT = 9;
    static_assert(
      renderer::SETTINGS_GROUP_COUNT * SOURCE_BITS <= 8 && FIRST_AMBIGUOUS_BIT + renderer::SETTINGS_GROUP_COUNT <= 13,
      "the outSources layout (render-settings design 3.5) holds at most four groups"
    );

    /// <summary>
    /// The candidates of the last call; main thread only, capacity kept across calls. The component pointers lead
    /// into chunk storage and are cleared before the entry returns.
    /// </summary>
    std::vector<renderer::scene_settings_candidate> sCandidates = {};

    /// <summary>
    /// Sets 'id' in 'mask' when the type is registered (an unregistered tag excludes nothing).
    /// </summary>
    void set_if_valid(ecs::component_mask &mask, ecs::component_id id) noexcept {
        if (id.is_valid()) {
            mask.set(id);
        }
    }

    /// <summary>
    /// Every enabled, active entity of the world carrying a render_settings_component that is on, with its scene guid
    /// (null when it has none) and entity index, into sCandidates. Nothing when the component type is not registered.
    /// </summary>
    void gather_candidates(ecs::world &world) {
        sCandidates.clear();
        const ecs::component_id settingsId = component_id_of(renderer::RENDER_SETTINGS_COMPONENT_TYPE_NAME);
        if (!settingsId.is_valid()) {
            return;
        }
        const ecs::component_registry &registry = world.registry();
        const ecs::component_id guidId = registry.id_of<scene::guid>();
        ecs::query_desc desc = {};
        desc.with.set(settingsId);
        set_if_valid(desc.without, registry.id_of<scene::disabled>());
        set_if_valid(desc.without, registry.id_of<scene::inactive>());
        world.create_query(desc).for_each_chunk([settingsId, guidId](ecs::chunk_view &view) {
            const ecs::chunk_view &readOnly = view;
            const auto *settings = static_cast<const renderer::render_settings_component *>(
              readOnly.column_data(settingsId)
            );
            const auto *guids =
              guidId.is_valid() ? static_cast<const scene::guid *>(readOnly.column_data(guidId)) : nullptr;
            const std::span<const ecs::entity> entities = view.entities();
            for (u32 row = 0; row < view.count(); ++row) {
                renderer::scene_settings_candidate candidate = {};
                candidate.component = &settings[row];
                candidate.guid = guids != nullptr ? guids[row].value : core::uuid{};
                candidate.entityIndex = entities[row].index;
                sCandidates.push_back(candidate);
            }
        });
    }

    /// <summary>
    /// The outSources word of a resolution (render-settings design 3.5).
    /// </summary>
    [[nodiscard]] u32 encode_sources(const renderer::resolved_render_settings &resolved) noexcept {
        u32 bits = 0;
        for (usize group = 0; group < renderer::SETTINGS_GROUP_COUNT; ++group) {
            const u32 shift = static_cast<u32>(group) * SOURCE_BITS;
            bits |= static_cast<u32>(resolved.source[group]) << shift;
            if (resolved.ambiguous[group]) {
                bits |= 1u << (FIRST_AMBIGUOUS_BIT + static_cast<u32>(group));
            }
        }
        if (resolved.postProcessDisabled) {
            bits |= POST_PROCESS_DISABLED_BIT;
        }
        return bits;
    }

    /// <summary>
    /// Copies every reflected field of the struct at 'source' to 'target', nested structs field by field, and leaves
    /// the padding bytes between and after the fields as 'target' holds them. The image handed to C# is zeroed first,
    /// so its padding, which the mirrors spell as Pad fields to leave 0, is 0 whatever padding the copies of the
    /// groups carried along (a struct assignment may copy it).
    /// </summary>
    void copy_reflected_fields(const core::reflect::type_info &info, const u8 *source, u8 *target) noexcept {
        for (const core::reflect::field_info &field : info.fields) {
            if (field.kind == core::reflect::field_kind::STRUCT && field.structType != nullptr) {
                copy_reflected_fields(*field.structType, source + field.offset, target + field.offset);
                continue;
            }
            std::memcpy(target + field.offset, source + field.offset, field.size);
        }
    }
#endif

    // The values of conjure_anti_aliasing (0 none, 1 FXAA) and the engine defaults the entries answer without a
    // renderer: anti_aliasing_settings' initialisers, checked against them where the renderer header is included.
    constexpr u8 POST_FXAA = 1;
    constexpr u32 DEFAULT_MSAA_SAMPLE_COUNT = 1;
    constexpr u8 DEFAULT_POST = 0;
    constexpr f32 DEFAULT_FXAA_SUBPIXEL = 0.75f;

    /// <summary>
    /// The record of an anti-aliasing value, its padding zero.
    /// </summary>
    [[nodiscard]] conjure_anti_aliasing anti_aliasing_record(u32 sampleCount, u8 post, f32 fxaaSubpixel) noexcept {
        conjure_anti_aliasing record = {};
        record.msaa_sample_count = sampleCount;
        record.post = post;
        record.fxaa_subpixel = fxaaSubpixel;
        return record;
    }

    /// <summary>
    /// The reason a record is not a valid anti-aliasing value, naming its first bad field in declaration order, or ""
    /// when it is valid. The pad bytes are not looked at.
    /// </summary>
    [[nodiscard]] std::string_view invalid_anti_aliasing_field(const conjure_anti_aliasing &value) noexcept {
        const u32 count = value.msaa_sample_count;
        if (count != 1 && count != 2 && count != 4 && count != 8) {
            return "msaa_sample_count must be 1, 2, 4 or 8";
        }
        if (value.post > POST_FXAA) {
            return "post must be 0 (none) or 1 (FXAA)";
        }
        // The negated range test also refuses NaN; an infinity is outside it.
        if (!(value.fxaa_subpixel >= 0.0f && value.fxaa_subpixel <= 1.0f)) {
            return "fxaa_subpixel must be a finite number in [0, 1]";
        }
        return {};
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // Without a renderer the entries answer the renderer's own defaults and refuse what its enum lacks.
    static_assert(
      renderer::anti_aliasing_settings{}.msaaSampleCount == DEFAULT_MSAA_SAMPLE_COUNT
        && static_cast<u8>(renderer::anti_aliasing_settings{}.post) == DEFAULT_POST
        && renderer::anti_aliasing_settings{}.fxaaSubpixel == DEFAULT_FXAA_SUBPIXEL
        && static_cast<u8>(renderer::post_anti_aliasing::FXAA) == POST_FXAA,
      "the record's defaults and post values are renderer::anti_aliasing_settings'"
    );
    static_assert(
      sizeof(renderer::anti_aliasing_settings) == sizeof(conjure_anti_aliasing)
        && offsetof(renderer::anti_aliasing_settings, post) == offsetof(conjure_anti_aliasing, post)
        && offsetof(renderer::anti_aliasing_settings, fxaaSubpixel) == offsetof(conjure_anti_aliasing, fxaa_subpixel),
      "conjure_anti_aliasing shares the layout of renderer::anti_aliasing_settings (anti-aliasing design 2.5)"
    );
#endif
}

int32_t conjure::bindings::entries::render_resolve_settings(
  uint64_t camera,
  void *outSettings,
  int32_t size,
  uint64_t layoutHash,
  uint32_t *outSources
) {
    constexpr native_function_id ID = native_function_id::render_resolve_settings;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (outSettings == nullptr || outSources == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "null output");
    }
    constexpr usize IMAGE_SIZE = sizeof(renderer::render_settings_component);
    if (size < 0 || static_cast<usize>(size) != IMAGE_SIZE) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "size is not sizeof(render_settings_component)");
    }
    const core::reflect::type_info *info = core::reflect::type_info_of<renderer::render_settings_component>();
    if (info == nullptr || info->layout_hash() != layoutHash) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "layout hash differs from render_settings_component");
    }
    const renderer::render_defaults *defaults = active_context().renderDefaults;
    if (defaults == nullptr) {
        return unavailable(ID, "render defaults");
    }
    ecs::world *world = active_world();
    if (world == nullptr) {
        return unavailable(ID, "world");
    }

    // The camera first: a refused camera must not leave the scratch candidates holding chunk pointers.
    const renderer::camera_component *cameraComponent = nullptr;
    const renderer::post_process_component *overrides = nullptr;
    if (camera != 0) {
        int32_t status = 0;
        cameraComponent = named_component_for_read<renderer::camera_component>(
          ID, camera, renderer::CAMERA_COMPONENT_TYPE_NAME, CAMERA, status
        );
        if (cameraComponent == nullptr) {
            return status;
        }
        // A post_process that is switched off overrides nothing: the camera shows the scene's settings.
        const ecs::component_id overridesId = component_id_of(renderer::POST_PROCESS_COMPONENT_TYPE_NAME);
        const ecs::entity cameraEntity = marshal::to_entity(camera);
        const ecs::world &readOnly = *world;
        if (readOnly.is_component_enabled(cameraEntity, overridesId)) {
            overrides = static_cast<const renderer::post_process_component *>(
              readOnly.get_raw(cameraEntity, overridesId)
            );
        }
    }

    gather_candidates(*world);
    const renderer::scene_settings_choice choice = renderer::choose_scene_settings(sCandidates);
    renderer::resolved_render_settings resolved =
      renderer::resolve_scene_settings(defaults->get(), sCandidates, choice);
    sCandidates.clear();
    if (cameraComponent != nullptr) {
        engine::apply_volume_settings(*world, marshal::to_entity(camera), resolved);
        resolved = renderer::resolve_camera_settings(resolved, *cameraComponent, overrides);
    }

    renderer::render_settings_component image = {};
    image.priority = 0;
    image.overridePostProcess = true;
    image.overrideShadows = true;
    image.overrideSsao = true;
    image.overrideAntiAliasing = true;
    image.postProcess = resolved.settings.postProcess;
    image.shadows = resolved.settings.shadows;
    image.ssao = resolved.settings.ssao;
    image.antiAliasing = resolved.settings.antiAliasing;
    std::memset(outSettings, 0, IMAGE_SIZE);
    copy_reflected_fields(*info, reinterpret_cast<const u8 *>(&image), static_cast<u8 *>(outSettings));
    *outSources = encode_sources(resolved);
    return 0;
#else
    CONJURE_UNUSED(camera);
    CONJURE_UNUSED(outSettings);
    CONJURE_UNUSED(size);
    CONJURE_UNUSED(layoutHash);
    CONJURE_UNUSED(outSources);
    return unavailable(ID, "renderer");
#endif
}

int32_t conjure::bindings::entries::rendering_get_anti_aliasing(conjure_anti_aliasing *out) {
    constexpr native_function_id ID = native_function_id::rendering_get_anti_aliasing;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "null output");
    }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    const renderer::renderer *instance = active_context().renderer;
    if (instance != nullptr) {
        const renderer::anti_aliasing_settings &current = instance->anti_aliasing();
        *out = anti_aliasing_record(current.msaaSampleCount, static_cast<u8>(current.post), current.fxaaSubpixel);
        return 0;
    }
#endif
    *out = anti_aliasing_record(DEFAULT_MSAA_SAMPLE_COUNT, DEFAULT_POST, DEFAULT_FXAA_SUBPIXEL);
    return 0;
}

int32_t conjure::bindings::entries::rendering_set_anti_aliasing(const conjure_anti_aliasing *value) {
    constexpr native_function_id ID = native_function_id::rendering_set_anti_aliasing;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (value == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "null value");
    }
    const std::string_view invalidField = invalid_anti_aliasing_field(*value);
    if (!invalidField.empty()) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, invalidField);
    }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    renderer::renderer *instance = active_context().renderer;
    if (instance != nullptr) {
        renderer::anti_aliasing_settings settings = {};
        settings.msaaSampleCount = value->msaa_sample_count;
        settings.post = static_cast<renderer::post_anti_aliasing>(value->post);
        settings.fxaaSubpixel = value->fxaa_subpixel;
        instance->set_anti_aliasing(settings);
    }
#endif
    return 0;
}

uint32_t conjure::bindings::entries::rendering_supported_msaa_sample_counts() {
    constexpr native_function_id ID = native_function_id::rendering_supported_msaa_sample_counts;
    // Off the main thread the answer is one sample, the count every renderer has; the guard logs the misuse.
    if (!check_main_thread(ID)) {
        return 1u;
    }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    const renderer::renderer *instance = active_context().renderer;
    if (instance != nullptr) {
        return instance->supported_msaa_sample_counts();
    }
#endif
    return 1u;
}

int32_t conjure::bindings::entries::sprite_animation_play(
  uint64_t entity, const char *utf8, int32_t length, int32_t restart
) {
    constexpr native_function_id ID = native_function_id::sprite_animation_play;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    int32_t status = 0;
    const auto *sprite = named_component_for_read<renderer::sprite_component>(
      ID, entity, renderer::SPRITE_COMPONENT_TYPE_NAME, "Sprite", status
    );
    if (sprite == nullptr) {
        return status;
    }
    const auto *animation = named_component_for_read<renderer::sprite_animation_component>(
      ID, entity, renderer::SPRITE_ANIMATION_COMPONENT_TYPE_NAME, "Sprite Animation", status
    );
    if (animation == nullptr) {
        return status;
    }
    auto *playbacks = active_context().spritePlaybacks;
    if (playbacks == nullptr) {
        return unavailable(ID, "sprite animation");
    }
    const auto text = marshal::read_utf8(utf8, length);
    if (!text.has_value()) {
        return fail_entry(ID, text.get_error());
    }
    const auto name = core::string_id::intern(*text);
    const auto problem = playbacks->entries[entity].play(*animation, *sprite, name, restart != 0);
    if (!problem.empty()) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, problem);
    }
    return 0;
#else
    CONJURE_UNUSED(entity);
    CONJURE_UNUSED(utf8);
    CONJURE_UNUSED(length);
    CONJURE_UNUSED(restart);
    return unavailable(ID, "renderer");
#endif
}

int32_t conjure::bindings::entries::sprite_animation_is_playing(uint64_t entity) {
    constexpr native_function_id ID = native_function_id::sprite_animation_is_playing;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    int32_t status = 0;
    const auto *animation = named_component_for_read<renderer::sprite_animation_component>(
      ID, entity, renderer::SPRITE_ANIMATION_COMPONENT_TYPE_NAME, "Sprite Animation", status
    );
    if (animation == nullptr) {
        return status;
    }
    const auto *playbacks = active_context().spritePlaybacks;
    if (playbacks == nullptr) {
        return unavailable(ID, "sprite animation");
    }
    const auto found = playbacks->entries.find(entity);
    const renderer::sprite_playback empty = {};
    const auto &clock = found != playbacks->entries.end() ? found->second : empty;
    return clock.is_playing(*animation) ? 1 : 0;
#else
    CONJURE_UNUSED(entity);
    return unavailable(ID, "renderer");
#endif
}

int32_t conjure::bindings::entries::sprite_animation_stop(uint64_t entity) {
    constexpr native_function_id ID = native_function_id::sprite_animation_stop;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    int32_t status = 0;
    const auto *animation = named_component_for_read<renderer::sprite_animation_component>(
      ID, entity, renderer::SPRITE_ANIMATION_COMPONENT_TYPE_NAME, "Sprite Animation", status
    );
    if (animation == nullptr) {
        return status;
    }
    auto *playbacks = active_context().spritePlaybacks;
    if (playbacks == nullptr) {
        return unavailable(ID, "sprite animation");
    }
    playbacks->entries[entity].stop(*animation);
    return 0;
#else
    CONJURE_UNUSED(entity);
    return unavailable(ID, "renderer");
#endif
}

int32_t conjure::bindings::entries::sprite_animation_read_frame(
  uint64_t entity,
  char *utf8,
  int32_t capacity,
  uint64_t *clip,
  uint64_t *run,
  uint64_t *entries,
  uint64_t *latest,
  int32_t *index,
  int32_t *count,
  double *position
) {
    constexpr native_function_id ID = native_function_id::sprite_animation_read_frame;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (!clip || !run || !entries || !latest || !index || !count || !position || capacity < 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "Invalid sprite frame output.");
    }
    *clip = 0;
    *run = 0;
    *entries = 0;
    *latest = 0;
    *index = 0;
    *count = 0;
    *position = 0.0;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    const auto *playbacks = active_context().spritePlaybacks;
    const auto *world = active_world();
    const auto target = ecs::entity::from_u64(entity);
    if (!playbacks || !world || !world->is_alive(target)) {
        return 0;
    }
    const auto found = playbacks->entries.find(entity);
    if (found == playbacks->entries.end()) {
        return 0;
    }
    const auto &clock = found->second;
    // A disabled object or either component switched off skips sync without losing its playback clock.
    if (clock.lastSync != playbacks->syncNumber || clock.shownName.is_null()) {
        return 0;
    }
    if (clock.usingClip) {
        *clip = clock.selected;
        *run = clock.runStart;
        *entries = clock.entries;
        *latest = clock.enteredThisSync;
        *index = 1 + static_cast<int32_t>(clock.cursor);
        *count = static_cast<int32_t>(clock.last - clock.first + 1);
        *position = clock.position();
    }
    return marshal::write_utf8(clock.shownName.view(), utf8, capacity);
#else
    CONJURE_UNUSED(entity);
    CONJURE_UNUSED(utf8);
    return 0;
#endif
}

int32_t conjure::bindings::entries::render_particles_emit(uint64_t entity, int32_t count) {
    constexpr native_function_id ID = native_function_id::render_particles_emit;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    const binding_context &context = active_context();
    if (context.app == nullptr) {
        return unavailable(ID, "application");
    }
    if (count < 1 || count > 4096) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "emit between 1 and 4096 particles");
    }
    const auto result = context.app->emit_particles(ecs::entity::from_u64(entity), static_cast<u32>(count));
    if (!result.has_value()) {
        return fail_entry(ID, result.get_error());
    }
    return 0;
}

int32_t conjure::bindings::entries::render_line_set_points(
  uint64_t entity,
  const conjure_vec3 *points,
  int32_t count
) {
    constexpr native_function_id ID = native_function_id::render_line_set_points;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    auto *app = active_context().app;
    if (app == nullptr) {
        return unavailable(ID, "application");
    }
    if (count < 0 || count > static_cast<int32_t>(renderer::MAX_LINE_POINTS)) {
        return fail_entry(ID, core::make_error(
          core::error_code::INVALID_ARGUMENT, "Line received {} points, expected 0 to {}", count,
          renderer::MAX_LINE_POINTS
        ));
    }
    if (points == nullptr && count != 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "missing Line points");
    }
    std::array<math::vec3, renderer::MAX_LINE_POINTS> local = {};
    const auto input = std::span(local).first(static_cast<usize>(count));
    for (usize i = 0; i < input.size(); ++i) {
        input[i] = marshal::to_vec3(points[i]);
    }
    const auto result = app->set_line_points(ecs::entity::from_u64(entity), input);
    if (!result.has_value()) {
        return fail_entry(ID, result.get_error());
    }
    return 0;
#else
    CONJURE_UNUSED(entity);
    CONJURE_UNUSED(points);
    CONJURE_UNUSED(count);
    return unavailable(ID, "renderer");
#endif
}

int32_t conjure::bindings::entries::render_trail_clear(uint64_t entity) {
    constexpr native_function_id ID = native_function_id::render_trail_clear;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    auto *app = active_context().app;
    if (app == nullptr) {
        return unavailable(ID, "application");
    }
    const auto result = app->clear_trail(ecs::entity::from_u64(entity));
    if (!result.has_value()) {
        return fail_entry(ID, result.get_error());
    }
    return 0;
}
