#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/test_environment.h"

#include "conjure/renderer/camera.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/light.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/sprite_batch.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/json_conversion.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/reflect/type_registry.h"
#include "conjure/core/random.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"

#include <array>
#include <cstddef>
#include <limits>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// components.h (docs/design/02_renderer.md 4.2, R7): plain reflected structs the engine registers
// into the ECS; this module never includes ecs. Registration, type names and the JSON round trip
// through the reflection system are what the tests pin.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;

namespace {

    template <typename T>
    [[nodiscard]] std::string to_json_text(const T &value) {
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(core::reflect::to_json(value, out));
        return out.finish();
    }

    template <typename T>
    [[nodiscard]] T from_json_text(std::string_view text) {
        const core::result<core::json::document> document = core::json::document::parse(text);
        CONJURE_REQUIRE_OK(document);
        T value = {};
        CONJURE_REQUIRE_OK(core::reflect::from_json(value, document.value().root()));
        return value;
    }

    /// <summary>
    /// A scene component overriding the groups given, with values that tell the components apart ('marker' in
    /// (0, 1]: every anti-aliasing field differs from the default; fxaaSubpixel, marker * 0.5, tells two markers
    /// apart).
    /// </summary>
    [[nodiscard]] render_settings_component scene_component(
      i32 priority,
      bool postProcess,
      bool shadows,
      bool ssao,
      f32 marker,
      bool antiAliasing = false
    ) {
        render_settings_component component = {};
        component.priority = priority;
        component.overridePostProcess = postProcess;
        component.overrideShadows = shadows;
        component.overrideSsao = ssao;
        component.overrideAntiAliasing = antiAliasing;
        component.postProcess.bloomIntensity = marker;
        component.shadows.distance = marker * 100.0f;
        component.ssao.radius = marker * 10.0f;
        component.antiAliasing.msaaSampleCount = marker < 0.5f ? 2u : 8u;
        component.antiAliasing.post = post_anti_aliasing::FXAA;
        component.antiAliasing.fxaaSubpixel = marker * 0.5f;
        return component;
    }

    [[nodiscard]] scene_settings_candidate candidate_of(
      const render_settings_component &component,
      core::uuid guid,
      u32 entityIndex
    ) {
        scene_settings_candidate candidate = {};
        candidate.component = &component;
        candidate.guid = guid;
        candidate.entityIndex = entityIndex;
        return candidate;
    }

    constexpr usize POST_PROCESS_GROUP = static_cast<usize>(render_settings_group::POST_PROCESS);
    constexpr usize SHADOWS_GROUP = static_cast<usize>(render_settings_group::SHADOWS);
    constexpr usize SSAO_GROUP = static_cast<usize>(render_settings_group::SSAO);
    constexpr usize ANTI_ALIASING_GROUP = static_cast<usize>(render_settings_group::ANTI_ALIASING);

    [[nodiscard]] post_process_settings random_post_process(core::random::engine &engine) {
        post_process_settings settings = {};
        settings.manualEv100 = core::random::uniform(engine, -30.0f, 30.0f);
        settings.exposureCompensation = core::random::uniform(engine, -12.0f, 12.0f);
        settings.adaptationSpeedUp = core::random::uniform(engine, 0.0f, 120.0f);
        settings.adaptationSpeedDown = core::random::uniform(engine, 0.0f, 120.0f);
        settings.minEv100 = core::random::uniform(engine, -20.0f, 20.0f);
        settings.maxEv100 = core::random::uniform(engine, -20.0f, 30.0f);
        settings.bloomIntensity = core::random::uniform(engine, 0.0f, 2.0f);
        settings.reinhardWhitePoint = core::random::uniform(engine, 0.0f, 200.0f);
        settings.exposure = static_cast<exposure_mode>(core::random::uniform<core::random::engine, u8>(engine, 0, 1));
        settings.tonemap = static_cast<tonemap_operator>(core::random::uniform<core::random::engine, u8>(engine, 0, 3));
        settings.agxLook = static_cast<agx_look>(core::random::uniform<core::random::engine, u8>(engine, 0, 2));
        settings.bloomEnabled = core::random::chance(engine, 0.5);
        return settings;
    }

    [[nodiscard]] ssao_settings random_ssao(core::random::engine &engine) {
        ssao_settings settings = {};
        settings.radius = core::random::uniform(engine, 0.0f, 12.0f);
        settings.intensity = core::random::uniform(engine, 0.0f, 10.0f);
        settings.thickness = core::random::uniform(engine, 0.0f, 1.5f);
        settings.enabled = core::random::chance(engine, 0.5);
        return settings;
    }
}

TEST_SUITE("renderer/components") {

    TEST_CASE("components - the defaults match the render_scene structs they map onto") {
        const mesh_renderer_component meshRenderer = {};
        CHECK_FALSE(meshRenderer.mesh.is_bound());
        CHECK(meshRenderer.mesh.id().is_null());
        CHECK(meshRenderer.layerMask == 1);
        CHECK(meshRenderer.castsShadows);
        CHECK(meshRenderer.receivesShadows);
        const sprite_component spriteValue = {};
        CONJURE_CHECK_APPROX(spriteValue.uvRect, math::vec4(0.0f, 0.0f, 1.0f, 1.0f));
        CONJURE_CHECK_APPROX(spriteValue.colour, math::vec4(1.0f));
        CHECK(spriteValue.space == sprite_space::WORLD);
        const camera_component cameraValue = {};
        CHECK(cameraValue.cameraData == camera());
        CHECK(cameraValue.layerMask == 0xFFFFFFFFu);
        CHECK(cameraValue.priority == 0);
        CHECK(cameraValue.isMain);
        CHECK(cameraValue.postProcess);
        const light_component lightValue = {};
        CHECK(lightValue.lightData == light());
        const environment_component environmentValue = {};
        CHECK(environmentValue.intensity == doctest::Approx(1.0f));
        CHECK(environmentValue.rotationRadians == doctest::Approx(0.0f));
        static_assert(std::is_trivially_copyable_v<mesh_renderer_component>, "memcpy relocated");
        static_assert(std::is_trivially_copyable_v<environment_component>, "memcpy relocated");
    }

    TEST_CASE("make_camera_view - the view is the rigid inverse of the camera's world matrix with its settings") {
        camera_component cameraValue = {};
        cameraValue.cameraData.projection = projection_type::ORTHOGRAPHIC;
        cameraValue.cameraData.orthographicHeight = 6.0f;
        cameraValue.layerMask = 0x5u;
        cameraValue.postProcess = false;

        // At (1, 2, 3), turned 90 degrees about +y (so it looks along -x) and scaled: the scale must not reach
        // the view matrix, or a scaled parent would warp the projection.
        const math::mat4 rotation = glm::rotate(math::mat4(1.0f), math::HALF_PI, math::vec3(0.0f, 1.0f, 0.0f));
        const math::mat4 worldFromCamera = glm::translate(math::mat4(1.0f), math::vec3(1.0f, 2.0f, 3.0f)) * rotation *
          glm::scale(math::mat4(1.0f), math::vec3(3.0f, 0.5f, 2.0f));
        const render_target_id target = render_target_id::from_u64(0x0000000100000007ull);
        const render_view view = make_camera_view(cameraValue, worldFromCamera, target);

        CONJURE_CHECK_APPROX(view.cameraPosition, math::vec3(1.0f, 2.0f, 3.0f));
        CHECK(view.cameraData == cameraValue.cameraData);
        CHECK(view.layerMask == 0x5u);
        CHECK(view.target == target);
        CHECK(view.flags == view_flags::NO_POST_PROCESS);
        // The camera's own position is the view-space origin, a point one unit ahead of it (along world -x)
        // is one unit down the view's -z axis, and world up stays up.
        CONJURE_CHECK_APPROX(math::vec3(view.viewFromWorld * math::vec4(1.0f, 2.0f, 3.0f, 1.0f)), math::vec3(0.0f));
        CONJURE_CHECK_APPROX(
          math::vec3(view.viewFromWorld * math::vec4(0.0f, 2.0f, 3.0f, 1.0f)),
          math::vec3(0.0f, 0.0f, -1.0f)
        );
        CONJURE_CHECK_APPROX(
          math::vec3(view.viewFromWorld * math::vec4(1.0f, 3.0f, 3.0f, 1.0f)),
          math::vec3(0.0f, 1.0f, 0.0f)
        );

        // The defaults: the swapchain, every layer, post-processing on.
        const render_view plain = make_camera_view(camera_component{}, math::mat4(1.0f));
        CHECK_FALSE(plain.target.is_valid());
        CHECK(plain.flags == view_flags::NONE);
        CHECK(plain.layerMask == 0xFFFFFFFFu);
        CONJURE_CHECK_APPROX(plain.viewFromWorld, math::mat4(1.0f));
    }

    TEST_CASE("components - the reflected type names are the documented ones") {
        CHECK(core::reflect::reflect_traits<mesh_renderer_component>::NAME == MESH_RENDERER_COMPONENT_TYPE_NAME);
        CHECK(core::reflect::reflect_traits<sprite_component>::NAME == SPRITE_COMPONENT_TYPE_NAME);
        CHECK(core::reflect::reflect_traits<camera_component>::NAME == CAMERA_COMPONENT_TYPE_NAME);
        CHECK(core::reflect::reflect_traits<light_component>::NAME == LIGHT_COMPONENT_TYPE_NAME);
        CHECK(core::reflect::reflect_traits<environment_component>::NAME == ENVIRONMENT_COMPONENT_TYPE_NAME);
        CHECK(MESH_RENDERER_COMPONENT_TYPE_NAME == "conjure.renderer.mesh_renderer");
        CHECK(SPRITE_COMPONENT_TYPE_NAME == "conjure.renderer.sprite");
        CHECK(CAMERA_COMPONENT_TYPE_NAME == "conjure.renderer.camera");
        CHECK(LIGHT_COMPONENT_TYPE_NAME == "conjure.renderer.light");
        CHECK(ENVIRONMENT_COMPONENT_TYPE_NAME == "conjure.renderer.environment");
        // The nested structs reflect under their own names so the editor can show them inline.
        CHECK(core::reflect::reflect_traits<camera>::NAME == "conjure.renderer.camera_data");
        CHECK(core::reflect::reflect_traits<light>::NAME == "conjure.renderer.light_data");
    }

    TEST_CASE("sprite_animation - only the four authored fields survive a scene round trip") {
        const sprite_animation_component initial = {};
        CHECK(initial.frame.is_null());
        CHECK(initial.clip.is_null());
        CHECK(initial.speed == 1.0f);
        CHECK(initial.loop);
        core::reflect::type_registry registry = {};
        CONJURE_REQUIRE_OK(register_components(registry));
        const auto &type = CONJURE_REQUIRE_NOT_NULL(registry.find(SPRITE_ANIMATION_COMPONENT_TYPE_NAME));
        REQUIRE(type.fields.size() == 4);
        CHECK(type.fields[0].offset == offsetof(sprite_animation_component, frame));
        CHECK(type.fields[1].offset == offsetof(sprite_animation_component, clip));
        CHECK(type.fields[2].offset == offsetof(sprite_animation_component, speed));
        CHECK(type.fields[2].attributes.min == std::optional(0.0));
        CHECK(type.fields[2].attributes.max == std::optional(16.0));
        CHECK(type.fields[3].offset == offsetof(sprite_animation_component, loop));
        sprite_animation_component authored = {};
        authored.frame = core::string_id::intern("Jump");
        authored.clip = core::string_id::intern("Run");
        authored.loop = false;
        authored.speed = 3.0f;
        sprite_playback clock = {};
        clock.stop(authored);
        REQUIRE(clock.stopped);
        const auto data = core::reflect::to_json_document(authored);
        CONJURE_REQUIRE_OK(data);
        CHECK(data.value().root().size() == 4);
        CHECK(data.value().root()["clip"].as_string() == "Run");
        sprite_animation_component back = {};
        CONJURE_REQUIRE_OK(core::reflect::from_json(back, data.value().root()));
        CHECK(back.frame == authored.frame);
        CHECK(back.clip == authored.clip);
        CHECK(back.speed == authored.speed);
        CHECK_FALSE(back.loop);
        const sprite_playback fresh = {};
        CHECK_FALSE(fresh.stopped);
        CHECK(fresh.is_playing(back));
        CHECK(sizeof(sprite_animation_component) == 24);
    }

    TEST_CASE("sprite_animation - named poses and clip requests wrap, hold, restart, and follow reimport") {
        // The sheet trailer of a cooked 4 x 2 picture, loaded in the same format a pack supplies.
        auto bytes = texture_asset::solid_colour({}, texture_colour_space::SRGB, 4, 2).write_blob();
        bytes[4] = std::byte{2};
        constexpr std::string_view SHEET =
          R"({"x":2,"names":["Idle","Jump"],"clips":[{"name":"Run","first":1,"last":2,"fps":4}]})";
        bytes.push_back(static_cast<std::byte>(SHEET.size()));
        bytes.insert(bytes.end(), 3, std::byte{0});
        for (const auto letter : SHEET) {
            bytes.push_back(static_cast<std::byte>(letter));
        }
        auto texture = texture_asset::parse_blob(bytes);
        CONJURE_REQUIRE_OK(texture);
        texture.value().set_filter(sampler_filter::POINT);
        assets::asset_slot slot = {};
        slot.id = core::uuid(41, 42);
        slot.type = assets::asset_type_traits<texture_asset>::id();
        slot.version = 1;
        sprite_component sprite = {};
        sprite.texture = assets::asset_ref<texture_asset>(slot.id, &slot);
        const math::vec4 first(0.0f, 0.0f, 0.5f, 1.0f);
        const math::vec4 last(0.5f, 0.0f, 1.0f, 1.0f);
        const auto run = core::string_id::intern("Run");
        sprite_animation_component animation = {};
        sprite_playback clock = {};
        animation.frame = core::string_id::intern("Jump");
        slot.state = assets::asset_state::LOADING;
        CHECK(clock.advance(animation, &sprite, 1.0f).empty());
        CHECK(clock.uv(sprite) == sprite.uvRect);
        slot.object = &texture.value();
        slot.state = assets::asset_state::LOADED;
        CHECK(clock.advance(animation, &sprite, 0.0f).empty());
        CHECK(clock.uv(sprite) == last);
        animation.clip = run;
        CHECK(clock.advance(animation, &sprite, 0.0f).empty());
        CHECK(clock.uv(sprite) == first);
        animation.speed = 2.0f;
        CHECK(clock.advance(animation, &sprite, 0.125f).empty());
        CHECK(clock.uv(sprite) == last);
        CHECK(clock.play(animation, sprite, run, false).empty());
        CHECK_FALSE(clock.play(animation, sprite, core::string_id::intern("Absent"), true).empty());
        CHECK(clock.advance(animation, &sprite, 0.0f).empty());
        CHECK(clock.uv(sprite) == last);
        CHECK(clock.advance(animation, &sprite, 0.375f).empty());
        CHECK(clock.uv(sprite) == first);
        animation.loop = false;
        CHECK(clock.advance(animation, &sprite, 0.25f).empty());
        CHECK_FALSE(clock.playing);
        CHECK(clock.uv(sprite) == last);
        CHECK(clock.play(animation, sprite, run, false).empty());
        CHECK(clock.advance(animation, &sprite, 0.0f).empty());
        CHECK(clock.playing);
        CHECK(clock.uv(sprite) == first);
        animation.speed = 0.0f;
        CHECK(clock.advance(animation, &sprite, 4.0f).empty());
        CHECK(clock.uv(sprite) == first);
        animation.speed = 1.0f;
        CHECK(clock.advance(animation, &sprite, 0.25f).empty());
        slot.version = 2;
        CHECK(clock.advance(animation, &sprite, 0.0f).empty());
        CHECK(clock.uv(sprite) == last);   // publishing the same frames preserves the running clip
        CHECK(clock.advance(animation, &sprite, 0.25f).empty());
        CHECK(clock.play(animation, sprite, run, true).empty());
        CHECK(clock.advance(animation, &sprite, 0.0f).empty());
        CHECK(clock.uv(sprite) == first);
        clock.stop(animation);
        CHECK(clock.playing);   // the last sync, until the next one applies Stop
        CHECK(clock.play(animation, sprite, run, false).empty());
        CHECK(clock.advance(animation, &sprite, 0.0f).empty());
        CHECK(clock.playing);   // Play after Stop in one script update must take effect
        CHECK(clock.uv(sprite) == first);
        clock.stop(animation);
        CHECK(clock.advance(animation, &sprite, 0.0f).empty());
        CHECK_FALSE(clock.playing);
        CHECK(clock.uv(sprite) == last);
        animation.frame = core::string_id::intern("Removed");
        CHECK_FALSE(clock.advance(animation, &sprite, 0.0f).empty());
        CHECK(clock.advance(animation, &sprite, 0.0f).empty());
        CHECK(clock.uv(sprite) == sprite.uvRect);
        CHECK_FALSE(clock.advance(animation, nullptr, 0.0f).empty());
        CHECK(clock.advance(animation, nullptr, 0.0f).empty());
    }

    TEST_CASE("sprite_playback - the shown cell follows UVs across skips and sheet changes") {
        const auto picture = [](std::string_view sheet) {
            auto bytes = texture_asset::solid_colour({}, texture_colour_space::SRGB, 10, 2).write_blob();
            bytes[4] = std::byte{2};
            bytes.push_back(static_cast<std::byte>(sheet.size()));
            bytes.insert(bytes.end(), 3, std::byte{0});
            for (const auto letter : sheet) {
                bytes.push_back(static_cast<std::byte>(letter));
            }
            return texture_asset::parse_blob(bytes);
        };
        auto texture = picture(
          R"({"x":5,"names":["Rest","Lift","Push","Hit","Land"],"clips":[{"name":"Run","first":2,"last":5,"fps":8}]})"
        );
        CONJURE_REQUIRE_OK(texture);
        const auto &grid = CONJURE_REQUIRE_NOT_NULL(texture.value().grid());
        texture.value().set_filter(sampler_filter::POINT);
        assets::asset_slot slot = {};
        slot.id = core::uuid(41, 54);
        slot.type = assets::asset_type_traits<texture_asset>::id();
        slot.state = assets::asset_state::LOADING;
        sprite_component sprite = {};
        sprite.texture = assets::asset_ref<texture_asset>(slot.id, &slot);
        const auto run = core::string_id::intern("Run");
        sprite_animation_component data = {.clip = run};
        sprite_playback clock = {};
        CHECK(clock.shownName.is_null());
        CHECK(clock.position() == 0.0);
        REQUIRE(clock.advance(data, &sprite, 1.0f).empty());
        CHECK(clock.shownName.is_null());
        CHECK(clock.enteredThisSync == 0);
        slot.object = &texture.value();
        slot.state = assets::asset_state::LOADED;
        ++slot.version;
        REQUIRE(clock.advance(data, &sprite, 1.0f).empty());
        CHECK(clock.shownName.view() == "Lift");
        CHECK(clock.uv(sprite) == grid.uv(1, false));
        CHECK(clock.position() == 0.0);
        CHECK(clock.entries == 1);
        CHECK(clock.enteredThisSync == 1);
        const u64 started = clock.runStart;
        REQUIRE(started != 0);
        REQUIRE(clock.advance(data, &sprite, 1.3125f).empty());   // 10.5 poses, two laps and part of a third
        CHECK(clock.shownName.view() == "Hit");
        CHECK(clock.uv(sprite) == grid.uv(3, false));
        CHECK(clock.entries == 11);
        CHECK(clock.enteredThisSync == 10);
        CHECK(clock.position() == 0.3125);
        REQUIRE(clock.play(data, sprite, run, false).empty());
        CHECK_FALSE(clock.play(data, sprite, core::string_id::intern("Absent"), true).empty());
        data.speed = 0.0f;
        REQUIRE(clock.advance(data, &sprite, 1.0f).empty());
        CHECK(clock.enteredThisSync == 0);
        CHECK(clock.position() == 0.3125);
        CHECK(clock.runStart == started);
        data.speed = 1.0f;

        SUBCASE("an extreme time scale bounds a single advance and keeps the wrapped pose") {
            REQUIRE(clock.advance(data, &sprite, std::numeric_limits<f32>::max()).empty());
            CHECK(clock.enteredThisSync == std::numeric_limits<u64>::max());
            CHECK(clock.shownName.view() == "Lift");
            CHECK(clock.position() == 0.0);
        }
        SUBCASE("the same range preserves the run but updates the cell name and rate") {
            auto next = picture(R"({"x":5,"clips":[{"name":"Run","first":2,"last":5,"fps":4}]})");
            CONJURE_REQUIRE_OK(next);
            slot.object = &next.value();
            ++slot.version;
            REQUIRE(clock.advance(data, &sprite, 0.0f).empty());
            CHECK(clock.shownName.view() == "Frame 4");
            CHECK(clock.runStart == started);
            CHECK(clock.position() == 0.625);
            CHECK(clock.entries == 11);
            CHECK(clock.enteredThisSync == 0);
        }
        SUBCASE("a changed range starts at its own first pose") {
            auto next = picture(R"({"x":5,"clips":[{"name":"Run","first":3,"last":5,"fps":4}]})");
            CONJURE_REQUIRE_OK(next);
            slot.object = &next.value();
            ++slot.version;
            REQUIRE(clock.advance(data, &sprite, 1.0f).empty());
            CHECK(clock.shownName.view() == "Frame 3");
            CHECK(clock.runStart != started);
            CHECK(clock.position() == 0.0);
            CHECK(clock.entries == 1);
        }
        SUBCASE("the last pose lasts one full interval then holds at the duration") {
            data.loop = false;
            REQUIRE(clock.advance(data, &sprite, 0.0625f).empty());
            CHECK(clock.shownName.view() == "Land");
            CHECK(clock.position() == 0.375);
            CHECK(clock.enteredThisSync == 1);
            REQUIRE(clock.advance(data, &sprite, 1.0f).empty());
            CHECK_FALSE(clock.is_playing(data));
            CHECK(clock.position() == 0.5);
            CHECK(clock.shownName.view() == "Land");
            CHECK(clock.enteredThisSync == 0);
            REQUIRE(clock.advance(data, &sprite, 1.0f).empty());
            CHECK(clock.position() == 0.5);
            CHECK(clock.entries == 12);
            REQUIRE(clock.play(data, sprite, run, true).empty());
            CHECK(clock.position() == 0.5);
            REQUIRE(clock.advance(data, &sprite, 1.0f).empty());
            CHECK(clock.runStart != started);
            CHECK(clock.entries == 1);
            REQUIRE(clock.advance(data, &sprite, 1.0f).empty());
            CHECK(clock.enteredThisSync == 3);
            CHECK(clock.entries == 4);
        }
        SUBCASE("a pending stop preserves the shown pose until the next sync") {
            clock.stop(data);
            CHECK(clock.shownName.view() == "Hit");
            CHECK(clock.position() == 0.3125);
            REQUIRE(clock.advance(data, &sprite, 1.0f).empty());
            CHECK(clock.shownName.view() == "Rest");
            CHECK(clock.uv(sprite) == grid.uv(0, false));
            CHECK(clock.position() == 0.0);
            CHECK(clock.enteredThisSync == 0);
            data.frame = core::string_id::intern("Push");
            REQUIRE(clock.advance(data, &sprite, 1.0f).empty());
            CHECK(clock.shownName.view() == "Push");
            CHECK(clock.position() == 0.0);
        }
        SUBCASE("an unavailable picture clears the old pose") {
            slot.object = nullptr;
            slot.state = assets::asset_state::LOADING;
            REQUIRE(clock.advance(data, &sprite, 1.0f).empty());
            CHECK(clock.shownName.is_null());
            CHECK(clock.position() == 0.0);
        }
        SUBCASE("a missing clip clears the old pose") {
            data.clip = core::string_id::intern("Missing");
            CHECK_FALSE(clock.advance(data, &sprite, 1.0f).empty());
            CHECK(clock.shownName.is_null());
            CHECK(clock.position() == 0.0);
            CHECK(clock.enteredThisSync == 0);
        }
    }

    TEST_CASE("sprite_playback - changing a request twice keeps the running clip and the first sync shows frame one") {
        auto bytes = texture_asset::solid_colour({}, texture_colour_space::SRGB, 4, 2).write_blob();
        bytes[4] = std::byte{2};
        constexpr std::string_view SHEET = R"({"x":2,"clips":[{"name":"Run","first":1,"last":2,"fps":120},)"
          R"({"name":"Wait","first":2,"last":2}]})";
        bytes.push_back(static_cast<std::byte>(SHEET.size()));
        bytes.insert(bytes.end(), 3, std::byte{0});
        for (const auto letter : SHEET) {
            bytes.push_back(static_cast<std::byte>(letter));
        }
        auto texture = texture_asset::parse_blob(bytes);
        CONJURE_REQUIRE_OK(texture);
        texture.value().set_filter(sampler_filter::POINT);
        assets::asset_slot slot = {};
        slot.id = core::uuid(41, 43);
        slot.state = assets::asset_state::LOADING;
        sprite_component sprite = {};
        sprite.texture = assets::asset_ref<texture_asset>(slot.id, &slot);
        const auto run = core::string_id::intern("Run");
        const auto wait = core::string_id::intern("Wait");
        const math::vec4 first(0.0f, 0.0f, 0.5f, 1.0f);
        const math::vec4 last(0.5f, 0.0f, 1.0f, 1.0f);
        sprite_animation_component data = {.clip = run, .loop = false};
        sprite_playback clock = {};
        CHECK(clock.is_playing(data));                         // before the game's first SYNC
        CHECK(clock.advance(data, &sprite, 1.0f).empty());
        CHECK(clock.is_playing(data));
        slot.object = &texture.value();
        slot.state = assets::asset_state::LOADED;
        CHECK(clock.advance(data, &sprite, 1.0f).empty());
        CHECK(clock.is_playing(data));
        CHECK(clock.uv(sprite) == first);
        CHECK(clock.advance(data, &sprite, 0.01f).empty());
        CHECK(clock.uv(sprite) == last);
        CHECK(clock.play(data, sprite, wait, false).empty());
        CHECK(clock.play(data, sprite, run, false).empty());
        CHECK(clock.advance(data, &sprite, 0.0f).empty());
        CHECK(clock.uv(sprite) == last);
        CHECK(clock.advance(data, &sprite, 1.0f).empty());
        CHECK_FALSE(clock.is_playing(data));
        ++slot.version;
        CHECK(clock.advance(data, &sprite, 1.0f).empty());
        CHECK_FALSE(clock.is_playing(data));
        CHECK(clock.uv(sprite) == last);
        data.loop = true;
        CHECK(clock.advance(data, &sprite, 0.01f).empty());
        CHECK(clock.is_playing(data));
        CHECK(clock.uv(sprite) == first);
        data.clip = wait;
        CHECK(clock.advance(data, &sprite, 0.0f).empty());
        CHECK(clock.uv(sprite) == last);
        clock.stop(data);
        data.clip = run;
        CHECK(clock.advance(data, &sprite, 1.0f).empty());
        CHECK(clock.is_playing(data));
        CHECK(clock.uv(sprite) == first);
        sprite.uvRect = math::vec4(1, 0, 0, 1);
        CHECK(clock.uv(sprite) == math::vec4(0.5f, 0, 0, 1));
        sprite.uvRect = math::vec4(0, 1, 1, 0);
        CHECK(clock.uv(sprite) == math::vec4(0, 1, 0.5f, 0));

        data.frame = core::string_id::intern("Gone");
        clock.stop(data);
        CHECK_FALSE(clock.advance(data, &sprite, 0.0f).empty());
        clock.stop(data);
        CHECK(clock.advance(data, &sprite, 0.0f).empty());
        CHECK_FALSE(clock.is_playing(data));
        CHECK_FALSE(clock.play(data, sprite, data.frame, false).empty());
    }

    TEST_CASE("sprite_playback - restart follows the final name while repeated Play retains a requested restart") {
        auto bytes = texture_asset::solid_colour({}, texture_colour_space::SRGB, 4, 2).write_blob();
        bytes[4] = std::byte{2};
        constexpr std::string_view SHEET = R"({"x":2,"clips":[{"name":"Run","first":1,"last":2,"fps":4},)"
          R"({"name":"Idle","first":2,"last":2}]})";
        bytes.push_back(static_cast<std::byte>(SHEET.size()));
        bytes.insert(bytes.end(), 3, std::byte{0});
        for (const auto letter : SHEET) {
            bytes.push_back(static_cast<std::byte>(letter));
        }
        auto texture = texture_asset::parse_blob(bytes);
        CONJURE_REQUIRE_OK(texture);
        assets::asset_slot slot = {};
        slot.id = core::uuid(61, 62);
        slot.state = assets::asset_state::LOADED;
        slot.object = &texture.value();
        sprite_component sprite = {};
        sprite.texture = assets::asset_ref<texture_asset>(slot.id, &slot);
        sprite_animation_component data = {};
        sprite_playback clock = {};
        const auto run = core::string_id::intern("Run");
        const auto idle = core::string_id::intern("Idle");
        REQUIRE(clock.play(data, sprite, run, false).empty());
        REQUIRE(clock.advance(data, &sprite, 0.0f).empty());
        REQUIRE(clock.advance(data, &sprite, 0.375f).empty());
        REQUIRE(clock.cursor == 1.5);
        const auto before = clock.uv(sprite);
        CHECK(clock.play(data, sprite, idle, true).empty());
        CHECK(clock.play(data, sprite, run, false).empty());
        CHECK(clock.advance(data, &sprite, 0.0f).empty());
        CHECK(clock.cursor == 1.5);
        CHECK(clock.uv(sprite) == before);
        CHECK(clock.play(data, sprite, run, true).empty());
        CHECK(clock.play(data, sprite, run, false).empty());
        CHECK(clock.advance(data, &sprite, 0.375f).empty());
        CHECK(clock.cursor == 0.0);
        CHECK(clock.uv(sprite) != before);
        CHECK(clock.advance(data, &sprite, 0.25f).empty());
        CHECK(clock.cursor == 1.0);
    }

    TEST_CASE("sprite_playback - only pending loads wait and a later load recovers an unloaded request") {
        assets::asset_slot slot = {};
        slot.id = core::uuid(63, 64);
        sprite_component sprite = {};
        sprite.texture = assets::asset_ref<texture_asset>(slot.id, &slot);
        sprite_animation_component data = {};
        sprite_playback clock = {};
        const auto run = core::string_id::intern("Run");
        REQUIRE(clock.play(data, sprite, run, false).empty());
        CHECK(clock.advance(data, &sprite, 0.1f) == "The picture is not loaded.");
        CHECK_FALSE(clock.is_playing(data));
        CHECK(clock.advance(data, &sprite, 0.1f).empty());
        CHECK_FALSE(clock.is_playing(data));
        for (const auto state : {assets::asset_state::QUEUED, assets::asset_state::LOADING,
          assets::asset_state::FINALISING, assets::asset_state::RELOADING}) {
            slot.state = state;
            CHECK(clock.advance(data, &sprite, 0.1f).empty());
            CHECK(clock.is_playing(data));
        }
        slot.state = assets::asset_state::FAILED;
        CHECK(clock.advance(data, &sprite, 0.1f) == "The picture failed to load.");
        CHECK_FALSE(clock.is_playing(data));
        sprite.texture = assets::asset_ref<texture_asset>(slot.id);  // no slot bound
        CHECK(clock.advance(data, &sprite, 0.1f) == "The picture is not loaded.");
        CHECK_FALSE(clock.is_playing(data));
        auto bytes = texture_asset::solid_colour({}, texture_colour_space::SRGB).write_blob();
        bytes[4] = std::byte{2};
        constexpr std::string_view SHEET = R"({"x":1,"clips":[{"name":"Run","first":1,"last":1}]})";
        bytes.push_back(static_cast<std::byte>(SHEET.size()));
        bytes.insert(bytes.end(), 3, std::byte{0});
        for (const auto letter : SHEET) {
            bytes.push_back(static_cast<std::byte>(letter));
        }
        auto texture = texture_asset::parse_blob(bytes);
        CONJURE_REQUIRE_OK(texture);
        slot.state = assets::asset_state::LOADED;
        slot.object = &texture.value();
        ++slot.version;
        sprite.texture = assets::asset_ref<texture_asset>(slot.id, &slot);
        CHECK(clock.advance(data, &sprite, 0.1f).empty());
        CHECK(clock.is_playing(data));
        CHECK(clock.index == 1);
    }

    TEST_CASE("sprite_playback - pending requests wait for publication and distinguish failure from no sheet") {
        assets::asset_slot slot = {};
        slot.id = core::uuid(42, 43);
        sprite_component sprite = {};
        sprite.texture = assets::asset_ref<texture_asset>(slot.id, &slot);
        sprite_animation_component data = {};
        sprite_playback clock = {};
        const auto run = core::string_id::intern("Run");
        CHECK_FALSE(clock.is_playing(data));
        slot.state = assets::asset_state::LOADING;
        CHECK(clock.play(data, sprite, run, false).empty());
        CHECK(clock.is_playing(data));
        CHECK(clock.advance(data, &sprite, 0.25f).empty());
        CHECK(clock.is_playing(data));
        slot.state = assets::asset_state::FAILED;
        CHECK_FALSE(clock.advance(data, &sprite, 0.25f).empty());
        CHECK_FALSE(clock.is_playing(data));
        CHECK(clock.play(data, sprite, run, false).find("failed to load") != std::string_view::npos);
        auto plain = texture_asset::solid_colour({}, texture_colour_space::SRGB);
        slot.object = &plain;
        slot.state = assets::asset_state::LOADED;
        CHECK(clock.play(data, sprite, run, false).find("no sprite sheet") != std::string_view::npos);
        CHECK_FALSE(clock.advance(data, &sprite, 0.25f).empty());
        CHECK_FALSE(clock.is_playing(data));
    }

    TEST_CASE("post_process_volume - starts inert and round trips every numeric choice without changing modes") {
        post_process_volume_component volume = {};
        CHECK(volume.shape == volume_shape::BOX);
        CHECK(volume.size == math::vec3(2.0f));
        CHECK(volume.radius == 1.0f);
        CHECK(volume.priority == 0);
        CHECK(volume.fadeDistance == 1.0f);
        CHECK_FALSE(make_post_process_region(volume, math::mat4(1.0f)).has_value());

        volume.shape = volume_shape::SPHERE;
        volume.radius = 2.0f;
        volume.priority = -3;
        volume.fadeDistance = 4.0f;
        volume.overrideManualEv100 = true;
        volume.manualEv100 = 6.0f;
        volume.overrideExposureCompensation = true;
        volume.exposureCompensation = 2.0f;
        volume.overrideAdaptationSpeedUp = true;
        volume.adaptationSpeedUp = 5.0f;
        volume.overrideAdaptationSpeedDown = true;
        volume.adaptationSpeedDown = 8.0f;
        volume.overrideMinEv100 = true;
        volume.minEv100 = -4.0f;
        volume.overrideMaxEv100 = true;
        volume.maxEv100 = 12.0f;
        volume.overrideBloomIntensity = true;
        volume.bloomIntensity = 0.25f;
        volume.overrideReinhardWhitePoint = true;
        volume.reinhardWhitePoint = 5.0f;
        volume.overrideSsaoRadius = true;
        volume.ssaoRadius = 4.0f;
        volume.overrideSsaoIntensity = true;
        volume.ssaoIntensity = 3.0f;
        volume.overrideSsaoThickness = true;
        volume.ssaoThickness = 0.25f;
        CHECK(from_json_text<post_process_volume_component>(to_json_text(volume)) == volume);
        const auto region = make_post_process_region(volume, math::mat4(1.0f));
        REQUIRE(region.has_value());
        post_process_settings post = {};
        post.bloomEnabled = false;
        post.exposure = exposure_mode::MANUAL;
        post.tonemap = tonemap_operator::AGX;
        ssao_settings ao = {};
        ao.enabled = false;
        const auto local = effective_view_settings(post, ao, {}, std::span(&*region, 1));
        CHECK(local.postProcess.manualEv100 == volume.manualEv100);
        CHECK(local.postProcess.exposureCompensation == volume.exposureCompensation);
        CHECK(local.postProcess.adaptationSpeedUp == volume.adaptationSpeedUp);
        CHECK(local.postProcess.adaptationSpeedDown == volume.adaptationSpeedDown);
        CHECK(local.postProcess.minEv100 == volume.minEv100);
        CHECK(local.postProcess.maxEv100 == volume.maxEv100);
        CHECK(local.postProcess.bloomIntensity == volume.bloomIntensity);
        CHECK(local.postProcess.reinhardWhitePoint == volume.reinhardWhitePoint);
        CHECK(local.ssao.radius == volume.ssaoRadius);
        CHECK(local.ssao.intensity == volume.ssaoIntensity);
        CHECK(local.ssao.thickness == volume.ssaoThickness);
        CHECK(local.postProcess.tonemap == post.tonemap);
        CHECK(local.postProcess.exposure == post.exposure);
        CHECK_FALSE(local.postProcess.bloomEnabled);
        CHECK_FALSE(local.ssao.enabled);
    }

    TEST_CASE("post_process_volume - the rotated box fades in world metres outside faces and corners") {
        post_process_volume_component volume = {};
        volume.overrideExposureCompensation = true;
        volume.exposureCompensation = 2.0f;
        volume.fadeDistance = 4.0f;
        volume.size = math::vec3(4.0f, 2.0f, 2.0f);
        const math::mat4 rotation = glm::rotate(math::mat4(1.0f), math::HALF_PI, math::vec3(0.0f, 1.0f, 0.0f));
        const auto region = make_post_process_region(volume, glm::scale(rotation, math::vec3(-3.0f, 2.0f, 1.0f)));
        REQUIRE(region.has_value());
        const auto sample = [&](f32 x, f32 y, f32 z) {
            render_view view = {};
            view.cameraPosition = math::vec3(x, y, z);
            const auto result = effective_view_settings({}, {}, view, std::span(&*region, 1));
            return result.postProcess.exposureCompensation;
        };
        // World half extents (1, 2, 6). Outside distances 0, 1, 2, 2, and 5.
        CONJURE_CHECK_APPROX(sample(0.0f, 0.0f, 5.0f), 2.0f);
        CONJURE_CHECK_APPROX(sample(2.0f, 0.0f, 0.0f), 1.6875f);
        CONJURE_CHECK_APPROX(sample(0.0f, 0.0f, 8.0f), 1.0f);
        CONJURE_CHECK_APPROX(sample(2.2f, 3.6f, 0.0f), 1.0f);
        CHECK(sample(4.0f, 6.0f, 0.0f) == 0.0f);
    }

    TEST_CASE("post_process_volume - sphere uses the largest scale and zero fade keeps the boundary") {
        post_process_volume_component volume = {};
        volume.shape = volume_shape::SPHERE;
        volume.radius = 2.0f;
        volume.overrideExposureCompensation = true;
        volume.exposureCompensation = 2.0f;
        const auto pose = glm::scale(math::mat4(1.0f), math::vec3(0.5f, -3.0f, 1.0f));
        const auto sample = [&](f32 x, f32 y) {
            const auto region = make_post_process_region(volume, pose);
            REQUIRE(region.has_value());
            render_view view = {};
            view.cameraPosition = math::vec3(x, y, 0.0f);
            return effective_view_settings({}, {}, view, std::span(&*region, 1)).postProcess.exposureCompensation;
        };
        CHECK(sample(6.5f, 0.0f) == 1.0f);
        volume.fadeDistance = 0.0f;
        CHECK(sample(6.0f, 0.0f) == 2.0f);
        CHECK(sample(6.01f, 0.0f) == 0.0f);
        CHECK(sample(5.0f, 5.0f) == 0.0f);
    }

    TEST_CASE("post_process_volume - a collapsed shape or parent contributes nothing even in its fade") {
        post_process_volume_component volume = {};
        volume.overrideManualEv100 = true;
        volume.size.z = 0.0f;
        CHECK_FALSE(make_post_process_region(volume, math::mat4(1.0f)).has_value());
        volume.shape = volume_shape::SPHERE;
        volume.radius = 0.0f;
        CHECK_FALSE(make_post_process_region(volume, math::mat4(1.0f)).has_value());
        volume.radius = 1.0f;
        const auto flat = glm::scale(math::mat4(1.0f), math::vec3(1.0f, 0.0f, 1.0f));
        CHECK_FALSE(make_post_process_region(volume, flat).has_value());
        const auto mixed = glm::rotate(flat, 0.5f, math::vec3(0.0f, 0.0f, 1.0f));
        CHECK_FALSE(make_post_process_region(volume, mixed).has_value());
    }

    TEST_CASE("post_process_volume - the offset moves the shape along the entity's turned and scaled axes") {
        post_process_volume_component volume = {};
        CHECK(volume.offset == math::vec3(0.0f));
        volume.size = math::vec3(4.0f, 2.0f, 6.0f);
        volume.offset = math::vec3(1.0f, -2.0f, 3.0f);
        volume.fadeDistance = 0.0f;
        const auto text = to_json_text(volume);
        CHECK(from_json_text<post_process_volume_component>(text).offset == volume.offset);
        // A volume saved before it had an offset stays centred on its entity.
        CHECK(from_json_text<post_process_volume_component>(R"({"size": [4, 2, 6]})").offset == math::vec3(0.0f));

        math::transform pose = {};
        pose.position = math::vec3(10.0f, 0.0f, 0.0f);
        pose.rotation = glm::angleAxis(math::HALF_PI, math::vec3(0.0f, 1.0f, 0.0f));
        pose.scale = math::vec3(2.0f, -3.0f, 0.5f);
        SUBCASE("a box") {
            const auto shape = make_post_process_shape(volume, pose);
            // The scaled offset (2, 6, 1.5), turned a quarter round Y.
            CONJURE_CHECK_APPROX(shape.centre, math::vec3(11.5f, 6.0f, -2.0f));
            CONJURE_CHECK_APPROX(shape.halfSize, math::vec3(4.0f, 3.0f, 1.5f));
            CHECK(shape.radius == 0.0f);
            // Its long side runs along the world's Z now.
            CHECK(region_weight(shape, shape.centre + math::vec3(0.0f, 0.0f, 3.99f)) == 1.0f);
            CHECK(region_weight(shape, shape.centre + math::vec3(3.99f, 0.0f, 0.0f)) == 0.0f);
        }
        SUBCASE("a sphere") {
            volume.shape = volume_shape::SPHERE;
            volume.radius = 2.0f;
            const auto shape = make_post_process_shape(volume, pose);
            CONJURE_CHECK_APPROX(shape.centre, math::vec3(11.5f, 6.0f, -2.0f));
            CHECK(shape.radius == 6.0f);
            CHECK(shape.halfSize == math::vec3(0.0f));
        }
    }

    TEST_CASE("post_process_volume - the drawn shape is the one that blends, and needs no checked setting") {
        post_process_volume_component volume = {};
        volume.size = math::vec3(3.0f, 1.0f, 2.0f);
        volume.offset = math::vec3(0.5f, 1.0f, -1.5f);
        volume.fadeDistance = 2.5f;
        math::transform pose = {};
        pose.position = math::vec3(-4.0f, 2.0f, 7.0f);
        pose.rotation = glm::angleAxis(0.7f, glm::normalize(math::vec3(1.0f, 2.0f, -0.5f)));
        pose.scale = math::vec3(2.0f, 1.5f, 0.75f);
        SUBCASE("a box") {
            volume.shape = volume_shape::BOX;
        }
        SUBCASE("a sphere") {
            volume.shape = volume_shape::SPHERE;
        }
        const auto drawn = make_post_process_shape(volume, pose);
        CHECK_FALSE(make_post_process_region(volume, pose.to_matrix()).has_value());
        volume.overrideExposureCompensation = true;
        const auto region = make_post_process_region(volume, pose.to_matrix());
        REQUIRE(region.has_value());
        CONJURE_CHECK_APPROX(region->centre, drawn.centre);
        CONJURE_CHECK_APPROX(region->worldToBox, drawn.worldToBox);
        CONJURE_CHECK_APPROX(region->halfSize, drawn.halfSize);
        CONJURE_CHECK_APPROX(region->radius, drawn.radius);
        CHECK(region->fadeDistance == drawn.fadeDistance);
    }

    TEST_CASE("post_process_volume - an axis scaled to nothing leaves a flat shape with finite bounds") {
        post_process_volume_component volume = {};
        volume.offset = math::vec3(1.0f, 5.0f, 1.0f);
        math::transform pose = {};
        pose.scale = math::vec3(1.0f, 0.0f, 2.0f);
        const auto shape = make_post_process_shape(volume, pose);
        CONJURE_CHECK_APPROX(shape.centre, math::vec3(1.0f, 0.0f, 2.0f));
        CONJURE_CHECK_APPROX(shape.halfSize, math::vec3(1.0f, 0.0f, 2.0f));
        CHECK(region_weight(shape, shape.centre) == 1.0f);
        CHECK(region_weight(shape, shape.centre + math::vec3(0.0f, 0.5f, 0.0f)) == 0.5f);
        // A fade below zero counts as none.
        volume.fadeDistance = -3.0f;
        CHECK(make_post_process_shape(volume, pose).fadeDistance == 0.0f);
    }

    TEST_CASE("post_process_volume - only checked numbers blend and exposure limits stay ordered") {
        post_process_volume_component volume = {};
        volume.overrideMinEv100 = true;
        volume.minEv100 = 18.0f;
        volume.maxEv100 = -10.0f;
        volume.bloomIntensity = 0.8f;
        const auto resolve = [&] {
            const auto region = make_post_process_region(volume, math::mat4(1.0f));
            REQUIRE(region.has_value());
            return effective_view_settings({}, {}, {}, std::span(&*region, 1)).postProcess;
        };
        auto result = resolve();
        CHECK(result.bloomIntensity == post_process_settings{}.bloomIntensity);
        CHECK(result.maxEv100 == 16.0f);
        CHECK(result.minEv100 == 16.0f);
        volume.overrideMaxEv100 = true;
        result = resolve();
        CHECK(result.minEv100 == 18.0f);
        CHECK(result.maxEv100 == 18.0f);
        volume.overrideMinEv100 = false;
        result = resolve();
        CHECK(result.minEv100 == -7.0f);
        CHECK(result.maxEv100 == -7.0f);
    }

    TEST_CASE("post_process_volume - each mode changes alone exactly at half weight") {
        post_process_volume_component volume = {};
        view_render_settings expected = {};
        SUBCASE("exposure") {
            volume.overrideExposure = true;
            volume.exposure = exposure_mode::MANUAL;
            expected.postProcess.exposure = exposure_mode::MANUAL;
        }
        SUBCASE("tonemap") {
            volume.overrideTonemap = true;
            volume.tonemap = tonemap_operator::AGX;
            expected.postProcess.tonemap = tonemap_operator::AGX;
        }
        SUBCASE("agxLook") {
            volume.overrideAgxLook = true;
            volume.agxLook = agx_look::GOLDEN;
            expected.postProcess.agxLook = agx_look::GOLDEN;
        }
        SUBCASE("bloomEnabled") {
            volume.overrideBloomEnabled = true;
            volume.bloomEnabled = false;
            expected.postProcess.bloomEnabled = false;
        }
        SUBCASE("ssaoEnabled") {
            volume.overrideSsaoEnabled = true;
            volume.ssaoEnabled = false;
            expected.ssao.enabled = false;
        }
        CHECK(from_json_text<post_process_volume_component>(to_json_text(volume)) == volume);
        const auto region = make_post_process_region(volume, math::mat4(1.0f));
        REQUIRE(region.has_value());
        render_view view = {};
        const auto sample = [&](f32 x) {
            view.cameraPosition.x = x;
            return effective_view_settings({}, {}, view, std::span(&*region, 1));
        };
        CHECK(sample(1.501f) == view_render_settings{});
        CHECK(sample(1.5f) == expected);
        CHECK(sample(1.499f) == expected);
        CHECK(sample(1.5f) == expected);
        CHECK(sample(1.501f) == view_render_settings{});
        view.settingsOverride = view_settings_override_flags::POST_PROCESS;
        CHECK(sample(1.5f).postProcess == view.postProcess);
        view.settingsOverride = view_settings_override_flags::SSAO;
        CHECK(sample(1.5f).ssao == view.ssao);
    }

    TEST_CASE("post_process_volume - later enabled modes can turn effects back on") {
        std::array<post_process_region, 2> regions = {};
        regions[0].bloomEnabled = false;
        regions[0].ssaoEnabled = false;
        regions[0].exposure = exposure_mode::MANUAL;
        regions[1].bloomEnabled = true;
        regions[1].ssaoEnabled = true;
        regions[1].exposure = exposure_mode::AUTOMATIC;
        for (auto &region : regions) {
            region.radius = 1.0f;
        }
        const auto local = effective_view_settings({}, {}, {}, regions);
        CHECK(local.postProcess.bloomEnabled);
        CHECK(local.ssao.enabled);
        CHECK(local.postProcess.exposure == exposure_mode::AUTOMATIC);
        std::swap(regions[0], regions[1]);
        const auto reversed = effective_view_settings({}, {}, {}, regions);
        CHECK_FALSE(reversed.postProcess.bloomEnabled);
        CHECK_FALSE(reversed.ssao.enabled);
        CHECK(reversed.postProcess.exposure == exposure_mode::MANUAL);
    }

    TEST_CASE("post_process_volume - camera groups replace the blended values independently") {
        post_process_region region = {};
        region.radius = 1.0f;
        region.ssaoIntensity = 2.0f;
        region.exposureCompensation = 4.0f;
        render_view view = {};
        view.postProcess.exposureCompensation = 3.0f;
        view.ssao.intensity = 5.0f;
        view.settingsOverride = view_settings_override_flags::POST_PROCESS;
        const auto ownPost = effective_view_settings({}, {}, view, std::span(&region, 1));
        CHECK(ownPost.postProcess == view.postProcess);
        CHECK(ownPost.ssao.intensity == 2.0f);
        view.settingsOverride = view_settings_override_flags::SSAO;
        const auto ownAo = effective_view_settings({}, {}, view, std::span(&region, 1));
        CHECK(ownAo.postProcess.exposureCompensation == 4.0f);
        CHECK(ownAo.ssao == view.ssao);
    }

    TEST_CASE("register_components - registers the enums, the nested structs and the thirteen components once") {
        core::reflect::type_registry registry = {};
        CONJURE_REQUIRE_OK(register_components(registry));
        CHECK(registry.find(MESH_RENDERER_COMPONENT_TYPE_NAME) != nullptr);
        CHECK(registry.find(SPRITE_COMPONENT_TYPE_NAME) != nullptr);
        CHECK(registry.find(CAMERA_COMPONENT_TYPE_NAME) != nullptr);
        CHECK(registry.find(LIGHT_COMPONENT_TYPE_NAME) != nullptr);
        CHECK(registry.find(ENVIRONMENT_COMPONENT_TYPE_NAME) != nullptr);
        CHECK(registry.find("conjure.renderer.camera_data") != nullptr);
        CHECK(registry.find("conjure.renderer.light_data") != nullptr);
        CHECK(registry.find_enum("conjure.renderer.projection_type") != nullptr);
        CHECK(registry.find_enum("conjure.renderer.light_type") != nullptr);
        CHECK(registry.find_enum("conjure.renderer.light_attenuation") != nullptr);
        CHECK(registry.find_enum("conjure.renderer.shadow_filter") != nullptr);
        CHECK(registry.find_enum("conjure.renderer.sprite_space") != nullptr);
        CHECK(registry.find(RENDER_SETTINGS_COMPONENT_TYPE_NAME) != nullptr);
        CHECK(registry.find(POST_PROCESS_COMPONENT_TYPE_NAME) != nullptr);
        CHECK(registry.find(POST_PROCESS_VOLUME_TYPE_NAME) != nullptr);
        CHECK(registry.find_enum("conjure.renderer.volume_shape") != nullptr);
        // Two nested camera and light structs, five settings structs, thirteen components and ten enums.
        const usize types = registry.type_count();
        const usize enums = registry.enum_count();
        CHECK(registry.find(SPRITE_ANIMATION_COMPONENT_TYPE_NAME) != nullptr);
        CHECK(registry.find(PARTICLE_EMITTER_COMPONENT_TYPE_NAME) != nullptr);
        CHECK(registry.find(SKYLIGHT_COMPONENT_TYPE_NAME) != nullptr);
        CHECK(registry.find("conjure.renderer.line") != nullptr);
        CHECK(registry.find("conjure.renderer.trail") != nullptr);
        CHECK(types == 20);
        CHECK(enums == 10);
        // Registering again is harmless and adds nothing.
        CONJURE_REQUIRE_OK(register_components(registry));
        CHECK(registry.type_count() == types);
        CHECK(registry.enum_count() == enums);
    }

    TEST_CASE("skylight_component - a day stores its length and switch but the hour belongs to the transform") {
        skylight_component sky = {};
        CHECK(sky.glow == 0.0f);
        CHECK_FALSE(sky.dayClock);
        CHECK(sky.dayLength == 10.0f);
        CHECK(sizeof(sky) == 84);
        sky.dayClock = true;
        sky.dayLength = 0.1f;
        sky.glow = 10.0f;
        CHECK(from_json_text<skylight_component>(to_json_text(sky)) == sky);
        core::reflect::type_registry registry = {};
        CONJURE_REQUIRE_OK(register_components(registry));
        const auto *type = registry.find(SKYLIGHT_COMPONENT_TYPE_NAME);
        REQUIRE(type != nullptr);
        CHECK(type->fields.size() == 15);
        CHECK(type->find_field("timeOfDay") == nullptr);
        const auto *glow = type->find_field("glow");
        REQUIRE(glow != nullptr);
        CHECK(glow->attributes.min == 0.0);
        CHECK(glow->attributes.max == 10.0);
        const auto *length = type->find_field("dayLength");
        REQUIRE(length != nullptr);
        CHECK(length->attributes.min == 0.1);
        CHECK(length->attributes.max == 1440.0);
    }

    TEST_CASE("register_components - the component descriptions list every field with its limits") {
        core::reflect::type_registry registry = {};
        CONJURE_REQUIRE_OK(register_components(registry));
        const core::reflect::type_info *meshRenderer = registry.find(MESH_RENDERER_COMPONENT_TYPE_NAME);
        REQUIRE(meshRenderer != nullptr);
        REQUIRE(meshRenderer->fields.size() == 6);
        CHECK(meshRenderer->fields[0].name == "mesh");
        CHECK(meshRenderer->fields[1].name == "materials");
        CHECK(meshRenderer->fields[5].name == "colour");
        const core::reflect::type_info *lightData = registry.find("conjure.renderer.light_data");
        REQUIRE(lightData != nullptr);
        CHECK(lightData->fields.size() == 15);
        const core::reflect::field_info &innerRange = CONJURE_REQUIRE_NOT_NULL(lightData->find_field("innerRange"));
        CHECK(innerRange.attributes.min == std::optional(0.0));
        CHECK_FALSE(innerRange.attributes.max.has_value());
        const core::reflect::field_info &falloff = CONJURE_REQUIRE_NOT_NULL(lightData->find_field("falloff"));
        CHECK(falloff.attributes.min == std::optional(0.1));
        CHECK(falloff.attributes.max == std::optional(8.0));
        bool foundResolution = false;
        for (const core::reflect::field_info &field : lightData->fields) {
            if (field.name == "shadowResolution") {
                foundResolution = true;
                REQUIRE(field.attributes.min.has_value());
                REQUIRE(field.attributes.max.has_value());
                CHECK(*field.attributes.min == doctest::Approx(256.0));
                CHECK(*field.attributes.max == doctest::Approx(1024.0));
            }
        }
        CHECK(foundResolution);
        const core::reflect::type_info *cameraComponent = registry.find(CAMERA_COMPONENT_TYPE_NAME);
        REQUIRE(cameraComponent != nullptr);
        CHECK(cameraComponent->fields.size() == 5);
        CHECK(cameraComponent->fields[0].name == "cameraData");
    }

    TEST_CASE("light_component - a light saved before #479 keeps its natural fade from its centre") {
        const light_component old = from_json_text<light_component>(
          R"({"lightData": {"type": "POINT", "intensity": 25.0, "range": 7.0}})"
        );
        CHECK(old.lightData.range == 7.0f);
        CHECK(old.lightData.innerRange == 0.0f);
        CHECK(old.lightData.attenuation == light_attenuation::NATURAL);
        CHECK(old.lightData.falloff == 1.0f);
        light_component changed = old;
        changed.lightData.innerRange = 2.5f;
        changed.lightData.attenuation = light_attenuation::SMOOTH;
        changed.lightData.falloff = 3.0f;
        CHECK(from_json_text<light_component>(to_json_text(changed)).lightData == changed.lightData);
    }

    TEST_CASE("register_components - the angle fields are stored in radians and say so, the others have no unit") {
        core::reflect::type_registry registry = {};
        CONJURE_REQUIRE_OK(register_components(registry));
        struct angle_field {
            std::string_view type = {};
            std::string_view field = {};
        };
        const angle_field angles[] = {
          {"conjure.renderer.camera_data", "verticalFovRadians"},
          {"conjure.renderer.light_data", "innerConeRadians"},
          {"conjure.renderer.light_data", "outerConeRadians"},
          {"conjure.renderer.environment", "rotationRadians"},
        };
        for (const angle_field &angle : angles) {
            CAPTURE(angle.type);
            CAPTURE(angle.field);
            const core::reflect::type_info *type = registry.find(angle.type);
            REQUIRE(type != nullptr);
            const core::reflect::field_info *field = type->find_field(angle.field);
            REQUIRE(field != nullptr);
            CHECK(field->attributes.unit == core::reflect::field_unit::RADIANS);
        }
        // The limits stay in radians: a light cone ends at a right angle, the field of view short of pi.
        const core::reflect::field_info *outerCone = registry.find("conjure.renderer.light_data")
          ->find_field("outerConeRadians");
        REQUIRE(outerCone != nullptr);
        CHECK(outerCone->attributes.max == doctest::Approx(1.5708));
        const core::reflect::field_info *fov = registry.find("conjure.renderer.camera_data")
          ->find_field("verticalFovRadians");
        REQUIRE(fov != nullptr);
        CHECK(fov->attributes.max == doctest::Approx(3.1));
        for (const std::string_view typeName : {
               std::string_view("conjure.renderer.camera_data"),
               std::string_view("conjure.renderer.light_data"),
               std::string_view("conjure.renderer.environment"),
               MESH_RENDERER_COMPONENT_TYPE_NAME,
               CAMERA_COMPONENT_TYPE_NAME,
             }) {
            const core::reflect::type_info *type = registry.find(typeName);
            REQUIRE(type != nullptr);
            for (const core::reflect::field_info &field : type->fields) {
                if (field.name.ends_with("Radians")) {
                    continue;
                }
                CAPTURE(typeName);
                CAPTURE(field.name);
                CHECK(field.attributes.unit == core::reflect::field_unit::NONE);
            }
        }
    }

    TEST_CASE("render_settings_component - defaults, size and field order are pinned") {
        static_assert(std::is_trivially_copyable_v<render_settings_component>, "memcpy relocated");
        static_assert(sizeof(render_settings_component) == 100);
        CHECK(offsetof(render_settings_component, priority) == 0);
        CHECK(offsetof(render_settings_component, overridePostProcess) == 4);
        CHECK(offsetof(render_settings_component, overrideShadows) == 5);
        CHECK(offsetof(render_settings_component, overrideSsao) == 6);
        // The anti-aliasing flag took byte 7, the padding kept for it, so the groups did not move.
        CHECK(offsetof(render_settings_component, overrideAntiAliasing) == 7);
        CHECK(offsetof(render_settings_component, postProcess) == 8);
        CHECK(offsetof(render_settings_component, shadows) == 44);
        CHECK(offsetof(render_settings_component, ssao) == 72);
        CHECK(offsetof(render_settings_component, antiAliasing) == 88);
        const render_settings_component component = {};
        CHECK(component.priority == 0);
        CHECK_FALSE(component.overridePostProcess);
        CHECK_FALSE(component.overrideShadows);
        CHECK_FALSE(component.overrideSsao);
        CHECK_FALSE(component.overrideAntiAliasing);
        CHECK(component.postProcess == post_process_settings());
        CHECK(component.shadows == shadow_settings());
        CHECK(component.ssao == ssao_settings());
        CHECK(component.antiAliasing == anti_aliasing_settings());
        CHECK(core::reflect::reflect_traits<render_settings_component>::NAME == RENDER_SETTINGS_COMPONENT_TYPE_NAME);
        CHECK(RENDER_SETTINGS_COMPONENT_TYPE_NAME == "conjure.renderer.render_settings");

        const core::reflect::type_info description = core::reflect::describe_struct<render_settings_component>();
        const std::vector<std::string> expected = {"priority", "overridePostProcess", "overrideShadows", "overrideSsao",
          "overrideAntiAliasing", "postProcess", "shadows", "ssao", "antiAliasing"};
        std::vector<std::string> names = {};
        for (const core::reflect::field_info &field : description.fields) {
            names.push_back(field.name);
        }
        CHECK(names == expected);
        CHECK(description.size == 100);
    }

    TEST_CASE("post_process_component - defaults, size and field order are pinned") {
        static_assert(std::is_trivially_copyable_v<post_process_component>, "memcpy relocated");
        static_assert(sizeof(post_process_component) == 60);
        CHECK(offsetof(post_process_component, overridePostProcess) == 0);
        CHECK(offsetof(post_process_component, overrideSsao) == 1);
        // Bytes 2 and 3 stay padding (byte 2 for a later group's flag).
        CHECK(offsetof(post_process_component, priority) == 4);
        CHECK(offsetof(post_process_component, postProcess) == 8);
        CHECK(offsetof(post_process_component, ssao) == 44);
        const post_process_component component = {};
        CHECK(component.priority == 0);
        CHECK_FALSE(component.overridePostProcess);
        CHECK_FALSE(component.overrideSsao);
        CHECK(component.postProcess == post_process_settings());
        CHECK(component.ssao == ssao_settings());
        CHECK(core::reflect::reflect_traits<post_process_component>::NAME == POST_PROCESS_COMPONENT_TYPE_NAME);
        CHECK(POST_PROCESS_COMPONENT_TYPE_NAME == "conjure.renderer.post_process");

        const core::reflect::type_info description = core::reflect::describe_struct<post_process_component>();
        const std::vector<std::string> expected = {
          "overridePostProcess", "overrideSsao", "priority", "postProcess", "ssao",
        };
        std::vector<std::string> names = {};
        for (const core::reflect::field_info &field : description.fields) {
            names.push_back(field.name);
        }
        CHECK(names == expected);
        CHECK(description.size == 60);
    }

    TEST_CASE("post_process_component - an old camera wins both groups against priority zero exactly") {
        const auto old = from_json_text<post_process_component>(
          R"({"overridePostProcess":true,"overrideSsao":true,"postProcess":{"manualEv100":4},"ssao":{"radius":3}})"
        );
        CHECK(old.priority == 0);
        CHECK(old.postProcess.manualEv100 == 4.0f);
        CHECK(old.ssao.radius == 3.0f);
        const auto view = make_camera_view({}, math::mat4(1.0f), {}, &old);
        post_process_region region = {};
        region.radius = 1.0f;
        region.manualEv100 = 9.0f;
        region.ssaoRadius = 0.25f;
        const auto result = effective_view_settings({}, {}, view, std::span(&region, 1));
        CHECK(result.postProcess == old.postProcess);
        CHECK(result.ssao == old.ssao);
        CHECK(result == effective_view_settings({}, {}, view));
    }

    TEST_CASE("post_process_component - the camera wins a priority one tie for both groups") {
        camera_component camera = {};
        camera.priority = -100;
        post_process_component cameraLook = {};
        cameraLook.priority = 1;
        cameraLook.overridePostProcess = true;
        cameraLook.overrideSsao = true;
        const auto view = make_camera_view(camera, math::mat4(1.0f), {}, &cameraLook);
        CHECK(view.postProcessPriority == 1);
        post_process_volume_component cave = {};
        cave.priority = 1;
        cave.overrideBloomIntensity = true;
        cave.bloomIntensity = 0.75f;
        cave.overrideSsaoIntensity = true;
        cave.ssaoIntensity = 4.0f;
        const auto region = make_post_process_region(cave, math::mat4(1.0f));
        REQUIRE(region.has_value());
        CHECK(region->priority == 1);
        const auto result = effective_view_settings({}, {}, view, std::span(&*region, 1));
        CHECK(result.postProcess == cameraLook.postProcess);
        CHECK(result.ssao == cameraLook.ssao);
    }

    TEST_CASE("post_process_component - stronger volumes fade from the camera and switch halfway") {
        std::array<post_process_region, 2> regions = {};
        regions[0].priority = -4;
        regions[0].radius = 10.0f;
        regions[0].manualEv100 = 5.0f;
        regions[0].ssaoIntensity = 3.0f;
        regions[1].priority = -2;
        regions[1].radius = 1.0f;
        regions[1].fadeDistance = 2.0f;
        regions[1].manualEv100 = 10.0f;
        regions[1].ssaoIntensity = 8.0f;
        regions[1].ssaoEnabled = false;
        regions[1].bloomEnabled = false;
        render_view view = {};
        view.postProcessPriority = -3;
        view.settingsOverride = view_settings_override_flags::POST_PROCESS | view_settings_override_flags::SSAO;
        view.postProcess.manualEv100 = 2.0f;
        view.ssao.intensity = 4.0f;
        const auto at = [&](f32 x) {
            view.cameraPosition.x = x;
            return effective_view_settings({}, {}, view, regions);
        };
        CHECK(at(1.0f).postProcess.manualEv100 == 10.0f);
        CHECK(at(1.0f).ssao.intensity == 8.0f);
        CHECK(at(2.0f).postProcess.manualEv100 == 6.0f);
        CHECK(at(2.0f).ssao.intensity == 6.0f);
        CHECK_FALSE(at(2.0f).postProcess.bloomEnabled);
        CHECK_FALSE(at(2.0f).ssao.enabled);
        CHECK(at(2.1f).postProcess.bloomEnabled);
        CHECK(at(2.1f).ssao.enabled);
        CHECK(at(3.0f).postProcess == view.postProcess);
        CHECK(at(3.0f).ssao == view.ssao);
        view.settingsOverride = view_settings_override_flags::POST_PROCESS;
        CHECK(at(2.0f).ssao.intensity == 5.5f);
        view.settingsOverride = view_settings_override_flags::SSAO;
        CHECK(at(2.0f).postProcess.manualEv100 == 7.5f);
    }

    TEST_CASE("particle_emitter_component - authoring defaults and asset links survive reflection") {
        particle_emitter_component effect = {};
        CHECK(effect.texture.id() == core::uuid());
        CHECK(effect.rate == 20.0f);
        CHECK(effect.lifetime == 1.0f);
        CHECK(effect.lifetimeVariation == 0.25f);
        CHECK(effect.speed == 2.0f);
        CHECK(effect.speedVariation == 0.25f);
        CHECK(effect.spreadRadians == doctest::Approx(0.5235988));
        CHECK(effect.burstCount == 0);
        CHECK(effect.burstInterval == 0.0f);
        CHECK(effect.gravity == math::vec3(0.0f, -3.0f, 0.0f));
        CHECK(effect.startSize == 0.15f);
        CHECK(effect.endSize == 0.0f);
        CHECK(effect.startColour == math::vec4(1.0f));
        CHECK(effect.endColour == math::vec4(1.0f, 1.0f, 1.0f, 0.0f));
        CHECK(effect.seed == 1);
        CHECK(effect.maxParticles == 256);
        CHECK(effect.additive);
        effect.texture = assets::asset_ref<texture_asset>(core::uuid(7, 10));
        effect.rate = 0.0f;
        effect.burstCount = 42;
        effect.burstInterval = 0.5f;
        effect.lifetime = 3.5f;
        effect.lifetimeVariation = 0.75f;
        effect.speed = 8.0f;
        effect.speedVariation = 0.0f;
        effect.spreadRadians = 0.0f;
        effect.gravity.x = -1.0f;
        effect.startSize = 0.5f;
        effect.endSize = 1.0f;
        effect.startColour.y = 0.25f;
        effect.endColour.z = 0.0f;
        effect.seed = 4294967295u;
        effect.maxParticles = 4096;
        effect.additive = false;
        const auto description = core::reflect::describe_struct<particle_emitter_component>();
        std::vector<std::string> names = {};
        for (const auto &field : description.fields) {
            names.push_back(field.name);
        }
        const std::vector<std::string> expected = {
            "texture", "startColour", "endColour", "gravity", "rate", "burstCount", "burstInterval", "lifetime",
            "lifetimeVariation", "speed", "speedVariation", "spreadRadians", "startSize", "endSize", "seed",
            "maxParticles", "additive"
        };
        CHECK(names == expected);
        CHECK(from_json_text<particle_emitter_component>(to_json_text(effect)) == effect);
    }

    TEST_CASE("register_components - every settings and component name resolves to its own type and none repeats") {
        core::reflect::type_registry registry = {};
        CONJURE_REQUIRE_OK(register_components(registry));
        struct named_size {
            std::string_view name = {};
            usize size = 0;
        };
        const named_size structs[] = {
          {"conjure.renderer.post_process_settings", sizeof(post_process_settings)},
          {"conjure.renderer.shadow_settings", sizeof(shadow_settings)},
          {"conjure.renderer.ssao_settings", sizeof(ssao_settings)},
          {"conjure.renderer.anti_aliasing_settings", sizeof(anti_aliasing_settings)},
          {"conjure.renderer.render_settings_data", sizeof(render_settings)},
          {RENDER_SETTINGS_COMPONENT_TYPE_NAME, sizeof(render_settings_component)},
          {POST_PROCESS_COMPONENT_TYPE_NAME, sizeof(post_process_component)},
          {PARTICLE_EMITTER_COMPONENT_TYPE_NAME, sizeof(particle_emitter_component)},
          {POST_PROCESS_VOLUME_TYPE_NAME, sizeof(post_process_volume_component)},
          {SKYLIGHT_COMPONENT_TYPE_NAME, sizeof(skylight_component)},
          {"conjure.renderer.line", sizeof(line_component)},
          {"conjure.renderer.trail", sizeof(trail_component)},
        };
        for (const named_size &entry : structs) {
            CAPTURE(entry.name);
            const core::reflect::type_info *type = registry.find(entry.name);
            REQUIRE(type != nullptr);
            CHECK(type->size == entry.size);
        }
        const std::string_view enums[] = {
          "conjure.renderer.agx_look",
          "conjure.renderer.exposure_mode",
          "conjure.renderer.tonemap_operator",
          "conjure.renderer.shadow_filter",
          "conjure.renderer.post_anti_aliasing",
          "conjure.renderer.volume_shape",
        };
        for (const std::string_view name : enums) {
            CAPTURE(name);
            const core::reflect::enum_info *info = registry.find_enum(name);
            REQUIRE(info != nullptr);
            CHECK(info->underlyingSize == 1);
        }

        // Every registered name is distinct, so no description was dropped as a duplicate.
        std::set<std::string> names = {};
        for (const core::reflect::type_info *type : registry.types()) {
            names.insert(type->name);
        }
        for (const core::reflect::enum_info *info : registry.enums()) {
            names.insert(info->name);
        }
        CHECK(names.size() == registry.type_count() + registry.enum_count());

        // Nested settings fields point at the registry's own copies.
        const core::reflect::type_info *component = registry.find(RENDER_SETTINGS_COMPONENT_TYPE_NAME);
        REQUIRE(component != nullptr);
        const core::reflect::field_info *shadows = component->find_field("shadows");
        REQUIRE(shadows != nullptr);
        CHECK(shadows->structType == registry.find("conjure.renderer.shadow_settings"));
        const core::reflect::field_info *antiAliasing = component->find_field("antiAliasing");
        REQUIRE(antiAliasing != nullptr);
        CHECK(antiAliasing->structType == registry.find("conjure.renderer.anti_aliasing_settings"));
        const core::reflect::type_info *antiAliasingType = registry.find("conjure.renderer.anti_aliasing_settings");
        REQUIRE(antiAliasingType != nullptr);
        const core::reflect::field_info *post = antiAliasingType->find_field("post");
        REQUIRE(post != nullptr);
        CHECK(post->enumType == registry.find_enum("conjure.renderer.post_anti_aliasing"));

        // Registering twice changes nothing.
        const usize typeCount = registry.type_count();
        const usize enumCount = registry.enum_count();
        CONJURE_REQUIRE_OK(register_components(registry));
        CHECK(registry.type_count() == typeCount);
        CHECK(registry.enum_count() == enumCount);
    }

    TEST_CASE("regression - code sweep W3-RS-L1A the settings data does not take the render_settings component name") {
        // register_components skips ALREADY_EXISTS, so a settings struct reflected under a component's name would
        // silently replace the component in the registry.
        CHECK(core::reflect::reflect_traits<render_settings>::NAME != RENDER_SETTINGS_COMPONENT_TYPE_NAME);
        core::reflect::type_registry registry = {};
        CONJURE_REQUIRE_OK(register_components(registry));
        const core::reflect::type_info *component = registry.find(RENDER_SETTINGS_COMPONENT_TYPE_NAME);
        REQUIRE(component != nullptr);
        CHECK(component->size == sizeof(render_settings_component));
        CHECK(component->find_field("priority") != nullptr);
    }

    TEST_CASE("components - the settings components round-trip through reflected JSON") {
        render_settings_component sceneValue = scene_component(5, true, false, true, 0.25f, true);
        sceneValue.postProcess.tonemap = tonemap_operator::AGX;
        sceneValue.postProcess.agxLook = agx_look::GOLDEN;
        sceneValue.shadows.defaultFilter = shadow_filter::PCSS;
        const std::string sceneText = to_json_text(sceneValue);
        CHECK(sceneText.find("\"GOLDEN\"") != std::string::npos);
        CHECK(sceneText.find("\"overrideShadows\"") != std::string::npos);
        CHECK(sceneText.find("\"overrideAntiAliasing\":true") != std::string::npos);
        CHECK(sceneText.find("\"FXAA\"") != std::string::npos);
        CHECK(from_json_text<render_settings_component>(sceneText) == sceneValue);

        post_process_component cameraValue = {};
        cameraValue.overrideSsao = true;
        cameraValue.ssao.radius = 0.5f;
        cameraValue.postProcess.exposure = exposure_mode::MANUAL;
        CHECK(from_json_text<post_process_component>(to_json_text(cameraValue)) == cameraValue);
    }

    TEST_CASE("choose_scene_settings - a higher priority wins only the groups it overrides") {
        const render_settings_component low = scene_component(0, true, true, true, 0.1f);
        const render_settings_component high = scene_component(10, true, false, false, 0.2f);
        const std::array<scene_settings_candidate, 2> candidates = {
          candidate_of(low, core::uuid(0, 1), 1),
          candidate_of(high, core::uuid(0, 2), 2),
        };
        const scene_settings_choice choice = choose_scene_settings(candidates);
        CHECK(choice.winner[POST_PROCESS_GROUP] == 1);
        CHECK(choice.winner[SHADOWS_GROUP] == 0);
        CHECK(choice.winner[SSAO_GROUP] == 0);
        CHECK(choice.winner[ANTI_ALIASING_GROUP] == NO_SETTINGS_CANDIDATE);
        CHECK(choice.ambiguous == std::array<bool, SETTINGS_GROUP_COUNT>{});
    }

    TEST_CASE("regression - code sweep W3-AA-L8 a component overriding anti-aliasing alone wins that group only") {
        // Anti-aliasing joins the scene layer (anti-aliasing design 2.5): one all-or-nothing flag for the group, so a
        // component with overrideAntiAliasing alone wins that group and no other, and one without it never takes
        // part in the group, however high its priority.
        const render_settings_component other = scene_component(100, true, true, true, 0.2f);
        const render_settings_component antiAliasing = scene_component(-3, false, false, false, 0.8f, true);
        const std::array<scene_settings_candidate, 2> candidates = {
          candidate_of(other, core::uuid(0, 1), 0),
          candidate_of(antiAliasing, core::uuid(0, 2), 1),
        };
        const scene_settings_choice choice = choose_scene_settings(candidates);
        CHECK(choice.winner[POST_PROCESS_GROUP] == 0);
        CHECK(choice.winner[SHADOWS_GROUP] == 0);
        CHECK(choice.winner[SSAO_GROUP] == 0);
        CHECK(choice.winner[ANTI_ALIASING_GROUP] == 1);
        CHECK(choice.ambiguous == std::array<bool, SETTINGS_GROUP_COUNT>{});
        render_settings project = {};
        project.antiAliasing.fxaaSubpixel = 0.1f;
        const resolved_render_settings resolved = resolve_scene_settings(project, candidates, choice);
        CHECK(resolved.settings.antiAliasing == antiAliasing.antiAliasing);
        CHECK(resolved.source[ANTI_ALIASING_GROUP] == render_settings_source::SCENE);
        CHECK(resolved.sceneWinner[ANTI_ALIASING_GROUP] == 1);
        CHECK(resolved.settings.postProcess == other.postProcess);

        const std::array<scene_settings_candidate, 1> withoutFlag = {candidate_of(other, core::uuid(0, 1), 0)};
        const resolved_render_settings untouched =
          resolve_scene_settings(project, withoutFlag, choose_scene_settings(withoutFlag));
        CHECK(untouched.settings.antiAliasing == project.antiAliasing);
        CHECK(untouched.source[ANTI_ALIASING_GROUP] == render_settings_source::PROJECT);
        CHECK(untouched.sceneWinner[ANTI_ALIASING_GROUP] == NO_SETTINGS_CANDIDATE);
    }

    TEST_CASE("choose_scene_settings - a higher anti-aliasing override replaces all three fields together") {
        // One override bool per group (owner answer): the winner's whole group replaces the layer below, so a field
        // the winner leaves at its default does not fall through to a lower component or the project.
        render_settings_component lower = scene_component(0, false, false, false, 0.2f, true);
        lower.antiAliasing = anti_aliasing_settings{.msaaSampleCount = 8, .post = post_anti_aliasing::FXAA,
          .fxaaSubpixel = 0.1f};
        render_settings_component higher = scene_component(1, false, false, false, 0.9f, true);
        higher.antiAliasing = anti_aliasing_settings{.msaaSampleCount = 2};
        render_settings project = {};
        project.antiAliasing = anti_aliasing_settings{.msaaSampleCount = 4, .post = post_anti_aliasing::FXAA,
          .fxaaSubpixel = 0.3f};
        const std::array<scene_settings_candidate, 2> candidates = {
          candidate_of(lower, core::uuid(0, 1), 0),
          candidate_of(higher, core::uuid(0, 2), 1),
        };
        const scene_settings_choice choice = choose_scene_settings(candidates);
        CHECK(choice.winner[ANTI_ALIASING_GROUP] == 1);
        CHECK_FALSE(choice.ambiguous[ANTI_ALIASING_GROUP]);
        const resolved_render_settings resolved = resolve_scene_settings(project, candidates, choice);
        CHECK(resolved.settings.antiAliasing.msaaSampleCount == 2);
        CHECK(resolved.settings.antiAliasing.post == post_anti_aliasing::NONE);
        CHECK(resolved.settings.antiAliasing.fxaaSubpixel == 0.75f);
    }

    TEST_CASE("choose_scene_settings - two anti-aliasing overrides at the top priority are ambiguous") {
        const render_settings_component first = scene_component(4, false, false, false, 0.2f, true);
        const render_settings_component second = scene_component(4, false, false, false, 0.8f, true);
        const std::array<scene_settings_candidate, 2> candidates = {
          candidate_of(first, core::uuid(0, 9), 0),
          candidate_of(second, core::uuid(0, 3), 1),
        };
        const scene_settings_choice choice = choose_scene_settings(candidates);
        CHECK(choice.winner[ANTI_ALIASING_GROUP] == 1);
        CHECK(choice.ambiguous[ANTI_ALIASING_GROUP]);
        // Only that group's flag: the others have no candidate.
        CHECK_FALSE(choice.ambiguous[POST_PROCESS_GROUP]);
        CHECK_FALSE(choice.ambiguous[SHADOWS_GROUP]);
        CHECK_FALSE(choice.ambiguous[SSAO_GROUP]);
        const resolved_render_settings resolved = resolve_scene_settings(render_settings(), candidates, choice);
        CHECK(resolved.ambiguous[ANTI_ALIASING_GROUP]);
        CHECK(resolved.settings.antiAliasing == second.antiAliasing);
    }

    TEST_CASE("choose_scene_settings - a component without override flags never wins") {
        const render_settings_component inert = scene_component(100, false, false, false, 0.9f);
        const render_settings_component active = scene_component(-5, false, true, false, 0.1f);
        const std::array<scene_settings_candidate, 2> candidates = {
          candidate_of(inert, core::uuid(0, 1), 0),
          candidate_of(active, core::uuid(0, 2), 1),
        };
        const scene_settings_choice choice = choose_scene_settings(candidates);
        CHECK(choice.winner[POST_PROCESS_GROUP] == NO_SETTINGS_CANDIDATE);
        CHECK(choice.winner[SHADOWS_GROUP] == 1);
        CHECK(choice.winner[SSAO_GROUP] == NO_SETTINGS_CANDIDATE);
        const std::array<scene_settings_candidate, 1> alone = {candidate_of(inert, core::uuid(0, 1), 0)};
        const scene_settings_choice none = choose_scene_settings(alone);
        for (usize group = 0; group < SETTINGS_GROUP_COUNT; ++group) {
            CAPTURE(group);
            CHECK(none.winner[group] == NO_SETTINGS_CANDIDATE);
            CHECK_FALSE(none.ambiguous[group]);
        }
    }

    TEST_CASE("choose_scene_settings - two components overriding different groups both apply without ambiguity") {
        // A base scene sets the mood, an additively loaded level the shadows, both at priority 0.
        const render_settings_component mood = scene_component(0, true, false, false, 0.3f);
        const render_settings_component level = scene_component(0, false, true, false, 0.4f);
        const std::array<scene_settings_candidate, 2> candidates = {
          candidate_of(mood, core::uuid(0, 7), 3),
          candidate_of(level, core::uuid(0, 2), 9),
        };
        const scene_settings_choice choice = choose_scene_settings(candidates);
        CHECK(choice.winner[POST_PROCESS_GROUP] == 0);
        CHECK(choice.winner[SHADOWS_GROUP] == 1);
        CHECK(choice.winner[SSAO_GROUP] == NO_SETTINGS_CANDIDATE);
        CHECK(choice.ambiguous == std::array<bool, SETTINGS_GROUP_COUNT>{});
        const resolved_render_settings resolved = resolve_scene_settings(render_settings(), candidates, choice);
        CHECK(resolved.settings.postProcess == mood.postProcess);
        CHECK(resolved.settings.shadows == level.shadows);
        CHECK(resolved.settings.ssao == ssao_settings());
    }

    TEST_CASE("choose_scene_settings - a priority tie goes to the lowest guid, guid-less last, then the entity index") {
        const render_settings_component first = scene_component(3, true, true, true, 0.1f, true);
        const render_settings_component second = scene_component(3, true, true, true, 0.2f, true);
        const render_settings_component third = scene_component(3, true, true, true, 0.3f, true);

        SUBCASE("lowest guid, whatever the order") {
            const std::array<scene_settings_candidate, 3> candidates = {
              candidate_of(first, core::uuid(0, 30), 0),
              candidate_of(second, core::uuid(0, 10), 1),
              candidate_of(third, core::uuid(1, 0), 2),
            };
            const scene_settings_choice choice = choose_scene_settings(candidates);
            for (usize group = 0; group < SETTINGS_GROUP_COUNT; ++group) {
                CAPTURE(group);
                CHECK(choice.winner[group] == 1);
                CHECK(choice.ambiguous[group]);
            }
        }
        SUBCASE("a candidate without a guid loses to any candidate that has one") {
            const std::array<scene_settings_candidate, 2> candidates = {
              candidate_of(first, core::uuid(), 0),
              candidate_of(second, core::uuid(~0ull, ~0ull), 5),
            };
            CHECK(choose_scene_settings(candidates).winner[SHADOWS_GROUP] == 1);
        }
        SUBCASE("guid-less candidates go by entity index") {
            const std::array<scene_settings_candidate, 3> candidates = {
              candidate_of(first, core::uuid(), 9),
              candidate_of(second, core::uuid(), 4),
              candidate_of(third, core::uuid(), 6),
            };
            const scene_settings_choice choice = choose_scene_settings(candidates);
            CHECK(choice.winner[POST_PROCESS_GROUP] == 1);
            CHECK(choice.ambiguous[POST_PROCESS_GROUP]);
        }
        SUBCASE("the same guid goes by entity index") {
            const std::array<scene_settings_candidate, 2> candidates = {
              candidate_of(first, core::uuid(0, 4), 8),
              candidate_of(second, core::uuid(0, 4), 2),
            };
            CHECK(choose_scene_settings(candidates).winner[SSAO_GROUP] == 1);
        }
    }

    TEST_CASE("choose_scene_settings - an empty span or null components choose nothing") {
        const scene_settings_choice empty = choose_scene_settings({});
        CHECK(empty.winner == scene_settings_choice().winner);
        CHECK(empty.ambiguous == std::array<bool, SETTINGS_GROUP_COUNT>{});
        const std::array<scene_settings_candidate, 2> nulls = {scene_settings_candidate{}, scene_settings_candidate{}};
        const scene_settings_choice choice = choose_scene_settings(nulls);
        for (usize group = 0; group < SETTINGS_GROUP_COUNT; ++group) {
            CAPTURE(group);
            CHECK(choice.winner[group] == NO_SETTINGS_CANDIDATE);
            CHECK_FALSE(choice.ambiguous[group]);
        }
        const resolved_render_settings resolved = resolve_scene_settings(render_settings(), nulls, choice);
        CHECK(resolved.settings == render_settings());
        CHECK(resolved.source == std::array<render_settings_source, SETTINGS_GROUP_COUNT>{});
    }

    TEST_CASE("choose_scene_settings - ambiguity is reported per group and cleared by a higher priority") {
        const render_settings_component tiedA = scene_component(1, true, true, false, 0.1f);
        const render_settings_component tiedB = scene_component(1, true, true, true, 0.2f);
        const render_settings_component higher = scene_component(2, false, true, false, 0.3f);
        const std::array<scene_settings_candidate, 3> candidates = {
          candidate_of(tiedA, core::uuid(0, 1), 0),
          candidate_of(tiedB, core::uuid(0, 2), 1),
          candidate_of(higher, core::uuid(0, 3), 2),
        };
        const scene_settings_choice choice = choose_scene_settings(candidates);
        CHECK(choice.winner[POST_PROCESS_GROUP] == 0);
        CHECK(choice.ambiguous[POST_PROCESS_GROUP]);
        CHECK(choice.winner[SHADOWS_GROUP] == 2);
        CHECK_FALSE(choice.ambiguous[SHADOWS_GROUP]);
        CHECK(choice.winner[SSAO_GROUP] == 1);
        CHECK_FALSE(choice.ambiguous[SSAO_GROUP]);
        // A lower priority after the top does not make the group ambiguous either.
        const std::array<scene_settings_candidate, 3> reordered = {
          candidate_of(higher, core::uuid(0, 3), 2),
          candidate_of(tiedA, core::uuid(0, 1), 0),
          candidate_of(tiedB, core::uuid(0, 2), 1),
        };
        const scene_settings_choice again = choose_scene_settings(reordered);
        CHECK(again.winner[SHADOWS_GROUP] == 0);
        CHECK_FALSE(again.ambiguous[SHADOWS_GROUP]);
        CHECK(again.ambiguous[POST_PROCESS_GROUP]);
    }

    TEST_CASE("resolve_scene_settings - each group with a winner takes its values and source, the rest the project's") {
        render_settings project = {};
        project.postProcess.tonemap = tonemap_operator::REINHARD_EXTENDED;
        project.shadows.cascadeCount = 2;
        project.ssao.intensity = 2.0f;
        project.antiAliasing.msaaSampleCount = 4;
        for (u32 mask = 0; mask < 16; ++mask) {
            CAPTURE(mask);
            const render_settings_component component = scene_component(
              0,
              (mask & 1u) != 0,
              (mask & 2u) != 0,
              (mask & 4u) != 0,
              0.5f,
              (mask & 8u) != 0
            );
            const std::array<scene_settings_candidate, 1> candidates = {candidate_of(component, core::uuid(0, 1), 0)};
            const resolved_render_settings resolved = resolve_scene_settings(
              project,
              candidates,
              choose_scene_settings(candidates)
            );
            const std::array<bool, SETTINGS_GROUP_COUNT> overridden = {
              (mask & 1u) != 0,
              (mask & 2u) != 0,
              (mask & 4u) != 0,
              (mask & 8u) != 0,
            };
            CHECK(resolved.settings.postProcess == (overridden[0] ? component.postProcess : project.postProcess));
            CHECK(resolved.settings.shadows == (overridden[1] ? component.shadows : project.shadows));
            CHECK(resolved.settings.ssao == (overridden[2] ? component.ssao : project.ssao));
            CHECK(resolved.settings.antiAliasing == (overridden[3] ? component.antiAliasing : project.antiAliasing));
            for (usize group = 0; group < SETTINGS_GROUP_COUNT; ++group) {
                CAPTURE(group);
                const render_settings_source source = overridden[group] ? render_settings_source::SCENE
                                                                        : render_settings_source::PROJECT;
                CHECK(resolved.source[group] == source);
                CHECK(resolved.sceneWinner[group] == (overridden[group] ? 0u : NO_SETTINGS_CANDIDATE));
                CHECK_FALSE(resolved.ambiguous[group]);
            }
            CHECK_FALSE(resolved.postProcessDisabled);
        }
    }

    TEST_CASE("resolve_scene_settings - ambiguity is copied and an invalid winner asserts and keeps the project's") {
        const render_settings_component component = scene_component(0, true, true, true, 0.5f);
        const std::array<scene_settings_candidate, 1> candidates = {candidate_of(component, core::uuid(0, 1), 0)};
        scene_settings_choice choice = {};
        choice.winner[SHADOWS_GROUP] = 0;
        choice.ambiguous[SHADOWS_GROUP] = true;
        const resolved_render_settings ambiguous = resolve_scene_settings(render_settings(), candidates, choice);
        CHECK(ambiguous.ambiguous[SHADOWS_GROUP]);
        CHECK(ambiguous.settings.shadows == component.shadows);

        scene_settings_choice invalid = {};
        invalid.winner[POST_PROCESS_GROUP] = 4;
        testing::expect_assert guard = {};
        const resolved_render_settings resolved = resolve_scene_settings(render_settings(), candidates, invalid);
        CHECK(guard.count() == testing::expected_asserts(1));
        CHECK(resolved.settings == render_settings());
        CHECK(resolved.source[POST_PROCESS_GROUP] == render_settings_source::PROJECT);
        CHECK(resolved.sceneWinner[POST_PROCESS_GROUP] == NO_SETTINGS_CANDIDATE);
    }

    TEST_CASE("resolve_camera_settings - each override group takes the camera's values and source CAMERA") {
        const render_settings_component sceneComponent = scene_component(0, true, true, true, 0.5f, true);
        const std::array<scene_settings_candidate, 1> candidates = {candidate_of(sceneComponent, core::uuid(0, 1), 0)};
        const resolved_render_settings scene = resolve_scene_settings(
          render_settings(),
          candidates,
          choose_scene_settings(candidates)
        );
        const camera_component camera = {};

        SUBCASE("no component") {
            const resolved_render_settings resolved = resolve_camera_settings(scene, camera, nullptr);
            CHECK(resolved.settings == scene.settings);
            CHECK(resolved.source == scene.source);
            CHECK_FALSE(resolved.postProcessDisabled);
        }
        SUBCASE("every flag combination") {
            for (u32 mask = 0; mask < 4; ++mask) {
                CAPTURE(mask);
                post_process_component overrides = {};
                overrides.overridePostProcess = (mask & 1u) != 0;
                overrides.overrideSsao = (mask & 2u) != 0;
                overrides.postProcess.tonemap = tonemap_operator::NONE;
                overrides.ssao.thickness = 0.9f;
                const resolved_render_settings resolved = resolve_camera_settings(scene, camera, &overrides);
                const bool ownPostProcess = overrides.overridePostProcess;
                const bool ownSsao = overrides.overrideSsao;
                const post_process_settings &expectedPostProcess = ownPostProcess ? overrides.postProcess
                                                                                  : scene.settings.postProcess;
                CHECK(resolved.settings.postProcess == expectedPostProcess);
                CHECK(resolved.settings.ssao == (ownSsao ? overrides.ssao : scene.settings.ssao));
                CHECK(resolved.settings.shadows == scene.settings.shadows);
                // Anti-aliasing has no camera layer: the scene's group stays, whatever the camera overrides.
                CHECK(resolved.settings.antiAliasing == scene.settings.antiAliasing);
                CHECK(resolved.source[ANTI_ALIASING_GROUP] == render_settings_source::SCENE);
                const render_settings_source postProcessSource = ownPostProcess ? render_settings_source::CAMERA
                                                                                : render_settings_source::SCENE;
                const render_settings_source ssaoSource = ownSsao ? render_settings_source::CAMERA
                                                                  : render_settings_source::SCENE;
                CHECK(resolved.source[POST_PROCESS_GROUP] == postProcessSource);
                CHECK(resolved.source[SHADOWS_GROUP] == render_settings_source::SCENE);
                CHECK(resolved.source[SSAO_GROUP] == ssaoSource);
                // The scene layer's winners stay reported, also where the camera replaced the group.
                CHECK(resolved.sceneWinner == scene.sceneWinner);
                CHECK_FALSE(resolved.postProcessDisabled);
            }
        }
        SUBCASE("over the project layer") {
            post_process_component overrides = {};
            overrides.overrideSsao = true;
            const resolved_render_settings resolved = resolve_camera_settings(
              resolved_render_settings(),
              camera,
              &overrides
            );
            CHECK(resolved.source[POST_PROCESS_GROUP] == render_settings_source::PROJECT);
            CHECK(resolved.source[SSAO_GROUP] == render_settings_source::CAMERA);
            CHECK(resolved.sceneWinner[SSAO_GROUP] == NO_SETTINGS_CANDIDATE);
        }
    }

    TEST_CASE("resolve_camera_settings - post-processing off keeps the configured values and says it is disabled") {
        camera_component camera = {};
        camera.postProcess = false;
        post_process_component overrides = {};
        overrides.overridePostProcess = true;
        overrides.postProcess.exposure = exposure_mode::MANUAL;
        overrides.postProcess.manualEv100 = 9.0f;
        const resolved_render_settings resolved = resolve_camera_settings(
          resolved_render_settings(),
          camera,
          &overrides
        );
        CHECK(resolved.postProcessDisabled);
        CHECK(resolved.settings.postProcess == overrides.postProcess);
        CHECK(resolved.source[POST_PROCESS_GROUP] == render_settings_source::CAMERA);
        const resolved_render_settings plain = resolve_camera_settings(resolved_render_settings(), camera, nullptr);
        CHECK(plain.postProcessDisabled);
        CHECK(plain.settings == render_settings());
    }

    TEST_CASE("make_camera_view - copies only the enabled override groups and names them in settingsOverride") {
        camera_component camera = {};
        SUBCASE("no component") {
            const render_view view = make_camera_view(camera, math::mat4(1.0f), {}, nullptr);
            CHECK(view.settingsOverride == view_settings_override_flags::NONE);
            CHECK(view.postProcess == post_process_settings());
            CHECK(view.ssao == ssao_settings());
            CHECK(view.debugMode == view_debug_mode::NONE);
        }
        SUBCASE("every flag combination, with post-processing on and off") {
            for (u32 mask = 0; mask < 8; ++mask) {
                CAPTURE(mask);
                camera.postProcess = (mask & 4u) == 0;
                post_process_component overrides = {};
                overrides.overridePostProcess = (mask & 1u) != 0;
                overrides.overrideSsao = (mask & 2u) != 0;
                overrides.postProcess.bloomEnabled = false;
                overrides.ssao.radius = 4.0f;
                const render_view view = make_camera_view(camera, math::mat4(1.0f), {}, &overrides);
                const bool ownPostProcess = overrides.overridePostProcess;
                const bool ownSsao = overrides.overrideSsao;
                CHECK(has_flag(view.settingsOverride, view_settings_override_flags::POST_PROCESS) == ownPostProcess);
                CHECK(has_flag(view.settingsOverride, view_settings_override_flags::SSAO) == ownSsao);
                CHECK(view.postProcess == (ownPostProcess ? overrides.postProcess : post_process_settings()));
                CHECK(view.ssao == (ownSsao ? overrides.ssao : ssao_settings()));
                CHECK(view.flags == (camera.postProcess ? view_flags::NONE : view_flags::NO_POST_PROCESS));
            }
        }
    }

    TEST_CASE("resolve_camera_settings - agrees with effective_view_settings of make_camera_view for random settings") {
        core::random::engine engine(testing::environment().seed);
        for (u32 iteration = 0; iteration < 200; ++iteration) {
            CAPTURE(iteration);
            render_settings_component sceneComponent = {};
            sceneComponent.overridePostProcess = core::random::chance(engine, 0.5);
            sceneComponent.overrideSsao = core::random::chance(engine, 0.5);
            sceneComponent.postProcess = random_post_process(engine);
            sceneComponent.ssao = random_ssao(engine);
            render_settings project = {};
            project.postProcess = random_post_process(engine);
            project.ssao = random_ssao(engine);
            camera_component camera = {};
            camera.postProcess = core::random::chance(engine, 0.5);
            post_process_component overrides = {};
            overrides.overridePostProcess = core::random::chance(engine, 0.5);
            overrides.overrideSsao = core::random::chance(engine, 0.5);
            overrides.postProcess = random_post_process(engine);
            overrides.ssao = random_ssao(engine);
            const bool withComponent = core::random::chance(engine, 0.75);

            const std::array<scene_settings_candidate, 1> candidates = {
              candidate_of(sceneComponent, core::uuid(0, 1), 0),
            };
            const resolved_render_settings scene = resolve_scene_settings(
              project,
              candidates,
              choose_scene_settings(candidates)
            );
            const post_process_component *cameraOverrides = withComponent ? &overrides : nullptr;
            const resolved_render_settings resolved = resolve_camera_settings(scene, camera, cameraOverrides);
            const render_view view = make_camera_view(camera, math::mat4(1.0f), {}, cameraOverrides);
            const view_render_settings effective = effective_view_settings(
              scene.settings.postProcess,
              scene.settings.ssao,
              view
            );
            CHECK(resolved.settings.postProcess == effective.postProcess);
            CHECK(resolved.settings.ssao == effective.ssao);
            CHECK(resolved.postProcessDisabled == has_flag(view.flags, view_flags::NO_POST_PROCESS));
        }
    }

    TEST_CASE("components - camera and light components round-trip through reflected JSON") {
        camera_component cameraValue = {};
        cameraValue.cameraData.projection = projection_type::ORTHOGRAPHIC;
        cameraValue.cameraData.orthographicHeight = 12.5f;
        cameraValue.cameraData.nearPlane = 0.5f;
        cameraValue.cameraData.farPlane = 250.0f;
        cameraValue.layerMask = 0x0000FF00u;
        cameraValue.priority = -3;
        cameraValue.isMain = false;
        cameraValue.postProcess = false;
        const std::string cameraText = to_json_text(cameraValue);
        CHECK(cameraText.find("\"ORTHOGRAPHIC\"") != std::string::npos);
        CHECK(cameraText.find("\"cameraData\"") != std::string::npos);
        const camera_component cameraRestored = from_json_text<camera_component>(cameraText);
        CHECK(cameraRestored == cameraValue);

        light_component lightValue = {};
        lightValue.lightData.type = light_type::SPOT;
        lightValue.lightData.position = math::vec3(1.0f, 2.0f, 3.0f);
        lightValue.lightData.direction = math::vec3(0.0f, 0.0f, -1.0f);
        lightValue.lightData.colour = math::vec3(0.5f, 0.25f, 1.0f);
        lightValue.lightData.intensity = 800.0f;
        lightValue.lightData.range = 15.0f;
        lightValue.lightData.innerConeRadians = 0.2f;
        lightValue.lightData.outerConeRadians = 0.5f;
        lightValue.lightData.sourceRadius = 0.1f;
        lightValue.lightData.castsShadows = true;
        lightValue.lightData.filter = shadow_filter::PCSS;
        lightValue.lightData.shadowResolution = 1024;
        const std::string lightText = to_json_text(lightValue);
        CHECK(lightText.find("\"SPOT\"") != std::string::npos);
        CHECK(lightText.find("\"PCSS\"") != std::string::npos);
        const light_component lightRestored = from_json_text<light_component>(lightText);
        CHECK(lightRestored == lightValue);
    }

    TEST_CASE("mesh_renderer_component - an older scene starts white and a per-object colour survives JSON") {
        const auto older = from_json_text<mesh_renderer_component>(R"({"castsShadows":false})");
        CHECK_FALSE(older.castsShadows);
        CHECK(older.colour == math::vec4(1.0f));
        mesh_renderer_component tinted = older;
        tinted.colour = math::vec4(0.25f, 0.5f, 0.75f, 0.125f);
        CHECK(from_json_text<mesh_renderer_component>(to_json_text(tinted)) == tinted);
    }

    TEST_CASE("components - asset references serialise as uuids and read back unbound") {
        mesh_renderer_component meshRenderer = {};
        meshRenderer.mesh = assets::asset_ref<mesh_asset>(core::uuid(0x1122334455667788ull, 0x99AABBCCDDEEFF00ull));
        meshRenderer.materials[0] = assets::asset_ref<material_asset>(core::uuid(1, 2));
        meshRenderer.materials[3] = assets::asset_ref<material_asset>(core::uuid(3, 4));
        meshRenderer.layerMask = 6;
        meshRenderer.castsShadows = false;
        const std::string text = to_json_text(meshRenderer);
        CHECK(text.find(core::uuid(0x1122334455667788ull, 0x99AABBCCDDEEFF00ull).to_string()) != std::string::npos);
        CHECK(text.find(core::uuid(3, 4).to_string()) != std::string::npos);

        // A bound destination reads back unbound with the stored uuid.
        assets::asset_slot slot = {};
        mesh_renderer_component restored = {};
        restored.mesh = assets::asset_ref<mesh_asset>(core::uuid(9, 9), &slot);
        CHECK(restored.mesh.is_bound());
        const core::result<core::json::document> document = core::json::document::parse(text);
        CONJURE_REQUIRE_OK(document);
        CONJURE_REQUIRE_OK(core::reflect::from_json(restored, document.value().root()));
        CHECK_FALSE(restored.mesh.is_bound());
        CHECK(restored.mesh.id() == meshRenderer.mesh.id());
        CHECK(restored.materials[0].id() == core::uuid(1, 2));
        CHECK(restored.materials[3].id() == core::uuid(3, 4));
        CHECK(restored.materials[1].id().is_null());
        CHECK(restored.layerMask == 6);
        CHECK_FALSE(restored.castsShadows);
        CHECK(restored.receivesShadows);

        sprite_component spriteValue = {};
        spriteValue.texture = assets::asset_ref<texture_asset>(core::uuid(5, 6));
        spriteValue.space = sprite_space::SCREEN;
        spriteValue.layer = -2;
        spriteValue.order = 7;
        spriteValue.size = math::vec2(64.0f, 32.0f);
        const sprite_component spriteRestored = from_json_text<sprite_component>(to_json_text(spriteValue));
        CHECK(spriteRestored == spriteValue);

        environment_component environmentValue = {};
        environmentValue.environment = assets::asset_ref<environment_asset>(core::uuid(7, 8));
        environmentValue.intensity = 0.5f;
        environmentValue.rotationRadians = 1.5f;
        const environment_component environmentRestored = from_json_text<environment_component>(
          to_json_text(environmentValue)
        );
        CHECK(environmentRestored == environmentValue);
    }
}
