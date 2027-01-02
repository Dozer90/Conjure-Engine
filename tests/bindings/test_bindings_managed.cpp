#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "conjure/testing/world_builder.h"
#include "bindings_test_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/audio/clip.h"
#include "conjure/audio/clip_asset.h"
#include "conjure/audio/components.h"
#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/bindings_subsystem.h"
#include "conjure/bindings/call_counters.h"
#include "conjure/bindings/marshal.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/math.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/reflect/type_registry.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_time.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/event.h"
#include "conjure/platform/gamepad.h"
#include "conjure/platform/input.h"
#include "conjure/platform/key.h"
#include "conjure/platform/mouse_button.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_runtime.h"
#include "engine/subsystems/audio_components.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/character_controller.h"
    #include "conjure/physics/components.h"
#endif
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/testing/headless_engine.h"

    #include "conjure/renderer/components.h"
    #include "conjure/renderer/material_asset.h"
    #include "conjure/renderer/mesh_asset.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/renderer/render_target.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/renderer/sprite_sheet.h"
    #include "conjure/renderer/texture_asset.h"
    #include "engine/subsystems/renderer_components.h"
    #include "engine/subsystems/renderer_subsystem.h"
#endif

#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The C# facades (docs/design/15_bindings.md 2.5, 2.6, 10) driven through Conjure.TestScripts over the real CLR
// inside a headless application: every probe records what it saw in public fields the test reads back. The
// cases are skipped without the .NET runtime, which CI treats as a failure where the SDK is installed.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

namespace {
    struct reload_label {
        std::string text = {};
    };
}

CONJURE_REFLECT_STRUCT(reload_label, "test.reload.label", CONJURE_FIELD(text));
CONJURE_COMPONENT(reload_label, "test.reload.label");

namespace {

    constexpr std::string_view FACADE_PROBE = "Conjure.TestScripts.BindingFacadeProbe";
    constexpr std::string_view EXCEPTION_PROBE = "Conjure.TestScripts.BindingExceptionProbe";
    constexpr std::string_view PREDICATE_PROBE = "Conjure.TestScripts.BindingPredicateProbe";
    constexpr std::string_view ASSET_PROBE = "Conjure.TestScripts.BindingAssetRefProbe";
    constexpr std::string_view ASSET_RELOAD_PROBE = "Conjure.TestScripts.BindingAssetReloadProbe";
    constexpr std::string_view HELPER_PROBE = "Conjure.TestScripts.BindingHelperProbe";
    constexpr std::string_view MIRROR_PROBE = "Conjure.TestScripts.BindingMirrorProbe";
    constexpr std::string_view BIND_PROBE = "Conjure.TestScripts.BindingAssetBindProbe";
    constexpr std::string_view MODULES_PROBE = "Conjure.TestScripts.BindingModulesProbe";
    constexpr std::string_view INPUT_PROBE = "Conjure.TestScripts.BindingInputProbe";
    constexpr std::string_view INPUT_HELD_PROBE = "Conjure.TestScripts.BindingInputHeldProbe";
    constexpr std::string_view RECORD_SIZE_PROBE = "Conjure.TestScripts.BindingRecordSizeProbe";
    constexpr std::string_view LAYER_MASK_PROBE = "Conjure.TestScripts.BindingLayerMaskProbe";
    constexpr std::string_view AUDIO_FIELDS_PROBE = "Conjure.TestScripts.BindingAudioFieldsProbe";
    constexpr std::string_view COLOR_PROBE = "Conjure.TestScripts.BindingColorProbe";
    constexpr std::string_view ENGINE_PHASE_PROBE = "Conjure.TestScripts.BindingEnginePhaseProbe";
    constexpr std::string_view ASSET_MISMATCH_PROBE = "Conjure.TestScripts.BindingAssetMismatchProbe";
    constexpr std::string_view PUBLIC_TYPES_PROBE = "Conjure.TestScripts.PublicTypesProbe";
    constexpr std::string_view FACADE_EXISTS_PROBE = "Conjure.TestScripts.FacadeExistsProbe";
    constexpr std::string_view ENTITY_FAILURE_PROBE = "Conjure.TestScripts.EntityFailureProbe";
    constexpr std::string_view ENTITY_NAME_PROBE = "Conjure.TestScripts.EntityNameProbe";
    constexpr std::string_view ENTITY_TAG_PROBE = "Conjure.TestScripts.EntityTagProbe";
    constexpr std::string_view WORLD_AXIS_PROBE = "Conjure.TestScripts.WorldAxisProbe";
    constexpr std::string_view RESERVED_FACADE_PROBE = "Conjure.TestScripts.ReservedFacadeProbe";
    constexpr std::string_view RESERVED_PREFAB_DESTROY_PROBE = "Conjure.TestScripts.ReservedPrefabDestroyProbe";
    constexpr std::string_view RENDER_SETTINGS_ERRORS_PROBE = "Conjure.TestScripts.RenderSettingsErrorsProbe";
    constexpr std::string_view LAMP_PREFAB_PATH = "assets://prefabs/lamp.prefab";
    constexpr std::string_view CLIP_PATH = "assets://audio/tone.wav";
    constexpr std::string_view OTHER_PREFAB_PATH = "assets://prefabs/other.prefab";

    [[nodiscard]] assets::cooked_blob prefab_blob(scene::scene &active, ecs::entity root, assets::asset_id id) {
        const auto lamp = scene::prefab::build_document(active, root, "lamp");
        CONJURE_REQUIRE_OK(lamp);
        core::json::writer writer = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::write_prefab(lamp.value(), writer));
        const std::string text = writer.finish();
        const auto bytes = std::as_bytes(std::span<const char>(text.data(), text.size()));
        const assets::cooked_blob_header header = {
          .type = assets::asset_type_traits<scene::prefab_asset>::id(),
          .typeVersion = 1,
          .importerVersion = 1,
          .id = id,
        };
        return assets::make_cooked_blob(header, {}, {bytes.begin(), bytes.end()});
    }

    /// <summary>
    /// managed_app in PLAY mode with a clip asset published under CLIP_PATH.
    /// </summary>
    struct managed_fixture : managed_app {
        assets::asset_id clip = test_uuid(3);

        managed_fixture() {
            REQUIRE(runtime().mode() == scripting::script_mode::PLAY);
            std::unique_ptr<assets::memory_asset_source> owned = std::make_unique<assets::memory_asset_source>();
            const std::vector<std::byte> wav = make_test_wav();
            const core::result<std::vector<std::byte>> cooked = audio::cook_clip(wav, audio::clip_import_settings{});
            CONJURE_REQUIRE_OK(cooked);
            assets::cooked_blob_header header = {};
            header.type = assets::asset_type_traits<audio::audio_clip>::id();
            header.typeVersion = 1;
            header.importerVersion = 1;
            header.id = clip;
            owned->add(assets::make_cooked_blob(header, {}, cooked.value()), CLIP_PATH);
            app().context().assets->add_source(std::move(owned));
        }
    };

    constexpr std::string_view NATIVE_CALL_PROBE = "Conjure.TestScripts.NativeCallProbe";

    // What run_inside_update() waits to call, and the table's entry that calls it meanwhile stands in for.
    std::function<void()> sInsideUpdate = {};
    decltype(conjure_native_api::entity_is_alive) sEntityIsAlive = nullptr;

    int32_t entity_is_alive_inside_update(uint64_t entity) {
        const std::function<void()> calls = std::exchange(sInsideUpdate, {});
        if (calls) {
            calls();
        }
        return sEntityIsAlive(entity);
    }

    /// <summary>
    /// Makes 'calls' once inside a script's OnUpdate, as the script would: a query opens in a script phase alone, and
    /// anywhere else is refused with NOT_IN_PHASE. NativeCallProbe's first Entity.IsAlive leads there, so a failure in
    /// 'calls' may not throw (CHECK, never REQUIRE): it would leave through the script's managed frames.
    /// </summary>
    void run_inside_update(managed_fixture &fixture, std::function<void()> calls) {
        conjure_native_api &api = fixture.runtime().native_api();
        sEntityIsAlive = std::exchange(api.entity_is_alive, &entity_is_alive_inside_update);
        sInsideUpdate = std::move(calls);
        (void) fixture.attach(fixture.create("caller"), NATIVE_CALL_PROBE);
        api.entity_is_alive = sEntityIsAlive;
        const bool waiting = std::exchange(sInsideUpdate, {}) != nullptr;
        REQUIRE_FALSE(waiting);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    void supply_mesh_replacements(assets::asset_manager &manager) {
        auto source = std::make_unique<assets::memory_asset_source>();
        assets::cooked_blob_header mesh = {};
        mesh.type = assets::asset_type_traits<renderer::mesh_asset>::id();
        mesh.typeVersion = renderer::MESH_BLOB_VERSION;
        mesh.importerVersion = 1;
        mesh.id = test_uuid(10);
        source->add(
          assets::make_cooked_blob(mesh, {}, renderer::mesh_asset::unit_cube().write_blob()),
          "assets://replacement.mesh"
        );
        mesh.id = test_uuid(11);
        source->add(
          assets::make_cooked_blob(mesh, {}, renderer::mesh_asset::quad().write_blob()),
          "assets://quad.mesh"
        );
        assets::cooked_blob_header material = {};
        material.type = assets::asset_type_traits<renderer::material_asset>::id();
        material.typeVersion = renderer::MATERIAL_IMPORTER_VERSION;
        material.importerVersion = 1;
        material.id = test_uuid(12);
        source->add(
          assets::make_cooked_blob(material, {}, renderer::material_asset().write_blob()),
          "assets://replacement.cmat"
        );
        material.id = test_uuid(13);
        source->add(assets::make_cooked_blob(material, {}, {std::byte{'{'}}), "assets://broken.cmat");
        manager.add_source(std::move(source));
    }

    constexpr std::string_view NATIVE_STRUCT_HASH_PROBE = "Conjure.TestScripts.NativeStructHashProbe";
    constexpr std::string_view MIRROR_DEFAULTS_PROBE = "Conjure.TestScripts.MirrorDefaultsProbe";
    constexpr std::string_view RENDERING_PROBE = "Conjure.TestScripts.RenderingProbe";

    /// <summary>
    /// The headless_engine_options::addSubsystems hook: the scripting bindings, a user subsystem.
    /// </summary>
    void add_bindings(engine::application &application) {
        application.add_subsystem(std::make_unique<scripting_bindings_subsystem>());
    }

    /// <summary>
    /// Checks the RenderingProbe field 'field' records an ArgumentOutOfRangeException carrying 'nativeMessage'.
    /// </summary>
    void check_refused(const core::json::value &fields, std::string_view field, std::string_view nativeMessage) {
        const std::string_view recorded = fields[field].as_string();
        const std::string expected = std::format("ArgumentOutOfRangeException: {}", nativeMessage);
        CHECK_MESSAGE(recorded.starts_with(expected), field, ": ", recorded);
    }

    /// <summary>
    /// One "name=hash;" pair of NativeStructHashProbe: a registered struct name and the C# layout hash.
    /// </summary>
    struct struct_hash {
        std::string name = {};
        u64 hash = 0;
    };

    constexpr std::string_view RENDER_SETTINGS_LAYOUT_PROBE = "Conjure.TestScripts.RenderSettingsLayoutProbe";
    constexpr std::string_view RENDER_SETTINGS_DEFAULTS_PROBE = "Conjure.TestScripts.RenderSettingsDefaultsProbe";
    constexpr std::string_view RENDER_SETTINGS_OVERRIDE_PROBE = "Conjure.TestScripts.RenderSettingsOverrideProbe";

    /// <summary>
    /// A registered enum as RenderSettingsLayoutProbe prints its mirror: "name=size:enumerator=value,...;" with
    /// each enumerator lower case and without underscores (ACES_FITTED and AcesFitted both give "acesfitted").
    /// </summary>
    [[nodiscard]] std::string native_enum_text(std::string_view registeredName) {
        const core::reflect::enum_info *info = core::reflect::registry().find_enum(registeredName);
        REQUIRE(info != nullptr);
        std::string text = std::format("{}={}:", registeredName, info->underlyingSize);
        for (usize index = 0; index < info->values.size(); ++index) {
            std::string name = {};
            for (const char letter : info->values[index].first) {
                if (letter != '_') {
                    name += static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
                }
            }
            text += std::format("{}{}={}", index > 0 ? "," : "", name, info->values[index].second);
        }
        return text + ";";
    }

    /// <summary>
    /// The pairs of a "name=hash;..." field (the hash in hex); a malformed pair fails the case.
    /// </summary>
    [[nodiscard]] std::vector<struct_hash> parse_struct_hashes(std::string_view text) {
        std::vector<struct_hash> pairs = {};
        while (!text.empty()) {
            const usize end = text.find(';');
            REQUIRE(end != std::string_view::npos);
            const std::string_view pair = text.substr(0, end);
            text.remove_prefix(end + 1);
            const usize equals = pair.find('=');
            REQUIRE(equals != std::string_view::npos);
            const std::string_view digits = pair.substr(equals + 1);
            struct_hash parsed = {};
            parsed.name = std::string(pair.substr(0, equals));
            const char *digitsEnd = digits.data() + digits.size();
            const std::from_chars_result read = std::from_chars(digits.data(), digitsEnd, parsed.hash, 16);
            REQUIRE(read.ec == std::errc{});
            REQUIRE(read.ptr == digitsEnd);
            pairs.push_back(std::move(parsed));
        }
        return pairs;
    }
#endif

    /// <summary>
    /// "Record.Field=offset;" for every field of the C records the managed side mirrors, in the order
    /// BindingRecordSizeProbe.RecordOffsets lists them, version 3's fields and records included. A managed PadN
    /// is byte N of the C 'pad' array; the raycast hit's tail 'pad' and the frame block's tail 'padding' have no
    /// managed field. PublicRaycastHit is Conjure.RaycastHit, whose Layer and private trigger byte sit where the
    /// native hit holds them.
    /// </summary>
    [[nodiscard]] std::string native_record_offsets() {
        std::string text = {};
        const auto add = [&text](std::string_view record, std::string_view field, usize offset) {
            text += std::format("{}.{}={};", record, field, offset);
        };
        add("RayQuery", "Origin", offsetof(conjure_ray_query, origin));
        add("RayQuery", "Direction", offsetof(conjure_ray_query, direction));
        add("RayQuery", "MaxDistance", offsetof(conjure_ray_query, max_distance));
        add("RayQuery", "LayerMask", offsetof(conjure_ray_query, layer_mask));
        add("RayQuery", "IgnoreEntity", offsetof(conjure_ray_query, ignore_entity));
        add("RayQuery", "Flags", offsetof(conjure_ray_query, flags));
        add("RayQuery", "Pad", offsetof(conjure_ray_query, pad));
        add("ShapeQuery", "Ray", offsetof(conjure_shape_query, ray));
        add("ShapeQuery", "Shape", offsetof(conjure_shape_query, shape));
        add("ShapeQuery", "Pad0", offsetof(conjure_shape_query, pad) + 0);
        add("ShapeQuery", "Pad1", offsetof(conjure_shape_query, pad) + 1);
        add("ShapeQuery", "Pad2", offsetof(conjure_shape_query, pad) + 2);
        add("ShapeQuery", "HalfExtents", offsetof(conjure_shape_query, half_extents));
        add("ShapeQuery", "Radius", offsetof(conjure_shape_query, radius));
        add("ShapeQuery", "Rotation", offsetof(conjure_shape_query, rotation));
        add("ShapeQuery", "PadTail", offsetof(conjure_shape_query, pad_tail));
        add("RaycastHit", "Entity", offsetof(conjure_raycast_hit, entity));
        add("RaycastHit", "Point", offsetof(conjure_raycast_hit, point));
        add("RaycastHit", "Normal", offsetof(conjure_raycast_hit, normal));
        add("RaycastHit", "Distance", offsetof(conjure_raycast_hit, distance));
        add("RaycastHit", "Layer", offsetof(conjure_raycast_hit, layer));
        add("RaycastHit", "IsTrigger", offsetof(conjure_raycast_hit, is_trigger));
        add("PublicRaycastHit", "Layer", offsetof(conjure_raycast_hit, layer));
        add("PublicRaycastHit", "_isTrigger", offsetof(conjure_raycast_hit, is_trigger));
        add("AssetInfo", "State", offsetof(conjure_asset_info, state));
        add("AssetInfo", "Pad0", offsetof(conjure_asset_info, pad) + 0);
        add("AssetInfo", "Pad1", offsetof(conjure_asset_info, pad) + 1);
        add("AssetInfo", "Pad2", offsetof(conjure_asset_info, pad) + 2);
        add("AssetInfo", "Version", offsetof(conjure_asset_info, version));
        add("AssetInfo", "TypeId", offsetof(conjure_asset_info, type_id));
        add("ModuleRecord", "VersionMajor", offsetof(conjure_module_record, version_major));
        add("ModuleRecord", "VersionMinor", offsetof(conjure_module_record, version_minor));
        add("ModuleRecord", "VersionPatch", offsetof(conjure_module_record, version_patch));
        add("ModuleRecord", "State", offsetof(conjure_module_record, state));
        add("ModuleRecord", "Kind", offsetof(conjure_module_record, kind));
        add("ModuleRecord", "Pad0", offsetof(conjure_module_record, pad) + 0);
        add("ModuleRecord", "Pad1", offsetof(conjure_module_record, pad) + 1);
        add("ModuleRecord", "FeatureFlags", offsetof(conjure_module_record, feature_flags));
        add("FrameStatsBlock", "FrameMs", offsetof(conjure_frame_stats_block, frame_ms));
        add("FrameStatsBlock", "PhaseMs", offsetof(conjure_frame_stats_block, phase_ms));
        add("FrameStatsBlock", "SubmitMs", offsetof(conjure_frame_stats_block, submit_ms));
        add("FrameStatsBlock", "FixedSteps", offsetof(conjure_frame_stats_block, fixed_steps));
        add("FrameStatsBlock", "JobsExecuted", offsetof(conjure_frame_stats_block, jobs_executed));
        add("FrameStatsBlock", "FrameMemoryHighWater", offsetof(conjure_frame_stats_block, frame_memory_high_water));
        add("FrameStatsBlock", "ManagedAllocatedBytes", offsetof(conjure_frame_stats_block, managed_allocated_bytes));
        add("FrameStatsBlock", "ManagedHeapBytes", offsetof(conjure_frame_stats_block, managed_heap_bytes));
        add("FrameStatsBlock", "ManagedCollections", offsetof(conjure_frame_stats_block, managed_collections));
        add(
          "FrameStatsBlock",
          "ManagedFullCollections",
          offsetof(conjure_frame_stats_block, managed_full_collections)
        );
        add("TransformData", "Position", offsetof(conjure_transform, position));
        add("TransformData", "Rotation", offsetof(conjure_transform, rotation));
        add("TransformData", "Scale", offsetof(conjure_transform, scale));
        add("UuidData", "High", offsetof(conjure_uuid, high));
        add("UuidData", "Low", offsetof(conjure_uuid, low));
        add("CollisionRecord", "Slot", offsetof(conjure_collision_record, slot));
        add("CollisionRecord", "Other", offsetof(conjure_collision_record, other));
        add("CollisionRecord", "Point", offsetof(conjure_collision_record, point));
        add("CollisionRecord", "Normal", offsetof(conjure_collision_record, normal));
        add("CollisionRecord", "Impulse", offsetof(conjure_collision_record, impulse));
        add("CollisionRecord", "Kind", offsetof(conjure_collision_record, kind));
        add("CollisionRecord", "StepEnd", offsetof(conjure_collision_record, step_end));
        add("CreateRequest", "Entity", offsetof(conjure_create_request, entity));
        add("CreateRequest", "ClassHash", offsetof(conjure_create_request, class_hash));
        add("CreateRequest", "Fields", offsetof(conjure_create_request, fields));
        add("CreateRequest", "FieldsSize", offsetof(conjure_create_request, fields_size));
        add("CreateRequest", "Flags", offsetof(conjure_create_request, flags));
        add("CreateRequest", "OutSlot", offsetof(conjure_create_request, out_slot));
        add("ScriptClassDesc", "Hash", offsetof(conjure_script_class_desc, hash));
        add("ScriptClassDesc", "FullName", offsetof(conjure_script_class_desc, full_name));
        add("ScriptClassDesc", "NameLength", offsetof(conjure_script_class_desc, name_length));
        add("ScriptClassDesc", "CallbackMask", offsetof(conjure_script_class_desc, callback_mask));
        add("ScriptClassDesc", "FieldCount", offsetof(conjure_script_class_desc, field_count));
        add("ScriptFieldDesc", "Hash", offsetof(conjure_script_field_desc, hash));
        add("ScriptFieldDesc", "Name", offsetof(conjure_script_field_desc, name));
        add("ScriptFieldDesc", "NameLength", offsetof(conjure_script_field_desc, name_length));
        add("ScriptFieldDesc", "Kind", offsetof(conjure_script_field_desc, kind));
        add("ScriptFieldDesc", "ElementKind", offsetof(conjure_script_field_desc, element_kind));
        add("ScriptFieldDesc", "DefaultJson", offsetof(conjure_script_field_desc, default_json));
        add("ScriptFieldDesc", "DefaultLength", offsetof(conjure_script_field_desc, default_length));
        add("ScriptFieldDesc", "MetaJson", offsetof(conjure_script_field_desc, meta_json));
        add("ScriptFieldDesc", "MetaLength", offsetof(conjure_script_field_desc, meta_length));
        add("ManagedComponentDesc", "NameHash", offsetof(conjure_managed_component_desc, name_hash));
        add("ManagedComponentDesc", "FullName", offsetof(conjure_managed_component_desc, full_name));
        add("ManagedComponentDesc", "NameLength", offsetof(conjure_managed_component_desc, name_length));
        add("ManagedComponentDesc", "Size", offsetof(conjure_managed_component_desc, size));
        add("ManagedComponentDesc", "Alignment", offsetof(conjure_managed_component_desc, alignment));
        add("ManagedComponentDesc", "LayoutHash", offsetof(conjure_managed_component_desc, layout_hash));
        add("ManagedComponentDesc", "SchemaJson", offsetof(conjure_managed_component_desc, schema_json));
        add("ManagedComponentDesc", "SchemaLength", offsetof(conjure_managed_component_desc, schema_length));
        add("QueryScope", "ScopeId", offsetof(conjure_query_scope, scope_id));
        add("QueryScope", "ChunkCount", offsetof(conjure_query_scope, chunk_count));
        add("QueryScope", "Chunks", offsetof(conjure_query_scope, chunks));
        add("ChunkViewData", "Entities", offsetof(conjure_chunk_view, entities));
        add("ChunkViewData", "Columns", offsetof(conjure_chunk_view, columns));
        add("ChunkViewData", "Count", offsetof(conjure_chunk_view, count));
        add("GamepadState", "ButtonsDown", offsetof(conjure_gamepad_state, buttons_down));
        add("GamepadState", "ButtonsPressed", offsetof(conjure_gamepad_state, buttons_pressed));
        add("GamepadState", "ButtonsReleased", offsetof(conjure_gamepad_state, buttons_released));
        add("GamepadState", "Axes", offsetof(conjure_gamepad_state, axes));
        add("GamepadState", "Connected", offsetof(conjure_gamepad_state, connected));
        add("InputBlock", "KeysDown", offsetof(conjure_input_block, keys_down));
        add("InputBlock", "KeysPressed", offsetof(conjure_input_block, keys_pressed));
        add("InputBlock", "KeysReleased", offsetof(conjure_input_block, keys_released));
        add("InputBlock", "MouseX", offsetof(conjure_input_block, mouse_x));
        add("InputBlock", "MouseY", offsetof(conjure_input_block, mouse_y));
        add("InputBlock", "MouseDx", offsetof(conjure_input_block, mouse_dx));
        add("InputBlock", "MouseDy", offsetof(conjure_input_block, mouse_dy));
        add("InputBlock", "ScrollX", offsetof(conjure_input_block, scroll_x));
        add("InputBlock", "ScrollY", offsetof(conjure_input_block, scroll_y));
        add("InputBlock", "MouseButtonsDown", offsetof(conjure_input_block, mouse_buttons_down));
        add("InputBlock", "MouseButtonsPressed", offsetof(conjure_input_block, mouse_buttons_pressed));
        add("InputBlock", "MouseButtonsReleased", offsetof(conjure_input_block, mouse_buttons_released));
        add("InputBlock", "Gamepads", offsetof(conjure_input_block, gamepads));
        add("FrameBlock", "TimeSeconds", offsetof(conjure_frame_block, time_seconds));
        add("FrameBlock", "UnscaledTimeSeconds", offsetof(conjure_frame_block, unscaled_time_seconds));
        add("FrameBlock", "DeltaTime", offsetof(conjure_frame_block, delta_time));
        add("FrameBlock", "FixedDeltaTime", offsetof(conjure_frame_block, fixed_delta_time));
        add("FrameBlock", "TimeScale", offsetof(conjure_frame_block, time_scale));
        add("FrameBlock", "FrameIndex", offsetof(conjure_frame_block, frame_index));
        add("FrameBlock", "FixedStepIndex", offsetof(conjure_frame_block, fixed_step_index));
        add("FrameBlock", "CurrentPhase", offsetof(conjure_frame_block, current_phase));
        add("FrameBlock", "InPlayMode", offsetof(conjure_frame_block, in_play_mode));
        add("FrameBlock", "Input", offsetof(conjure_frame_block, input));
        add("FrameBlock", "ScreenWidth", offsetof(conjure_frame_block, screen_width));
        add("FrameBlock", "ScreenHeight", offsetof(conjure_frame_block, screen_height));
        add("FrameBlock", "ContentScaleX", offsetof(conjure_frame_block, content_scale_x));
        add("FrameBlock", "ContentScaleY", offsetof(conjure_frame_block, content_scale_y));
        add("FrameBlock", "UiScale", offsetof(conjure_frame_block, ui_scale));
        add("FrameBlock", "WindowState", offsetof(conjure_frame_block, window_state));
        add("FrameBlock", "UiCapture", offsetof(conjure_frame_block, ui_capture));
        add("FrameBlock", "UnscaledDeltaTime", offsetof(conjure_frame_block, unscaled_delta_time));
        add("FrameBlock", "PendingTimeScale", offsetof(conjure_frame_block, pending_time_scale));
        add("UiEventRecord", "Instance", offsetof(conjure_ui_event_record, instance));
        add("UiEventRecord", "Context", offsetof(conjure_ui_event_record, context));
        add("UiEventRecord", "Member", offsetof(conjure_ui_event_record, member));
        add("UiEventRecord", "Subscription", offsetof(conjure_ui_event_record, subscription));
        add("UiEventRecord", "SubscriptionGeneration", offsetof(conjure_ui_event_record, subscription_generation));
        add("UiEventRecord", "PayloadOffset", offsetof(conjure_ui_event_record, payload_offset));
        add("UiEventRecord", "PayloadSize", offsetof(conjure_ui_event_record, payload_size));
        add("UiEventRecord", "CallId", offsetof(conjure_ui_event_record, call_id));
        add("UiEventRecord", "Player", offsetof(conjure_ui_event_record, player));
        add("UiEventRecord", "Method", offsetof(conjure_ui_event_record, method));
        add("UiEventRecord", "Status", offsetof(conjure_ui_event_record, status));
        add("UiEventRecord", "Reserved", offsetof(conjure_ui_event_record, reserved));
        add("SpawnComponent", "TypeId", offsetof(conjure_spawn_component, type_id));
        add("SpawnComponent", "Stride", offsetof(conjure_spawn_component, stride));
        add("SpawnComponent", "Data", offsetof(conjure_spawn_component, data));
        add("SpawnDesc", "Components", offsetof(conjure_spawn_desc, components));
        add("SpawnDesc", "ComponentCount", offsetof(conjure_spawn_desc, component_count));
        add("SpawnDesc", "Count", offsetof(conjure_spawn_desc, count));
        add("SpawnDesc", "Parent", offsetof(conjure_spawn_desc, parent));
        add("SpawnDesc", "Flags", offsetof(conjure_spawn_desc, flags));
        add("SpawnDesc", "Pad", offsetof(conjure_spawn_desc, pad));
        add("ManagedMemory", "ThreadAllocatedBytes", offsetof(conjure_managed_memory, thread_allocated_bytes));
        add("ManagedMemory", "HeapBytes", offsetof(conjure_managed_memory, heap_bytes));
        add("ManagedMemory", "Gen0Collections", offsetof(conjure_managed_memory, gen0_collections));
        add("ManagedMemory", "Gen2Collections", offsetof(conjure_managed_memory, gen2_collections));
        add("AntiAliasingSettings", "MsaaSampleCount", offsetof(conjure_anti_aliasing, msaa_sample_count));
        add("AntiAliasingSettings", "Post", offsetof(conjure_anti_aliasing, post));
        add("AntiAliasingSettings", "Pad0", offsetof(conjure_anti_aliasing, pad) + 0);
        add("AntiAliasingSettings", "Pad1", offsetof(conjure_anti_aliasing, pad) + 1);
        add("AntiAliasingSettings", "Pad2", offsetof(conjure_anti_aliasing, pad) + 2);
        add("AntiAliasingSettings", "FxaaSubpixel", offsetof(conjure_anti_aliasing, fxaa_subpixel));
        return text;
    }
}

TEST_SUITE("bindings/bindings_managed") {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("bindings_managed - an unparented spawn outlives its additive room and keeps its mesh [dotnet]") {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        auto &context = fixture.app().context();
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.assets);
        auto &scenes = CONJURE_REQUIRE_NOT_NULL(context.scenes);
        auto &scripts = fixture.runtime();
        supply_mesh_replacements(manager);
        const auto model = test_uuid(40);
        const auto root = fixture.create("enemy");
        auto blob = prefab_blob(scenes.active(), root, model);
        CONJURE_REQUIRE_OK(scenes.active().destroy_now(root));
        auto source = std::make_unique<assets::memory_asset_source>();
        source->add(assets::make_cooked_blob(blob.header, {test_uuid(10), test_uuid(12)}, std::move(blob.payload)));
        manager.add_source(std::move(source));
        core::vfs::memory_file_system files = {};
        const std::string room = R"({"format":"conjure.scene","version":1,"name":"room","settings":{},)"
          R"("roots":["00000000-0000-4000-8000-000000000123"],"archive":{"entities":[{"components":{)"
          R"("conjure.scene.guid":{"value":"00000000-0000-4000-8000-000000000123"}}}]}})";
        CONJURE_REQUIRE_OK(files.write_text_file("room.scene.json", room));
        const auto loaded = scenes.load_file(files, "room.scene.json", scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(loaded);
        REQUIRE_FALSE(scenes.active().roots().empty());
        const auto owner = scenes.active().roots().back().entity;
        scene::prefab_instance marker = {};
        marker.prefab = assets::asset_ref<scene::prefab_asset>(model);
        CONJURE_REQUIRE_OK(context.world->add<scene::prefab_instance>(owner, marker));
        scripts.on_asset_write(owner, scenes.active().ids().prefabInstance, true);
        scripts.on_late_writes();
        manager.flush();
        const auto id = uuid_of(model);
        uint64_t spawned = 0;
        REQUIRE(scripts.native_api().prefab_instantiate(&id, 0, nullptr, &spawned) == 0);
        CONJURE_REQUIRE_OK(scenes.unload(loaded.value()));
        manager.collect();
        CHECK_FALSE(context.world->is_alive(owner));
        CHECK(context.world->is_alive(ecs::entity::from_u64(spawned)));
        for (const auto &asset : {model, test_uuid(10), test_uuid(12)}) {
            CHECK(manager.state_of(asset) == assets::asset_state::LOADED);
        }
    }
#endif


    TEST_CASE("Application.Quit - headless exits before the frame limit after OnDestroy [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        auto config = headless_config();
        config.maxFrames = 20;
        config.scripting.useNullHost = false;
        config.scripting.managedDirectory = managed_directory();
        config.scripting.gameAssembly = test_scripts_assembly();
        auto app = make_app(config);
        CONJURE_REQUIRE_OK(app->initialise());
        const auto entity = app->context().scenes->active().create_entity(core::string_id("Quitting"));
        CONJURE_REQUIRE_OK(entity);
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(app->context().scripting);
        const auto fields = core::json::object({});
        const auto id = runtime.add_script(
          *entity, scripting::script_name_hash("Conjure.TestScripts.QuitProbe"), fields.root()
        );
        REQUIRE(id.is_valid());
        const log_capture logs = {};
        CHECK(app->run() == 0);
        CHECK(app->time().frameIndex > 0);
        CHECK(app->time().frameIndex < config.maxFrames);
        CHECK(logs.contains(core::log_level::WARN, "QuitProbe destroyed after return"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "QuitProbe destroyed inside callback"));
    }

    TEST_CASE("bindings_managed - facade switches target their component and allow immediate Play [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const auto owner = fixture.create("Switches");
        // OnCreate alone, before a frame in which the audio system takes the request.
        const auto probe = fixture.attach(owner, "Conjure.TestScripts.SwitchFacadeProbe", 0);
        fixture.runtime().flush_pending();
        CHECK(fixture.field_string(probe, "Errors") == "none");
        CHECK(fixture.field_i64(probe, "Sound") == 1);
        CHECK(fixture.field_i64(probe, "Listener") == 1);
        CHECK(fixture.field_i64(probe, "Body") == 1);
        CHECK(fixture.field_i64(probe, "Controller") == 1);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CHECK(fixture.field_i64(probe, "View") == 1);
#else
        CHECK(fixture.field_i64(probe, "View") == 0);
#endif
        const auto *source = fixture.app().context().world->get<audio::audio_source>(owner);
        REQUIRE(source != nullptr);
        CHECK(source->playbackRequest == audio::audio_playback_request::PLAY);
        // The audio system takes it as the request of a source that is on: one that is off is told so.
        fixture.step(1);
        source = fixture.app().context().world->get<audio::audio_source>(owner);
        REQUIRE(source != nullptr);
        CHECK(source->playbackRequest == audio::audio_playback_request::NONE);
        CHECK_FALSE(logs.contains("is asked to play"));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("bindings_managed - facade calls increment the counters [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        reset_call_counters();
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), FACADE_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Ran") == 1);
        CHECK(fixture.field_i64(probe, "PositionY") == 3);
        CHECK(fixture.field_i64(probe, "ChildCount") == 2);
        CHECK(fixture.field_i64(probe, "TagMatches") == 1);
        CHECK(fixture.field_i64(probe, "Layer") == 5);
        CHECK(fixture.field_i64(probe, "WasDisabled") == 1);
        CHECK(fixture.field_i64(probe, "LoadedScenes") == 0);
        CHECK(fixture.field_i64(probe, "GravityNegative") == 1);
        CHECK(fixture.field_i64(probe, "MasterGainPercent") == 100);
        CHECK(fixture.field_i64(probe, "CursorMode") == static_cast<i64>(conjure_cursor_mode::HIDDEN));
        CHECK(fixture.field_i64(probe, "ModuleCount") > 0);
        // Distribution keeps no counters: Diagnostics.CallCount throws NotSupportedException and the probe stores -1.
#if CONJURE_DISTRIBUTION
        CHECK(fixture.field_i64(probe, "SetLocalCallsSeen") == -1);
#else
        CHECK(fixture.field_i64(probe, "SetLocalCallsSeen") >= 2);
        CHECK(call_count(native_function_id::transform_set_local) >= 2);
        CHECK(call_count(native_function_id::entity_create_many) >= 1);
        CHECK(call_count(native_function_id::entity_set_tag) >= 1);
        CHECK(call_count(native_function_id::physics_get_gravity) >= 1);
        CHECK(call_count(native_function_id::audio_get_master_gain) >= 1);
        CHECK(call_count(native_function_id::input_set_cursor_mode) >= 1);
        CHECK(call_count(native_function_id::diagnostics_check) >= 1);
        CHECK(call_count(native_function_id::diagnostics_call_count) >= 1);
        CHECK(call_count(native_function_id::modules_count) >= 1);
#endif
        CHECK(fixture.app().context().checks->all_passed());
        CHECK(fixture.app().context().checks->record_count() >= 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - code sweep W5-FEATURE-TEST-H the CLR's assembly load registrations are counted [dotnet]" *
      doctest::timeout(120)
    ) {
        // Conjure.TestScripts declares script classes with fields and [EcsComponent] structs: loading it at startup
        // calls the three core registration entries, which used to stay unwrapped until after the load.
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        reset_call_counters();
        managed_fixture fixture = {};
        REQUIRE(fixture.runtime().is_assembly_loaded());
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::script_register_class) > 0);
        CHECK(call_count(native_function_id::script_register_field) > 0);
        CHECK(call_count(native_function_id::component_register_managed) > 0);
#endif
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("bindings_managed - every status maps to its exception type [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), EXCEPTION_PROBE);
        CHECK(fixture.field_string(probe, "DeadEntity") == "EntityNotAliveException");
        CHECK(fixture.field_string(probe, "UnknownLayer") == "KeyNotFoundException");
        CHECK(fixture.field_string(probe, "UnknownScene") == "KeyNotFoundException");
        CHECK(fixture.field_string(probe, "NullAsset") == "ArgumentException");
        CHECK(fixture.field_string(probe, "UnloadedPrefab") == "AssetNotLoadedException");
        CHECK(fixture.field_string(probe, "MissingComponent") == "ConjureNativeException");
        CHECK(fixture.field_string(probe, "LastErrorMessage").find("transform_get_local") != std::string::npos);
        CHECK(fixture.field_i64(probe, "LastErrorStatus") == -static_cast<i64>(bindings_error::ENTITY_NOT_ALIVE));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "bindings_managed - scripting.ui_dispatch reaches the CLR, which answers every UI event record [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        // Stands in for the UI runtime's queue for one frame: two deliveries of one occurrence sharing its payload,
        // and a release. No managed subscription exists, so neither delivery finds its subscription.
        struct three_record_source final : scripting::ui_event_source {
            std::array<conjure_ui_event_record, 3> records = {};
            std::array<u8, 4> payload = {1, 2, 3, 4};
            u32 takes = 0;
            u32 reports = 0;
            std::vector<u8> statuses = {};
            i32 result = -1;

            [[nodiscard]] scripting::ui_event_batch take_ui_events() override {
                ++takes;
                if (takes > 1) {
                    return {};
                }
                records[0].subscription = 1;
                records[0].payload_offset = 1;
                records[0].payload_size = 2;
                records[1] = records[0];
                records[1].subscription = 2;
                records[2].subscription = 3;
                records[2].status = static_cast<u8>(conjure_ui_event_status::RELEASED);
                return scripting::ui_event_batch{records, payload};
            }

            void ui_events_dispatched(std::span<const conjure_ui_event_record> dispatched, i32 returned) override {
                ++reports;
                statuses.clear();
                for (const conjure_ui_event_record &record : dispatched) {
                    statuses.push_back(record.status);
                }
                result = returned;
            }
        };
        // Declared before the application, so it outlives it even when a REQUIRE ends the case early.
        three_record_source source = {};
        managed_fixture fixture = {};
        fixture.runtime().set_ui_event_source(&source);
        CONJURE_REQUIRE_OK(fixture.app().step_frame());
        fixture.runtime().set_ui_event_source(nullptr);
        CHECK(source.takes == 1);
        REQUIRE(source.reports == 1);
        CHECK(source.result == 0);                      // no handler ran
        CHECK(
          source.statuses
          == std::vector<u8>{
            static_cast<u8>(conjure_ui_event_status::TARGET_GONE),
            static_cast<u8>(conjure_ui_event_status::TARGET_GONE),
            static_cast<u8>(conjure_ui_event_status::RELEASED),
          }
        );
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "bindings_managed - predicates are false on dead entities and setters throw [dotnet]" * doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), PREDICATE_PROBE);
        CHECK(fixture.field_i64(probe, "IsAlive") == 0);
        CHECK(fixture.field_i64(probe, "Enabled") == 0);
        CHECK(fixture.field_i64(probe, "IsSleeping") == 0);
        CHECK(fixture.field_i64(probe, "IsPlaying") == 0);
        CHECK(fixture.field_i64(probe, "IsInstanceRoot") == 0);
        CHECK(fixture.field_i64(probe, "ChildCount") == 0);
        CHECK(fixture.field_string(probe, "SetterThrew") == "EntityNotAliveException");
        CHECK(fixture.field_string(probe, "EnabledSetterThrew") == "EntityNotAliveException");
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("bindings_managed - EndFrame follows only changed asset fields [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        auto &manager = *fixture.app().context().assets;
        std::string_view fields = "{}";
        bool destroy = false;
        SUBCASE("destroy the owner with a live field") {
            destroy = true;
        }
        SUBCASE("scalar") {}
        SUBCASE("array element written in place") {
            fields = R"({"Mode":1})";
        }
        SUBCASE("list element written in place") {
            fields = R"({"Mode":2})";
        }
        const auto owner = fixture.create("radio");
#if !CONJURE_DISTRIBUTION
        constexpr auto UPDATE_REFS = native_function_id::asset_update_script_refs;
        const u32 beforeAttach = call_count(UPDATE_REFS);
#endif
        const auto probe = fixture.attach(owner, "Conjure.TestScripts.ScriptAssetChangeProbe", 3, fields);
        CHECK(fixture.field_i64(probe, "ReadyAtAssignment") == 0);
        manager.flush();
        manager.collect();
        REQUIRE(manager.state_of(fixture.clip) == assets::asset_state::LOADED);
        const u64 revision = fixture.runtime().asset_revision();
#if !CONJURE_DISTRIBUTION
        // Native code also ignores equal snapshots. Count calls across the steady frame
        // to catch a redundant managed publication even when the revision stays put.
        const u32 afterAssignment = call_count(UPDATE_REFS);
        CHECK(afterAssignment > beforeAttach);
#endif
        fixture.step(1);
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(UPDATE_REFS) == afterAssignment);
#endif
        CHECK(fixture.runtime().asset_revision() == revision);
        auto *bindings = find_bindings(fixture.app());
        REQUIRE(bindings != nullptr);
        CHECK_FALSE(bindings->residency().holds(fixture.clip));
        if (destroy) {
            CONJURE_REQUIRE_OK(fixture.app().context().world->destroy_entity(owner));
        }
        fixture.step(4);
        manager.collect();
        CHECK(manager.state_of(fixture.clip) == assets::asset_state::UNLOADED);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("bindings_managed - assigning a clip and calling Play together starts once ready [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const auto speaker = fixture.create("radio");
        const auto probe = fixture.attach(speaker, "Conjure.TestScripts.ScriptAssetChangeProbe", 3, R"({"Mode":3})");
        CHECK(fixture.field_i64(probe, "ReadyAtAssignment") == 0);
        fixture.app().context().assets->flush();
        fixture.step(2);
        const auto &world = *fixture.app().context().world;
        const auto &source = CONJURE_REQUIRE_NOT_NULL(world.get<audio::audio_source>(speaker));
        CHECK(source.clip.id() == fixture.clip);
        CHECK(source.clip.get() != nullptr);
        CHECK(source.isPlaying);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("bindings_managed - written mirror slots load after successful writes [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        auto &manager = *fixture.app().context().assets;
        auto &world = *fixture.app().context().world;
        auto &api = fixture.runtime().native_api();
        const u32 type = world.registry().id_of<audio::audio_source>().value;
        ecs::entity owner = fixture.create("speaker");
        audio::audio_source value = {};
        value.clip = assets::asset_ref<audio::audio_clip>(fixture.clip);
        value.playOnStart = false;
        bool written = true;
        const auto check_not_loaded_yet = [&] {
            CHECK(manager.state_of(fixture.clip) != assets::asset_state::LOADED);
        };
        SUBCASE("direct add") {
            REQUIRE(api.component_add(owner.to_u64(), type, &value) == 1);
            check_not_loaded_yet();
        }
        SUBCASE("direct set") {
            CONJURE_REQUIRE_OK(world.add<audio::audio_source>(owner));
            REQUIRE(api.component_set(owner.to_u64(), type, &value) == 1);
            check_not_loaded_yet();
        }
        SUBCASE("read-only query") {
            CONJURE_REQUIRE_OK(world.add<audio::audio_source>(owner, value));
            run_inside_update(fixture, [&] {
                conjure_query_scope scope = {};
                CHECK(api.query_begin_access(&type, 1, 0, nullptr, 0, 0, &scope) == 0);
                CHECK(scope.chunk_count == 1);
                api.query_end(scope.scope_id);
                check_not_loaded_yet();
            });
            written = false;
        }
        SUBCASE("write through query") {
            CONJURE_REQUIRE_OK(world.add<audio::audio_source>(owner));
            run_inside_update(fixture, [&] {
                conjure_query_scope scope = {};
                CHECK(api.query_begin(&type, 1, nullptr, 0, &scope) == 0);
                CHECK(scope.chunk_count == 1);
                if (scope.chunk_count == 1) {
                    auto *rows = static_cast<audio::audio_source *>(scope.chunks[0].columns[0]);
                    rows[0].playOnStart = false;
                    rows[0].clip = value.clip;
                }
                api.query_end(scope.scope_id);
                check_not_loaded_yet();
            });
        }
        SUBCASE("deferred add") {
            run_inside_update(fixture, [&] {
                conjure_query_scope scope = {};
                CHECK(api.query_begin(&type, 1, nullptr, 0, &scope) == 0);
                CHECK(api.component_add(owner.to_u64(), type, &value) == 1);
                api.query_end(scope.scope_id);
                check_not_loaded_yet();
            });
        }
        SUBCASE("a reserved entity obtains a clip before the query ends") {
            u64 reserved = 0;
            run_inside_update(fixture, [&] {
                conjure_query_scope scope = {};
                CHECK(api.query_begin(&type, 1, nullptr, 0, &scope) == 0);
                reserved = api.entity_create(nullptr, 0);
                CHECK(api.component_add(reserved, type, &value) == 1);
                api.query_end(scope.scope_id);
                check_not_loaded_yet();
            });
            REQUIRE(reserved != 0);
            owner = ecs::entity::from_u64(reserved);
        }
        SUBCASE("spawn broadcast") {
            const conjure_spawn_component part = {type, 0, &value};
            const conjure_spawn_desc desc = {&part, 1, 1, 0, 0, 0};
            u64 packed = 0;
            REQUIRE(api.entity_spawn(&desc, &packed) == 1);
            owner = ecs::entity::from_u64(packed);
            check_not_loaded_yet();
        }
        SUBCASE("refused write") {
            CHECK(api.component_set(owner.to_u64(), type, &value) == 0);
            check_not_loaded_yet();
            written = false;
        }
        SUBCASE("final value wins") {
            REQUIRE(api.component_add(owner.to_u64(), type, &value) == 1);
            value.clip = {};
            REQUIRE(api.component_set(owner.to_u64(), type, &value) == 1);
            check_not_loaded_yet();
            written = false;
        }

        fixture.step(2);
        manager.flush();
        manager.collect();
        CHECK((manager.state_of(fixture.clip) == assets::asset_state::LOADED) == written);
        if (written) {
            const auto &source = CONJURE_REQUIRE_NOT_NULL(std::as_const(world).get<audio::audio_source>(owner));
            CHECK(source.clip.get() != nullptr);
            const auto sourceType = world.registry().id_of<audio::audio_source>();
            CONJURE_REQUIRE_OK(world.set_component_enabled(owner, sourceType, false));
            fixture.step(1);
            manager.collect();
            CHECK(manager.state_of(fixture.clip) == assets::asset_state::LOADED);
            // Removing an already disabled component sends no second REMOVED event.
            CONJURE_REQUIRE_OK(world.remove<audio::audio_source>(owner));
            fixture.step(1);
            manager.collect();
            CHECK(manager.state_of(fixture.clip) == assets::asset_state::UNLOADED);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("bindings_managed - AssetRef find, load and IsLoaded [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), ASSET_PROBE, 4);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Found") == 1);
        CHECK(fixture.field_i64(probe, "LoadedBeforeLoad") == 0);
        CHECK(fixture.field_i64(probe, "LoadedAfterFrames") == 1);
        CHECK(fixture.field_i64(probe, "TypeIdNonZero") == 1);
        CHECK(fixture.field_i64(probe, "MissingIsInvalid") == 1);
        CHECK(fixture.field_string(probe, "IdText") == fixture.clip.to_string());
        CHECK(fixture.field_i64(probe, "DurationMs") == 100);
        CHECK(fixture.app().context().assets->state_of(fixture.clip) == assets::asset_state::LOADED);
        scripting_bindings_subsystem *bindings = find_bindings(fixture.app());
        REQUIRE(bindings != nullptr);
        CHECK(bindings->residency().holds(fixture.clip));
        fixture.step(1);
        CHECK(fixture.field_i64(probe, "Released") == 1);
        CHECK_FALSE(bindings->residency().holds(fixture.clip));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - F661 IsLoaded follows the published asset type across reloads [dotnet]" * doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(fixture.app().context().assets);
        const auto loaded = manager.load_blocking(fixture.clip);
        CONJURE_REQUIRE_OK(loaded);
        const auto probe = fixture.attach(fixture.create("probe"), ASSET_RELOAD_PROBE, 0);
        fixture.runtime().flush_pending();
        const auto check = [&](assets::asset_state state, int clipLoaded, int prefabLoaded) {
            // Run only the script phase so the asset manager cannot finish a pending reload before the probe.
            fixture.runtime().run_phase(scripting::script_phase::UPDATE, 0.016f);
            CHECK(fixture.field_string(probe, "Error") == "none");
            CHECK(fixture.field_i64(probe, "State") == static_cast<i64>(state));
            CHECK(fixture.field_i64(probe, "UntypedLoaded") == 1);
            CHECK(fixture.field_i64(probe, "ClipLoaded") == clipLoaded);
            CHECK(fixture.field_i64(probe, "PrefabLoaded") == prefabLoaded);
        };
        manager.reload(fixture.clip);
        check(assets::asset_state::RELOADING, 1, 0);
        manager.flush();
        check(assets::asset_state::LOADED, 1, 0);

        scene::scene &active = CONJURE_REQUIRE_NOT_NULL(fixture.app().context().scenes).active();
        auto replacement = std::make_unique<assets::memory_asset_source>();
        replacement->add(prefab_blob(active, fixture.create("lamp"), fixture.clip), LAMP_PREFAB_PATH);
        manager.swap_source(std::move(replacement));
        manager.reload(fixture.clip);
        manager.flush();
        check(assets::asset_state::LOADED, 0, 1);
        manager.reload(fixture.clip);
        check(assets::asset_state::RELOADING, 0, 1);
        manager.flush();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - F661 a prefab waits for its module values to be read again [dotnet]" * doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        auto &context = fixture.app().context();
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.assets);
        auto &registry = CONJURE_REQUIRE_NOT_NULL(context.components);
        auto &world = CONJURE_REQUIRE_NOT_NULL(context.world);
        auto &active = CONJURE_REQUIRE_NOT_NULL(context.scenes).active();
        const auto descriptor = ecs::describe_component<reload_label>();
        const auto label = registry.register_described(descriptor);
        CONJURE_REQUIRE_OK(label);
        const ecs::entity root = fixture.create("lamp");
        CONJURE_REQUIRE_OK(world.add<reload_label>(root, {"from the file"}));
        const auto lamp = test_uuid(4);
        const auto other = test_uuid(5);
        const auto original = prefab_blob(active, root, lamp);
        CONJURE_REQUIRE_OK(active.destroy_now(root));
        auto owned = std::make_unique<assets::memory_asset_source>();
        auto &source = *owned;
        source.add(original, LAMP_PREFAB_PATH);
        source.add(prefab_blob(active, fixture.create("plain"), other), OTHER_PREFAB_PATH);
        manager.add_source(std::move(owned));
        const auto loaded = manager.load_blocking(lamp);
        CONJURE_REQUIRE_OK(loaded);
        const auto plain = manager.load_blocking(other);
        CONJURE_REQUIRE_OK(plain);
        const u32 version = loaded.value().version();

        const auto attach = [&](std::string_view path) {
            const auto fields = std::format(R"({{"Path":"{}"}})", path);
            return fixture.attach(fixture.create("probe"), ASSET_RELOAD_PROBE, 0, fields);
        };
        const auto probe = attach(LAMP_PREFAB_PATH);
        const auto otherProbe = attach(OTHER_PREFAB_PATH);
        fixture.runtime().flush_pending();
        auto &api = fixture.runtime().native_api();
        const auto id = uuid_of(lamp);
        const auto otherId = uuid_of(other);
        const auto check = [&](
          const conjure_uuid &asset,
          scripting::script_entry_id script,
          assets::asset_state state,
          u32 expectedVersion,
          bool ready
        ) {
            conjure_asset_info info = {};
            CHECK(api.asset_ref_get(&asset, static_cast<uint64_t>(original.header.type), &info) == (ready ? 0 : 1));
            conjure_asset_info untyped = {};
            CHECK(api.asset_ref_get(&asset, 0, &untyped) == (ready ? 0 : 1));
            CHECK(untyped.state == static_cast<uint8_t>(state));
            CHECK(info.state == static_cast<uint8_t>(state));
            CHECK(info.version == expectedVersion);
            CHECK(fixture.field_string(script, "Error") == "none");
            CHECK(fixture.field_i64(script, "State") == static_cast<i64>(state));
            CHECK(fixture.field_i64(script, "Version") == expectedVersion);
            CHECK(fixture.field_i64(script, "UntypedLoaded") == static_cast<i64>(ready));
            CHECK(fixture.field_i64(script, "PrefabLoaded") == static_cast<i64>(ready));
        };
        const auto checkMessage = [&]() {
            CHECK(last_error_message().find(lamp.to_string()) != std::string_view::npos);
            CHECK(last_error_message().find("code module changed") != std::string_view::npos);
        };
        const auto refused = [&](assets::asset_state state) {
            fixture.runtime().run_phase(scripting::script_phase::UPDATE, 0.016f);
            check(id, probe, state, version, false);
            const u32 before = world.entity_count();
            const int32_t unavailable = to_status(bindings_error::ASSET_NOT_LOADED);
            std::array<uint64_t, 2> roots = {};
            CHECK(api.prefab_instantiate(&id, 0, nullptr, &roots[0]) == unavailable);
            checkMessage();
            CHECK(api.prefab_instantiate_many(&id, 0, 2, roots.data()) == unavailable);
            checkMessage();
            CHECK(world.entity_count() == before);
        };

        // The module releases its non-trivial values before detaching its code. Both assets now reload.
        manager.reload(other);
        const std::array<u16, 1> ids = {label.value().value};
        CHECK(manager.release_component_values(ids, assets::component_release_reason::MODULE_CHANGE) == 1);
        CONJURE_REQUIRE_OK(registry.detach_ops(label.value()));
        refused(assets::asset_state::RELOADING);
        check(otherId, otherProbe, assets::asset_state::RELOADING, plain.value().version(), true);
        std::array<uint64_t, 2> copies = {};
        CHECK(api.prefab_instantiate(&otherId, 0, nullptr, &copies[0]) == 0);
        CHECK(api.prefab_instantiate_many(&otherId, 0, 2, copies.data()) == 2);

        SUBCASE("the code module stays unloaded") {
            CHECK_FALSE(registry.is_available(label.value()));
        }
        SUBCASE("a failed read is retried after the module returns") {
            source.add(assets::make_cooked_blob(original.header, {}, {std::byte{'{'}}), LAMP_PREFAB_PATH);
            const auto blockingRefused = [&]() {
                CHECK(api.asset_load_blocking(&id, static_cast<uint64_t>(original.header.type)) ==
                  to_status(bindings_error::ASSET_NOT_LOADED));
                checkMessage();
                CHECK(api.asset_release(&id) == 0);
            };
            SUBCASE("the background read fails first") {
                manager.flush();
            }
            SUBCASE("the blocking read encounters the malformed file") {
                blockingRefused();
            }
            refused(assets::asset_state::FAILED);
            blockingRefused();

            CONJURE_REQUIRE_OK(registry.rebind_ops(label.value(), descriptor));
            source.add(original, LAMP_PREFAB_PATH);
            // The previous read already dropped the component. The module change still retries that asset.
            CHECK(manager.release_component_values(ids, assets::component_release_reason::MODULE_CHANGE) == 0);
            refused(assets::asset_state::RELOADING);
        }
        manager.flush();
        fixture.runtime().run_phase(scripting::script_phase::UPDATE, 0.016f);
        check(id, probe, assets::asset_state::LOADED, version + 1, true);
        uint64_t spawned = 0;
        REQUIRE(api.prefab_instantiate(&id, 0, nullptr, &spawned) == 0);
        const ecs::entity instance = ecs::entity::from_u64(spawned);
        if (registry.is_available(label.value())) {
            CHECK(CONJURE_REQUIRE_NOT_NULL(world.get<reload_label>(instance)).text == "from the file");
        } else {
            const void *raw = world.get_raw(instance, ecs::component_id{0}, false);
            const auto &kept = CONJURE_REQUIRE_NOT_NULL(static_cast<const ecs::unresolved_components *>(raw));
            REQUIRE(kept.entries.size() == 1);
            CHECK(kept.entries[0].name == "test.reload.label");
            CHECK(kept.entries[0].json.find("from the file") != std::string::npos);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "bindings_managed - AssetId.TryParse accepts UUIDs and clears bad input [dotnet]" * doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        const auto probe = fixture.attach(fixture.create("probe"), HELPER_PROBE);
        constexpr core::uuid EXPECTED(0x0123456789abcdefull, 0xba9876543210fedcull);
        CHECK(fixture.field_string(probe, "Canonical") == EXPECTED.to_string());
        CHECK(static_cast<u64>(fixture.field_i64(probe, "High")) == EXPECTED.high());
        CHECK(static_cast<u64>(fixture.field_i64(probe, "Low")) == EXPECTED.low());
        CHECK(fixture.field_string(probe, "Upper") == EXPECTED.to_string());
        CHECK(fixture.field_string(probe, "Compact") == EXPECTED.to_string());
        CHECK(fixture.field_i64(probe, "Refusals") == 8);
    }

    TEST_CASE("bindings_managed - NameHash hashes UTF-8 bytes like native [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        const auto probe = fixture.attach(fixture.create("probe"), HELPER_PROBE);
        const std::string text = "Caf\xc3\xa9\xe9\xa2\xa8\xf0\x9f\x8e\xae";
        CHECK(fixture.field_string(probe, "ShortHash") == std::format("{:016x}", core::hash::fnv1a64(text)));
        const std::string longer = std::string(245, 'x') + text;
        CHECK(longer.size() == 257);
        CHECK(fixture.field_string(probe, "LongHash") == std::format("{:016x}", core::hash::fnv1a64(longer)));
    }

    TEST_CASE("bindings_managed - JsonText preserves escaped tooltip text [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        const auto &info = CONJURE_REQUIRE_NOT_NULL(fixture.runtime().classes().find(HELPER_PROBE));
        const auto &field = CONJURE_REQUIRE_NOT_NULL(info.find_field("Canonical"));
        CHECK(field.meta.root()["tooltip"].as_string() == "Use \"A\\B\"\nnext\x01");
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("bindings_managed - #445 old references survive a load until script replacements land [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        auto &context = fixture.app().context();
        REQUIRE(context.renderer == nullptr);
        auto &manager = *context.assets;
        supply_mesh_replacements(manager);
        const ecs::entity entity = fixture.create("Chest");
        renderer::mesh_renderer_component initial = {};
        const auto held = manager.load_blocking(test_uuid(11));
        CONJURE_REQUIRE_OK(held);
        initial.mesh = held.value().ref<renderer::mesh_asset>();
        initial.materials[7] = assets::asset_ref<renderer::material_asset>(test_uuid(14));
        CONJURE_REQUIRE_OK(context.world->add<renderer::mesh_renderer_component>(entity, initial));
        const auto probe = fixture.attach(entity, "Conjure.TestScripts.MeshSwitchProbe");
        CHECK(fixture.field_i64(probe, "Kept") == 1);
        fixture.step(6);
        REQUIRE(fixture.field_i64(probe, "Landed") == 1);
        CONJURE_UNUSED(manager.collect());
        const auto *mesh = std::as_const(*context.world).get<renderer::mesh_renderer_component>(entity);
        REQUIRE(mesh != nullptr);
        CHECK(mesh->mesh.id() == test_uuid(10));
        CHECK(mesh->mesh.get() != nullptr);
        CHECK(mesh->materials[7].id() == test_uuid(12));
        CHECK(mesh->materials[7].get() != nullptr);
        CHECK(mesh->materials[0].id().is_null());
        CONJURE_REQUIRE_OK(context.world->remove<renderer::mesh_renderer_component>(entity));
        fixture.step(1);
        CONJURE_UNUSED(manager.collect());
        CHECK(manager.state_of(test_uuid(10)) == assets::asset_state::UNLOADED);
        CHECK(manager.state_of(test_uuid(12)) == assets::asset_state::UNLOADED);
    }

    TEST_CASE("bindings_managed - #445 queued writes respect later edits, removals, and entity reuse [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        auto &context = fixture.app().context();
        auto &api = fixture.runtime().native_api();
        auto &world = *context.world;
        supply_mesh_replacements(*context.assets);
        const conjure_uuid cube = marshal::from_uuid(test_uuid(10));
        const conjure_uuid quad = marshal::from_uuid(test_uuid(11));
        const conjure_uuid material = marshal::from_uuid(test_uuid(12));
        const conjure_uuid none = {};
        const auto request = [&](std::string_view name) {
            const ecs::entity id = fixture.create(name);
            CONJURE_REQUIRE_OK(world.add<renderer::mesh_renderer_component>(id));
            REQUIRE(api.render_mesh_set_asset(id.to_u64(), -1, &cube) == 0);
            return id;
        };
        const ecs::entity latest = request("Latest");
        REQUIRE(api.render_mesh_set_asset(latest.to_u64(), -1, &quad) == 0);
        REQUIRE(api.render_mesh_set_asset(latest.to_u64(), -1, &material) ==
                to_status(bindings_error::ASSET_TYPE_MISMATCH));
        const ecs::entity cleared = request("Cleared");
        REQUIRE(api.render_mesh_set_asset(cleared.to_u64(), -1, &none) == 0);
        const ecs::entity edited = request("Edited");
        const assets::asset_id other = test_uuid(16);
        auto &live = CONJURE_REQUIRE_NOT_NULL(world.get<renderer::mesh_renderer_component>(edited));
        live.mesh = assets::asset_ref<renderer::mesh_asset>(other);
        const ecs::entity replaced = request("Replaced");
        CONJURE_REQUIRE_OK(world.remove<renderer::mesh_renderer_component>(replaced));
        CONJURE_REQUIRE_OK(world.add<renderer::mesh_renderer_component>(replaced));
        const ecs::entity old = request("Removed");
        CONJURE_REQUIRE_OK(context.scenes->active().destroy_now(old));
        const ecs::entity next = fixture.create("Next");
        CONJURE_REQUIRE_OK(world.add<renderer::mesh_renderer_component>(next));
        fixture.step(6);
        const auto current = [&world](ecs::entity id) {
            const auto *value = std::as_const(world).get<renderer::mesh_renderer_component>(id);
            REQUIRE(value != nullptr);
            return value->mesh.id();
        };
        CHECK(current(latest) == test_uuid(11));
        CHECK(current(cleared).is_null());
        CHECK(current(edited) == other);
        CHECK(current(replaced).is_null());
        CHECK(current(next).is_null());
    }

    TEST_CASE("bindings_managed - #554 a script's error names the object it happened on [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        managed_fixture fixture = {};
        const ecs::entity door = fixture.create("Door");
        const ecs::entity nameless = fixture.create("");
        (void) fixture.attach(door, "Conjure.TestScripts.Thrower");
        (void) fixture.attach(nameless, "Conjure.TestScripts.CreateThrower");
        fixture.step(4);
        CHECK(logs.contains(core::log_level::ERR, "Conjure.TestScripts.Thrower.Update threw on 'Door': System."));
        CHECK(logs.contains(core::log_level::ERR, "Conjure.TestScripts.CreateThrower.Create threw: System."));
        // One warning says that the callback stopped, and it leads to the object.
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Thrower.Update disabled"));
        CHECK(logs.contains(core::log_level::WARN, std::format("on entity {} (Door) disabled after", door)));
    }

    TEST_CASE("bindings_managed - #445 a failed material load leaves the previous bound material [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        logs.allow_errors();
        managed_fixture fixture = {};
        auto &context = fixture.app().context();
        auto &api = fixture.runtime().native_api();
        supply_mesh_replacements(*context.assets);
        const ecs::entity id = fixture.create("Door");
        CONJURE_REQUIRE_OK(context.world->add<renderer::mesh_renderer_component>(id));
        const conjure_uuid good = marshal::from_uuid(test_uuid(12));
        const conjure_uuid broken = marshal::from_uuid(test_uuid(13));
        REQUIRE(api.render_mesh_set_asset(id.to_u64(), 0, &good) == 0);
        fixture.step(6);
        const auto current = [&] {
            const auto *value = std::as_const(*context.world).get<renderer::mesh_renderer_component>(id);
            REQUIRE(value != nullptr);
            return value->materials[0];
        };
        REQUIRE(current().get() != nullptr);
        REQUIRE(api.render_mesh_set_asset(id.to_u64(), 0, &broken) == 0);
        fixture.step(6);
        REQUIRE(context.assets->state_of(test_uuid(13)) == assets::asset_state::FAILED);
        CONJURE_UNUSED(context.assets->collect());
        CHECK(current().id() == test_uuid(12));
        CHECK(current().get() != nullptr);
        const conjure_uuid none = {};
        REQUIRE(api.render_mesh_set_asset(id.to_u64(), 0, &none) == 0);
        CONJURE_UNUSED(context.assets->collect());
        CHECK(context.assets->state_of(test_uuid(12)) == assets::asset_state::UNLOADED);
    }

    TEST_CASE("bindings_managed - #445 the old mesh and material stay until GPU uploads flush [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const auto assembly = test_scripts_assembly();
        headless_engine_options options = {};
        options.jobThreadCount = 0;
        options.enablePhysics = false;
        options.enableAudio = false;
        options.enableScripting = true;
        options.gameAssembly = &assembly;
        options.addSubsystems = &add_bindings;
        headless_engine engine(options);
        REQUIRE(engine.renderer_enabled());
        auto &context = engine.context();
        auto &api = CONJURE_REQUIRE_NOT_NULL(context.scripting).native_api();
        supply_mesh_replacements(*context.assets);
        const auto entity = engine.active_scene().create_entity(core::string_id("Lantern"));
        CONJURE_REQUIRE_OK(entity);
        const ecs::entity id = entity.value();
        renderer::mesh_renderer_component initial = {};
        const auto previous = context.assets->load_blocking(test_uuid(11));
        CONJURE_REQUIRE_OK(previous);
        initial.mesh = previous.value().ref<renderer::mesh_asset>();
        CONJURE_REQUIRE_OK(context.world->add<renderer::mesh_renderer_component>(id, initial));
        engine.step_frames(2);
        const auto loadedMesh = context.assets->load_blocking(test_uuid(10));
        const auto loadedMaterial = context.assets->load_blocking(test_uuid(12));
        CONJURE_REQUIRE_OK(loadedMesh);
        CONJURE_REQUIRE_OK(loadedMaterial);
        const conjure_uuid cube = marshal::from_uuid(test_uuid(10));
        const conjure_uuid material = marshal::from_uuid(test_uuid(12));
        REQUIRE(api.render_mesh_set_asset(id.to_u64(), -1, &cube) == 0);
        REQUIRE(api.render_mesh_set_asset(id.to_u64(), 1, &material) == 0);
        const auto read = [&] {
            return CONJURE_REQUIRE_NOT_NULL(std::as_const(*context.world).get<renderer::mesh_renderer_component>(id));
        };
        CHECK(read().mesh.id() == test_uuid(11));
        CHECK(read().materials[1].id().is_null());
        engine.step_frames(1);
        CHECK(read().mesh.id() == test_uuid(11));
        CHECK(read().materials[1].id().is_null());
        engine.step_frames(2);
        CHECK(read().mesh.id() == test_uuid(10));
        CHECK(read().materials[1].id() == test_uuid(12));
        const conjure_uuid prior = marshal::from_uuid(test_uuid(11));
        REQUIRE(api.render_mesh_set_asset(id.to_u64(), -1, &prior) == 0);
        CHECK(read().mesh.id() == test_uuid(11));
    }

    TEST_CASE("bindings_managed - sprite listeners count skipped poses once across callbacks and loops [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const auto picture = renderer::texture_asset::solid_colour({}, renderer::texture_colour_space::SRGB, 10, 2);
        auto bytes = picture.write_blob();
        bytes[4] = std::byte{2};
        constexpr std::string_view SHEET =
          R"({"x":5,"names":["Rest","Líft","Push","Hit","Land"],)"
          R"("clips":[{"name":"Run","first":2,"last":5,"fps":16}]})";
        bytes.push_back(static_cast<std::byte>(SHEET.size()));
        bytes.insert(bytes.end(), 3, std::byte{0});
        for (const auto letter : SHEET) {
            bytes.push_back(static_cast<std::byte>(letter));
        }
        auto texture = renderer::texture_asset::parse_blob(bytes);
        CONJURE_REQUIRE_OK(texture);
        assets::asset_slot slot = {};
        slot.id = test_uuid(47);
        slot.state = assets::asset_state::LOADING;
        renderer::sprite_component sprite = {};
        sprite.texture = assets::asset_ref<renderer::texture_asset>(slot.id, &slot);
        managed_fixture fixture = {};
        auto &app = fixture.app();
        const auto actor = fixture.create("Runner");
        auto &world = *app.context().world;
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_component>(actor, sprite));
        renderer::sprite_animation_component animation = {};
        animation.clip = core::string_id::intern("Run");
        animation.speed = 10.5f;
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_animation_component>(actor, animation));
        const auto probe = fixture.attach(actor, "Conjure.TestScripts.SpriteFrameProbe", 0);
        const auto number = [&](std::string_view field) { return fixture.field_i64(probe, field); };
        // Each simulated frame advances exactly 10.5 poses and contains several fixed ticks.
        const auto step = [&]() { CONJURE_REQUIRE_OK(app.step_frame(0.0625)); };
        step();
        CHECK(number("Index") == 0);
        CHECK(fixture.field_string(probe, "Name").empty());
        slot.object = &texture.value();
        slot.state = assets::asset_state::LOADED;
        ++slot.version;
        step();   // still waiting at the last sync
        CHECK(number("Index") == 0);
        CHECK(number("First") == 0);
        step();
        CHECK(fixture.field_string(probe, "Name") == "Líft");
        CHECK(number("Index") == 1);
        CHECK(number("First") == 1);
        CHECK(number("Steps") == 0);
        CHECK(fixture.field_f64(probe, "Position") == 0.0);
        const i64 fixed = number("FixedReads");
        REQUIRE(fixed > 1);
        app.set_time_scale(0.0f);
        step();   // observe the last running advance even though this frame holds
        CHECK(number("FixedReads") == fixed);
        CHECK(fixture.field_string(probe, "Name") == "Hit");
        CHECK(number("Index") == 3);
        CHECK(number("First") == 2);
        CHECK(number("Steps") == 5);
        CHECK(number("Hits") == 3);
        CHECK(number("Fresh") == 2);
        CHECK(number("SinceWaiting") == 3);   // saw the empty sprite, then missed its first picture
        CHECK(number("Bytes") == 0);
        CHECK(fixture.field_f64(probe, "Position") == 0.15625);
        app.set_time_scale(1.0f);
        step();
        CHECK(number("Index") == 3);
        CHECK(number("Hits") == 0);
        CHECK(number("First") == 0);
        CHECK(number("Steps") == 0);
        CHECK(number("Fresh") == 0);
        step();   // pose 2 requests Stop during Update, LateUpdate must still see pose 2
        CHECK(number("Index") == 2);
        CHECK(fixture.field_string(probe, "Name") == "Push");
        CHECK(number("Sparse") == 6);   // one listener has not read since the first pose
        CHECK(number("First") == 3);
        CHECK(number("Hits") == 2);
        CHECK(number("Steps") == 6);
        step();   // Rest requests Play, visible only after the next sync
        CHECK(fixture.field_string(probe, "Name") == "Rest");
        CHECK(number("Index") == 0);
        CHECK(number("Steps") == 0);
        CHECK(fixture.field_f64(probe, "Position") == 0.0);
        const i64 late = number("LateReads");
        REQUIRE(late >= 6);
        app.set_simulation_mode(engine::simulation_mode::PAUSED);
        step();
        CHECK(number("LateReads") == late);
        app.set_simulation_mode(engine::simulation_mode::STEP_ONCE);
        step();
        CHECK(number("LateReads") == late + 1);
        CHECK(number("Index") == 1);
        CHECK(number("First") == 1);
        CHECK(number("Fresh") == 0);
        CHECK(number("Unexpected") == 0);
    }

    TEST_CASE("bindings_managed - Play reports immediately after a high still frame or a missing pose [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        const auto picture = renderer::texture_asset::solid_colour({}, renderer::texture_colour_space::SRGB, 200, 1);
        auto bytes = picture.write_blob();
        bytes[4] = std::byte{2};
        constexpr std::string_view SHEET = R"({"x":200,"clips":[{"name":"Run","first":1,"last":2}]})";
        bytes.push_back(static_cast<std::byte>(SHEET.size()));
        bytes.insert(bytes.end(), 3, std::byte{0});
        for (const auto letter : SHEET) {
            bytes.push_back(static_cast<std::byte>(letter));
        }
        auto texture = renderer::texture_asset::parse_blob(bytes);
        CONJURE_REQUIRE_OK(texture);
        assets::asset_slot slot = {};
        slot.id = test_uuid(43);
        slot.object = &texture.value();
        slot.state = assets::asset_state::LOADED;
        renderer::sprite_component sprite = {};
        sprite.texture = assets::asset_ref<renderer::texture_asset>(slot.id, &slot);
        managed_fixture fixture = {};
        auto &context = fixture.app().context();
        const auto actor = fixture.create("Runner");
        CONJURE_REQUIRE_OK(context.world->add<renderer::sprite_component>(actor, sprite));
        renderer::sprite_animation_component animation = {};
        SUBCASE("still frame 200") {
            animation.frame = core::string_id::intern("Frame 200");
        }
        SUBCASE("missing frame") {
            animation.frame = core::string_id::intern("Gone");
        }
        CONJURE_REQUIRE_OK(context.world->add<renderer::sprite_animation_component>(actor, animation));
        fixture.step(1);
        const auto &clocks = CONJURE_REQUIRE_NOT_NULL(context.spritePlaybacks).entries;
        const auto found = clocks.find(actor.to_u64());
        REQUIRE(found != clocks.end());
        if (animation.frame == core::string_id::intern("Frame 200")) {
            REQUIRE(found->second.index == 200);
        } else {
            REQUIRE(found->second.index > renderer::sprite_sheet::MAX_FRAMES);
            REQUIRE(logs.contains(core::log_level::WARN, "Frame missing from the sprite sheet."));
        }
        const auto probe = fixture.attach(actor, "Conjure.TestScripts.ImmediateSpritePlayProbe");
        REQUIRE(fixture.field_string(probe, "Error") == "none");
        CHECK(fixture.field_i64(probe, "Before") == 0);
        CHECK(fixture.field_i64(probe, "ImmediatelyAfter") == 1);
    }

    TEST_CASE("bindings_managed - a pending sprite request retains the script spelling for a later warning [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        auto bytes = renderer::texture_asset::solid_colour({}, renderer::texture_colour_space::SRGB, 4, 2).write_blob();
        bytes[4] = std::byte{2};
        constexpr std::string_view SHEET = R"({"x":2,"clips":[{"name":"Run","first":1,"last":2}]})";
        bytes.push_back(static_cast<std::byte>(SHEET.size()));
        bytes.insert(bytes.end(), 3, std::byte{0});
        for (const auto letter : SHEET) {
            bytes.push_back(static_cast<std::byte>(letter));
        }
        auto texture = renderer::texture_asset::parse_blob(bytes);
        CONJURE_REQUIRE_OK(texture);
        assets::asset_slot slot = {};
        slot.id = test_uuid(42);
        slot.state = assets::asset_state::LOADING;
        renderer::sprite_component sprite = {};
        sprite.texture = assets::asset_ref<renderer::texture_asset>(slot.id, &slot);
        managed_fixture fixture = {};
        const auto actor = fixture.create("Hero");
        auto &world = *fixture.app().context().world;
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_component>(actor, sprite));
        CONJURE_REQUIRE_OK(world.add<renderer::sprite_animation_component>(actor));
        const auto probe = fixture.attach(actor, "Conjure.TestScripts.PendingSpriteNameProbe", 2);
        REQUIRE(fixture.field_string(probe, "Error") == "none");
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Clip missing from the sprite sheet."));
        slot.object = &texture.value();
        slot.state = assets::asset_state::LOADED;
        ++slot.version;
        fixture.step(1);
        // Plain text here. Interning the spelling from C++ would hide a lost name in Play.
        CHECK(logs.contains(core::log_level::WARN, "clip 'Jmup_455_É'"));
        CHECK(logs.contains(core::log_level::WARN, "Clip missing from the sprite sheet."));
    }

    TEST_CASE("bindings_managed - Sprite Animation plays independently on live and reserved objects [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        // A cooked texture from a pack, without a source or metadata file.
        auto bytes = renderer::texture_asset::solid_colour({}, renderer::texture_colour_space::SRGB, 4, 2).write_blob();
        bytes[4] = std::byte{2};
        constexpr std::string_view SHEET = R"({"x":2,"clips":[{"name":"Run","first":1,"last":2,"fps":4}]})";
        bytes.push_back(static_cast<std::byte>(SHEET.size()));
        bytes.insert(bytes.end(), 3, std::byte{0});
        for (const auto letter : SHEET) {
            bytes.push_back(static_cast<std::byte>(letter));
        }
        auto source = std::make_unique<assets::memory_asset_source>();
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<renderer::texture_asset>::id();
        header.typeVersion = renderer::TEXTURE_BLOB_VERSION;
        header.importerVersion = renderer::TEXTURE_IMPORTER_VERSION;
        header.id = test_uuid(41);
        source->add(assets::make_cooked_blob(header, {}, std::move(bytes)), "assets://hero.png");
        auto &context = fixture.app().context();
        context.assets->add_source(std::move(source));
        const auto actor = fixture.create("Hero");
        const auto probe = fixture.attach(actor, "Conjure.TestScripts.SpriteAnimationProbe", 5);
        REQUIRE(fixture.field_string(probe, "Error") == "none");
        CHECK(fixture.field_i64(probe, "DuringQuery") == 0);
        const auto &world = *context.world;
        const auto copy = ecs::entity::from_u64(static_cast<u64>(fixture.field_i64(probe, "CopyId")));
        REQUIRE_FALSE(copy.is_null());
        const auto &playing = CONJURE_REQUIRE_NOT_NULL(world.get<renderer::sprite_animation_component>(copy));
        CHECK(playing.loop);
        CHECK(playing.speed == 1.0f);
        auto &clocks = CONJURE_REQUIRE_NOT_NULL(context.spritePlaybacks).entries;
        CHECK(clocks[copy.to_u64()].requested == core::hash::fnv1a64("Run"));
        CHECK(fixture.field_i64(probe, "Pending") == 1);
        CHECK(fixture.field_i64(probe, "SurvivedWrite") == 1);
        CHECK(fixture.field_string(probe, "MissingDetail").find("Unknown") != std::string::npos);
        CHECK(fixture.field_i64(probe, "Active") == 1);
        CHECK(fixture.field_i64(probe, "ReservedStopped") == 1);
        CHECK(fixture.field_i64(probe, "ReservedRunning") == 1);
        CHECK(fixture.field_string(probe, "BlankInQuery") == "ArgumentException");
        CHECK(fixture.field_i64(probe, "BeforeSync") == 1);
        CHECK(fixture.field_i64(probe, "AfterSync") == 0);
        CHECK(fixture.field_string(probe, "Missing") == "ArgumentException");
        CHECK(fixture.field_string(probe, "Empty") == "ArgumentException");
        REQUIRE(world.get<renderer::sprite_animation_component>(actor) != nullptr);
        CHECK_FALSE(clocks[actor.to_u64()].playing);
        CHECK(clocks[copy.to_u64()].playing);
    }

    TEST_CASE("bindings_managed - #445 the Mesh Renderer keeps its slots and switches independent [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        const ecs::entity entity = fixture.create("Door");
        ecs::world &world = *fixture.app().context().world;
        renderer::mesh_renderer_component original = {};
        original.mesh = assets::asset_ref<renderer::mesh_asset>(core::uuid(10, 11));
        for (usize slot = 0; slot < original.materials.size(); ++slot) {
            original.materials[slot] = assets::asset_ref<renderer::material_asset>(core::uuid(20, slot));
        }
        CONJURE_REQUIRE_OK(world.add<renderer::mesh_renderer_component>(entity, original));
        const auto probe = fixture.attach(entity, "Conjure.TestScripts.MeshAccessProbe");
        CHECK(fixture.field_i64(probe, "Present") == 1);
        CHECK(fixture.field_i64(probe, "CorrectSlots") == 8);
        CHECK(fixture.field_i64(probe, "Cleared") == 1);
        CHECK(fixture.field_i64(probe, "Switches") == 2);
        CHECK(fixture.field_i64(probe, "White") == 1);
        CHECK(fixture.field_string(probe, "NonFinite") == "ArgumentException");
        CHECK(fixture.field_string(probe, "Negative") == "ArgumentOutOfRangeException");
        CHECK(fixture.field_string(probe, "PastEnd") == "ArgumentOutOfRangeException");
        CHECK(fixture.field_string(probe, "WrongMesh").find("expected a mesh") != std::string::npos);
        CHECK(fixture.field_string(probe, "WrongMaterial").find("expected a material") != std::string::npos);
        CHECK(fixture.app().context().assets->state_of(fixture.clip) == assets::asset_state::UNLOADED);
        const auto *mesh = std::as_const(world).get<renderer::mesh_renderer_component>(entity);
        REQUIRE(mesh != nullptr);
        CHECK(mesh->mesh.id().is_null());
        CHECK(mesh->materials[7].id().is_null());
        CHECK(mesh->materials[6].id() == original.materials[6].id());
        CHECK(mesh->castsShadows);
        CHECK_FALSE(mesh->receivesShadows);
    }

    TEST_CASE("bindings_managed - #445 writes to a reserved prefab apply in order after the query [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        const ecs::entity lamp = fixture.create("Lamp");
        auto &context = fixture.app().context();
        CONJURE_REQUIRE_OK(context.world->add<renderer::mesh_renderer_component>(lamp));
        auto source = std::make_unique<assets::memory_asset_source>();
        const assets::asset_id id = test_uuid(5);
        source->add(prefab_blob(context.scenes->active(), lamp, id), LAMP_PREFAB_PATH);
        context.assets->add_source(std::move(source));
        const auto held = context.assets->load_blocking(id);
        CONJURE_REQUIRE_OK(held);
        const auto probe = fixture.attach(fixture.create("Spawner"), "Conjure.TestScripts.ReservedMeshProbe");
        CHECK(fixture.field_i64(probe, "Applied") == 1);
    }

    TEST_CASE("bindings_managed - #445 a pickup flashes while a door stays green [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        const ecs::entity door = fixture.create("Door");
        const ecs::entity pickup = fixture.create("Pickup");
        ecs::world &world = *fixture.app().context().world;
        CONJURE_REQUIRE_OK(world.add<renderer::mesh_renderer_component>(door));
        CONJURE_REQUIRE_OK(world.add<renderer::mesh_renderer_component>(pickup));
        CONJURE_UNUSED(fixture.attach(door, "Conjure.TestScripts.GreenDoor"));
        CONJURE_UNUSED(fixture.attach(pickup, "Conjure.TestScripts.PickupFlash"));
        const auto colour = [&world](ecs::entity entity) {
            return CONJURE_REQUIRE_NOT_NULL(std::as_const(world).get<renderer::mesh_renderer_component>(entity)).colour;
        };
        const math::vec4 before = colour(pickup);
        fixture.step(3);
        CHECK(colour(pickup).r != before.r);
        CHECK(colour(pickup).a == 1.0f);
        CHECK(colour(door) == math::vec4(0.0f, 1.0f, 0.0f, 1.0f));
    }

    TEST_CASE("bindings_managed - #445 setting 1000 mesh colours per frame allocates nothing [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        ecs::world &world = *fixture.app().context().world;
        std::array<ecs::entity, 1000> objects = {};
        for (usize i = 0; i < objects.size(); ++i) {
            objects[i] = fixture.create(std::format("Tint{}", i));
            CONJURE_REQUIRE_OK(world.add<renderer::mesh_renderer_component>(objects[i]));
        }
        const auto probe = fixture.attach(fixture.create("Painter"), "Conjure.TestScripts.MeshColourLoop");
        auto &api = fixture.runtime().native_api();
        const auto &read = std::as_const(world);
        for (i64 frame = 0; frame < 4; ++frame) {
            fixture.step(1);
            const i64 frames = fixture.field_i64(probe, "Frames");
            REQUIRE(frames >= frame + 1);
            CHECK(fixture.field_i64(probe, "Bytes") == 0);
            const math::vec4 expected((frames & 1) != 0 ? 0.5f : 0.0f, 0.25f, 0.75f, 1.0f);
            for (const ecs::entity entity : objects) {
                const auto *mesh = read.get<renderer::mesh_renderer_component>(entity);
                REQUIRE(mesh != nullptr);
                REQUIRE(mesh->colour == expected);
            }

            // Measure the same hot native calls separately from frame and CLR bookkeeping.
            const conjure_vec4 white = {1.0f, 1.0f, 1.0f, 1.0f};
            u64 allocations = 0;
            int status = 0;
            {
                const allocation_scope scope = {};
                for (const ecs::entity entity : objects) {
                    status |= api.render_mesh_set_colour(entity.to_u64(), &white);
                }
                allocations = scope.allocation_count();
            }
            CHECK(status == 0);
            CHECK(allocations == 0);
        }
    }
#endif

    TEST_CASE("bindings_managed - every mirror resolves to a non-zero id [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const ecs::entity entity = fixture.create("probe");
        const scripting::script_entry_id probe = fixture.attach(entity, MIRROR_PROBE);
        const i64 total = fixture.field_i64(probe, "Total");
        // 23 scene, physics, and audio mirrors, then Inactive and eleven renderer mirrors.
        CHECK(total == 35);
        CHECK(fixture.field_i64(probe, "LocalTransformRead") == 1);
        CHECK(fixture.field_i64(probe, "RigidBodyAdded") == 1);
        CHECK(fixture.field_i64(probe, "PlatformDefaults") == 1);
        // The probe entity carries no camera in either build.
        CHECK(fixture.field_i64(probe, "CameraExists") == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        // Without the renderer its components are never registered: the eleven mirrors resolve to 0, the Sprite
        // round trip throws, Camera.Exists stays false instead of throwing and the camera entries are stubs.
        MESSAGE("this build has no renderer: its mirrors must stay unresolved; the Sprite round trip is skipped");
        CHECK(fixture.field_i64(probe, "Resolved") == total - 11);
        CHECK(
          fixture.field_string(probe, "Unresolved") ==
          "Sprite CameraSettings Light Skylight LineData TrailData "
          "RenderSettingsData PostProcessData PostProcessVolumeData "
          "SpriteAnimationData ParticleEmitter "
        );
        CHECK(fixture.field_string(probe, "Errors").starts_with("InvalidOperationException"));
        CHECK(fixture.field_string(probe, "MainRay") == "NotSupportedException");
#else
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Resolved") == total);
        CHECK(fixture.field_string(probe, "Unresolved").empty());
        // No camera at all: Main is the null entity.
        CHECK(fixture.field_string(probe, "MainRay") == "EntityNotAliveException");

        // The Sprite round trip: the bytes C# wrote are the native sprite_component, and C# reads them back.
        const std::string_view expectedSprite = "125,250,500,750 1000,500,250,750 2000,3000 Screen -2 7 untextured";
        CHECK(fixture.field_string(probe, "SpriteRead") == expectedSprite);
        const ecs::world &world = *fixture.app().context().world;
        const renderer::sprite_component *sprite = world.get<renderer::sprite_component>(entity);
        REQUIRE(sprite != nullptr);
        CHECK(sprite->texture.id().is_null());
        CHECK(sprite->uvRect == math::vec4(0.125f, 0.25f, 0.5f, 0.75f));
        CHECK(sprite->colour == math::vec4(1.0f, 0.5f, 0.25f, 0.75f));
        CHECK(sprite->size == math::vec2(2.0f, 3.0f));
        CHECK(sprite->space == renderer::sprite_space::SCREEN);
        CHECK(sprite->layer == -2);
        CHECK(sprite->order == 7);
#endif
    }

    TEST_CASE(
      "bindings_managed - each renderer mirror's Default is the native default component [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        MESSAGE("this build has no renderer: Sprite, CameraSettings and Light have no native component to compare");
#else
        log_capture logs = {};
        managed_fixture fixture = {};
        const ecs::entity sprite = fixture.create("sprite");
        const ecs::entity camera = fixture.create("camera");
        const ecs::entity light = fixture.create("light");
        const ecs::entity emitter = fixture.create("emitter");
        const std::string entities = std::format(
          R"({{"SpriteEntity":{},"CameraEntity":{},"LightEntity":{},"EmitterEntity":{}}})",
          sprite.to_u64(),
          camera.to_u64(),
          light.to_u64(),
          emitter.to_u64()
        );
        const scripting::script_entry_id probe =
          fixture.attach(fixture.create("probe"), MIRROR_DEFAULTS_PROBE, 2, entities);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Ran") == 1);
        const ecs::world &world = *fixture.app().context().world;
        const renderer::sprite_component *spriteComponent = world.get<renderer::sprite_component>(sprite);
        REQUIRE(spriteComponent != nullptr);
        CHECK(*spriteComponent == renderer::sprite_component{});
        const renderer::camera_component *cameraComponent = world.get<renderer::camera_component>(camera);
        REQUIRE(cameraComponent != nullptr);
        CHECK(*cameraComponent == renderer::camera_component{});
        const renderer::light_component *lightComponent = world.get<renderer::light_component>(light);
        REQUIRE(lightComponent != nullptr);
        CHECK(*lightComponent == renderer::light_component{});
        const auto *effect = world.get<renderer::particle_emitter_component>(emitter);
        REQUIRE(effect != nullptr);
        CHECK(*effect == renderer::particle_emitter_component{});
        CHECK(logs.count(core::log_level::ERR) == 0);
#endif
    }

    TEST_CASE(
      "bindings_managed - every [NativeStruct] mirror hashes like its registered native struct [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        MESSAGE("this build has no renderer: the shipped [NativeStruct] mirrors have no registered native struct");
#else
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), NATIVE_STRUCT_HASH_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Ran") == 1);
        const std::vector<struct_hash> shipped = parse_struct_hashes(fixture.field_string(probe, "Shipped"));
        // CameraData and LightData at least; a later nested mirror joins the list without a change here.
        CHECK(shipped.size() >= 2);
        for (const struct_hash &mirror : shipped) {
            CAPTURE(mirror.name);
            const core::reflect::type_info *native = core::reflect::registry().find(mirror.name);
            // A name the registry does not know is a mirror of nothing: it fails too.
            REQUIRE(native != nullptr);
            CHECK(native->layout_hash() == mirror.hash);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
#endif
    }

    TEST_CASE(
      "bindings_managed - a drifted [NativeStruct] mirror hashes unlike its native struct [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        MESSAGE("this build has no renderer: conjure.renderer.camera_data is not registered to compare with");
#else
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), NATIVE_STRUCT_HASH_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        // DriftedCameraData swaps the near and far planes: same size, same kinds, a different layout.
        const std::vector<struct_hash> drifted = parse_struct_hashes(fixture.field_string(probe, "Drifted"));
        REQUIRE(drifted.size() == 1);
        CHECK(drifted.front().name == "conjure.renderer.camera_data");
        const core::reflect::type_info *native = core::reflect::registry().find(drifted.front().name);
        REQUIRE(native != nullptr);
        CHECK(native->layout_hash() != drifted.front().hash);
        const std::vector<struct_hash> shipped = parse_struct_hashes(fixture.field_string(probe, "Shipped"));
        bool shippedSeen = false;
        for (const struct_hash &mirror : shipped) {
            if (mirror.name != drifted.front().name) {
                continue;
            }
            shippedSeen = true;
            CHECK(mirror.hash != drifted.front().hash);
        }
        CHECK(shippedSeen);
#endif
    }

    TEST_CASE(
      "bindings_managed - the render settings component mirrors resolve with their native layout [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        MESSAGE("this build has no renderer: RenderSettingsData and PostProcessData have no native component");
#else
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), RENDER_SETTINGS_LAYOUT_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Ran") == 1);
        // The top-level size and layout hash (B10) matched the registered components: their ids are not 0.
        const ecs::component_registry &registry = *fixture.app().context().components;
        const ecs::component_id settingsId = registry.id_of<renderer::render_settings_component>();
        const ecs::component_id postProcessId = registry.id_of<renderer::post_process_component>();
        REQUIRE(settingsId.is_valid());
        REQUIRE(postProcessId.is_valid());
        CHECK(fixture.field_i64(probe, "RenderSettingsDataId") == static_cast<i64>(settingsId.value));
        CHECK(fixture.field_i64(probe, "PostProcessDataId") == static_cast<i64>(postProcessId.value));
        CHECK(logs.count(core::log_level::ERR) == 0);
#endif
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE(
      "bindings_managed - the volume mirror matches all fields and both shapes [dotnet]" * doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), RENDER_SETTINGS_LAYOUT_PROBE);
        REQUIRE(fixture.field_string(probe, "Errors").empty());
        using volume = renderer::post_process_volume_component;
        const auto id = fixture.app().context().components->id_of<volume>();
        REQUIRE(id.is_valid());
        CHECK(fixture.field_i64(probe, "VolumeId") == static_cast<i64>(id.value));
        CHECK(fixture.field_i64(probe, "VolumeSize") == static_cast<i64>(sizeof(volume)));
        CHECK(fixture.field_string(probe, "VolumeShapeEnum") == native_enum_text("conjure.renderer.volume_shape"));
    }

    TEST_CASE(
      "bindings_managed - Play resolves volume edits and removal in one update [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        const ecs::entity eye = fixture.create("eye");
        auto &world = *fixture.app().context().world;
        CONJURE_REQUIRE_OK(world.add<renderer::camera_component>(eye, renderer::camera_component{}));
        const ecs::entity cave = fixture.create("cave");
        const std::string fields = std::format(R"({{"Eye":{}}})", eye.to_u64());
        const auto probe = fixture.attach(cave, "Conjure.TestScripts.VolumeSettingsProbe", 2, fields);
        REQUIRE(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Ran") == 1);
        const std::string project = "Project,Project,Project,Project";
        CHECK(fixture.field_string(probe, "Outside") == project + " 0 on");
        CHECK(fixture.field_string(probe, "Inside") == "Volume,Project,Volume,Project -2000 off");
        CHECK(fixture.field_string(probe, "SceneOnly") == project);
        CHECK(fixture.field_string(probe, "SwitchedOff") == project + " 0 on");
        CHECK(fixture.field_string(probe, "SwitchedOn") == "Volume,Project,Volume,Project -3000 off");
        CHECK(fixture.field_string(probe, "CameraTie") == "Camera,Project,Camera,Project 2000 on");
        CHECK(fixture.field_string(probe, "StrongerVolume") == "Volume,Project,Volume,Project -3000 off");
        CHECK(fixture.field_string(probe, "Removed") == project + " 0 on");
        CHECK_FALSE(world.has<renderer::post_process_volume_component>(cave));
    }
#endif

    TEST_CASE(
      "bindings_managed - the nested render settings mirrors match the native layouts and enums [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        MESSAGE("this build has no renderer: the settings structs and enums are not registered to compare with");
#else
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), RENDER_SETTINGS_LAYOUT_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        // A component's layout hash covers its top-level fields only (B10, unchanged): a nested struct that drifted
        // keeps the component resolving, so each nested mirror is compared here, by its registered name.
        const std::vector<struct_hash> structs = parse_struct_hashes(fixture.field_string(probe, "Structs"));
        REQUIRE(structs.size() == 4);
        CHECK(structs[0].name == "conjure.renderer.post_process_settings");
        CHECK(structs[1].name == "conjure.renderer.shadow_settings");
        CHECK(structs[2].name == "conjure.renderer.ssao_settings");
        CHECK(structs[3].name == "conjure.renderer.anti_aliasing_settings");
        for (const struct_hash &mirror : structs) {
            CAPTURE(mirror.name);
            const core::reflect::type_info *native = core::reflect::registry().find(mirror.name);
            REQUIRE(native != nullptr);
            CHECK(native->layout_hash() == mirror.hash);
        }
        // Each mirrored enum: the underlying size and every enumerator, by name and value, in order.
        const std::string expectedEnums = native_enum_text("conjure.renderer.exposure_mode")
          + native_enum_text("conjure.renderer.tonemap_operator") + native_enum_text("conjure.renderer.agx_look")
          + native_enum_text("conjure.renderer.shadow_filter")
          + native_enum_text("conjure.renderer.post_anti_aliasing");
        CHECK(fixture.field_string(probe, "Enums") == expectedEnums);
        // The anti-aliasing flag took the padding byte 7 and the group was appended: 88 bytes became 100.
        constexpr i64 NATIVE_SIZE = static_cast<i64>(sizeof(renderer::render_settings_component));
        constexpr i64 NATIVE_FLAG_OFFSET =
          static_cast<i64>(offsetof(renderer::render_settings_component, overrideAntiAliasing));
        constexpr i64 NATIVE_GROUP_OFFSET =
          static_cast<i64>(offsetof(renderer::render_settings_component, antiAliasing));
        CHECK(fixture.field_i64(probe, "RenderSettingsDataSize") == NATIVE_SIZE);
        CHECK(fixture.field_i64(probe, "RenderSettingsDataSize") == 100);
        CHECK(fixture.field_i64(probe, "OverrideAntiAliasingOffset") == NATIVE_FLAG_OFFSET);
        CHECK(fixture.field_i64(probe, "OverrideAntiAliasingOffset") == 7);
        CHECK(fixture.field_i64(probe, "AntiAliasingOffset") == NATIVE_GROUP_OFFSET);
#endif
    }

    TEST_CASE(
      "bindings_managed - each render settings mirror's Default is the native default and Resolve gives the project "
      "defaults [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        MESSAGE("this build has no renderer: there are no native settings components or project defaults to compare");
#else
        log_capture logs = {};
        managed_fixture fixture = {};
        renderer::render_defaults *defaults = fixture.app().context().renderDefaults;
        REQUIRE(defaults != nullptr);
        renderer::render_settings custom = custom_render_defaults();
        custom.antiAliasing.msaaSampleCount = 4;
        custom.antiAliasing.post = renderer::post_anti_aliasing::FXAA;
        custom.antiAliasing.fxaaSubpixel = 0.25f;
        defaults->set(custom);
        const ecs::entity settings = fixture.create("settings");
        const ecs::entity postProcess = fixture.create("post_process");
        const ecs::entity resolved = fixture.create("resolved");
        const std::string entities = std::format(
          R"({{"SettingsEntity":{},"PostProcessEntity":{},"ResolvedEntity":{}}})",
          settings.to_u64(),
          postProcess.to_u64(),
          resolved.to_u64()
        );
        const scripting::script_entry_id probe =
          fixture.attach(fixture.create("probe"), RENDER_SETTINGS_DEFAULTS_PROBE, 2, entities);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Ran") == 1);
        CHECK(fixture.field_string(probe, "Sources") == "Project,Project,Project,Project");
        CHECK(fixture.field_string(probe, "Flags") == "disabled=0 ambiguous=0000");
        const ecs::world &world = *fixture.app().context().world;
        const renderer::render_settings_component *settingsComponent =
          world.get<renderer::render_settings_component>(settings);
        REQUIRE(settingsComponent != nullptr);
        CHECK(*settingsComponent == renderer::render_settings_component{});
        const renderer::post_process_component *postProcessComponent =
          world.get<renderer::post_process_component>(postProcess);
        REQUIRE(postProcessComponent != nullptr);
        CHECK(*postProcessComponent == renderer::post_process_component{});
        const auto *volume = world.get<renderer::post_process_volume_component>(postProcess);
        REQUIRE(volume != nullptr);
        CHECK(*volume == renderer::post_process_volume_component{});
        // What Resolve() returned before anything overrode a group: the live project defaults.
        const renderer::render_settings_component *seen = world.get<renderer::render_settings_component>(resolved);
        REQUIRE(seen != nullptr);
        const renderer::render_settings &expected = custom;
        CHECK(seen->postProcess == expected.postProcess);
        CHECK(seen->shadows == expected.shadows);
        CHECK(seen->ssao == expected.ssao);
        CHECK(seen->antiAliasing == expected.antiAliasing);
        CHECK_FALSE(seen->overridePostProcess);
        CHECK_FALSE(seen->overrideAntiAliasing);
        CHECK(logs.count(core::log_level::ERR) == 0);
#endif
    }

    TEST_CASE(
      "bindings_managed - RenderSettings.Resolve reports the scene and camera layers of C# components [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        MESSAGE("this build has no renderer: Resolve is NOT_SUPPORTED (the refusals case checks that)");
#else
        log_capture logs = {};
        managed_fixture fixture = {};
        ecs::world &world = *fixture.app().context().world;
        const ecs::entity camera = fixture.create("camera");
        CONJURE_REQUIRE_OK(world.add<renderer::camera_component>(camera, renderer::camera_component{}));
        const ecs::entity noPostCamera = fixture.create("no_post_camera");
        renderer::camera_component off = {};
        off.postProcess = false;
        CONJURE_REQUIRE_OK(world.add<renderer::camera_component>(noPostCamera, off));
        const ecs::entity tieA = fixture.create("tie_a");
        const ecs::entity tieB = fixture.create("tie_b");
        const std::string entities = std::format(
          R"({{"Camera":{},"NoPostCamera":{},"TieA":{},"TieB":{}}})",
          camera.to_u64(),
          noPostCamera.to_u64(),
          tieA.to_u64(),
          tieB.to_u64()
        );
        const scripting::script_entry_id probe =
          fixture.attach(fixture.create("probe"), RENDER_SETTINGS_OVERRIDE_PROBE, 2, entities);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Ran") == 1);

        // SetComponent with only OverrideShadows: shadows come from the scene, post-process stays the project's.
        CHECK(fixture.field_string(probe, "SceneSources") == "Project,Scene,Project,Project");
        CHECK(fixture.field_i64(probe, "SceneShadowDistance") == 40000);
        CHECK(fixture.field_i64(probe, "ScenePostProcessUnchanged") == 1);

        // AddComponent<PostProcessData> on a camera: its view takes the post-process group from the camera.
        CHECK(fixture.field_string(probe, "CameraSources") == "Camera,Scene,Project,Project");
        CHECK(fixture.field_string(probe, "CameraFlags") == "disabled=0 ambiguous=0000");
        CHECK(fixture.field_i64(probe, "CameraExposureCompensation") == 2000);
        CHECK(fixture.field_string(probe, "SceneAfterCameraSources") == "Project,Scene,Project,Project");

        // A camera with PostProcess off: the configured values come back with PostProcessDisabled.
        CHECK(fixture.field_string(probe, "NoPostSources") == "Project,Scene,Camera,Project");
        CHECK(fixture.field_string(probe, "NoPostFlags") == "disabled=1 ambiguous=0000");
        CHECK(fixture.field_i64(probe, "NoPostSsaoRadius") == 2000);
        CHECK(fixture.field_i64(probe, "NoPostBloomEnabled") == 1);

        // The scene layer now overrides post-process too: the camera's group still wins, and clearing the camera's
        // OverridePostProcess hands the group back to the scene.
        CHECK(fixture.field_string(probe, "CameraOverSceneSources") == "Camera,Scene,Project,Project");
        CHECK(fixture.field_string(probe, "ClearedSources") == "Scene,Scene,Project,Project");
        CHECK(fixture.field_i64(probe, "ClearedBloomIntensity") == 300);

        // OverrideAntiAliasing alone on the probe's component: the group comes from the scene, all three fields of it
        // ("samples,post,sub-pixel in thousandths"), and a camera has no anti-aliasing layer of its own.
        CHECK(fixture.field_string(probe, "AntiAliasingSources") == "Scene,Scene,Project,Scene");
        CHECK(fixture.field_string(probe, "AntiAliasingValue") == "4,1,250");
        CHECK(fixture.field_string(probe, "AntiAliasingCameraSources") == "Scene,Scene,Project,Scene");
        CHECK(fixture.field_string(probe, "AntiAliasingCameraValue") == "4,1,250");

        // The components the probe left, as the views of their cameras take them: make_camera_view is what the
        // extraction calls for each camera. The extraction itself is not run here, because it needs a renderer and
        // this headless fixture has none; the engine case named below runs it over a camera's post_process component.
        MESSAGE(
          "the extracted view is covered by engine.regression - code sweep W3-RS-L2 a camera's post_process component "
          "reaches its view; this headless fixture has no renderer to extract with"
        );
        const auto viewOf = [&world](ecs::entity cameraEntity) {
            const renderer::camera_component *cameraComponent = world.get<renderer::camera_component>(cameraEntity);
            REQUIRE(cameraComponent != nullptr);
            return renderer::make_camera_view(
              *cameraComponent,
              math::mat4(1.0f),
              renderer::render_target_id{},
              world.get<renderer::post_process_component>(cameraEntity)
            );
        };
        // The AddComponent on NoPostCamera carries its ambient occlusion group into the view.
        const renderer::post_process_component *noPost = world.get<renderer::post_process_component>(noPostCamera);
        REQUIRE(noPost != nullptr);
        CHECK_FALSE(noPost->overridePostProcess);
        CHECK(noPost->overrideSsao);
        CHECK(noPost->ssao.radius == 2.0f);
        const renderer::render_view noPostView = viewOf(noPostCamera);
        CHECK(noPostView.settingsOverride == renderer::view_settings_override_flags::SSAO);
        CHECK(noPostView.ssao.radius == 2.0f);
        CHECK(noPostView.flags == renderer::view_flags::NO_POST_PROCESS);
        // The SetComponent that cleared OverridePostProcess on Camera changed only the flag: the group it set stays
        // for the next time it is ticked, and the view has nothing to override.
        const renderer::post_process_component *cleared = world.get<renderer::post_process_component>(camera);
        REQUIRE(cleared != nullptr);
        CHECK_FALSE(cleared->overridePostProcess);
        CHECK_FALSE(cleared->overrideSsao);
        CHECK(cleared->postProcess.exposureCompensation == 2.0f);
        CHECK(viewOf(camera).settingsOverride == renderer::view_settings_override_flags::NONE);

        // Two components at priority 3 tie on one group at a time: only that group's ambiguity flag is set (a swapped
        // bit would show in the wrong place), and the lowest guid wins it.
        const scene::guid *guidA = world.get<scene::guid>(tieA);
        const scene::guid *guidB = world.get<scene::guid>(tieB);
        REQUIRE(guidA != nullptr);
        REQUIRE(guidB != nullptr);
        const bool aWins = guidA->value < guidB->value;
        CHECK(fixture.field_string(probe, "TiePostProcessSources") == "Scene,Scene,Project,Project");
        CHECK(fixture.field_string(probe, "TiePostProcessFlags") == "disabled=0 ambiguous=1000");
        CHECK(fixture.field_i64(probe, "TieBloomIntensity") == (aWins ? 500 : 750));
        CHECK(fixture.field_string(probe, "TieShadowsSources") == "Scene,Scene,Project,Project");
        CHECK(fixture.field_string(probe, "TieShadowsFlags") == "disabled=0 ambiguous=0100");
        CHECK(fixture.field_i64(probe, "TieShadowDistance") == (aWins ? 30000 : 45000));
        CHECK(fixture.field_string(probe, "TieSsaoSources") == "Scene,Scene,Scene,Project");
        CHECK(fixture.field_string(probe, "TieSsaoFlags") == "disabled=0 ambiguous=0010");
        CHECK(fixture.field_i64(probe, "TieSsaoRadius") == (aWins ? 500 : 750));
        CHECK(fixture.field_string(probe, "TieAntiAliasingSources") == "Scene,Scene,Project,Scene");
        CHECK(fixture.field_string(probe, "TieAntiAliasingFlags") == "disabled=0 ambiguous=0001");
        CHECK(fixture.field_i64(probe, "TieMsaaSampleCount") == (aWins ? 2 : 8));
        CHECK(logs.count(core::log_level::ERR) == 0);
#endif
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("bindings_managed - Skylight field limits and warmed frame edits [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        const auto sun = fixture.create("Sun");
        auto &world = *fixture.app().context().world;
        CONJURE_REQUIRE_OK(world.add<renderer::skylight_component>(sun));
        const auto probe = fixture.attach(sun, "Conjure.TestScripts.SkylightProbe", 8);
        for (const auto field : {"Defaults", "OffWrite", "Bounded", "Clock"}) {
            CAPTURE(field);
            CHECK(fixture.field_i64(probe, field) == 1);
        }
        CHECK(fixture.field_i64(probe, "Frames") == 8);
        CHECK(fixture.field_i64(probe, "Bytes") == 0);
        const auto &sky = CONJURE_REQUIRE_NOT_NULL(world.get<const renderer::skylight_component>(sun));
        CHECK(sky.glow == 0.75f);
        CHECK(sky.colour == math::vec3(0.75f));
        CHECK_FALSE(sky.dayClock);
        CHECK(sky.dayLength == 0.1f);
    }

    TEST_CASE("bindings_managed - switching Skylights in Update changes that frame [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const auto assembly = test_scripts_assembly();
        headless_engine_options options = {};
        options.jobThreadCount = 0;
        options.enablePhysics = false;
        options.enableAudio = false;
        options.enableScripting = true;
        options.gameAssembly = &assembly;
        options.addSubsystems = &add_bindings;
        headless_engine game(options);
        REQUIRE(game.renderer_enabled());
        auto &context = game.context();
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(context.scripting);
        REQUIRE(runtime.is_assembly_loaded());
        const auto day = game.active_scene().create_entity(core::string_id("Day"));
        const auto night = game.active_scene().create_entity(core::string_id("Night"));
        CONJURE_REQUIRE_OK(day);
        CONJURE_REQUIRE_OK(night);
        using sky = renderer::skylight_component;
        CONJURE_REQUIRE_OK(context.world->add<sky>(day.value()));
        CONJURE_REQUIRE_OK(context.world->add<sky>(night.value()));
        const auto type = context.components->id_of<sky>();
        CONJURE_REQUIRE_OK(context.world->set_component_enabled(night.value(), type, false));
        const auto probe = runtime.add_script(day.value(), scripting::script_name_hash(
          "Conjure.TestScripts.SkylightSwitchProbe"), core::json::document::object().root());
        REQUIRE(probe.is_valid());
        auto *subsystem = engine::renderer_subsystem::find(game.application().subsystems());
        REQUIRE(subsystem != nullptr);
        engine::render_extract_runner extract(context, *subsystem);
        for (const auto expected : {night.value(), day.value()}) {
            game.step_frames(1);
            renderer::render_scene frame = {};
            extract.run(frame);
            REQUIRE(frame.lights.size() == 1);
            CHECK(frame.lights.front().entityId == expected.index);
        }
        const auto collected = runtime.collect_entry_fields(probe);
        CONJURE_REQUIRE_OK(collected);
        CHECK(collected.value().root()["Both"].as_i64() == 1);
        CHECK(collected.value().root()["Deferred"].as_i64() == 1);
        CHECK(collected.value().root()["Restored"].as_i64() == 1);
    }

    TEST_CASE(
      "bindings_managed - Particles.Emit waits for a reserved emitter and preserves both bursts [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const std::filesystem::path assembly = test_scripts_assembly();
        REQUIRE(std::filesystem::is_regular_file(assembly));
        headless_engine_options options = {};
        options.jobThreadCount = 0;
        options.enablePhysics = false;
        options.enableAudio = false;
        options.enableScripting = true;
        options.gameAssembly = &assembly;
        options.addSubsystems = &add_bindings;
        headless_engine engine(options);
        REQUIRE(engine.renderer_enabled());
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(engine.context().scripting);
        REQUIRE(runtime.is_assembly_loaded());
        const auto owner = engine.active_scene().create_entity(core::string_id("Owner"));
        CONJURE_REQUIRE_OK(owner);
        const auto probe = runtime.add_script(
          owner.value(),
          scripting::script_name_hash("Conjure.TestScripts.ReservedParticleProbe"),
          core::json::document::object().root()
        );
        REQUIRE(probe.is_valid());
        engine.step_frames(2);
        const auto collected = runtime.collect_entry_fields(probe);
        CONJURE_REQUIRE_OK(collected);
        const auto fields = collected.value().root();
        CHECK(fields["During"].as_i64(-1) == 0);
        CHECK(fields["Invalid"].as_string() == "ArgumentOutOfRangeException");
        CHECK(fields["Result"].as_string() == "none");
        CHECK(fields["Live"].as_i64(-1) == 1);

        auto &instance = *engine.context().renderer;
        renderer::render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(32, 32);
        const auto target = instance.create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(target);
        renderer::render_view view = {};
        view.target = target.value();
        view.cameraPosition.z = 3.0f;
        view.viewFromWorld[3].z = -3.0f;
        instance.submit_view(view);
        engine.step_frames(1);
        CHECK(instance.stats().spritesDrawn == 5);
        instance.destroy_render_target(target.value());
    }

    TEST_CASE(
      "bindings_managed - Particles.Emit preserves the burst size and maps invalid calls [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const std::filesystem::path assembly = test_scripts_assembly();
        REQUIRE(std::filesystem::is_regular_file(assembly));
        headless_engine_options options = {};
        options.jobThreadCount = 0;
        options.enablePhysics = false;
        options.enableAudio = false;
        options.enableScripting = true;
        options.gameAssembly = &assembly;
        options.addSubsystems = &add_bindings;
        headless_engine engine(options);
        // Every build with the renderer has the shader index the null device needs: a renderer that did not start
        // is a failure, never a silent pass.
        REQUIRE(engine.renderer_enabled());
        scripting::script_runtime *runtime = engine.context().scripting;
        REQUIRE(runtime != nullptr);
        REQUIRE(runtime->is_assembly_loaded());
        const auto made = engine.active_scene().create_entity(core::string_id("Emitter"));
        CONJURE_REQUIRE_OK(made);
        renderer::particle_emitter_component settings = {};
        settings.rate = 0.0f;
        CONJURE_REQUIRE_OK(engine.context().world->add<renderer::particle_emitter_component>(made.value(), settings));
        const auto probe = runtime->add_script(
          made.value(),
          scripting::script_name_hash("Conjure.TestScripts.ParticleEmitProbe"),
          core::json::document::object().root()
        );
        REQUIRE(probe.is_valid());
        engine.step_frames(2);
        auto &instance = *engine.context().renderer;
        renderer::render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(32, 32);
        const auto target = instance.create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(target);
        renderer::render_view view = {};
        view.target = target.value();
        view.cameraPosition.z = 3.0f;
        view.viewFromWorld[3].z = -3.0f;
        instance.submit_view(view);
        engine.step_frames(1);
        CHECK(instance.stats().spritesDrawn == 7);
        instance.destroy_render_target(target.value());
        const auto collected = runtime->collect_entry_fields(probe);
        CONJURE_REQUIRE_OK(collected);
        const auto fields = collected.value().root();
        CHECK(fields["Zero"].as_string() == "ArgumentOutOfRangeException");
        CHECK(fields["TooMany"].as_string() == "ArgumentOutOfRangeException");
        CHECK(fields["Missing"].as_string() == "ConjureNativeException");
        CHECK(fields["Gone"].as_string() == "EntityNotAliveException");
        CHECK(fields["Sent"].as_string() == "none");
    }

    TEST_CASE("bindings_managed - script replaces and resets Line and clears Trail [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const auto assembly = test_scripts_assembly();
        headless_engine_options options = {};
        options.jobThreadCount = 0;
        options.enablePhysics = false;
        options.enableAudio = false;
        options.enableScripting = true;
        options.gameAssembly = &assembly;
        options.addSubsystems = &add_bindings;
        headless_engine game(options);
        REQUIRE(game.renderer_enabled());
        auto &context = game.context();
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(context.scripting);
        REQUIRE(runtime.is_assembly_loaded());
        const auto made = game.active_scene().create_entity(core::string_id("Stroke"));
        CONJURE_REQUIRE_OK(made);
        const auto owner = made.value();
        CONJURE_REQUIRE_OK(context.world->add<renderer::line_component>(owner));
        CONJURE_REQUIRE_OK(context.world->add<renderer::trail_component>(owner));
        auto &subsystem = CONJURE_REQUIRE_NOT_NULL(engine::renderer_subsystem::find(game.application().subsystems()));
        engine::render_extract_runner extract(context, subsystem);
        renderer::render_scene frame = {};
        game.step_frames(1, 0.025);
        scene::local_transform moved = {};
        moved.position.x = 2.0f;
        CONJURE_REQUIRE_OK(game.active_scene().set_local_transform(owner, moved));
        game.step_frames(1, 0.025);
        extract.run(frame);
        REQUIRE(frame.ribbons.size() == 2);
        const auto probe = runtime.add_script(owner, scripting::script_name_hash("Conjure.TestScripts.RibbonProbe"),
          core::json::document::object().root());
        REQUIRE(probe.is_valid());
        game.step_frames(1);
        extract.run(frame);
        const auto collected = runtime.collect_entry_fields(probe);
        CONJURE_REQUIRE_OK(collected);
        const auto fields = collected.value().root();
        REQUIRE(fields["Error"].as_string().empty());
        CHECK(fields["Warm"].as_i64() == 1);
        CHECK(fields["Saved"].as_i64() == 1);
        CHECK(fields["Stopped"].as_i64() == 1);
        CHECK(fields["NotFinite"].as_string() == "ArgumentException");
        CHECK(fields["Oversize"].as_string().starts_with("ArgumentOutOfRangeException"));
        CHECK(fields["Oversize"].as_string().find("1025") != std::string_view::npos);
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(context.world->get<renderer::trail_component>(owner)).emitting);
        REQUIRE(frame.ribbons.size() == 1);
        REQUIRE(frame.ribbonPoints.size() == 1024);
        CHECK(frame.ribbonPoints.front().position == math::vec3(2, 2, 3));
        CHECK(frame.ribbonPoints.back().position == math::vec3(1025, 2, 3));
        game.step_frames(1);
        extract.run(frame);
        CHECK(CONJURE_REQUIRE_NOT_NULL(context.world->get<renderer::trail_component>(owner)).emitting);
        REQUIRE(frame.ribbonPoints.size() == 64);
        CHECK(frame.ribbonPoints.back().position == math::vec3(2, 63, 0));
    }

    TEST_CASE(
      "bindings_managed - Rendering.AntiAliasing round-trips, refuses bad values and reports the counts [dotnet]" *
      doctest::timeout(120)
    ) {
        // Wave 3 anti-aliasing 3.6, 8: the C# facade over rendering_get/set_anti_aliasing and
        // rendering_supported_msaa_sample_counts, against an engine whose renderer runs on the null device (which
        // reports every sample count). Each refusal maps INVALID_ARGUMENT to ArgumentOutOfRangeException and leaves
        // the value as it was; a count far above 8 and the count 0 of a value built without .Default are refused like
        // any other. Anti-aliasing design 2.5 (W3-AA-L8): the getter reads the value in effect, the scene's group once
        // a frame rendered it, and the setter's override wins over that group until the renderer clears it.
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const std::filesystem::path assembly = test_scripts_assembly();
        REQUIRE(std::filesystem::is_regular_file(assembly));
        headless_engine_options options = {};
        options.jobThreadCount = 0;
        options.enablePhysics = false;
        options.enableAudio = false;
        options.enableScripting = true;
        options.gameAssembly = &assembly;
        options.addSubsystems = &add_bindings;
        headless_engine engine(options);
        // Every build with the renderer has the shader index the null device needs: a renderer that did not start
        // is a failure, never a silent pass.
        REQUIRE(engine.renderer_enabled());
        scripting::script_runtime *runtime = engine.context().scripting;
        REQUIRE(runtime != nullptr);
        REQUIRE(runtime->is_assembly_loaded());

        // The scene overrides the anti-aliasing group (the engine defaults are the project layer here).
        renderer::render_settings_component sceneSettings = {};
        sceneSettings.overrideAntiAliasing = true;
        sceneSettings.antiAliasing.msaaSampleCount = 2;
        sceneSettings.antiAliasing.post = renderer::post_anti_aliasing::FXAA;
        sceneSettings.antiAliasing.fxaaSubpixel = 0.25f;
        const core::result<ecs::entity> settingsEntity =
          engine.active_scene().create_entity(core::string_id("render_settings"));
        CONJURE_REQUIRE_OK(settingsEntity);
        CONJURE_REQUIRE_OK(
          engine.context().world->add<renderer::render_settings_component>(settingsEntity.value(), sceneSettings)
        );
        const core::result<ecs::entity> probeEntity = engine.active_scene().create_entity(core::string_id("probe"));
        CONJURE_REQUIRE_OK(probeEntity);
        const core::result<core::json::document> noFields = core::json::document::parse("{}");
        REQUIRE(noFields.has_value());
        const scripting::script_entry_id probe = runtime->add_script(
          probeEntity.value(),
          scripting::script_name_hash(RENDERING_PROBE),
          noFields.value().root()
        );
        REQUIRE(probe.is_valid());
        engine.step_frames(3);
        const core::result<core::json::document> collected = runtime->collect_entry_fields(probe);
        REQUIRE(collected.has_value());
        const core::json::value fields = collected.value().root();
        CHECK(fields["Ran"].as_i64(-1) == 2);
        CHECK(fields["Errors"].as_string() == "");

        // "count,post,sub-pixel in thousandths": the defaults the renderer was created with, the scene's group once a
        // frame rendered it, then the value set, unchanged by every refusal.
        constexpr std::string_view SET_VALUE = "4,1,500";
        CHECK(fields["Initial"].as_string() == "1,0,750");
        CHECK(fields["SceneInEffect"].as_string() == "2,1,250");
        CHECK(fields["AfterSet"].as_string() == SET_VALUE);
        constexpr std::string_view COUNT_MESSAGE =
          "rendering_set_anti_aliasing: msaa_sample_count must be 1, 2, 4 or 8";
        check_refused(fields, "CountThree", COUNT_MESSAGE);
        CHECK(fields["AfterCountThree"].as_string() == SET_VALUE);
        check_refused(fields, "HugeCount", COUNT_MESSAGE);
        CHECK(fields["AfterHugeCount"].as_string() == SET_VALUE);
        check_refused(fields, "ZeroCount", COUNT_MESSAGE);
        CHECK(fields["AfterZeroCount"].as_string() == SET_VALUE);
        check_refused(fields, "PostOutsideEnum", "rendering_set_anti_aliasing: post must be 0 (none) or 1 (FXAA)");
        CHECK(fields["AfterPostOutsideEnum"].as_string() == SET_VALUE);
        check_refused(
          fields,
          "SubpixelNaN",
          "rendering_set_anti_aliasing: fxaa_subpixel must be a finite number in [0, 1]"
        );
        CHECK(fields["AfterSubpixelNaN"].as_string() == SET_VALUE);
        CHECK(fields["Supported"].as_i64(-1) == (1 | 2 | 4 | 8));

        // The value C# set is the renderer's own, not a copy the facade keeps, and it outlives the frames that render
        // the scene's group, until the override is cleared.
        const renderer::anti_aliasing_settings &applied = engine.context().renderer->anti_aliasing();
        CHECK(applied.msaaSampleCount == 4);
        CHECK(applied.post == renderer::post_anti_aliasing::FXAA);
        CHECK(applied.fxaaSubpixel == 0.5f);
        engine.context().renderer->clear_anti_aliasing_override();
        engine.step_frames(1);
        CHECK(engine.context().renderer->anti_aliasing() == sceneSettings.antiAliasing);
        CHECK(engine.logs().count(core::log_level::ERR) == 0);
    }
#endif

    TEST_CASE(
      "bindings_managed - RenderSettings.Resolve refuses a dead, null or non-camera entity and other threads "
      "[dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), RENDER_SETTINGS_ERRORS_PROBE);
        CHECK(fixture.field_i64(probe, "Ran") == 1);
        // The null entity and another thread are refused by C# before native is called.
        CHECK(fixture.field_string(probe, "NullCamera") == "EntityNotAliveException");
        CHECK(fixture.field_string(probe, "OffThread") == "InvalidOperationException");
#if !defined(CONJURE_WITH_RENDERER) || !CONJURE_WITH_RENDERER
        MESSAGE("this build has no renderer: every native call answers NOT_SUPPORTED");
        CHECK(fixture.field_string(probe, "SceneLevel") == "NotSupportedException");
        CHECK(fixture.field_string(probe, "DeadCamera") == "NotSupportedException");
        CHECK(fixture.field_string(probe, "NotACamera") == "NotSupportedException");
#else
        CHECK(fixture.field_string(probe, "SceneLevel") == "none");
        CHECK(fixture.field_string(probe, "DeadCamera") == "EntityNotAliveException");
        CHECK(fixture.field_string(probe, "NotACamera") == "InvalidOperationException");
#endif
    }

    TEST_CASE(
      "bindings_managed - SetComponent with an AssetRef field binds the slot [dotnet]" * doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const ecs::entity speaker = fixture.create("speaker");
        const scripting::script_entry_id probe = fixture.attach(speaker, BIND_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Added") == 1);
        const audio::audio_source *source = fixture.app().context().world->get<audio::audio_source>(speaker);
        REQUIRE(source != nullptr);
        CHECK(source->clip.id() == fixture.clip);
        CHECK(source->clip.is_bound());
        CHECK(source->clip.slot() == fixture.app().context().assets->bind_slot(fixture.clip));
        CHECK(source->volume == 0.5f);
        CHECK(source->loop);
        CHECK(fixture.field_i64(probe, "VolumeReadPercent") == 50);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("bindings_managed - Modules.Registry lists the engine libraries [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), MODULES_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "Count") >= 6);
        CHECK(fixture.field_i64(probe, "EcsLoaded") == 1);
        CHECK(fixture.field_i64(probe, "UnknownLoaded") == 0);
        CHECK(fixture.field_string(probe, "FirstName").starts_with("conjure."));
        CHECK(fixture.field_i64(probe, "EcsIsEngine") == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "bindings_managed - the C# records and NativeFunction match the native layouts [dotnet]" * doctest::timeout(120)
    ) {
        // Design 10's BindingRecordSizesMatchDocumented and NativeFunctionEnumMatchesManifest, run from here
        // because the repository has no Conjure.Managed.Tests project: a Records.cs edit whose sizes drift from
        // the native static_asserts fails this case (the field offsets are compared by the F670 case below)
        // instead of producing garbage query results.
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), RECORD_SIZE_PROBE);
        CHECK(fixture.field_i64(probe, "Ran") == 1);
        CHECK(fixture.field_i64(probe, "RayQuery") == static_cast<i64>(sizeof(conjure_ray_query)));
        CHECK(fixture.field_i64(probe, "ShapeQuery") == static_cast<i64>(sizeof(conjure_shape_query)));
        CHECK(fixture.field_i64(probe, "RaycastHit") == static_cast<i64>(sizeof(conjure_raycast_hit)));
        CHECK(fixture.field_i64(probe, "AssetInfo") == static_cast<i64>(sizeof(conjure_asset_info)));
        CHECK(fixture.field_i64(probe, "ModuleRecord") == static_cast<i64>(sizeof(conjure_module_record)));
        CHECK(fixture.field_i64(probe, "FrameStatsBlock") == static_cast<i64>(sizeof(conjure_frame_stats_block)));
        CHECK(fixture.field_i64(probe, "TransformData") == static_cast<i64>(sizeof(conjure_transform)));
        CHECK(fixture.field_i64(probe, "UuidData") == static_cast<i64>(sizeof(conjure_uuid)));
        CHECK(fixture.field_i64(probe, "CollisionRecord") == static_cast<i64>(sizeof(conjure_collision_record)));
        const i64 assetRefSize = static_cast<i64>(sizeof(assets::asset_ref<scene::prefab_asset>));
        CHECK(fixture.field_i64(probe, "AssetRefPrefab") == assetRefSize);
        CHECK(fixture.field_i64(probe, "PublicRaycastHit") == static_cast<i64>(sizeof(conjure_raycast_hit)));
        CHECK(fixture.field_i64(probe, "SpawnComponent") == static_cast<i64>(sizeof(conjure_spawn_component)));
        CHECK(fixture.field_i64(probe, "SpawnDesc") == static_cast<i64>(sizeof(conjure_spawn_desc)));
        CHECK(fixture.field_i64(probe, "ManagedMemory") == static_cast<i64>(sizeof(conjure_managed_memory)));
        CHECK(fixture.field_i64(probe, "AntiAliasingSettings") == static_cast<i64>(sizeof(conjure_anti_aliasing)));
        CHECK(fixture.field_i64(probe, "FrameBlock") == static_cast<i64>(sizeof(conjure_frame_block)));
        CHECK(fixture.field_i64(probe, "NativeFunctionCount") == static_cast<i64>(NATIVE_FUNCTION_COUNT));
        CHECK(fixture.field_i64(probe, "EntryCount") == static_cast<i64>(NATIVE_FUNCTION_COUNT));
        CHECK(fixture.field_i64(probe, "LastFunction") == static_cast<i64>(NATIVE_FUNCTION_COUNT) - 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("bindings_managed - two scripts see each injected tap in one fixed step [dotnet]" *
              doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        fixture.step(1);     // frame zero always has a step
        constexpr std::string_view PROBE = "Conjure.TestScripts.FixedInputProbe";
        const auto first = fixture.attach(fixture.create("first"), PROBE, 0);
        const auto second = fixture.attach(fixture.create("second"), PROBE, 0);
        engine::application &app = fixture.app();
        platform::input &input = CONJURE_REQUIRE_NOT_NULL(app.context().input);
        const auto inject = [&input](platform::button_action action) {
            input.inject(platform::key_event{.keyCode = platform::key::SPACE, .action = action});
            input.inject(platform::mouse_button_event{.button = platform::mouse_button::RIGHT, .action = action});
            input.inject(platform::gamepad_button_event{
              .gamepadIndex = 3,
              .button = platform::gamepad_button::Y,
              .action = action
            });
        };
        inject(platform::button_action::PRESS);
        CONJURE_REQUIRE_OK(app.step_frame(0.0));
        REQUIRE(app.time().fixedStepsThisFrame == 0);
        inject(platform::button_action::RELEASE);
        CONJURE_REQUIRE_OK(app.step_frame(0.0));
        REQUIRE(app.time().fixedStepsThisFrame == 0);
        app.step_fixed(2);
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(app.time().fixedStepsThisFrame == 2);
        // A tap has both edges, but is already up. The second step never sees the same tap twice.
        for (const auto &id : {first, second}) {
            CHECK(fixture.field_string(id, "Steps") == "333 000 ");
            CHECK(fixture.field_string(id, "Frames") == "555 222 000 ");
        }

        inject(platform::button_action::PRESS);
        app.step_fixed(2);
        CONJURE_REQUIRE_OK(app.step_frame());
        inject(platform::button_action::RELEASE);
        app.step_fixed(2);
        CONJURE_REQUIRE_OK(app.step_frame());
        for (const auto &id : {first, second}) {
            CHECK(fixture.field_string(id, "Steps") == "333 000 555 444 222 000 ");
            CHECK(fixture.field_string(id, "Frames") == "555 222 000 555 222 ");
        }
    }

    TEST_CASE("bindings_managed - an injected key is seen in the next frame [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), INPUT_PROBE, 3);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "PressedSameFrame") == 0);
        CHECK(fixture.field_i64(probe, "PressedNextFrame") == 1);
        CHECK(fixture.field_i64(probe, "DownNextFrame") == 1);
        CHECK(fixture.field_i64(probe, "ReleasedLater") == 1);
        // The null window's clipboard starts without text, which reads as "" (code sweep W5-FEATURE-TEST-G, E3).
        CHECK(fixture.field_string(probe, "EmptyClipboard") == "");
        CHECK(fixture.field_string(probe, "Clipboard") == "managed clipboard");
        CHECK(fixture.field_i64(probe, "GamepadNameEmpty") == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - code sweep F637 C# keys, mouse and gamepad buttons are pressed for one frame then held "
      "[dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), INPUT_HELD_PROBE, 5);
        CHECK(fixture.field_string(probe, "Errors").empty());
        // Pressed, Down, Held and Released per frame: the press frame, the frame after it, the release frame.
        CHECK(fixture.field_string(probe, "KeyFrames") == "1100 0110 0001");
        CHECK(fixture.field_string(probe, "MouseFrames") == "1100 0110 0001");
        CHECK(fixture.field_string(probe, "GamepadFrames") == "1100 0110 0001");
        CHECK(fixture.field_i64(probe, "Aliased") == 0);
        // The range check ends at the last real button: Button8 and DpadLeft are down and held on the frame after.
        CHECK(fixture.field_i64(probe, "LastValid") == 4);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F670: every C# record field sits at its native offset [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), RECORD_SIZE_PROBE);
        const std::string managed = fixture.field_string(probe, "Offsets");
        const std::string native = native_record_offsets();
        CHECK_MESSAGE(managed == native, "managed: ", managed, "\nnative:  ", native);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE(
      "bindings_managed - TryJump from Update and FixedUpdate reaches the next sweep [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_app fixture = {};
        engine::application &app = fixture.app();
        scene::scene &active = CONJURE_REQUIRE_NOT_NULL(app.context().scenes).active();
        auto &entities = active.world();
        const auto floor = fixture.create("deck");
        scene::local_transform pose = {};
        pose.position.y = -0.5f;
        CONJURE_REQUIRE_OK(active.set_local_transform(floor, pose));
        physics::box_collider slab = {};
        slab.halfExtents = math::vec3(5.0f, 0.5f, 5.0f);
        CONJURE_REQUIRE_OK(entities.add<physics::box_collider>(floor, slab));
        const auto rider = [&](f32 x) {
            const auto person = fixture.create("rider");
            scene::local_transform start = {};
            start.position.x = x;
            CONJURE_REQUIRE_OK(active.set_local_transform(person, start));
            CONJURE_REQUIRE_OK(entities.add<physics::character_controller>(person));
            return person;
        };
        const auto early = rider(-1.0f);
        const auto late = rider(1.0f);
        const f64 halfStep = static_cast<f64>(app.desc().config.time.fixedDeltaSeconds) * 0.5;
        for (u32 frame = 0; frame < 21; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame(halfStep));
        }
        constexpr std::string_view PROBE = "Conjure.TestScripts.BindingJumpProbe";
        const auto update = fixture.attach(early, PROBE, 0);
        const auto fixed = fixture.attach(late, PROBE, 0, R"({"FromFixed":1})");
        CONJURE_REQUIRE_OK(app.step_frame(halfStep));
        REQUIRE(app.time().fixedStepsThisFrame == 0);
        REQUIRE(fixture.field_i64(update, "Accepted") == 1);
        CHECK(fixture.field_i64(fixed, "Accepted") == 0);
        CHECK(CONJURE_REQUIRE_NOT_NULL(entities.get<physics::character_controller>(early)).velocity.y == 0.0f);

        CONJURE_REQUIRE_OK(app.step_frame(halfStep));
        REQUIRE(app.time().fixedStepsThisFrame == 1);
        for (const auto id : {update, fixed}) {
            CHECK(fixture.field_i64(id, "Accepted") == 1);
            CHECK(fixture.field_i64(id, "Duplicate") == 0);
            CHECK(fixture.field_string(id, "BadSpeed") == "ArgumentOutOfRangeException");
            CHECK(fixture.field_string(id, "NonFinite") == "ArgumentOutOfRangeException");
        }
        for (const auto person : {early, late}) {
            const auto &body = CONJURE_REQUIRE_NOT_NULL(entities.get<physics::character_controller>(person));
            CHECK(body.ground == physics::ground_state::IN_AIR);
            CHECK(body.velocity.x == doctest::Approx(1.0f));
            CHECK(body.velocity.y == doctest::Approx(5.0f));
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - #372 Interpolated follows the drawn body and child at twice the fixed rate [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_app fixture = {};
        engine::application &app = fixture.app();
        scene::scene &active = CONJURE_REQUIRE_NOT_NULL(app.context().scenes).active();
        const ecs::world &world = active.world();
        constexpr f32 HEIGHT = 3.0f;
        const auto body = spawn_box_body(active, math::vec3(0.0f, HEIGHT, 0.0f), physics::motion_type::DYNAMIC);
        CONJURE_REQUIRE_OK(body);
        const auto child = active.create_entity(core::string_id("child"), body.value());
        CONJURE_REQUIRE_OK(child);
        scene::local_transform offset = {};
        offset.position.y = 1.0f;
        CONJURE_REQUIRE_OK(active.set_local_transform(child.value(), offset));
        constexpr std::string_view PROBE = "Conjure.TestScripts.InterpolatedPoseProbe";
        const scripting::script_entry_id bodyProbe = fixture.attach(body.value(), PROBE, 0);
        const scripting::script_entry_id childProbe = fixture.attach(child.value(), PROBE, 0);

        // The first frame runs a full step. Subsequent pairs share a step, so the second picture of a
        // moving pair must advance even though physics has written nothing since the first picture.
        const f64 halfStep = static_cast<f64>(app.desc().config.time.fixedDeltaSeconds) * 0.5;
        f32 lastSimulation = HEIGHT;
        f32 lastPicture = HEIGHT;
        for (i64 frame = 1; frame <= 6; ++frame) {
            CAPTURE(frame);
            CONJURE_REQUIRE_OK(app.step_frame(halfStep));
            const bool stepped = frame % 2 == 1;
            CHECK(app.time().fixedStepsThisFrame == (stepped ? 1u : 0u));
            CHECK(app.time().interpolationAlpha == doctest::Approx(stepped ? 0.0f : 0.5f));
            const auto check = [&](ecs::entity entity, scripting::script_entry_id id, f32 previousY) {
                const core::json::document fields = fixture.fields_of(id);
                const core::json::value sample = fields.root();
                CHECK_MESSAGE(sample["Errors"].as_string().empty(), sample["Errors"].as_string());
                CHECK(sample["FixedUpdates"].as_i64(-1) == (frame + 1) / 2);
                CHECK(sample["Updates"].as_i64(-1) == frame);
                CHECK(sample["LateUpdates"].as_i64(-1) == frame);
                if (stepped) {
                    CHECK(sample["FixedY"].as_f64() == doctest::Approx(previousY));
                }
                const auto &picture = CONJURE_REQUIRE_NOT_NULL(world.get<scene::render_world_transform>(entity));
                const f32 drawn = picture.matrix[3].y;
                CHECK(sample["UpdateY"].as_f64() == doctest::Approx(drawn));
                CHECK(sample["LateY"].as_f64() == doctest::Approx(drawn));
                return drawn;
            };
            const f32 drawn = check(body.value(), bodyProbe, lastSimulation);
            const f32 childDrawn = check(child.value(), childProbe, lastSimulation + offset.position.y);
            CHECK(childDrawn == doctest::Approx(drawn + offset.position.y));
            const auto &simulation = CONJURE_REQUIRE_NOT_NULL(world.get<scene::world_transform>(body.value()));
            lastSimulation = simulation.matrix[3].y;
            if (!stepped && frame > 2) {
                CHECK(drawn < lastPicture);
                CHECK(drawn > lastSimulation);
            }
            lastPicture = drawn;
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F437: Physics queries with LayerMask.None hit nothing [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const ecs::entity ground = fixture.create("ground");
        physics::rigid_body body = {};
        body.motionType = physics::motion_type::STATIC;
        CONJURE_REQUIRE_OK(fixture.app().context().world->add<physics::rigid_body>(ground, body));
        physics::box_collider collider = {};
        collider.halfExtents = math::vec3(1.0f);
        CONJURE_REQUIRE_OK(fixture.app().context().world->add<physics::box_collider>(ground, collider));
        fixture.step(1);

        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), LAYER_MASK_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "HitDefault") == 1);            // no mask: every layer
        CHECK(fixture.field_i64(probe, "HitNone") == 0);               // LayerMask.None: no layer
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
#endif

    TEST_CASE(
      "regression - sweep-2026-11-12 F630: the gameplay enums and TransformData live in namespace Conjure [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), PUBLIC_TYPES_PROBE);
        CHECK(fixture.field_string(probe, "Namespaces") == "Conjure,Conjure,Conjure,Conjure,Conjure");
        CHECK(fixture.field_i64(probe, "Sum") == 5);                    // Impulse 1, Normal 0, Press 1, High 2, scale 1
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F675: AudioSource volume, pitch and loop setters skip the asset bind [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        ecs::world &world = *fixture.app().context().world;

        // A source whose clip native already bound: the three setters cost no asset_ref_bind.
        const ecs::entity speaker = fixture.create("speaker");
        static_cast<void>(fixture.attach(speaker, BIND_PROBE));
        const scripting::script_entry_id probe = fixture.attach(speaker, AUDIO_FIELDS_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
#if CONJURE_DISTRIBUTION
        CHECK(fixture.field_i64(probe, "BindCalls") == -1);   // no counters to read
#else
        CHECK(fixture.field_i64(probe, "BindCalls") == 0);
#endif
        const audio::audio_source *source = world.get<audio::audio_source>(speaker);
        REQUIRE(source != nullptr);
        CHECK(source->volume == 0.25f);
        CHECK(source->pitch == 1.5f);
        CHECK(source->loop);
        CHECK(source->clip.id() == fixture.clip);
        CHECK(source->clip.is_bound());

        // A source holding an unbound clip id: the setter still binds it, as every write did before.
        const ecs::entity unbound = fixture.create("unbound");
        audio::audio_source authored = {};
        authored.clip = assets::asset_ref<audio::audio_clip>(fixture.clip);
        authored.playOnStart = false;
        CONJURE_REQUIRE_OK(world.add<audio::audio_source>(unbound, authored));
        CHECK_FALSE(world.get<audio::audio_source>(unbound)->clip.is_bound());
        const scripting::script_entry_id fallback = fixture.attach(unbound, AUDIO_FIELDS_PROBE);
        CHECK(fixture.field_string(fallback, "Errors").empty());
        // Volume binds through SetComponent; Pitch and Loop then read a bound slot and skip the bind.
#if CONJURE_DISTRIBUTION
        CHECK(fixture.field_i64(fallback, "BindCalls") == -1);   // no counters to read
#else
        CHECK(fixture.field_i64(fallback, "BindCalls") == 1);
#endif
        const audio::audio_source *rebound = world.get<audio::audio_source>(unbound);
        REQUIRE(rebound != nullptr);
        CHECK(rebound->volume == 0.25f);
        CHECK(rebound->clip.id() == fixture.clip);
        CHECK(rebound->clip.is_bound());
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - sweep-2026-11-12 F677: Color compares with == and != [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), COLOR_PROBE);
        CHECK(fixture.field_i64(probe, "EqualWhite") == 1);
        CHECK(fixture.field_i64(probe, "DifferentBlack") == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F676: with the component registered, Exists answers whether the entity has it "
      "[dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        // The application registers the audio (and, when compiled, physics) components, so Exists falls through to
        // the entity's own components and HasComponent<AudioSourceData> answers instead of throwing.
        const ecs::entity speaker = fixture.create("speaker");
        audio::audio_source source = {};
        source.playOnStart = false;
        CONJURE_REQUIRE_OK(fixture.app().context().world->add<audio::audio_source>(speaker, source));
        const scripting::script_entry_id probe = fixture.attach(speaker, FACADE_EXISTS_PROBE);
        CHECK(fixture.field_i64(probe, "AudioSourceExists") == 1);
        CHECK(fixture.field_i64(probe, "RigidbodyExists") == 0);
        CHECK(fixture.field_i64(probe, "CharacterControllerExists") == 0);
        CHECK(fixture.field_string(probe, "HasComponentThrows") == "none");
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F679: EnginePhase mirrors ecs::system_phase [dotnet]" * doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), ENGINE_PHASE_PROBE);
        std::string expected = {};
        for (u32 index = 0; index < ecs::SYSTEM_PHASE_COUNT; ++index) {
            if (index > 0) {
                expected += ',';
            }
            for (const char character : ecs::to_string(static_cast<ecs::system_phase>(index))) {
                if (character != '_') {
                    expected += character;
                }
            }
        }
        CHECK(fixture.field_string(probe, "Names") == expected);
        CHECK(fixture.field_i64(probe, "MatchesPhaseCount") == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F681: a mismatched AssetRef on SetComponent lands unbound [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        // A prefab the sources know by its header only: never loaded, its type is what refuses the bind.
        const assets::asset_id prefab = test_uuid(4);
        std::unique_ptr<assets::memory_asset_source> owned = std::make_unique<assets::memory_asset_source>();
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<scene::prefab_asset>::id();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = prefab;
        owned->add(assets::make_cooked_blob(header, {}, std::vector<std::byte>(16)), OTHER_PREFAB_PATH);
        fixture.app().context().assets->add_source(std::move(owned));

        const ecs::entity speaker = fixture.create("speaker");
        const scripting::script_entry_id probe = fixture.attach(speaker, ASSET_MISMATCH_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "BoundBefore") == 1);
        CHECK(fixture.field_i64(probe, "StillBound") == 0);
        const audio::audio_source *source = fixture.app().context().world->get<audio::audio_source>(speaker);
        REQUIRE(source != nullptr);
        CHECK(source->clip.id() == prefab);
        CHECK_FALSE(source->clip.is_bound());
        CHECK(logs.contains(core::log_level::WARN, "is not of the field's asset type"));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #367 managed Draw checks colours before packing [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_app fixture = {};
        const auto probe = fixture.attach(fixture.create("probe"), "Conjure.TestScripts.DrawValidationProbe");
        CHECK(fixture.field_string(probe, "Line") == "color");
        CHECK(fixture.field_string(probe, "Box") == "color");
        CHECK(fixture.field_string(probe, "Sphere") == "color");
        CHECK(fixture.field_string(probe, "Text") == "color");
        const std::string rotation = fixture.field_string(probe, "Rotation");
        CHECK(rotation == "diagnostics_draw_box: rotation (0, 0, 0, 0) is not a rotation");
        CHECK(fixture.field_i64(probe, "Clamped") == 0x0080FFFF);
        CHECK(fixture.field_i64(probe, "AllocatedBytes") == 0);
    }

    TEST_CASE(
      "regression - code sweep F591 managed pose errors identify the call and a reserved entity [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        const auto probe = fixture.attach(fixture.create("probe"), "Conjure.TestScripts.PoseFailureProbe");
        const std::string local = fixture.field_string(probe, "Local");
        CHECK(local.starts_with("ArgumentException transform_set_local: rotation (0, 0, 0, 0)"));
        const std::string write = fixture.field_string(probe, "Write");
        CHECK(write.starts_with("InvalidOperationException component_set: entity "));
        CHECK(write.ends_with("rotation (0, 0, 0, 0) is not a rotation"));
        const std::string missing = fixture.field_string(probe, "Missing");
        CHECK(missing.starts_with("InvalidOperationException component_set: entity "));
        CHECK(missing.ends_with(" has no LocalTransform"));
        const std::string reserved = fixture.field_string(probe, "Reserved");
        CHECK(reserved.starts_with("InvalidOperationException component_add: entity "));
        CHECK(reserved.find("rotation (0, 0, 0, 0)") != std::string::npos);
        CHECK(reserved.find("query closes") != std::string::npos);
        const std::string mirror = fixture.field_string(probe, "Mirror");
        CHECK(mirror.starts_with("InvalidOperationException component_add: entity "));
        CHECK(mirror.find("rotation (0, 0, 0, 0)") != std::string::npos);
        CHECK(mirror.find("query closes") != std::string::npos);
    }

    TEST_CASE("Entity - AddScript rejects only the exact class and explains how to change it [dotnet]") {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        managed_fixture fixture = {};
        const auto probe = fixture.attach(fixture.create("probe"), "Conjure.TestScripts.DuplicateScriptProbe");
        CHECK(fixture.field_string(probe, "Message") ==
              "'Cart' already has the script 'Conjure.TestScripts.BindingIdleScript'. "
              "Use GetScript<Conjure.TestScripts.BindingIdleScript>() to change it.");
        CHECK(fixture.field_string(probe, "Derived") == "none");
        CHECK(fixture.field_string(probe, "Queued") == "InvalidOperationException");
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F631: Entity component and script calls report failure by exception [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), ENTITY_FAILURE_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        SUBCASE("dead entity: the mutators and GetComponent throw EntityNotAliveException") {
            CHECK(fixture.field_string(probe, "AddDead") == "EntityNotAliveException");
            CHECK(fixture.field_string(probe, "SetDead") == "EntityNotAliveException");
            CHECK(fixture.field_string(probe, "GetDead") == "EntityNotAliveException");
            CHECK(fixture.field_string(probe, "AddScriptDead") == "EntityNotAliveException");
        }
        SUBCASE("dead entity: the facade Data getter and setter throw like the facade's other members") {
            CHECK(fixture.field_string(probe, "DataGetDead") == "EntityNotAliveException");
            CHECK(fixture.field_string(probe, "DataSetDead") == "EntityNotAliveException");
        }
        SUBCASE("dead entity: the message names the entry and the entity") {
            const std::string message = fixture.field_string(probe, "DeadMessage");
            CHECK(message.starts_with("component_set: entity "));
            CHECK(message.ends_with(" is not alive"));
        }
        SUBCASE("dead entity: RemoveComponent and Destroy answer false instead") {
            CHECK(fixture.field_i64(probe, "RemoveDead") == 0);
            CHECK(fixture.field_i64(probe, "DestroyDead") == 0);
        }
        SUBCASE("a present component: AddComponent throws InvalidOperationException") {
            CHECK(fixture.field_string(probe, "AddFirst") == "none");
            CHECK(fixture.field_string(probe, "AddPresent") == "InvalidOperationException");
            const std::string message = fixture.field_string(probe, "PresentMessage");
            CHECK(message.starts_with("component_add: entity "));
            CHECK(message.ends_with(" already has Layer"));
        }
        SUBCASE("a missing component: SetComponent and GetComponent throw InvalidOperationException") {
            CHECK(fixture.field_string(probe, "SetPresent") == "none");
            CHECK(fixture.field_string(probe, "SetMissing") == "InvalidOperationException");
            CHECK(fixture.field_string(probe, "GetMissing") == "InvalidOperationException");
            // The message pins that the throw is Entity's own, not ComponentType's for an unregistered type.
            const std::string message = fixture.field_string(probe, "MissingMessage");
            CHECK(message.starts_with("component_set: entity "));
            CHECK(message.ends_with(" has no AudioListenerData"));
        }
        SUBCASE("the ScriptBehaviour wrappers and the facade Data setter report the failure") {
            CHECK(fixture.field_string(probe, "WrapperAddPresent") == "InvalidOperationException");
            CHECK(fixture.field_string(probe, "WrapperSetMissing") == "InvalidOperationException");
            CHECK(fixture.field_string(probe, "DataSetMissing") == "InvalidOperationException");
        }
        SUBCASE("RemoveComponent and Destroy answer whether there was something to do") {
            CHECK(fixture.field_i64(probe, "RemovePresent") == 1);
            CHECK(fixture.field_i64(probe, "RemoveMissing") == 0);
            CHECK(fixture.field_i64(probe, "DestroyAlive") == 1);
        }
        SUBCASE("AddScript past MAX_SCRIPTS_PER_ENTITY") {
            static_assert(scripting::MAX_SCRIPTS_PER_ENTITY == 8, "EntityFailureProbe adds exactly this many");
            CHECK(fixture.field_string(probe, "ScriptsUpToMax") == "none");
            CHECK(fixture.field_string(probe, "ScriptPastMax") == "InvalidOperationException");
            CHECK(logs.contains(core::log_level::WARN, "already carries 8 scripts"));
        }
        SUBCASE("inside a query scope an add to a live entity is deferred and the flush applies it like a set") {
            // The call cannot see that the entity already has a Layer; command_buffer::add then overwrites it.
            CHECK(fixture.field_string(probe, "ScopeAddPresent") == "none");
            CHECK(fixture.field_i64(probe, "ScopeLayerAfter") == 6);
            CHECK(fixture.runtime().open_query_scope_count() == 0);
        }
        SUBCASE("inside a query scope an entity Create reserved takes the add and has the component once it closes") {
            CHECK(fixture.field_string(probe, "ScopeAddReserved") == "none");
            CHECK(fixture.field_i64(probe, "ScopeReservedAlive") == 1);
            CHECK(fixture.field_i64(probe, "ScopeReservedLayer") == 7);
        }
        SUBCASE("inside a query scope an entity Create reserved takes scripts up to the maximum, then refuses one") {
            // The refusal is InvalidOperationException, not EntityNotAliveException: the entity exists at the flush
            // and refused (script_add's status says which), although IsAlive answers false for it in the scope.
            CHECK(fixture.field_string(probe, "ScopeReservedScripts") == "none");
            CHECK(fixture.field_string(probe, "ScopeReservedPastMax") == "InvalidOperationException");
            const i64 packed = fixture.field_i64(probe, "ScopeReservedId");
            const ecs::entity reserved = ecs::entity::from_u64(static_cast<u64>(packed));
            CHECK(fixture.runtime().scripts_of(reserved).size() == scripting::MAX_SCRIPTS_PER_ENTITY);
        }
        SUBCASE("inside a query scope the Name, Tag, Layer and Enabled setters record on an entity Create reserved") {
            CHECK(fixture.field_string(probe, "ScopeReservedSetters") == "none");
            CHECK(fixture.field_string(probe, "ScopeSpawnedTagInside").empty());
            CHECK(fixture.field_i64(probe, "ScopeSpawnedLayerInside") == -1);
            CHECK(fixture.field_string(probe, "ScopeSpawnedName") == "scope_spawned");
            CHECK(fixture.field_string(probe, "ScopeSpawnedTag") == "scope_tag");
            CHECK(fixture.field_i64(probe, "ScopeSpawnedLayer") == 9);
            CHECK(fixture.field_i64(probe, "ScopeSpawnedEnabled") == 0);
        }
        SUBCASE("inside a query scope a first AddScript is deferred to the scope's end, a further one joins the set") {
            // The first script needs the script component: add_script records it in the deferred commands and the
            // scope's flush adds it (code sweep F069), so the managed caller sees no exception and no WARN.
            CHECK(fixture.field_string(probe, "ScopeAddScriptFresh") == "none");
            CHECK(fixture.field_string(probe, "ScopeAddScriptHolder") == "none");
        }
        // The two WARNs are the refused AddScripts' (past the maximum on a live and on a reserved entity).
        CHECK(logs.count(core::log_level::WARN) == 2);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "bindings_managed - Entity.Name sets, clears and keeps SetName as a forward [dotnet]" * doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        reset_call_counters();
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), ENTITY_NAME_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_string(probe, "AfterSet") == "renamed");
        CHECK(fixture.field_i64(probe, "FoundByNewName") == 1);
        CHECK(fixture.field_string(probe, "AfterForward") == "forwarded");
        CHECK(fixture.field_i64(probe, "ClearedByEmpty") == 1);
        CHECK(fixture.field_i64(probe, "ClearedByNull") == 1);
        CHECK(fixture.field_string(probe, "DeadSetter") == "EntityNotAliveException");
        CHECK(fixture.field_string(probe, "DeadGetter").empty());           // a getter never throws for it
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::entity_set_name) >= 5);
#endif
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - code sweep OWN-TAG: Entity.Tag reads and writes the text, TagId keeps the hash [dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        reset_call_counters();
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), ENTITY_TAG_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        SUBCASE("an untagged live entity reads \"\" and StringId.Null") {
            CHECK(fixture.field_string(probe, "Untagged").empty());
            CHECK(fixture.field_i64(probe, "UntaggedIdNull") == 1);
        }
        SUBCASE("the setter tags the entity and the getter returns the text, also past the stack scratch") {
            CHECK(fixture.field_string(probe, "AfterSet") == "Enemy");
            CHECK(fixture.field_i64(probe, "IdMatchesText") == 1);
            CHECK(fixture.field_i64(probe, "HasTagAfterSet") == 1);
            CHECK(fixture.field_i64(probe, "FoundByTag") == 1);
            CHECK(fixture.field_i64(probe, "LongRoundTrip") == 1);
        }
        SUBCASE("SetTag stays as a forward to the setter") {
            CHECK(fixture.field_string(probe, "AfterForward") == "forwarded");
        }
        SUBCASE("\"\" and null remove the tag") {
            CHECK(fixture.field_i64(probe, "ClearedByEmpty") == 1);
            CHECK(fixture.field_i64(probe, "ClearedByNull") == 1);
        }
        SUBCASE("a StringId.Of value written into the Tag component reads \"\" while TagId keeps it") {
            CHECK(fixture.field_string(probe, "Unspelled").empty());
            CHECK(fixture.field_i64(probe, "UnspelledIdKept") == 1);
        }
        SUBCASE("a dead entity: the setter and the forward throw, the getters answer \"\" and StringId.Null") {
            CHECK(fixture.field_string(probe, "DeadSetter") == "EntityNotAliveException");
            CHECK(fixture.field_string(probe, "DeadForward") == "EntityNotAliveException");
            CHECK(fixture.field_string(probe, "DeadGetter").empty());
            CHECK(fixture.field_i64(probe, "DeadIdNull") == 1);
        }
#if !CONJURE_DISTRIBUTION
        CHECK(call_count(native_function_id::entity_get_tag_text) >= 8);
        CHECK(call_count(native_function_id::entity_set_tag) >= 7);
#endif
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - code sweep OWN-P2 the component facades take writes on an entity a query scope reserved "
      "[dotnet]" *
      doctest::timeout(120)
    ) {
        // Owner ruling 2026-11-24: an entity accepts work as soon as it has an id. The Transform and AudioSource
        // writes on an entity Entity.Create reserved never throw; they are made in call order once the scope closed,
        // after the flush that created the entity, while the reads still throw as for a dead entity.
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        reset_call_counters();
        ecs::world &world = *fixture.app().context().world;
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), RESERVED_FACADE_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        SUBCASE("inside the scope the writes are kept and the reads throw") {
            CHECK(fixture.field_string(probe, "InsideWrites") == "none");
            CHECK(fixture.field_string(probe, "InsidePositionRead") == "EntityNotAliveException");
            CHECK(fixture.field_string(probe, "InsideVolumeRead") == "EntityNotAliveException");
            CHECK(fixture.field_i64(probe, "InsidePlaying") == 0);
        }
        SUBCASE("once the scope closed the writes were made in call order on the created entity") {
            CHECK(fixture.field_f64(probe, "PositionX") == doctest::Approx(11.0));     // Position, then Translate
            CHECK(fixture.field_f64(probe, "PositionY") == doctest::Approx(2.0));
            CHECK(fixture.field_f64(probe, "ScaleX") == doctest::Approx(2.0));
            CHECK(fixture.field_f64(probe, "Volume") == doctest::Approx(0.5));
            const ecs::entity spawned = ecs::entity::from_u64(static_cast<u64>(fixture.field_i64(probe, "SpawnedId")));
            REQUIRE(world.is_alive(spawned));
            const scene::local_transform *local = std::as_const(world).get<scene::local_transform>(spawned);
            REQUIRE(local != nullptr);
            CHECK(local->position.x == doctest::Approx(11.0f));
            CHECK(local->scale.y == doctest::Approx(2.0f));
            const audio::audio_source *source = std::as_const(world).get<audio::audio_source>(spawned);
            REQUIRE(source != nullptr);
            CHECK(source->volume == doctest::Approx(0.5f));
#if !CONJURE_DISTRIBUTION
            CHECK(call_count(native_function_id::audio_play) == 1);                    // the doomed Play was dropped
#endif
        }
        SUBCASE("a Destroy recorded in the scope drops the writes kept for the entity") {
            CHECK(fixture.field_string(probe, "DoomedWrites") == "none");
            const ecs::entity doomed = ecs::entity::from_u64(static_cast<u64>(fixture.field_i64(probe, "DoomedId")));
            CHECK_FALSE(world.is_alive(doomed));
        }
        SUBCASE("a scope left open: the next managed call makes the write once native force-closed it") {
            const ecs::entity leaked = ecs::entity::from_u64(static_cast<u64>(fixture.field_i64(probe, "LeakedId")));
            REQUIRE(world.is_alive(leaked));
            const scene::local_transform *local = std::as_const(world).get<scene::local_transform>(leaked);
            REQUIRE(local != nullptr);
            CHECK(local->position.x == doctest::Approx(7.0f));
            CHECK(logs.contains(core::log_level::WARN, "force-closed"));
        }
        CHECK(logs.count(core::log_level::WARN) == 1);           // the leaked scope's force-close
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - code sweep OWN-P2 Destroy on a prefab root instantiated in the same query scope cancels it "
      "[dotnet]" *
      doctest::timeout(120)
    ) {
        // Owner ruling 2026-11-24: the destroy is recorded in call order and the flush cancels the instantiation, so
        // neither the root nor the prefab's child is ever created.
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        scene::scene &active = fixture.app().context().scenes->active();
        const ecs::entity source = fixture.create("lamp_root");
        const core::result<ecs::entity> child = active.create_entity(core::string_id("lamp_child"), source);
        CONJURE_REQUIRE_OK(child);
        const core::result<scene::prefab_document> document = scene::prefab::build_document(active, source, "lamp");
        CONJURE_REQUIRE_OK(document);
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::write_prefab(document.value(), out));
        const std::string text = out.finish();
        const assets::asset_id lamp = test_uuid(5);
        assets::cooked_blob_header header = {};
        header.type = assets::asset_type_traits<scene::prefab_asset>::id();
        header.typeVersion = 1;
        header.importerVersion = 1;
        header.id = lamp;
        std::unique_ptr<assets::memory_asset_source> owned = std::make_unique<assets::memory_asset_source>();
        const std::span<const std::byte> bytes = std::as_bytes(std::span<const char>(text.data(), text.size()));
        owned->add(
          assets::make_cooked_blob(header, {}, std::vector<std::byte>(bytes.begin(), bytes.end())),
          LAMP_PREFAB_PATH
        );
        fixture.app().context().assets->add_source(std::move(owned));
        const core::result<assets::asset_handle> loaded = fixture.app().context().assets->load_blocking(lamp);
        CONJURE_REQUIRE_OK(loaded);
        fixture.app().context().assets->pin(lamp, true);
        CONJURE_REQUIRE_OK(active.destroy_now(source));

        ecs::world &world = *fixture.app().context().world;
        const ecs::entity holder = fixture.create("probe");
        const u32 entitiesBefore = world.entity_count();
        const scripting::script_entry_id probe = fixture.attach(holder, RESERVED_PREFAB_DESTROY_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        CHECK(fixture.field_i64(probe, "AliveInside") == 0);
        CHECK(fixture.field_i64(probe, "DestroyResult") == 1);
        CHECK(fixture.field_i64(probe, "AliveAfter") == 0);
        const ecs::entity root = ecs::entity::from_u64(static_cast<u64>(fixture.field_i64(probe, "RootId")));
        CHECK_FALSE(root.is_null());
        CHECK_FALSE(world.is_alive(root));
        CHECK(world.entity_count() == entitiesBefore);
        CONJURE_CHECK_OK(active.validate());
        CHECK(logs.count(core::log_level::ERR) == 0);
        fixture.app().context().assets->pin(lamp, false);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F631: Transform world axes follow the parent chain while Forward stays local "
      "[dotnet]" *
      doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        managed_fixture fixture = {};
        const scripting::script_entry_id probe = fixture.attach(fixture.create("probe"), WORLD_AXIS_PROBE);
        CHECK(fixture.field_string(probe, "Errors").empty());
        SUBCASE("a child at identity under a parent turned 90 degrees about +Y and scaled by 2") {
            CHECK(fixture.field_string(probe, "Forward") == "0,0,-1000");        // parent space
            CHECK(fixture.field_string(probe, "WorldForward") == "-1000,0,0");   // unit length despite the scale
            CHECK(fixture.field_string(probe, "WorldRight") == "0,0,-1000");
            CHECK(fixture.field_string(probe, "WorldUp") == "0,1000,0");
        }
        SUBCASE("a negative scale mirrors the axis, a zero scale collapses it to zero") {
            CHECK(fixture.field_string(probe, "MirroredForward") == "1000,0,0");
            CHECK(fixture.field_string(probe, "CollapsedForward") == "0,0,0");
            CHECK(fixture.field_string(probe, "CollapsedRight") == "0,0,-1000");
        }
        SUBCASE("a tiny but nonzero scale still gives a unit axis") {
            CHECK(fixture.field_string(probe, "TinyForward") == "-1000,0,0");
            CHECK(fixture.field_string(probe, "FaintForward") == "-1000,0,0");
        }
        SUBCASE("after LookAt the world axis points at the target, the local one does not") {
            CHECK(fixture.field_string(probe, "LookAtWorldForward") == "600,0,800");
            CHECK(fixture.field_string(probe, "LookAtForward") == "-800,0,600");
        }
        SUBCASE("a dead entity throws") {
            CHECK(fixture.field_string(probe, "DeadAxis") == "EntityNotAliveException");
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
}
