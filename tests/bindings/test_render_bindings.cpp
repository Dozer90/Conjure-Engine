#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "bindings_test_support.h"

#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/call_counters.h"
#include "conjure/bindings/native_api_entries.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/scripting/native_api.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/testing/headless_engine.h"

    #include "conjure/bindings/bindings_subsystem.h"
    #include "conjure/core/math.h"
    #include "conjure/core/reflect/type_info.h"
    #include "conjure/core/reflect/type_registry.h"
    #include "conjure/core/string_id.h"
    #include "conjure/core/uuid.h"
    #include "conjure/ecs/component_registry.h"
    #include "conjure/ecs/world.h"
    #include "conjure/engine/application.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/renderer/render_target.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/scene/scene_manager.h"
    #include "conjure/scene/transform_system.h"
    #include "conjure/scene/components.h"
    #include "conjure/scene/scene.h"
    #include "conjure/scripting/script_runtime.h"
    #include "engine/subsystems/renderer_components.h"
    #include "engine/subsystems/renderer_subsystem.h"
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <stop_token>
#include <string_view>
#include <vector>

// render_* (wave 3 GAP-RENDER-SETTINGS 3.5, 8): render_resolve_settings resolves the project defaults, the scene's
// render_settings winners per group and a camera's post_process groups and postProcess switch into one
// render_settings_component image (priority 0, every override flag set), with each group's source in two bits from
// bit 0 (the anti-aliasing group's at bits 6-7, never CAMERA), postProcessDisabled at bit 8 and the scene layer's
// ambiguity from bit 9 (the anti-aliasing group's at 12); the image's padding bytes are written as 0. Every refusal
// leaves both outputs as they were, NOT_SUPPORTED without the project defaults included. No configuration builds the
// bindings without the renderer today (the engine needs rhi), so the case of the -NOT_SUPPORTED body of such a build
// is compiled and run nowhere yet.
//
// rendering_* (wave 3 anti-aliasing 3.6, 8): get, set and supported_msaa_sample_counts without a renderer (one
// sample, the defaults, a set that validates and has no effect: decision 14), every refused field, null pointers and
// calls off the main thread, and the renderer of a headless engine on the null device taking a set value into its
// next frame.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    constexpr int32_t NOT_SUPPORTED = to_status(bindings_error::NOT_SUPPORTED);
    constexpr int32_t INVALID_ARGUMENT = to_status(bindings_error::INVALID_ARGUMENT);
    // What a refusal must leave in the outputs: the image bytes and the sources word the caller seeded.
    constexpr std::byte SENTINEL_BYTE = std::byte{0x5A};
    constexpr u32 SENTINEL_SOURCES = 0xA5A5A5A5u;

    /// <summary>
    /// Checks that a refused call left 'image' and 'sources' at the sentinels; names the first byte written.
    /// </summary>
    void check_untouched(std::span<const std::byte> image, u32 sources) {
        const auto written = std::ranges::find_if(image, [](std::byte value) {
            return value != SENTINEL_BYTE;
        });
        const usize firstWritten = static_cast<usize>(written - image.begin());
        CAPTURE(firstWritten);
        CHECK(written == image.end());
        CHECK(sources == SENTINEL_SOURCES);
    }

    // What get must overwrite: every byte of the record, padding included.
    constexpr u8 RECORD_SENTINEL = 0xA5;

    /// <summary>
    /// A record of the given values, its padding zero.
    /// </summary>
    [[nodiscard]] conjure_anti_aliasing anti_aliasing(u32 sampleCount, u8 post, float fxaaSubpixel) noexcept {
        conjure_anti_aliasing record = {};
        record.msaa_sample_count = sampleCount;
        record.post = post;
        record.fxaa_subpixel = fxaaSubpixel;
        return record;
    }

    /// <summary>
    /// What one rendering_get_anti_aliasing call returned and wrote over a record of sentinel bytes.
    /// </summary>
    struct anti_aliasing_reading {
        int32_t status = 0;
        conjure_anti_aliasing record = {};
    };

    [[nodiscard]] anti_aliasing_reading read_anti_aliasing(conjure_native_api &api) {
        anti_aliasing_reading result = {};
        std::memset(&result.record, RECORD_SENTINEL, sizeof(result.record));
        result.status = api.rendering_get_anti_aliasing(&result.record);
        return result;
    }

    /// <summary>
    /// Checks a reading is a success holding the values, its padding written as zero.
    /// </summary>
    void check_reading(const anti_aliasing_reading &reading, u32 sampleCount, u8 post, float fxaaSubpixel) {
        CHECK(reading.status == 0);
        CHECK(reading.record.msaa_sample_count == sampleCount);
        CHECK(reading.record.post == post);
        CHECK(reading.record.fxaa_subpixel == fxaaSubpixel);
        CHECK(reading.record.pad[0] == 0);
        CHECK(reading.record.pad[1] == 0);
        CHECK(reading.record.pad[2] == 0);
    }

    /// <summary>
    /// A record rendering_set_anti_aliasing must refuse and the detail its last error names.
    /// </summary>
    struct refused_value {
        const char *what = "";
        conjure_anti_aliasing value = {};
        std::string_view message = {};
    };

    constexpr std::string_view SET_COUNT_MESSAGE =
      "rendering_set_anti_aliasing: msaa_sample_count must be 1, 2, 4 or 8";
    constexpr std::string_view SET_POST_MESSAGE = "rendering_set_anti_aliasing: post must be 0 (none) or 1 (FXAA)";
    constexpr std::string_view SET_SUBPIXEL_MESSAGE =
      "rendering_set_anti_aliasing: fxaa_subpixel must be a finite number in [0, 1]";

    /// <summary>
    /// Every kind of bad field, each with the other fields valid.
    /// </summary>
    [[nodiscard]] std::array<refused_value, 12> refused_values() noexcept {
        constexpr float NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();
        constexpr float INFINITE_VALUE = std::numeric_limits<float>::infinity();
        return {{
            {"count 0", anti_aliasing(0, 0, 0.75f), SET_COUNT_MESSAGE},
            {"count 3", anti_aliasing(3, 0, 0.75f), SET_COUNT_MESSAGE},
            {"count 16", anti_aliasing(16, 1, 0.75f), SET_COUNT_MESSAGE},
            {"count 0xFFFFFFFF (-1 from C#)", anti_aliasing(0xFFFFFFFFu, 0, 0.75f), SET_COUNT_MESSAGE},
            {"post 2", anti_aliasing(4, 2, 0.75f), SET_POST_MESSAGE},
            {"post 255", anti_aliasing(4, 255, 0.75f), SET_POST_MESSAGE},
            {"sub-pixel below 0", anti_aliasing(4, 1, -0.01f), SET_SUBPIXEL_MESSAGE},
            {"sub-pixel above 1", anti_aliasing(4, 1, 1.01f), SET_SUBPIXEL_MESSAGE},
            {"sub-pixel NaN", anti_aliasing(4, 1, NOT_A_NUMBER), SET_SUBPIXEL_MESSAGE},
            {"sub-pixel infinity", anti_aliasing(4, 1, INFINITE_VALUE), SET_SUBPIXEL_MESSAGE},
            {"sub-pixel minus infinity", anti_aliasing(4, 1, -INFINITE_VALUE), SET_SUBPIXEL_MESSAGE},
            {"two bad fields name the first", anti_aliasing(5, 9, 2.0f), SET_COUNT_MESSAGE},
        }};
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    constexpr u32 POST_PROCESS_DISABLED = 1u << 8;
    constexpr u32 POST_PROCESS_AMBIGUOUS = 1u << 9;
    constexpr u32 SHADOWS_AMBIGUOUS = 1u << 10;
    constexpr u32 SSAO_AMBIGUOUS = 1u << 11;
    constexpr u32 ANTI_ALIASING_AMBIGUOUS = 1u << 12;
    // Every bit the layout defines (render-settings design 3.5): four source pairs, the disabled flag, four ties.
    constexpr u32 DEFINED_SOURCE_BITS = 0x1FFFu;
    constexpr u32 SOURCE_PROJECT = static_cast<u32>(renderer::render_settings_source::PROJECT);
    constexpr u32 SOURCE_SCENE = static_cast<u32>(renderer::render_settings_source::SCENE);
    constexpr u32 SOURCE_CAMERA = static_cast<u32>(renderer::render_settings_source::CAMERA);
    constexpr u32 SOURCE_VOLUME = static_cast<u32>(renderer::render_settings_source::VOLUME);
    static_assert(SOURCE_VOLUME == 3);

    /// <summary>
    /// The source of one group in an outSources word.
    /// </summary>
    [[nodiscard]] u32 source_of(u32 sources, renderer::render_settings_group group) noexcept {
        return (sources >> (static_cast<u32>(group) * 2u)) & 3u;
    }

    /// <summary>
    /// The sources word of the four groups (post-process, shadows, SSAO, anti-aliasing) with no flag set.
    /// </summary>
    [[nodiscard]] constexpr u32 sources_word(
      u32 postProcess,
      u32 shadows,
      u32 ssao,
      u32 antiAliasing = SOURCE_PROJECT
    ) noexcept {
        return postProcess | (shadows << 2u) | (ssao << 4u) | (antiAliasing << 6u);
    }

    /// <summary>
    /// bare_fixture with the renderer's camera, render_settings and post_process components registered, as the
    /// engine's renderer subsystem registers them, and live project defaults (custom_render_defaults) in the context.
    /// </summary>
    struct render_fixture {
        bare_fixture base = {};
        renderer::render_defaults defaults = {};

        render_fixture() {
            CONJURE_REQUIRE_OK(renderer::register_components(core::reflect::registry()));
            constexpr ecs::component_flags SWITCHABLE = ecs::component_flags::SWITCHABLE;
            CONJURE_REQUIRE_OK(base.registry.register_component<renderer::camera_component>(SWITCHABLE));
            CONJURE_REQUIRE_OK(base.registry.register_component<renderer::render_settings_component>(SWITCHABLE));
            CONJURE_REQUIRE_OK(base.registry.register_component<renderer::post_process_component>(SWITCHABLE));
            CONJURE_REQUIRE_OK(base.registry.register_component<renderer::post_process_volume_component>(SWITCHABLE));
            defaults.set(custom_render_defaults());
            base.context.renderDefaults = &defaults;
            base.fill();
        }

        [[nodiscard]] conjure_native_api &api() noexcept {
            return base.api();
        }

        /// <summary>
        /// A scene entity carrying 'settings'.
        /// </summary>
        [[nodiscard]] ecs::entity add_settings(
          std::string_view name,
          const renderer::render_settings_component &settings
        ) {
            const ecs::entity entity = base.create(name);
            CONJURE_REQUIRE_OK(base.world.add<renderer::render_settings_component>(entity, settings));
            return entity;
        }

        /// <summary>
        /// A scene entity carrying 'camera'.
        /// </summary>
        [[nodiscard]] ecs::entity add_camera(std::string_view name, const renderer::camera_component &camera = {}) {
            const ecs::entity entity = base.create(name);
            CONJURE_REQUIRE_OK(base.world.add<renderer::camera_component>(entity, camera));
            return entity;
        }

        /// <summary>
        /// Switches a component of an entity on or off.
        /// </summary>
        template <typename ComponentType>
        void enable(ecs::entity entity, bool enabled) {
            const ecs::component_id id = base.registry.id_of<ComponentType>();
            CONJURE_REQUIRE_OK(base.world.set_component_enabled(entity, id, enabled));
        }
    };

    /// <summary>
    /// What one call returned and wrote.
    /// </summary>
    struct resolution {
        int32_t status = 0;
        renderer::render_settings_component image = {};
        std::array<std::byte, sizeof(renderer::render_settings_component)> bytes = {};  // as written, padding too
        u32 sources = 0;
    };

    /// <summary>
    /// render_resolve_settings with the native component's size and layout hash.
    /// </summary>
    [[nodiscard]] resolution resolve(conjure_native_api &api, u64 camera = 0) {
        resolution result = {};
        // Seeded with the sentinel, so a padding byte the call leaves unwritten is not 0.
        result.bytes.fill(SENTINEL_BYTE);
        const core::reflect::type_info *info = core::reflect::type_info_of<renderer::render_settings_component>();
        REQUIRE(info != nullptr);
        result.status = api.render_resolve_settings(
          camera,
          result.bytes.data(),
          static_cast<int32_t>(result.bytes.size()),
          info->layout_hash(),
          &result.sources
        );
        std::memcpy(&result.image, result.bytes.data(), result.bytes.size());
        return result;
    }

    /// <summary>
    /// Marks the bytes the reflected fields of a struct cover, from 'offset', nested structs field by field.
    /// </summary>
    void mark_field_bytes(const core::reflect::type_info &info, usize offset, std::span<bool> covered) {
        for (const core::reflect::field_info &field : info.fields) {
            const usize start = offset + field.offset;
            if (field.kind == core::reflect::field_kind::STRUCT) {
                REQUIRE(field.structType != nullptr);
                mark_field_bytes(*field.structType, start, covered);
                continue;
            }
            REQUIRE(start + field.size <= covered.size());
            std::fill_n(covered.begin() + static_cast<std::ptrdiff_t>(start), field.size, true);
        }
    }

    /// <summary>
    /// The offsets of the padding bytes of render_settings_component: the bytes no field covers.
    /// </summary>
    [[nodiscard]] std::vector<usize> image_padding_offsets() {
        const core::reflect::type_info *info = core::reflect::type_info_of<renderer::render_settings_component>();
        REQUIRE(info != nullptr);
        std::array<bool, sizeof(renderer::render_settings_component)> covered = {};
        mark_field_bytes(*info, 0, covered);
        std::vector<usize> padding = {};
        for (usize offset = 0; offset < covered.size(); ++offset) {
            if (!covered[offset]) {
                padding.push_back(offset);
            }
        }
        return padding;
    }

    /// <summary>
    /// What one refused call left in outputs seeded with the sentinels.
    /// </summary>
    struct refusal {
        int32_t status = 0;
        std::array<std::byte, sizeof(renderer::render_settings_component)> image = {};
        u32 sources = SENTINEL_SOURCES;
    };

    /// <summary>
    /// render_resolve_settings, as resolve() calls it, into outputs that hold the sentinels.
    /// </summary>
    [[nodiscard]] refusal resolve_refused(conjure_native_api &api, u64 camera) {
        refusal result = {};
        result.image.fill(SENTINEL_BYTE);
        const core::reflect::type_info *info = core::reflect::type_info_of<renderer::render_settings_component>();
        REQUIRE(info != nullptr);
        result.status = api.render_resolve_settings(
          camera,
          result.image.data(),
          static_cast<int32_t>(result.image.size()),
          info->layout_hash(),
          &result.sources
        );
        return result;
    }

    /// <summary>
    /// Checks the fixed part of every image: priority 0, every override flag set, every padding byte 0 (the C#
    /// mirrors spell them as Pad fields to leave 0), no bit beyond the layout's, and an anti-aliasing source that is
    /// never the camera's.
    /// </summary>
    void check_image_frame(const resolution &result) {
        CHECK(result.status == 0);
        CHECK(result.image.priority == 0);
        CHECK(result.image.overridePostProcess);
        CHECK(result.image.overrideShadows);
        CHECK(result.image.overrideSsao);
        CHECK(result.image.overrideAntiAliasing);
        // Two after the shadow group, three after the SSAO group and three inside the anti-aliasing group.
        const std::vector<usize> padding = image_padding_offsets();
        CHECK(padding.size() == 8);
        for (const usize offset : padding) {
            CAPTURE(offset);
            CHECK(result.bytes[offset] == std::byte{0});
        }
        CHECK((result.sources & ~DEFINED_SOURCE_BITS) == 0u);
        CHECK(source_of(result.sources, renderer::render_settings_group::ANTI_ALIASING) != SOURCE_CAMERA);
    }
#endif
}

TEST_SUITE("bindings/render_bindings") {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

    TEST_CASE("render_resolve_settings - the scene level without components is the project defaults") {
        render_fixture fixture = {};
        const resolution result = resolve(fixture.api());
        check_image_frame(result);
        CHECK(result.sources == sources_word(SOURCE_PROJECT, SOURCE_PROJECT, SOURCE_PROJECT));
        const renderer::render_settings expected = custom_render_defaults();
        CHECK(result.image.postProcess == expected.postProcess);
        CHECK(result.image.shadows == expected.shadows);
        CHECK(result.image.ssao == expected.ssao);
        CHECK(result.image.antiAliasing == expected.antiAliasing);
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::render_resolve_settings) == 1);
#endif
        CHECK(last_error_code() == bindings_error::NONE);
    }

    TEST_CASE("render_resolve_settings - the live project defaults are read at every call") {
        render_fixture fixture = {};
        const resolution before = resolve(fixture.api());
        check_image_frame(before);
        CHECK(before.image.ssao.enabled);
        // Changed after a call, as the editor's project settings change them: the next call sees the change.
        renderer::render_settings changed = custom_render_defaults();
        changed.ssao.enabled = false;
        fixture.defaults.set(changed);
        const resolution after = resolve(fixture.api());
        check_image_frame(after);
        CHECK_FALSE(after.image.ssao.enabled);
        CHECK(after.image.ssao.radius == 0.75f);
    }

    TEST_CASE("render_resolve_settings - each group takes its own scene winner") {
        render_fixture fixture = {};
        renderer::render_settings_component mood = {};
        mood.overridePostProcess = true;
        mood.postProcess.bloomIntensity = 0.5f;
        static_cast<void>(fixture.add_settings("mood", mood));
        renderer::render_settings_component level = {};
        level.priority = 2;
        level.overrideShadows = true;
        level.shadows.distance = 40.0f;
        static_cast<void>(fixture.add_settings("level", level));
        renderer::render_settings_component weaker = {};
        weaker.priority = 1;
        weaker.overrideShadows = true;
        weaker.shadows.distance = 500.0f;
        static_cast<void>(fixture.add_settings("weaker", weaker));

        const resolution result = resolve(fixture.api());
        check_image_frame(result);
        CHECK(source_of(result.sources, renderer::render_settings_group::POST_PROCESS) == SOURCE_SCENE);
        CHECK(source_of(result.sources, renderer::render_settings_group::SHADOWS) == SOURCE_SCENE);
        CHECK(source_of(result.sources, renderer::render_settings_group::SSAO) == SOURCE_PROJECT);
        CHECK(result.sources == sources_word(SOURCE_SCENE, SOURCE_SCENE, SOURCE_PROJECT));
        CHECK(result.image.postProcess == mood.postProcess);
        CHECK(result.image.shadows == level.shadows);
        CHECK(result.image.ssao == custom_render_defaults().ssao);
    }

    TEST_CASE("regression - code sweep W3-AA-L8 the anti-aliasing group's scene winner is reported in bits 6-7") {
        // Anti-aliasing joined the rendering-settings layers (anti-aliasing design 2.5): its group resolves like the
        // others, its source in the bits kept for it, all three fields from the winner, and no camera layer.
        render_fixture fixture = {};
        renderer::render_defaults &defaults = fixture.defaults;
        renderer::render_settings project = custom_render_defaults();
        project.antiAliasing.msaaSampleCount = 8;
        project.antiAliasing.post = renderer::post_anti_aliasing::FXAA;
        defaults.set(project);
        const resolution before = resolve(fixture.api());
        check_image_frame(before);
        CHECK(before.sources == sources_word(SOURCE_PROJECT, SOURCE_PROJECT, SOURCE_PROJECT, SOURCE_PROJECT));
        CHECK(before.image.antiAliasing == project.antiAliasing);

        renderer::render_settings_component menu = {};
        menu.overrideAntiAliasing = true;
        menu.antiAliasing.msaaSampleCount = 2;
        menu.antiAliasing.fxaaSubpixel = 0.25f;
        static_cast<void>(fixture.add_settings("menu", menu));
        const resolution after = resolve(fixture.api());
        check_image_frame(after);
        CHECK(after.sources == sources_word(SOURCE_PROJECT, SOURCE_PROJECT, SOURCE_PROJECT, SOURCE_SCENE));
        CHECK(after.image.antiAliasing == menu.antiAliasing);
        CHECK(after.image.postProcess == project.postProcess);

        // A camera's post_process component, whatever it overrides, leaves the group the scene's.
        const ecs::entity camera = fixture.add_camera("camera");
        renderer::post_process_component overrides = {};
        overrides.overridePostProcess = true;
        overrides.overrideSsao = true;
        CONJURE_REQUIRE_OK(fixture.base.world.add<renderer::post_process_component>(camera, overrides));
        const resolution viewed = resolve(fixture.api(), camera.to_u64());
        check_image_frame(viewed);
        CHECK(viewed.sources == sources_word(SOURCE_CAMERA, SOURCE_PROJECT, SOURCE_CAMERA, SOURCE_SCENE));
        CHECK(viewed.image.antiAliasing == menu.antiAliasing);
    }

    TEST_CASE("render_resolve_settings - a tie at the top priority sets the group's ambiguity bit") {
        render_fixture fixture = {};
        renderer::render_settings_component first = {};
        first.priority = 3;
        first.postProcess.bloomIntensity = 0.5f;
        first.shadows.distance = 30.0f;
        first.ssao.radius = 0.5f;
        first.antiAliasing.msaaSampleCount = 2;
        renderer::render_settings_component second = first;
        second.postProcess.bloomIntensity = 0.75f;
        second.shadows.distance = 45.0f;
        second.ssao.radius = 2.0f;
        second.antiAliasing.msaaSampleCount = 4;
        renderer::render_settings_group group = renderer::render_settings_group::POST_PROCESS;
        u32 ambiguousBit = 0;
        // Each group ties on its own, so a bit written for the wrong group fails its variant.
        SUBCASE("post-process") {
            first.overridePostProcess = true;
            second.overridePostProcess = true;
            group = renderer::render_settings_group::POST_PROCESS;
            ambiguousBit = POST_PROCESS_AMBIGUOUS;
        }
        SUBCASE("shadows") {
            first.overrideShadows = true;
            second.overrideShadows = true;
            group = renderer::render_settings_group::SHADOWS;
            ambiguousBit = SHADOWS_AMBIGUOUS;
        }
        SUBCASE("SSAO") {
            first.overrideSsao = true;
            second.overrideSsao = true;
            group = renderer::render_settings_group::SSAO;
            ambiguousBit = SSAO_AMBIGUOUS;
        }
        SUBCASE("anti-aliasing") {
            first.overrideAntiAliasing = true;
            second.overrideAntiAliasing = true;
            group = renderer::render_settings_group::ANTI_ALIASING;
            ambiguousBit = ANTI_ALIASING_AMBIGUOUS;
        }
        const u32 groupIndex = static_cast<u32>(group);
        CAPTURE(groupIndex);
        const ecs::entity a = fixture.add_settings("a", first);
        const ecs::entity b = fixture.add_settings("b", second);
        const scene::guid *guidA = fixture.base.world.get<scene::guid>(a);
        const scene::guid *guidB = fixture.base.world.get<scene::guid>(b);
        REQUIRE(guidA != nullptr);
        REQUIRE(guidB != nullptr);

        const resolution result = resolve(fixture.api());
        check_image_frame(result);
        CHECK(result.sources == ((SOURCE_SCENE << (groupIndex * 2u)) | ambiguousBit));
        CHECK(source_of(result.sources, group) == SOURCE_SCENE);
        // The lowest scene guid wins the tie; the other groups stay the project's.
        const renderer::render_settings_component &winner = guidA->value < guidB->value ? first : second;
        const renderer::render_settings project = custom_render_defaults();
        CHECK(result.image.postProcess == (first.overridePostProcess ? winner.postProcess : project.postProcess));
        CHECK(result.image.shadows == (first.overrideShadows ? winner.shadows : project.shadows));
        CHECK(result.image.ssao == (first.overrideSsao ? winner.ssao : project.ssao));
        CHECK(result.image.antiAliasing == (first.overrideAntiAliasing ? winner.antiAliasing : project.antiAliasing));
    }

    TEST_CASE("render_resolve_settings - disabled, inactive and flagless components take part in no group") {
        render_fixture fixture = {};
        renderer::render_settings_component strong = {};
        strong.priority = 10;
        strong.overridePostProcess = true;
        strong.overrideShadows = true;
        strong.overrideSsao = true;
        strong.overrideAntiAliasing = true;
        strong.postProcess.bloomEnabled = false;
        const ecs::entity disabled = fixture.add_settings("disabled", strong);
        CONJURE_REQUIRE_OK(fixture.base.active().set_enabled(disabled, false));
        const ecs::entity parent = fixture.base.create("parent");
        const ecs::entity child = fixture.base.create("child", parent);
        CONJURE_REQUIRE_OK(fixture.base.world.add<renderer::render_settings_component>(child, strong));
        CONJURE_REQUIRE_OK(fixture.base.active().set_enabled(parent, false));
        REQUIRE(fixture.base.world.has<scene::inactive>(child));
        renderer::render_settings_component flagless = {};
        flagless.priority = 20;
        flagless.postProcess.bloomEnabled = false;
        static_cast<void>(fixture.add_settings("flagless", flagless));

        const resolution result = resolve(fixture.api());
        check_image_frame(result);
        CHECK(result.sources == sources_word(SOURCE_PROJECT, SOURCE_PROJECT, SOURCE_PROJECT));
        CHECK(result.image.postProcess == custom_render_defaults().postProcess);

        // Enabled again, the strong component wins every group.
        CONJURE_REQUIRE_OK(fixture.base.active().set_enabled(disabled, true));
        const resolution enabled = resolve(fixture.api());
        check_image_frame(enabled);
        CHECK(enabled.sources == sources_word(SOURCE_SCENE, SOURCE_SCENE, SOURCE_SCENE, SOURCE_SCENE));
        CHECK_FALSE(enabled.image.postProcess.bloomEnabled);
    }

    TEST_CASE("render_resolve_settings - a volume samples current parent and camera poses before propagation") {
        render_fixture fixture = {};
        auto &active = fixture.base.active();
        const auto parent = fixture.base.create("wall");
        const auto child = fixture.base.create("cave", parent);
        const auto eye = fixture.add_camera("eye");
        const auto other = fixture.add_camera("other");
        renderer::post_process_volume_component cave = {};
        cave.offset.x = 3.0f;
        cave.fadeDistance = 2.0f;
        cave.overrideExposureCompensation = true;
        cave.exposureCompensation = -4.0f;
        cave.overrideBloomEnabled = true;
        cave.bloomEnabled = false;
        CONJURE_REQUIRE_OK(fixture.base.world.add<renderer::post_process_volume_component>(child, cave));

        // The parent's scale moves the centre to 16 and doubles the half-width. The fade stays two metres.
        scene::local_transform wall = {};
        wall.position.x = 10.0f;
        wall.scale.x = 2.0f;
        CONJURE_REQUIRE_OK(active.set_local_transform(parent, wall));
        scene::local_transform at = {};
        at.position.x = 19.0f;
        CONJURE_REQUIRE_OK(active.set_local_transform(eye, at));
        const auto halfway = resolve(fixture.api(), eye.to_u64());
        check_image_frame(halfway);
        CHECK(halfway.image.postProcess.exposureCompensation == -2.0f);
        CHECK_FALSE(halfway.image.postProcess.bloomEnabled);
        CHECK(halfway.sources == sources_word(SOURCE_VOLUME, SOURCE_PROJECT, SOURCE_PROJECT));
        CHECK(resolve(fixture.api(), other.to_u64()).sources == 0u);
        CHECK(resolve(fixture.api()).sources == 0u);

        wall.position.x += 1.0f;
        CONJURE_REQUIRE_OK(active.set_local_transform(parent, wall));
        CHECK(resolve(fixture.api(), eye.to_u64()).image.postProcess.exposureCompensation == -4.0f);
        CONJURE_REQUIRE_OK(active.set_enabled(parent, false));
        CHECK(resolve(fixture.api(), eye.to_u64()).sources == 0u);
        CONJURE_REQUIRE_OK(active.set_enabled(parent, true));
        CONJURE_REQUIRE_OK(active.set_enabled(child, false));
        CHECK(resolve(fixture.api(), eye.to_u64()).sources == 0u);
        CONJURE_REQUIRE_OK(active.set_enabled(child, true));
        CHECK(resolve(fixture.api(), eye.to_u64()).sources == sources_word(SOURCE_VOLUME, 0, 0));
        at.position.x = 21.0f;
        CONJURE_REQUIRE_OK(active.set_local_transform(eye, at));
        CHECK(resolve(fixture.api(), eye.to_u64()).sources == 0u);
    }

    TEST_CASE("render_resolve_settings - camera priority and volume contributions update even for equal values") {
        render_fixture fixture = {};
        const auto eye = fixture.add_camera("eye");
        const auto room = fixture.base.create("room");
        auto &world = fixture.base.world;
        renderer::post_process_component own = {};
        own.overridePostProcess = true;
        own.overrideSsao = true;
        own.priority = -2;
        own.postProcess.manualEv100 = 2.0f;
        CONJURE_REQUIRE_OK(world.add<renderer::post_process_component>(eye, own));
        renderer::post_process_volume_component local = {};
        local.priority = -1;
        local.overrideManualEv100 = true;
        local.manualEv100 = 2.0f;
        local.overrideSsaoEnabled = true;
        local.ssaoEnabled = false;
        CONJURE_REQUIRE_OK(world.add<renderer::post_process_volume_component>(room, local));
        const auto sample = [&] { return resolve(fixture.api(), eye.to_u64()); };
        CHECK(sample().sources == sources_word(SOURCE_VOLUME, 0, SOURCE_VOLUME));
        CHECK_FALSE(sample().image.ssao.enabled);
        world.get<renderer::post_process_volume_component>(room)->manualEv100 = 3.0f;
        CHECK(sample().image.postProcess.manualEv100 == 3.0f);
        world.get<renderer::post_process_component>(eye)->priority = -1;
        CHECK(sample().sources == sources_word(SOURCE_CAMERA, 0, SOURCE_CAMERA));
        CHECK(sample().image.postProcess.manualEv100 == 2.0f);
        CHECK(sample().image.ssao.enabled);
        fixture.enable<renderer::post_process_component>(eye, false);
        CHECK(sample().image.postProcess.manualEv100 == 3.0f);
    }

    TEST_CASE("render_resolve_settings - only changed groups claim volume source before camera overrides") {
        render_fixture fixture = {};
        using volume = renderer::post_process_volume_component;
        const auto cave = fixture.base.create("cave");
        renderer::camera_component camera = {};
        camera.postProcess = false;
        const auto eye = fixture.add_camera("eye", camera);
        volume local = {};
        local.overrideSsaoEnabled = true;
        local.ssaoEnabled = false;
        local.overrideBloomIntensity = true;
        local.bloomIntensity = custom_render_defaults().postProcess.bloomIntensity;
        local.fadeDistance = 2.0f;
        auto &world = fixture.base.world;
        CONJURE_REQUIRE_OK(world.add<volume>(cave, local));
        scene::local_transform at = {};
        at.position.x = 2.5f;
        CONJURE_REQUIRE_OK(fixture.base.active().set_local_transform(eye, at));
        const auto faint = resolve(fixture.api(), eye.to_u64());
        check_image_frame(faint);
        CHECK(faint.sources == POST_PROCESS_DISABLED);
        CHECK(faint.image.ssao.enabled);
        at.position.x = 2.0f;
        CONJURE_REQUIRE_OK(fixture.base.active().set_local_transform(eye, at));
        const auto middle = resolve(fixture.api(), eye.to_u64());
        CHECK(middle.sources == (sources_word(0, 0, SOURCE_VOLUME) | POST_PROCESS_DISABLED));
        CHECK_FALSE(middle.image.ssao.enabled);

        auto *stored = world.get<volume>(cave);
        REQUIRE(stored != nullptr);
        stored->bloomIntensity = 0.5f;
        renderer::post_process_component replacement = {};
        replacement.overrideSsao = true;
        CONJURE_REQUIRE_OK(world.add<renderer::post_process_component>(eye, replacement));
        const auto own = resolve(fixture.api(), eye.to_u64());
        CHECK(own.sources == (sources_word(SOURCE_VOLUME, 0, SOURCE_CAMERA) | POST_PROCESS_DISABLED));
        CHECK(own.image.ssao.enabled);
        fixture.enable<volume>(cave, false);
        const auto switchedOff = resolve(fixture.api(), eye.to_u64());
        CHECK(switchedOff.sources == (sources_word(0, 0, SOURCE_CAMERA) | POST_PROCESS_DISABLED));
        fixture.enable<volume>(cave, true);
        CHECK(resolve(fixture.api(), eye.to_u64()).sources == own.sources);
        CONJURE_REQUIRE_OK(world.remove<volume>(cave));
        const auto removed = resolve(fixture.api(), eye.to_u64());
        CHECK(removed.sources == (sources_word(0, 0, SOURCE_CAMERA) | POST_PROCESS_DISABLED));
        CHECK(removed.image.postProcess == custom_render_defaults().postProcess);
    }

    TEST_CASE("render_resolve_settings - a camera's post_process groups have source CAMERA") {
        render_fixture fixture = {};
        renderer::render_settings_component sceneSettings = {};
        sceneSettings.overridePostProcess = true;
        sceneSettings.overrideSsao = true;
        sceneSettings.postProcess.exposureCompensation = -1.0f;
        sceneSettings.ssao.intensity = 2.0f;
        static_cast<void>(fixture.add_settings("scene", sceneSettings));
        const ecs::entity camera = fixture.add_camera("camera");

        SUBCASE("a camera without post_process resolves the scene level") {
            const resolution result = resolve(fixture.api(), camera.to_u64());
            check_image_frame(result);
            CHECK(result.sources == sources_word(SOURCE_SCENE, SOURCE_PROJECT, SOURCE_SCENE));
            CHECK(result.image.postProcess == sceneSettings.postProcess);
        }
        SUBCASE("the post-process override replaces that group only") {
            renderer::post_process_component overrides = {};
            overrides.overridePostProcess = true;
            overrides.postProcess.exposureCompensation = 2.0f;
            overrides.ssao.radius = 9.0f;
            CONJURE_REQUIRE_OK(fixture.base.world.add<renderer::post_process_component>(camera, overrides));
            const resolution result = resolve(fixture.api(), camera.to_u64());
            check_image_frame(result);
            CHECK(result.sources == sources_word(SOURCE_CAMERA, SOURCE_PROJECT, SOURCE_SCENE));
            CHECK(result.image.postProcess == overrides.postProcess);
            CHECK(result.image.ssao == sceneSettings.ssao);
            // The scene level does not see a camera's component.
            const resolution sceneLevel = resolve(fixture.api());
            CHECK(sceneLevel.sources == sources_word(SOURCE_SCENE, SOURCE_PROJECT, SOURCE_SCENE));
            CHECK(sceneLevel.image.postProcess == sceneSettings.postProcess);
        }
        SUBCASE("both overrides replace both groups; shadows stay the scene's") {
            renderer::post_process_component overrides = {};
            overrides.overridePostProcess = true;
            overrides.overrideSsao = true;
            overrides.ssao.enabled = false;
            CONJURE_REQUIRE_OK(fixture.base.world.add<renderer::post_process_component>(camera, overrides));
            const resolution result = resolve(fixture.api(), camera.to_u64());
            check_image_frame(result);
            CHECK(result.sources == sources_word(SOURCE_CAMERA, SOURCE_PROJECT, SOURCE_CAMERA));
            CHECK(result.image.ssao == overrides.ssao);
            CHECK(result.image.shadows == custom_render_defaults().shadows);
        }
        SUBCASE("a post_process on an entity without a camera changes nothing") {
            const ecs::entity orphan = fixture.base.create("orphan");
            renderer::post_process_component overrides = {};
            overrides.overridePostProcess = true;
            overrides.postProcess.bloomEnabled = false;
            CONJURE_REQUIRE_OK(fixture.base.world.add<renderer::post_process_component>(orphan, overrides));
            const resolution result = resolve(fixture.api());
            check_image_frame(result);
            CHECK(result.sources == sources_word(SOURCE_SCENE, SOURCE_PROJECT, SOURCE_SCENE));
            CHECK(result.image.postProcess == sceneSettings.postProcess);
        }
    }

    TEST_CASE("render_resolve_settings - a component that is switched off takes part in nothing") {
        render_fixture fixture = {};
        renderer::render_settings_component sceneSettings = {};
        sceneSettings.overridePostProcess = true;
        sceneSettings.postProcess.exposureCompensation = -1.0f;
        const ecs::entity look = fixture.add_settings("scene", sceneSettings);
        const ecs::entity camera = fixture.add_camera("camera");
        renderer::post_process_component overrides = {};
        overrides.overridePostProcess = true;
        overrides.postProcess.exposureCompensation = 2.0f;
        CONJURE_REQUIRE_OK(fixture.base.world.add<renderer::post_process_component>(camera, overrides));

        SUBCASE("render_settings: the project defaults are in effect") {
            fixture.enable<renderer::render_settings_component>(look, false);
            const resolution off = resolve(fixture.api());
            check_image_frame(off);
            CHECK(off.sources == sources_word(SOURCE_PROJECT, SOURCE_PROJECT, SOURCE_PROJECT));
            CHECK(off.image.postProcess == custom_render_defaults().postProcess);
            fixture.enable<renderer::render_settings_component>(look, true);
            const resolution on = resolve(fixture.api());
            CHECK(on.sources == sources_word(SOURCE_SCENE, SOURCE_PROJECT, SOURCE_PROJECT));
            CHECK(on.image.postProcess == sceneSettings.postProcess);
        }
        SUBCASE("post_process: the camera shows the scene's settings") {
            fixture.enable<renderer::post_process_component>(camera, false);
            const resolution off = resolve(fixture.api(), camera.to_u64());
            check_image_frame(off);
            CHECK(off.sources == sources_word(SOURCE_SCENE, SOURCE_PROJECT, SOURCE_PROJECT));
            CHECK(off.image.postProcess == sceneSettings.postProcess);
            fixture.enable<renderer::post_process_component>(camera, true);
            const resolution on = resolve(fixture.api(), camera.to_u64());
            CHECK(on.sources == sources_word(SOURCE_CAMERA, SOURCE_PROJECT, SOURCE_PROJECT));
            CHECK(on.image.postProcess == overrides.postProcess);
        }
        SUBCASE("a camera that is named still answers while it is off") {
            fixture.enable<renderer::camera_component>(camera, false);
            const resolution off = resolve(fixture.api(), camera.to_u64());
            check_image_frame(off);
            CHECK(off.sources == sources_word(SOURCE_CAMERA, SOURCE_PROJECT, SOURCE_PROJECT));
            CHECK(off.image.postProcess == overrides.postProcess);
        }
    }

    TEST_CASE("render_resolve_settings - a camera with postProcess off reports the configured values and bit 8") {
        render_fixture fixture = {};
        renderer::camera_component off = {};
        off.postProcess = false;
        const ecs::entity camera = fixture.add_camera("camera", off);
        renderer::post_process_component overrides = {};
        overrides.overrideSsao = true;
        overrides.ssao.radius = 2.0f;
        CONJURE_REQUIRE_OK(fixture.base.world.add<renderer::post_process_component>(camera, overrides));

        const resolution result = resolve(fixture.api(), camera.to_u64());
        check_image_frame(result);
        CHECK(result.sources == (sources_word(SOURCE_PROJECT, SOURCE_PROJECT, SOURCE_CAMERA) | POST_PROCESS_DISABLED));
        // The configured values, not the hard-off ones the view renders with.
        CHECK(result.image.postProcess == custom_render_defaults().postProcess);
        CHECK(result.image.ssao.radius == 2.0f);
        CHECK(result.image.ssao.enabled);
        // The scene level never carries the flag.
        const resolution sceneLevel = resolve(fixture.api());
        CHECK((sceneLevel.sources & POST_PROCESS_DISABLED) == 0u);
    }

    TEST_CASE("render_resolve_settings - an out-of-range component value is reported unsanitised") {
        render_fixture fixture = {};
        renderer::render_settings_component extreme = {};
        extreme.overridePostProcess = true;
        extreme.postProcess.reinhardWhitePoint = 0.0f;
        static_cast<void>(fixture.add_settings("extreme", extreme));
        const resolution result = resolve(fixture.api());
        check_image_frame(result);
        // The renderer clamps the value when it renders; the entry reports what is configured.
        CHECK(result.image.postProcess.reinhardWhitePoint == 0.0f);
    }

    TEST_CASE("render_resolve_settings - refuses null outputs, a wrong size and a wrong layout hash") {
        render_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const core::reflect::type_info *info = core::reflect::type_info_of<renderer::render_settings_component>();
        REQUIRE(info != nullptr);
        const u64 hash = info->layout_hash();
        const int32_t size = static_cast<int32_t>(sizeof(renderer::render_settings_component));
        // Eight bytes beyond the image catch a write of the longer size.
        std::array<std::byte, sizeof(renderer::render_settings_component) + 8> image = {};
        image.fill(SENTINEL_BYTE);
        u32 sources = SENTINEL_SOURCES;

        SUBCASE("null settings") {
            CHECK(api.render_resolve_settings(0, nullptr, size, hash, &sources) == INVALID_ARGUMENT);
        }
        SUBCASE("null sources") {
            CHECK(api.render_resolve_settings(0, image.data(), size, hash, nullptr) == INVALID_ARGUMENT);
        }
        SUBCASE("a size one byte short") {
            CHECK(api.render_resolve_settings(0, image.data(), size - 1, hash, &sources) == INVALID_ARGUMENT);
        }
        SUBCASE("a size one byte long") {
            CHECK(api.render_resolve_settings(0, image.data(), size + 1, hash, &sources) == INVALID_ARGUMENT);
        }
        SUBCASE("a negative size") {
            CHECK(api.render_resolve_settings(0, image.data(), -1, hash, &sources) == INVALID_ARGUMENT);
        }
        SUBCASE("another layout hash") {
            CHECK(api.render_resolve_settings(0, image.data(), size, hash ^ 1u, &sources) == INVALID_ARGUMENT);
        }
        CHECK(last_error_code() == bindings_error::INVALID_ARGUMENT);
        CHECK(last_error_message().starts_with("render_resolve_settings: "));
        check_untouched(image, sources);
    }

    TEST_CASE("render_resolve_settings - a dead camera and an entity without a camera component are refused") {
        render_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const ecs::entity plain = fixture.base.create("plain");
        renderer::post_process_component overrides = {};
        overrides.overridePostProcess = true;
        CONJURE_REQUIRE_OK(fixture.base.world.add<renderer::post_process_component>(plain, overrides));
        const ecs::entity doomed = fixture.add_camera("doomed");
        CONJURE_REQUIRE_OK(fixture.base.active().destroy_now(doomed));

        SUBCASE("dead") {
            const refusal result = resolve_refused(api, doomed.to_u64());
            CHECK(result.status == to_status(bindings_error::ENTITY_NOT_ALIVE));
            CHECK(last_error_code() == bindings_error::ENTITY_NOT_ALIVE);
            check_untouched(result.image, result.sources);
        }
        SUBCASE("no camera component") {
            const refusal result = resolve_refused(api, plain.to_u64());
            CHECK(result.status == to_status(bindings_error::COMPONENT_MISSING));
            CHECK(last_error_message() == "render_resolve_settings: camera");
            check_untouched(result.image, result.sources);
        }
        // A refusal leaves nothing behind: the scene level resolves as before.
        CHECK(resolve(api).status == 0);
    }

    TEST_CASE("render_resolve_settings - without the project defaults the entry answers NOT_SUPPORTED") {
        render_fixture fixture = {};
        fixture.base.context.renderDefaults = nullptr;
        fixture.base.fill();
        CHECK(group_available("render", fixture.base.context));
        CHECK(is_implementation_installed(fixture.api(), native_function_id::render_resolve_settings));
        const refusal result = resolve_refused(fixture.api(), 0);
        CHECK(result.status == NOT_SUPPORTED);
        CHECK(last_error_message() == "render_resolve_settings: render defaults unavailable");
        check_untouched(result.image, result.sources);
    }

    TEST_CASE("render_resolve_settings - off the main thread the entry answers WRONG_THREAD") {
        render_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        const core::reflect::type_info *info = core::reflect::type_info_of<renderer::render_settings_component>();
        REQUIRE(info != nullptr);
        const u64 hash = info->layout_hash();
        refusal result = {};
        result.image.fill(SENTINEL_BYTE);
        {
            // The guard asserts and logs, then returns the status itself; only the assert depends on the build.
#if CONJURE_ASSERTS_ENABLED
            expect_assert guard = {};
#endif
            core::jobs::dedicated_thread caller("render-off-main", [&api, &result, hash](std::stop_token) {
                result.status = api.render_resolve_settings(
                  0,
                  result.image.data(),
                  static_cast<int32_t>(result.image.size()),
                  hash,
                  &result.sources
                );
            });
            caller.join();
#if CONJURE_ASSERTS_ENABLED
            CHECK(guard.count() == 1);
#endif
        }
        CHECK(result.status == to_status(bindings_error::WRONG_THREAD));
        check_untouched(result.image, result.sources);
        // The last-error buffer belongs to the main thread: the off-thread call leaves it alone.
        CHECK(last_error_code() == bindings_error::NONE);
    }

    TEST_CASE("regression - code sweep W3-RS-L3 a script reads the project, scene and camera layers in effect") {
        render_fixture fixture = {};
        renderer::render_settings_component sceneSettings = {};
        sceneSettings.overrideShadows = true;
        sceneSettings.shadows.distance = 25.0f;
        static_cast<void>(fixture.add_settings("scene", sceneSettings));
        const ecs::entity camera = fixture.add_camera("camera");
        renderer::post_process_component overrides = {};
        overrides.overridePostProcess = true;
        overrides.postProcess.exposure = renderer::exposure_mode::MANUAL;
        CONJURE_REQUIRE_OK(fixture.base.world.add<renderer::post_process_component>(camera, overrides));

        const resolution result = resolve(fixture.api(), camera.to_u64());
        check_image_frame(result);
        CHECK(result.sources == sources_word(SOURCE_CAMERA, SOURCE_SCENE, SOURCE_PROJECT));
        CHECK(result.image.postProcess.exposure == renderer::exposure_mode::MANUAL);
        CHECK(result.image.shadows.distance == 25.0f);
        CHECK(result.image.ssao == custom_render_defaults().ssao);
    }

#endif

    TEST_CASE("render_resolve_settings - answers NOT_SUPPORTED in a build without the renderer") {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        MESSAGE(
          "this build has the renderer; no configuration builds the bindings without the renderer "
          "(CONJURE_WITH_RENDERER OFF also removes rhi and so the engine), so this branch is compiled nowhere"
        );
#else
        // sizeof(renderer::render_settings_component), whose header this build does not have.
        constexpr usize RENDER_SETTINGS_IMAGE_SIZE = 100;
        bare_fixture fixture = {};
        conjure_native_api &api = fixture.api();
        CHECK(group_compiled("render"));
        CHECK(is_implementation_installed(api, native_function_id::render_resolve_settings));
        std::array<std::byte, RENDER_SETTINGS_IMAGE_SIZE> image = {};
        image.fill(SENTINEL_BYTE);
        u32 sources = SENTINEL_SOURCES;
        const int32_t status =
          api.render_resolve_settings(0, image.data(), static_cast<int32_t>(image.size()), 0, &sources);
        CHECK(status == NOT_SUPPORTED);
        CHECK(last_error_message() == "render_resolve_settings: renderer unavailable");
        check_untouched(image, sources);
#endif
    }

    TEST_CASE("rendering_get_anti_aliasing - without a renderer it reports the defaults with zero padding") {
        // Decision 14: with nothing rendering there is no active setting, so the defaults are what is in effect.
        bare_fixture fixture = {};
        REQUIRE(fixture.context.renderer == nullptr);
        clear_last_error();
        const anti_aliasing_reading reading = read_anti_aliasing(fixture.api());
        check_reading(reading, 1, 0, 0.75f);
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::rendering_get_anti_aliasing) == 1);
#endif
        CHECK(last_error_code() == bindings_error::NONE);
    }

    TEST_CASE("rendering_supported_msaa_sample_counts - without a renderer it is one sample") {
        bare_fixture fixture = {};
        clear_last_error();
        CHECK(fixture.api().rendering_supported_msaa_sample_counts() == 1u);
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::rendering_supported_msaa_sample_counts) == 1);
#endif
        CHECK(last_error_code() == bindings_error::NONE);
    }

    TEST_CASE("rendering_set_anti_aliasing - without a renderer a valid value succeeds with no effect") {
        bare_fixture fixture = {};
        clear_last_error();
        conjure_anti_aliasing padded = anti_aliasing(2, 1, 0.5f);
        padded.pad[0] = 0xFF;
        padded.pad[2] = 0x01;
        const std::array<conjure_anti_aliasing, 6> accepted = {
          anti_aliasing(1, 0, 0.75f), anti_aliasing(2, 1, 0.0f), anti_aliasing(4, 0, 1.0f),
          anti_aliasing(8, 1, 0.3f), anti_aliasing(4, 1, -0.0f), padded,
        };
        for (usize index = 0; index < accepted.size(); ++index) {
            CAPTURE(index);
            CHECK(fixture.api().rendering_set_anti_aliasing(&accepted[index]) == 0);
            CHECK(last_error_code() == bindings_error::NONE);
            check_reading(read_anti_aliasing(fixture.api()), 1, 0, 0.75f);
        }
    }

    TEST_CASE("rendering_set_anti_aliasing - each invalid field is INVALID_ARGUMENT naming the field") {
        bare_fixture fixture = {};
        for (const refused_value &entry : refused_values()) {
            CAPTURE(entry.what);
            clear_last_error();
            CHECK(fixture.api().rendering_set_anti_aliasing(&entry.value) == INVALID_ARGUMENT);
            CHECK(last_error_code() == bindings_error::INVALID_ARGUMENT);
            CHECK(last_error_message() == entry.message);
        }
    }

    TEST_CASE("rendering_* - a null record is INVALID_ARGUMENT") {
        bare_fixture fixture = {};
        CHECK(fixture.api().rendering_get_anti_aliasing(nullptr) == INVALID_ARGUMENT);
        CHECK(last_error_message() == "rendering_get_anti_aliasing: null output");
        CHECK(fixture.api().rendering_set_anti_aliasing(nullptr) == INVALID_ARGUMENT);
        CHECK(last_error_message() == "rendering_set_anti_aliasing: null value");
        clear_last_error();
    }

    TEST_CASE("rendering_* - off the main thread get and set answer WRONG_THREAD and supported one sample") {
        bare_fixture fixture = {};
        clear_last_error();
        conjure_native_api &api = fixture.api();
        const conjure_anti_aliasing value = anti_aliasing(4, 1, 0.5f);
        conjure_anti_aliasing written = anti_aliasing(2, 0, 0.25f);
        int32_t getStatus = 0;
        int32_t setStatus = 0;
        uint32_t supported = 0;
        {
            // The guard asserts and logs, then answers itself; only the assert depends on the build.
#if CONJURE_ASSERTS_ENABLED
            expect_assert guard = {};
#endif
            core::jobs::dedicated_thread caller(
              "rendering-off-main",
              [&api, &value, &written, &getStatus, &setStatus, &supported](std::stop_token) {
                  getStatus = api.rendering_get_anti_aliasing(&written);
                  setStatus = api.rendering_set_anti_aliasing(&value);
                  supported = api.rendering_supported_msaa_sample_counts();
              }
            );
            caller.join();
#if CONJURE_ASSERTS_ENABLED
            CHECK(guard.count() == 3);
#endif
        }
        CHECK(getStatus == to_status(bindings_error::WRONG_THREAD));
        CHECK(setStatus == to_status(bindings_error::WRONG_THREAD));
        CHECK(supported == 1u);
        // Nothing was written, and the last-error buffer belongs to the main thread.
        CHECK(written.msaa_sample_count == 2);
        CHECK(written.fxaa_subpixel == 0.25f);
        CHECK(last_error_code() == bindings_error::NONE);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("sprite_animation_read_frame - copies only a live synced pose through the installed table") {
        renderer::sprite_playbacks playbacks = {};
        bare_fixture fixture = {};
        fixture.context.spritePlaybacks = &playbacks;
        fixture.fill();
        const auto actor = fixture.create("Runner");
        const u64 id = actor.to_u64();
        std::array<char, 6> bytes = {};
        u64 clip = 1;
        u64 run = 1;
        u64 total = 1;
        u64 latest = 1;
        i32 index = 1;
        i32 count = 1;
        f64 position = 1.0;
        const auto read = [&](i32 capacity) {
            return fixture.api().sprite_animation_read_frame(
              id, bytes.data(), capacity, &clip, &run, &total, &latest, &index, &count, &position
            );
        };
        CHECK(read(-1) == INVALID_ARGUMENT);
        CHECK(fixture.api().sprite_animation_read_frame(
          id, nullptr, 0, &clip, &run, &total, &latest, &index, &count, nullptr
        ) == INVALID_ARGUMENT);
        clear_last_error();
        const auto absent = [&]() {
            CHECK(read(6) == 0);
            CHECK(index == 0);
            CHECK(count == 0);
            CHECK(clip == 0);
            CHECK(run == 0);
            CHECK(total == 0);
            CHECK(latest == 0);
            CHECK(position == 0.0);
        };
        absent();
        playbacks.syncNumber = 7;
        auto &clock = playbacks.entries[id];
        clock.lastSync = 7;
        clock.shownName = core::string_id::intern("Reach");
        clock.usingClip = true;
        clock.selected = core::string_id::intern("Run").hash();
        clock.first = 4;
        clock.last = 7;
        clock.fps = 8;
        clock.runStart = 3;
        clock.entries = 11;
        clock.enteredThisSync = 6;
        clock.playing = true;
        clock.cursor = 2.5;
        CHECK(read(2) == 5);
        CHECK(std::string_view(bytes.data(), 2) == "Re");
        CHECK(bytes[2] == 0);
        i32 length = 0;
        CONJURE_CHECK_NO_ALLOCATIONS(length = read(6));
        CHECK(length == 5);
        CHECK(std::string_view(bytes.data(), 5) == "Reach");
        CHECK(clip == clock.selected);
        CHECK(index == 3);
        CHECK(count == 4);
        CHECK(run == 3);
        CHECK(total == 11);
        CHECK(latest == 6);
        CHECK(position == 0.3125);
        ++playbacks.syncNumber;
        absent();
        clock.lastSync = playbacks.syncNumber;
        clock.usingClip = false;
        CHECK(read(6) == 5);
        CHECK(index == 0);
        CHECK(run == 0);
        CHECK(total == 0);
        CHECK(position == 0.0);
        clock.usingClip = true;
        clock.shownName = {};
        absent();
        clock.shownName = core::string_id::intern("Reach");
        CONJURE_REQUIRE_OK(fixture.world.destroy_entity(actor));
        absent();
    }

    TEST_CASE("trail - script writes stop and resume emission even within one update") {
        headless_engine_options options = {};
        options.jobThreadCount = 0;
        options.enablePhysics = false;
        options.enableAudio = false;
        options.enableScripting = true;
        options.useNullScriptHost = true;
        options.addSubsystems = [](engine::application &app) {
            app.add_subsystem(std::make_unique<scripting_bindings_subsystem>());
        };
        headless_engine game(options);
        auto &context = game.context();
        auto &api = CONJURE_REQUIRE_NOT_NULL(context.scripting).native_api();
        auto &world = *context.world;
        auto &subsystem = CONJURE_REQUIRE_NOT_NULL(engine::renderer_subsystem::find(game.application().subsystems()));
        engine::render_extract_runner extract(context, subsystem);
        renderer::render_scene frame = {};
        const auto made = game.active_scene().create_entity(core::string_id("Stroke"));
        CONJURE_REQUIRE_OK(made);
        const auto owner = made.value();
        const auto type = world.registry().id_of<renderer::trail_component>().value;
        renderer::trail_component settings = {};
        CONJURE_REQUIRE_OK(world.add<renderer::trail_component>(owner, settings));
        const auto tick = [&](f32 x) {
            scene::local_transform pose = {};
            pose.position.x = x;
            CONJURE_REQUIRE_OK(game.active_scene().set_local_transform(owner, pose));
            game.step_frames(1, 0.025);
            extract.run(frame);
        };
        tick(0.0f);
        tick(1.0f);
        REQUIRE(frame.ribbonPoints.size() == 2);
        // Trail.Emitting uses SetComponent. No picture or fixed step sees the intermediate value.
        settings.emitting = false;
        REQUIRE(api.component_set(owner.to_u64(), type, &settings) == 1);
        settings.emitting = true;
        REQUIRE(api.component_set(owner.to_u64(), type, &settings) == 1);
        tick(2.0f);
        REQUIRE(frame.ribbonPoints.size() == 2);
        CHECK(frame.ribbonPoints.front().position.x == 1.0f);
        tick(3.0f);
        REQUIRE(frame.ribbons.size() == 2);
        REQUIRE(frame.ribbonPoints.size() == 4);
        CHECK(frame.ribbonPoints[1].position.x == 2.0f);
        CHECK(frame.ribbonPoints[2].position.x == 1.0f);
    }

    TEST_CASE("render_particles_emit - validates the count and live emitter through the installed table") {
        headless_engine_options options = {};
        options.fixedDeltaSeconds = 1.0 / 60.0;
        options.jobThreadCount = 0;
        options.enablePhysics = false;
        options.enableAudio = false;
        headless_engine engine(options);
        conjure_native_api api = scripting::make_native_api(nullptr);
        CONJURE_REQUIRE_OK(fill_native_table(api, binding_context::from(engine.context())));
        ecs::world &world = *engine.context().world;
        const auto made = world.create_entity();
        CONJURE_REQUIRE_OK(made);
        const auto owner = made.value();
        const auto id = owner.to_u64();
        CHECK(api.render_particles_emit(id, 1) == to_status(bindings_error::COMPONENT_MISSING));
        renderer::particle_emitter_component effect = {};
        effect.rate = 0.0f;
        CONJURE_REQUIRE_OK(world.add<renderer::particle_emitter_component>(owner, effect));
        CHECK(api.render_particles_emit(id, -1) == INVALID_ARGUMENT);
        CHECK(api.render_particles_emit(id, 0) == INVALID_ARGUMENT);
        CHECK(api.render_particles_emit(id, 4097) == INVALID_ARGUMENT);
        clear_last_error();
        REQUIRE(engine.renderer_enabled());
        renderer::renderer &instance = *engine.context().renderer;
        renderer::render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(32, 32);
        const auto target = instance.create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(target);
        // Keep the origin in front of the near plane. Draw one fixed step behind the simulation so the
        // first picture precedes the birth and the next shows the entire burst at its original pose.
        engine.context().scenes->transforms().set_interpolation_enabled(true);
        renderer::render_view view = {};
        view.target = target.value();
        view.cameraPosition.z = 3.0f;
        view.viewFromWorld[3].z = -3.0f;
        instance.submit_view(view);
        REQUIRE(api.render_particles_emit(id, 7) == 0);
        engine.step_frames(1);
        CHECK(instance.stats().spritesDrawn == 0);
        instance.submit_view(view);
        engine.step_frames(1);
        CHECK(instance.stats().spritesDrawn == 7);
        instance.destroy_render_target(target.value());
        CHECK(api.render_particles_emit(id, 4096) == 0);
        CONJURE_REQUIRE_OK(world.destroy_entity(owner));
        CHECK(api.render_particles_emit(id, 1) == to_status(bindings_error::ENTITY_NOT_ALIVE));
        clear_last_error();
        clear_active_context();
    }

    TEST_CASE("rendering_* - an engine's renderer takes a set value into its next frame and get reports it") {
        headless_engine_options options = {};
        options.jobThreadCount = 0;
        options.enablePhysics = false;
        options.enableAudio = false;
        headless_engine engine(options);
        // The renderer needs the shader index conjure_shaders writes, which every build with the renderer has: a
        // renderer that did not start is a failure, never a silent pass.
        REQUIRE(engine.renderer_enabled());
        renderer::renderer &instance = *engine.context().renderer;
        // The table as the bindings subsystem fills it: the engine context's renderer, copied by from().
        conjure_native_api api = scripting::make_native_api(nullptr);
        const binding_context context = binding_context::from(engine.context());
        REQUIRE(context.renderer == &instance);
        CONJURE_REQUIRE_OK(fill_native_table(api, context));

        // The null device reports every count; the entry is the renderer's mask, bit 1 included.
        CHECK(api.rendering_supported_msaa_sample_counts() == instance.supported_msaa_sample_counts());
        CHECK(api.rendering_supported_msaa_sample_counts() == (1u | 2u | 4u | 8u));
        check_reading(read_anti_aliasing(api), 1, 0, 0.75f);

        const conjure_anti_aliasing value = anti_aliasing(4, 1, 0.5f);
        REQUIRE(api.rendering_set_anti_aliasing(&value) == 0);
        CHECK(instance.anti_aliasing().msaaSampleCount == 4);
        CHECK(instance.anti_aliasing().post == renderer::post_anti_aliasing::FXAA);
        CHECK(instance.anti_aliasing().fxaaSubpixel == 0.5f);
        check_reading(read_anti_aliasing(api), 4, 1, 0.5f);

        // A refused value changes nothing. One of each refused field, without a loop: CAPTURE and SUBCASE keep doctest
        // storage alive past the engine, which its memory check would count as a leak.
        const conjure_anti_aliasing badCount = anti_aliasing(3, 0, 0.75f);
        const conjure_anti_aliasing badPost = anti_aliasing(2, 2, 0.75f);
        const conjure_anti_aliasing badSubpixel = anti_aliasing(2, 0, std::numeric_limits<float>::quiet_NaN());
        CHECK(api.rendering_set_anti_aliasing(&badCount) == INVALID_ARGUMENT);
        CHECK(api.rendering_set_anti_aliasing(&badPost) == INVALID_ARGUMENT);
        CHECK(api.rendering_set_anti_aliasing(&badSubpixel) == INVALID_ARGUMENT);
        check_reading(read_anti_aliasing(api), 4, 1, 0.5f);
        clear_last_error();

        // The next frame renders with it (headless there is no swapchain: the view draws into a target).
        renderer::render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(32, 32);
        const core::result<renderer::render_target_id> target = instance.create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(target);
        renderer::render_view view = {};
        view.target = target.value();
        instance.submit_view(view);
        engine.step_frames(1);
        CHECK(instance.stats().viewsRendered == 1);
        CHECK(instance.stats().msaaSampleCount == 4);
        instance.destroy_render_target(target.value());
        clear_active_context();
    }
#endif
}
