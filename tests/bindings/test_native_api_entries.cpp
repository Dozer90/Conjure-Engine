#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "bindings_test_support.h"

#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/call_counters.h"
#include "conjure/bindings/native_api_entries.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/result.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/scripting/native_api.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/render_settings.h"
#endif

#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <set>
#include <string>
#include <string_view>

// native_api_entries.h (docs/design/15_bindings.md 3.1, B2, B3, 3.6): the table is complete after every
// fill, stubs answer NOT_SUPPORTED naming the entry, the bindings groups are exactly the documented ones, core
// slots are untouched, foreign slots are overridden or kept, the committed manifest matches the table, and the
// version 7 table holds the wave 3 entries (GAP-CSHARP, GAP-RENDER-SETTINGS, anti-aliasing), the time group's
// entry (19_ui_system.md 4.6) and the ui group's eighteen (8.4) in their place with their signatures.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    int32_t foreign_set_gravity(const conjure_vec3 *) {
        return 1234;
    }

    int32_t foreign_check(const char *, int32_t, int32_t, const char *, int32_t) {
        return 4321;
    }

    void fake_query_end(uint32_t) {}

    [[nodiscard]] std::set<std::string_view> owned_groups() {
        std::set<std::string_view> groups = {};
        for (const native_entry_descriptor &descriptor : native_entry_descriptors()) {
            if (descriptor.ownedByBindings) {
                groups.insert(descriptor.group);
            }
        }
        return groups;
    }
}

TEST_SUITE("bindings/native_api_entries") {

    TEST_CASE("test_native_table_complete - a null context fills every owned slot with a stub") {
        log_capture logs = {};
        conjure_native_api api = scripting::make_native_api(nullptr);
        const binding_context empty = {};
        CONJURE_REQUIRE_OK(fill_native_table(api, empty));
        const std::span<void *const> slots = scripting::native_api_slots(api);
        for (u32 index = 0; index < NATIVE_FUNCTION_COUNT; ++index) {
            const native_function_id id = static_cast<native_function_id>(index);
            CAPTURE(function_name(id));
            if (!is_bindings_owned(id)) {
                CHECK(slots[index] == nullptr);           // core slots are scripting's
                continue;
            }
            CHECK(slots[index] != nullptr);
            const std::string_view group = native_entry_descriptor_of(id).group;
            if (group == "diagnostics" || group == "rendering") {
                // The diagnostics and rendering groups need no service: their entries are real in every context.
                CHECK(is_implementation_installed(api, id));
                continue;
            }
            CHECK(is_stub_installed(api, id));
            CHECK_FALSE(is_implementation_installed(api, id));
        }

        // Every stub returns -NOT_SUPPORTED and names its entry; uint64_t stubs return 0.
        clear_last_error();
        conjure_transform transform = {};
        CHECK(api.transform_get_local(1, &transform) == to_status(bindings_error::NOT_SUPPORTED));
        CHECK(last_error_message() == "transform_get_local: subsystem unavailable");
        CHECK(api.entity_get_parent(1) == 0);
        CHECK(last_error_message() == "entity_get_parent: subsystem unavailable");
        CHECK(api.scene_loaded_count() == to_status(bindings_error::NOT_SUPPORTED));
        CHECK(api.modules_count() == to_status(bindings_error::NOT_SUPPORTED));
        CHECK(api.asset_type_id("x", 1) == 0);
        CHECK(last_error_code() == bindings_error::NOT_SUPPORTED);
        conjure_frame_stats_block block = {};
        CHECK(api.diagnostics_frame_stats(&block) == to_status(bindings_error::NOT_SUPPORTED));   // real, no stats
        CHECK(active_context().world == nullptr);
        clear_active_context();
    }

    TEST_CASE("test_native_table_complete - a full headless context installs no stub for a compiled-in group") {
        bare_fixture_options options = {};
        options.physics = true;
        options.audio = true;
        bare_fixture fixture(options);
        const conjure_native_api &api = fixture.api();
        for (const native_entry_descriptor &descriptor : native_entry_descriptors()) {
            CAPTURE(function_name(descriptor.id));
            if (!descriptor.ownedByBindings) {
                continue;
            }
            if (!group_available(descriptor.group, fixture.context)) {
                // Compiled out, or a service the bare fixture does not create (the module registry).
                CHECK(is_stub_installed(api, descriptor.id));
                continue;
            }
            CHECK(is_implementation_installed(api, descriptor.id));
            CHECK_FALSE(is_stub_installed(api, descriptor.id));
#if !CONJURE_DISTRIBUTION
            CHECK(is_counting_installed(api, descriptor.id));
#endif
        }
        CHECK(active_context().world == &fixture.world);
        CHECK(active_context().scenes == &fixture.scenes);
    }

    TEST_CASE("native_api_entries - a partial context stubs only the groups whose services are missing") {
        bare_fixture_options options = {};
        options.window = false;
        options.physics = false;
        options.audio = false;
        bare_fixture fixture(options);
        const conjure_native_api &api = fixture.api();
        CHECK(is_implementation_installed(api, native_function_id::transform_get_local));
        CHECK(is_implementation_installed(api, native_function_id::asset_find));
        CHECK(is_implementation_installed(api, native_function_id::diagnostics_check));
        CHECK(is_stub_installed(api, native_function_id::input_clipboard_get));
        CHECK(is_stub_installed(api, native_function_id::modules_count));
        CHECK(is_stub_installed(api, native_function_id::physics_raycast));
        CHECK(is_stub_installed(api, native_function_id::audio_play));
        // A fade without sound sets the target volume, for which the world is enough.
        CHECK(is_implementation_installed(api, native_function_id::audio_fade_to) == group_compiled("audio"));
        CHECK(api.audio_play(1) == to_status(bindings_error::NOT_SUPPORTED));
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::audio_play) == 1);       // the stub is counted too
#endif
        CHECK(group_available("transform", fixture.context));
        CHECK_FALSE(group_available("physics", fixture.context));
        CHECK_FALSE(group_available("nonsense", fixture.context));
        CHECK(group_available("diagnostics", binding_context{}));
        CHECK(group_compiled("asset"));
        CHECK_FALSE(group_compiled("log"));
    }

    TEST_CASE("native_api_entries - owned groups are exactly the documented set") {
        const std::set<std::string_view> groups = owned_groups();
        const std::set<std::string_view> expected = {
          "transform", "entity", "scene", "prefab", "physics", "audio", "input", "asset", "diagnostics", "modules",
          "camera", "render", "rendering", "time", "ui", "save", "application", "window", "sprite_animation"
        };
        CHECK(groups == expected);
        CHECK(groups.size() == BINDINGS_GROUP_COUNT);
        for (const std::string_view group : expected) {
            CAPTURE(group);
            if (group == "physics") {
                CHECK(group_compiled(group) == (CONJURE_BINDINGS_GROUP_COMPILED(physics) == 1));
            } else if (group == "audio") {
                CHECK(group_compiled(group) == (CONJURE_BINDINGS_GROUP_COMPILED(audio) == 1));
            } else if (group == "camera") {
                CHECK(group_compiled(group) == (CONJURE_BINDINGS_GROUP_COMPILED(camera) == 1));
            } else {
                CHECK(group_compiled(group));
            }
        }
        CHECK(CONJURE_BINDINGS_OWNS_GROUP(transform) == 1);
        CHECK(CONJURE_BINDINGS_OWNS_GROUP(entity) == 1);
        CHECK(CONJURE_BINDINGS_OWNS_GROUP(modules) == 1);
        CHECK(CONJURE_BINDINGS_OWNS_GROUP(camera) == 1);
        CHECK(CONJURE_BINDINGS_OWNS_GROUP(render) == 1);
        CHECK(CONJURE_BINDINGS_GROUP_COMPILED(render) == 1);
        CHECK(CONJURE_BINDINGS_OWNS_GROUP(sprite_animation) == 1);
        CHECK(CONJURE_BINDINGS_GROUP_COMPILED(sprite_animation) == 1);
        CHECK(CONJURE_BINDINGS_OWNS_GROUP(rendering) == 1);
        CHECK(CONJURE_BINDINGS_GROUP_COMPILED(rendering) == 1);
        CHECK(CONJURE_BINDINGS_OWNS_GROUP(time) == 1);
        CHECK(CONJURE_BINDINGS_GROUP_COMPILED(time) == 1);
        CHECK(CONJURE_BINDINGS_OWNS_GROUP(log) == 0);
        CHECK(CONJURE_BINDINGS_OWNS_GROUP(query) == 0);
        // The five core entity entries stay scripting's.
        CHECK_FALSE(is_bindings_owned(native_function_id::entity_create));
        CHECK_FALSE(is_bindings_owned(native_function_id::entity_find_by_name));
        CHECK(is_bindings_owned(native_function_id::entity_set_name));
        CHECK(is_bindings_owned(native_function_id::entity_create_many));
    }

    TEST_CASE("native_api_entries - core slots are untouched by fill") {
        conjure_native_api api = scripting::make_native_api(nullptr);
        api.entity_create = [](const char *, int32_t) -> uint64_t {
            return 99;
        };
        api.log_write = [](uint8_t, const char *, int32_t) {};
        const auto createBefore = api.entity_create;
        const auto logBefore = api.log_write;
        CONJURE_REQUIRE_OK(fill_native_table(api, binding_context{}));
        CHECK(api.entity_create == createBefore);
        CHECK(api.log_write == logBefore);
        CHECK(api.query_begin == nullptr);
        CHECK(api.component_has == nullptr);
        CHECK(api.entity_create("a", 1) == 99);
        clear_active_context();
    }

    TEST_CASE("test_generated_manifest_matches - the committed manifest equals the native table") {
        const core::result<core::json::document> parsed = core::json::document::parse_file(manifest_path());
        CONJURE_REQUIRE_OK(parsed);
        const core::json::value root = parsed.value().root();
        REQUIRE(root.is_object());
        CHECK(root["entryCount"].as_u64() == NATIVE_FUNCTION_COUNT);
        CHECK(root["coreEntryCount"].as_u64() == CONJURE_NATIVE_API_CORE_ENTRY_COUNT);
        CHECK(root["version"].as_u64() == CONJURE_NATIVE_API_VERSION);
        const std::string hash = std::string(root["hash"].as_string());
        CHECK(hash == std::format("0x{:016X}", static_cast<u64>(CONJURE_NATIVE_API_HASH)));
        CHECK(scripting::compute_native_api_hash() == CONJURE_NATIVE_API_HASH);

        const core::json::value entries = root["entries"];
        REQUIRE(entries.is_array());
        REQUIRE(entries.size() == NATIVE_FUNCTION_COUNT);
        const std::span<const native_entry_descriptor> descriptors = native_entry_descriptors();
        for (usize index = 0; index < descriptors.size(); ++index) {
            CAPTURE(index);
            const core::json::value entry = entries[index];
            CHECK(entry["index"].as_u64() == index);
            CHECK(entry["group"].as_string() == descriptors[index].group);
            CHECK(entry["name"].as_string() == descriptors[index].name);
            CHECK(entry["signature"].as_string() == descriptors[index].signature);
            const std::string returns = std::string(entry["returns"].as_string());
            CHECK(descriptors[index].signature.starts_with(returns + " ("));
        }
    }

    TEST_CASE("native_api_entries - an override of a filled owned slot warns and installs ours") {
        log_capture logs = {};
        conjure_native_api api = scripting::make_native_api(nullptr);
        api.diagnostics_check = &foreign_check;     // a plugin filled a compiled-in slot by name (R36)
        CONJURE_REQUIRE_OK(fill_native_table(api, binding_context{}));
        CHECK(api.diagnostics_check != &foreign_check);
        CHECK(is_implementation_installed(api, native_function_id::diagnostics_check));
        CHECK(logs.contains(core::log_level::WARN, "diagnostics_check"));
        CHECK(logs.count(core::log_level::WARN) == 1);

        // Our own pointers are never reported as overrides: a second fill is quiet.
        logs.clear();
        CONJURE_REQUIRE_OK(fill_native_table(api, binding_context{}));
        wrap_with_counters(api);
        CONJURE_REQUIRE_OK(fill_native_table(api, binding_context{}));
        CHECK(logs.count(core::log_level::WARN) == 0);
        clear_active_context();
    }

    TEST_CASE("native_api_entries - a plugin fill is kept for a compiled-out group") {
        conjure_native_api api = scripting::make_native_api(nullptr);
        api.physics_set_gravity = &foreign_set_gravity;
        CONJURE_REQUIRE_OK(fill_native_table(api, binding_context{}));
        if (group_compiled("physics")) {
            // Compiled in: the bindings own the slot and replace the plugin's pointer (B3).
            CHECK(api.physics_set_gravity != &foreign_set_gravity);
            CHECK(is_stub_installed(api, native_function_id::physics_set_gravity));
        } else {
            CHECK(api.physics_set_gravity == &foreign_set_gravity);
            const conjure_vec3 gravity = {};
            CHECK(api.physics_set_gravity(&gravity) == 1234);
        }
        clear_active_context();
    }

    TEST_CASE("native_api_entries - fail_entry logs once per entry per frame") {
        log_capture logs = {};
        bindings::detail::clear_frame_failure_log();
        CHECK_FALSE(bindings::detail::failure_logged_this_frame(native_function_id::transform_get_local));
        CHECK(
          bindings::detail::fail_entry(native_function_id::transform_get_local, bindings_error::ENTITY_NOT_ALIVE) == -2
        );
        CHECK(
          bindings::detail::fail_entry(native_function_id::transform_get_local, bindings_error::ENTITY_NOT_ALIVE) == -2
        );
#if !CONJURE_DISTRIBUTION
        CHECK(bindings::detail::failure_logged_this_frame(native_function_id::transform_get_local));
#endif
        CHECK(last_error_message() == "transform_get_local");
#if !CONJURE_DISTRIBUTION
        CHECK(logs.count(core::log_level::DEBUG) == 1);
#endif
        bindings::detail::clear_frame_failure_log();
        CHECK_FALSE(bindings::detail::failure_logged_this_frame(native_function_id::transform_get_local));
        CHECK_FALSE(bindings::detail::failure_logged_this_frame(native_function_id::COUNT));
        clear_last_error();
    }

    TEST_CASE("regression - #236 the native table omits three entries unused by the managed API") {
        CHECK(find_function("transform_set_parent") == native_function_id::COUNT);
        CHECK(find_function("asset_state_of") == native_function_id::COUNT);
        CHECK(find_function("asset_type_of") == native_function_id::COUNT);
        CHECK(find_function("transform_set_parent_ex") == native_function_id::transform_set_parent_ex);
        CHECK(find_function("asset_ref_get") == native_function_id::asset_ref_get);
    }

    TEST_CASE("native_api_entries - version 9 holds 191 entries and keeps mesh access after the window group") {
        CHECK(CONJURE_NATIVE_API_VERSION == 9);
        CHECK(NATIVE_FUNCTION_COUNT == 191);
        CHECK(CONJURE_NATIVE_API_CORE_ENTRY_COUNT == 25);
        CHECK(scripting::compute_native_api_hash() == CONJURE_NATIVE_API_HASH);

        // Appended after entity_get_tag_text, in this order; camera, render, rendering, time and ui are bindings
        // groups of their own.
        constexpr std::array<std::string_view, 63> TAIL = {
          "entity_get_tag_text", "entity_spawn", "camera_main", "camera_screen_ray", "camera_screen_to_world",
          "camera_world_to_screen", "render_resolve_settings", "rendering_get_anti_aliasing",
          "rendering_set_anti_aliasing", "rendering_supported_msaa_sample_counts", "time_set_scale", "ui_is_alive",
          "ui_matches", "ui_find_registered", "ui_get_bool", "ui_set_bool", "ui_get_i32", "ui_set_i32", "ui_get_f32",
          "ui_set_f32", "ui_get_colour", "ui_set_colour", "ui_get_string", "ui_set_string", "ui_get_asset",
          "ui_set_asset", "ui_subscribe", "ui_unsubscribe", "ui_show_screen",
          "save_get_directory",
          "application_quit",
          "window_get_state", "window_get_title", "window_set_title", "window_set_size", "window_set_fullscreen",
          "render_mesh_exists", "render_mesh_get_asset", "render_mesh_set_asset", "render_mesh_get_shadow",
          "render_mesh_set_shadow", "render_mesh_get_colour", "render_mesh_set_colour", "ui_present",
          "asset_update_script_refs", "physics_drop_through", "physics_ignore_collision", "physics_sleep",
          "physics_shape_cast_all", "audio_fade_to", "audio_set_group_paused", "scene_keep",
          "sprite_animation_play", "sprite_animation_stop", "sprite_animation_is_playing", "render_particles_emit",
          "render_line_set_points", "render_trail_clear", "scene_request_tracked", "scene_load_result",
          "camera_drawn_ray", "sprite_animation_read_frame", "physics_character_try_jump"
        };
        for (usize offset = 0; offset < TAIL.size(); ++offset) {
            CAPTURE(offset);
            const u32 index = NATIVE_FUNCTION_COUNT - static_cast<u32>(TAIL.size()) + static_cast<u32>(offset);
            const native_function_id id = static_cast<native_function_id>(index);
            CHECK(function_name(id) == TAIL[offset]);
            CHECK(is_bindings_owned(id));
            CHECK(find_function(TAIL[offset]) == id);
        }
        CHECK(native_entry_descriptor_of(native_function_id::entity_spawn).group == "entity");
        CHECK(native_entry_descriptor_of(native_function_id::camera_main).group == "camera");
        CHECK(native_entry_descriptor_of(native_function_id::camera_drawn_ray).group == "camera");
        CHECK(native_entry_descriptor_of(native_function_id::render_resolve_settings).group == "render");
        CHECK(native_entry_descriptor_of(native_function_id::rendering_get_anti_aliasing).group == "rendering");
        CHECK(native_entry_descriptor_of(native_function_id::rendering_set_anti_aliasing).group == "rendering");
        CHECK(
          native_entry_descriptor_of(native_function_id::rendering_supported_msaa_sample_counts).group == "rendering"
        );
        CHECK(native_entry_descriptor_of(native_function_id::time_set_scale).group == "time");
        CHECK(native_entry_descriptor_of(native_function_id::save_get_directory).group == "save");
        CHECK(native_entry_descriptor_of(native_function_id::application_quit).group == "application");
        CHECK(native_entry_descriptor_of(native_function_id::window_get_state).group == "window");
        CHECK(native_entry_descriptor_of(native_function_id::window_get_title).group == "window");
        CHECK(native_entry_descriptor_of(native_function_id::window_set_title).group == "window");
        CHECK(native_entry_descriptor_of(native_function_id::window_set_size).group == "window");
        CHECK(native_entry_descriptor_of(native_function_id::window_set_fullscreen).group == "window");
        for (usize offset = 11; offset < 29; ++offset) {
            CAPTURE(TAIL[offset]);
            CHECK(native_entry_descriptor_of(find_function(TAIL[offset])).group == "ui");
        }

        // The signatures the generator normalised: the three entries changed in place and the entries added since.
        CHECK(
          native_entry_descriptor_of(native_function_id::query_begin).signature
          == "int32_t (const uint32_t *ids, int32_t count, const uint32_t *withoutIds, int32_t withoutCount, "
             "conjure_query_scope *out)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::physics_overlap_sphere).signature
          == "int32_t (const conjure_vec3 *center, float radius, uint32_t layerMask, uint32_t flags, "
             "uint64_t ignoreEntity, uint64_t *out, int32_t capacity, uint64_t *outParts)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::physics_overlap_box).signature
          == "int32_t (const conjure_vec3 *center, const conjure_vec3 *halfExtents, const conjure_quat_xyzw "
             "*rotation, uint32_t layerMask, uint32_t flags, uint64_t ignoreEntity, uint64_t *out, "
             "int32_t capacity, uint64_t *outParts)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::entity_spawn).signature
          == "int32_t (const conjure_spawn_desc *desc, uint64_t *outEntities)"
        );
        CHECK(native_entry_descriptor_of(native_function_id::camera_main).signature == "uint64_t (void)");
        CHECK(
          native_entry_descriptor_of(native_function_id::camera_screen_ray).signature
          == "int32_t (uint64_t camera, const conjure_vec2 *screenPixels, conjure_vec3 *outOrigin, "
             "conjure_vec3 *outDirection)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::camera_drawn_ray).signature
          == "int32_t (uint64_t camera, const conjure_vec2 *screenPixels, const conjure_vec4 *viewport, "
             "conjure_vec3 *outOrigin, conjure_vec3 *outDirection)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::camera_screen_to_world).signature
          == "int32_t (uint64_t camera, const conjure_vec3 *screenPixelsAndDepth, conjure_vec3 *outWorld)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::camera_world_to_screen).signature
          == "int32_t (uint64_t camera, const conjure_vec3 *world, conjure_vec3 *outScreenPixelsAndDepth)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::render_resolve_settings).signature
          == "int32_t (uint64_t camera, void *outSettings, int32_t size, uint64_t layoutHash, uint32_t *outSources)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::rendering_get_anti_aliasing).signature
          == "int32_t (conjure_anti_aliasing *out)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::rendering_set_anti_aliasing).signature
          == "int32_t (const conjure_anti_aliasing *value)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::rendering_supported_msaa_sample_counts).signature
          == "uint32_t (void)"
        );
        CHECK(native_entry_descriptor_of(native_function_id::time_set_scale).signature == "int32_t (float scale)");
        CHECK(
          native_entry_descriptor_of(native_function_id::ui_matches).signature
          == "int32_t (uint64_t instance, uint64_t contractHash)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::ui_find_registered).signature
          == "uint64_t (const char *utf8Name, int32_t length)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::ui_get_string).signature
          == "int32_t (uint64_t instance, uint64_t contractHash, int32_t member, char *utf8, int32_t capacity)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::ui_set_colour).signature
          == "int32_t (uint64_t instance, uint64_t contractHash, int32_t member, const conjure_vec4 *value)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::ui_subscribe).signature
          == "int32_t (uint64_t instance, uint64_t contractHash, int32_t member, uint32_t managedSlot, "
             "uint32_t managedGeneration, uint64_t *outSubscription)"
        );
        CHECK(
          native_entry_descriptor_of(native_function_id::ui_show_screen).signature == "int32_t (uint64_t instance)"
        );
    }

    TEST_CASE("save_get_directory - editor saves have no route to the player folder") {
        const temp_directory directory = {};
        auto project = engine::project::parse(R"({"name":"Small Game"})", directory.path());
        REQUIRE(project.has_value());
        engine::engine_config config = engine::engine_config::headless_defaults();
        config.editor = true;
        bare_fixture fixture = {};
        CHECK(is_stub_installed(fixture.api(), native_function_id::save_get_directory));
        fixture.context.config = &config;
        fixture.context.project = &*project;
        fixture.fill();
        const auto read = fixture.api().save_get_directory;
        CHECK(read(nullptr, -1) == to_status(bindings_error::INVALID_ARGUMENT));
        const auto path = [read]() {
            const int32_t length = read(nullptr, 0);
            REQUIRE(length > 0);
            std::string bytes(static_cast<usize>(length), ' ');
            REQUIRE(read(bytes.data(), length) == length);
            return bytes;
        };
        CHECK(path().ends_with("/.conjure/play-data"));
        CHECK_FALSE(std::filesystem::exists(directory.file(".conjure")));
        config.editor = false;
        CHECK(path().ends_with("/Games/Small Game"));
        project->description().name = "NUL.txt";
        const auto reserved = path();
        CHECK(reserved.find("/Games/game-") != std::string::npos);
        project->description().name = "a/b";
        const auto first = path();
        CHECK(first.find("/Games/game-") != std::string::npos);
        CHECK(first == path());
        project->description().name = "a:b";
        CHECK(path() != first);
    }

    TEST_CASE("native_api_entries - the time group needs the application") {
        CHECK(group_compiled("time"));
        CHECK_FALSE(group_available("time", binding_context{}));
        conjure_native_api api = scripting::make_native_api(nullptr);
        CONJURE_REQUIRE_OK(fill_native_table(api, binding_context{}));
        CHECK(is_stub_installed(api, native_function_id::time_set_scale));
        CHECK(api.time_set_scale(1.0f) == to_status(bindings_error::NOT_SUPPORTED));
        clear_last_error();
        clear_active_context();
    }

    TEST_CASE("native_api_entries - the rendering group is always compiled and available without a renderer") {
        // Its entries answer for a null renderer themselves (one sample, the defaults, a set that only validates:
        // anti-aliasing design decision 14), so no stub is ever installed for them; test_render_bindings.cpp runs
        // them.
        CHECK(group_compiled("rendering"));
        CHECK(group_available("rendering", binding_context{}));
        conjure_native_api api = scripting::make_native_api(nullptr);
        CONJURE_REQUIRE_OK(fill_native_table(api, binding_context{}));
        constexpr std::array<native_function_id, 3> ENTRIES = {
          native_function_id::rendering_get_anti_aliasing,
          native_function_id::rendering_set_anti_aliasing,
          native_function_id::rendering_supported_msaa_sample_counts,
        };
        for (const native_function_id id : ENTRIES) {
            CAPTURE(function_name(id));
            CHECK(is_bindings_owned(id));
            CHECK(is_implementation_installed(api, id));
            CHECK_FALSE(is_stub_installed(api, id));
        }
        clear_active_context();
    }

    TEST_CASE("native_api_entries - the render group is always compiled and needs the world only") {
        // Without the renderer the group is still built: its entry answers NOT_SUPPORTED itself, as it does while
        // the context holds no project rendering defaults. test_render_bindings.cpp runs the second; no
        // configuration builds the bindings without the renderer today (the engine needs rhi), so the first is
        // compiled nowhere.
        CHECK(group_compiled("render"));
        CHECK_FALSE(group_available("render", binding_context{}));
        bare_fixture fixture = {};
        CHECK(group_available("render", fixture.context));
        CHECK(is_implementation_installed(fixture.api(), native_function_id::render_resolve_settings));
        binding_context noScenes = fixture.context;
        noScenes.scenes = nullptr;
        CHECK(group_available("render", noScenes));
        binding_context noWorld = fixture.context;
        noWorld.world = nullptr;
        CHECK_FALSE(group_available("render", noWorld));
        // from() copies the live defaults the renderer subsystem publishes (null until it publishes them).
        engine::engine_context engineContext = {};
        CHECK(binding_context::from(engineContext).renderDefaults == nullptr);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        renderer::render_defaults defaults = {};
        engineContext.renderDefaults = &defaults;
        CHECK(binding_context::from(engineContext).renderDefaults == &defaults);
#endif
    }

    TEST_CASE("native_api_entries - Sprite Animation needs only the world") {
        bare_fixture fixture = {};
        binding_context worldOnly = {};
        worldOnly.world = &fixture.world;
        CHECK(group_available("sprite_animation", worldOnly));
        CHECK_FALSE(group_available("sprite_animation", binding_context{}));
        CHECK(is_implementation_installed(fixture.api(), native_function_id::sprite_animation_play));
        CHECK(is_implementation_installed(fixture.api(), native_function_id::sprite_animation_stop));
        CHECK(is_implementation_installed(fixture.api(), native_function_id::sprite_animation_is_playing));
        CHECK(is_implementation_installed(fixture.api(), native_function_id::sprite_animation_read_frame));
    }

    TEST_CASE("native_api_entries - the camera group needs the world and the scenes and follows the renderer") {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CHECK(CONJURE_BINDINGS_GROUP_COMPILED(camera) == 1);
#else
        CHECK(CONJURE_BINDINGS_GROUP_COMPILED(camera) == 0);
#endif
        CHECK(group_compiled("camera") == (CONJURE_BINDINGS_GROUP_COMPILED(camera) == 1));
        CHECK_FALSE(group_available("camera", binding_context{}));
        bare_fixture fixture = {};
        CHECK(group_available("camera", fixture.context) == group_compiled("camera"));
        binding_context noScenes = fixture.context;
        noScenes.scenes = nullptr;
        CHECK_FALSE(group_available("camera", noScenes));
        binding_context noWorld = fixture.context;
        noWorld.world = nullptr;
        CHECK_FALSE(group_available("camera", noWorld));
    }

    TEST_CASE(
      "native_api_entries - entity_spawn is the entity group's implementation, the camera group is a stub without "
      "the renderer"
    ) {
        bare_fixture fixture = {};
        const conjure_native_api &api = fixture.api();
        clear_last_error();

        // entity_spawn: installed as the entity group's implementation (test_entity_spawn_bindings.cpp covers it).
        CHECK(is_implementation_installed(api, native_function_id::entity_spawn));
        conjure_spawn_desc desc = {};
        desc.count = 1;
        std::array<uint64_t, 1> spawned = {};
        CHECK(api.entity_spawn(nullptr, spawned.data()) == to_status(bindings_error::INVALID_ARGUMENT));
        CHECK(last_error_message() == "entity_spawn: desc");
        CHECK(spawned[0] == 0);
        CHECK(api.entity_spawn(&desc, spawned.data()) == 1);
        CHECK(fixture.world.is_alive(ecs::entity::from_u64(spawned[0])));
        CHECK(fixture.world.mask_of(ecs::entity::from_u64(spawned[0])).count() == 0);

        // camera_*: the implementation with the renderer (test_camera_bindings.cpp covers it), the stubs without it.
        CHECK(is_implementation_installed(api, native_function_id::camera_main) == group_compiled("camera"));
        const conjure_vec2 pixels = {1.0f, 2.0f};
        const conjure_vec3 point = {1.0f, 2.0f, 3.0f};
        conjure_vec3 origin = {};
        conjure_vec3 direction = {};
        clear_last_error();
        CHECK(api.camera_main() == 0);
        if (group_compiled("camera")) {
            // The real entries: no camera in the bare world is not an error; entity 1 is not alive.
            CHECK(last_error_code() == bindings_error::NONE);
            const int32_t notAlive = to_status(bindings_error::ENTITY_NOT_ALIVE);
            CHECK(api.camera_screen_ray(1, &pixels, &origin, &direction) == notAlive);
            CHECK(api.camera_drawn_ray(1, &pixels, nullptr, &origin, &direction) == notAlive);
            CHECK(api.camera_screen_to_world(1, &point, &origin) == notAlive);
            CHECK(api.camera_world_to_screen(1, &point, &origin) == notAlive);
            CHECK(last_error_message() == "camera_world_to_screen");
        } else {
            CHECK(last_error_code() == bindings_error::NOT_SUPPORTED);
            const int32_t unsupported = to_status(bindings_error::NOT_SUPPORTED);
            CHECK(api.camera_screen_ray(1, &pixels, &origin, &direction) == unsupported);
            CHECK(api.camera_drawn_ray(1, &pixels, nullptr, &origin, &direction) == unsupported);
            CHECK(api.camera_screen_to_world(1, &point, &origin) == unsupported);
            CHECK(api.camera_world_to_screen(1, &point, &origin) == unsupported);
            CHECK(last_error_message() == "camera_world_to_screen: subsystem unavailable");
        }
        clear_last_error();
    }

    TEST_CASE("native_api_entries - is_scope_hook_installed follows wrap_with_counters and a core refill") {
        conjure_native_api api = scripting::make_native_api(nullptr);
        CHECK_FALSE(is_scope_hook_installed(api));
        wrap_with_counters(api);
        CHECK_FALSE(is_scope_hook_installed(api));            // a null query_end gets no hook
        CHECK(api.query_end == nullptr);
        api.query_end = &fake_query_end;
        wrap_with_counters(api);
        CHECK(is_scope_hook_installed(api));
        // A core refill without a wrap (fill_core_native_entries on the live table) writes the raw entry back over
        // the slot: the hook is gone until the next wrap (the subsystem's begin_frame does that).
        api.query_end = &fake_query_end;
        CHECK_FALSE(is_scope_hook_installed(api));
        wrap_with_counters(api);
        CHECK(is_scope_hook_installed(api));
        reset_call_counters();
    }
}
