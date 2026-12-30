#pragma once

#include "conjure/scripting/native_api_hash.h"

#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>

// The C ABI shared with Conjure.Managed (docs/design/03_scripting.md 2.1, 15_bindings.md 2.4).
//
// Everything in this header is standard-layout and blittable: fixed-width integers, floats, pointers and
// the records below, which C# mirrors field for field with StructLayout.Sequential. The records use
// snake_case fields, the documented C-ABI exception to the camelCase rule (R31). conjure_native_api is
// the X-macro expansion of native_api.inl: native fills it (this module the core entries, bindings the
// rest), managed validates size, version and layout hash before calling anything.
//
// CONJURE_NATIVE_API_HASH covers the entries of native_api.inl and, after them, every conjure_* struct and
// enumeration below as text: the declaration, each member in order (padding members included), the header
// members of conjure_native_api and the members of conjure_managed_api (sweep F445). Reordering, renaming,
// retyping, adding or removing a member, or changing an enumeration, therefore changes the hash, and a
// Conjure.Managed.dll built before the change fails the handshake with ABI_MISMATCH; regenerate with
// tools/generate_native_api.py. Default member initialisers are no part of the hash. The generator reads
// one member declaration per ';' (one enumerator per ','), with no nested definition and no conjure_* union.
// The hash does not read the hand-written C# mirrors (Interop/Records.cs, Interop/ManagedApi.cs): a record
// mirror that drifts within one build is caught only by the handshake's size check (RecordSizes) and the
// field offset test of tests/bindings (sweep F670), and a drifted ManagedApi.cs only by the managed table size
// check of validate_managed_api (a same-size reorder or retype is not caught).

// Version 2: the layout hash also covers the records and the managed table (sweep F445).
// Version 3 (wave 3, GAP-CSHARP): query_begin takes an exclusion list, the overlap entries take query flags and an
// ignored entity, the query records carry flags and the hit record is_trigger, the frame block carries the game
// screen, the stats block the managed-memory figures, and the managed table gains sample_memory and set_active.
// Version 4 (sweep F610): query_begin_access, between query_begin and query_end, opens a scope that reads the
// columns its write mask leaves clear without stamping them as changed; query_end and every bindings entry move one
// slot down.
// Version 5 (docs/design/19_ui_system.md 4.6, 4.2): time_set_scale, in a time group appended last, and the frame
// block's ui_capture byte and unscaled_delta_time, placed in its tail padding (the block stays 512 bytes).
// Version 6 (docs/design/19_ui_system.md 8.5): the game UI's events reach managed code through dispatch_ui_events, the
// managed table's 13th function, one conjure_ui_event_record per delivery; the frame block's pending_time_scale, in its
// tail padding (the block stays 512 bytes), is the scale the next frame runs at; the ui group, appended last, holds
// the game UI's instances, values, subscriptions and ShowScreen (8.4).
// Version 7 (#236): remove transform_set_parent, asset_state_of and asset_type_of. The 21 core slots and the
// order of the remaining entries stay the same. The ui group starts three slots earlier.
// Within version 7 (#446), game_event becomes the managed table's 14th function.
// Version 8 (#427): four switch entries before query_begin. The 146 bindings slots move four places and
// query_begin_access takes flags before its output. Rebuild the managed mirror with the host.
// Version 9 (#448): append the collider entity to each hit and an optional parallel part buffer
// to both overlap entries. No slots move. Rebuild both sides for the new 56-byte hit stride.
#define CONJURE_NATIVE_API_VERSION 9

// The X-macro table. It is expanded once per translation unit (the struct below); the descriptor table
// of native_entry_descriptors() comes from CONJURE_NATIVE_API_FOR_EACH_ENTRY in the generated
// native_api_hash.h, which the generator derives from the same file.
#define CONJURE_NATIVE_API_TABLE "conjure/scripting/native_api.inl"

/*===========================================================================*/
/*===========================================================================*/
// Math and identity records

struct conjure_vec2 {
    float x;
    float y;
};

struct conjure_vec3 {
    float x;
    float y;
    float z;
};

struct conjure_vec4 {
    float x;
    float y;
    float z;
    float w;
};

/// <summary>
/// A quaternion in explicit x, y, z, w storage order (converted from math::quat by name, D15/R58).
/// </summary>
struct conjure_quat_xyzw {
    float x;
    float y;
    float z;
    float w;
};

/// <summary>
/// Column-major 4x4 matrix.
/// </summary>
struct conjure_mat4 {
    float m[16];
};

struct conjure_transform {
    conjure_vec3 position;
    conjure_quat_xyzw rotation;
    conjure_vec3 scale;
};

struct conjure_uuid {
    uint64_t high;
    uint64_t low;
};

/*===========================================================================*/
/*===========================================================================*/
// Per-frame shared memory (D4)

struct conjure_gamepad_state {
    uint32_t buttons_down;
    uint32_t buttons_pressed;
    uint32_t buttons_released;
    float axes[6];
    uint8_t connected;
};

struct conjure_input_block {
    uint64_t keys_down[8];
    uint64_t keys_pressed[8];
    uint64_t keys_released[8];
    float mouse_x;
    float mouse_y;
    float mouse_dx;
    float mouse_dy;
    float scroll_x;
    float scroll_y;
    uint32_t mouse_buttons_down;
    uint32_t mouse_buttons_pressed;
    uint32_t mouse_buttons_released;
    conjure_gamepad_state gamepads[4];
};

/// <summary>
/// Written once per frame by the engine before FRAME_BEGIN and read directly by Time, Input and Screen in C#.
/// The screen fields are application::current_game_screen() (conjure/engine/game_screen.h): the picture in pixels
/// (0 x 0 while minimised or without a window), the framebuffer / logical ratio, the OS UI scale of the window's
/// monitor, and window_state, a set of the FRAME_WINDOW_* bits of conjure::scripting. ui_capture is the set of
/// FRAME_UI_CAPTURES_* bits the game UI holds this frame (engine::application::ui_capture); unscaled_delta_time is
/// the frame delta before the time scale (engine_time::unscaledDeltaTime), which moves while the time scale is 0.
/// pending_time_scale is the scale the next frame runs at: time_scale when the frame starts, then the scale a request
/// made since (time_set_scale, the editor's Play and Stop) asked for, so a script reads its own write and a script
/// created after a Play or Stop in the same frame reads the scale its session starts at. reserved is written as 0.
/// </summary>
struct alignas(64) conjure_frame_block {
    double time_seconds;
    double unscaled_time_seconds;
    float delta_time;
    float fixed_delta_time;
    float time_scale;
    uint64_t frame_index;
    uint32_t fixed_step_index;
    uint8_t current_phase;
    uint8_t in_play_mode;
    conjure_input_block input;
    uint32_t screen_width;
    uint32_t screen_height;
    float content_scale_x;
    float content_scale_y;
    float ui_scale;
    uint8_t window_state;
    uint8_t ui_capture;
    uint8_t reserved[2];        // aligns unscaled_delta_time to 464 explicitly, so the layout hash lists it
    float unscaled_delta_time;
    float pending_time_scale;
    uint8_t padding[40];        // explicit tail padding: 472 content bytes rounded to the 64-byte alignment
};

/*===========================================================================*/
/*===========================================================================*/
// Script records

/// <summary>
/// One instance to create; filled by native, out_slot written by managed.
/// </summary>
struct conjure_create_request {
    uint64_t entity;
    uint64_t class_hash;
    const uint8_t *fields;
    int32_t fields_size;
    uint8_t flags;
    int32_t out_slot;
};

struct conjure_collision_record {
    int32_t slot;
    uint64_t other;
    conjure_vec3 point;
    conjure_vec3 normal;
    float impulse;
    uint8_t kind;
    uint64_t step_end;
};

/// <summary>
/// One delivery of a game UI event to one managed subscription (docs/design/19_ui_system.md 8.5), filled by native
/// for conjure_managed_api::dispatch_ui_events. instance is the UI instance handle, context the UI context, member the
/// event's member index in the instance's contract, subscription and subscription_generation the managed slot and
/// generation the subscription was made with (ui_subscribe's arguments; managed owns the slot table). The event's
/// payload is the payload_size bytes at payload_offset of the call's payload blob, which every delivery of one
/// occurrence shares (0 and 0 for an event without a payload). call_id is 0 unless the event completes a call; player
/// is the player index; method is the conjure_ui_change_method the event came about by. status is a
/// conjure_ui_event_status: native writes PENDING for a delivery, which managed replaces with what happened, and
/// RELEASED for a subscription whose target instance is gone, which managed frees without calling its handler. reserved
/// is written as 0.
/// </summary>
struct conjure_ui_event_record {
    uint64_t instance;
    uint32_t context;
    uint32_t member;
    uint32_t subscription;
    uint32_t subscription_generation;
    uint32_t payload_offset;
    uint32_t payload_size;
    uint32_t call_id;
    uint8_t player;
    uint8_t method;
    uint8_t status;
    uint8_t reserved[9];        // explicit tail padding: 39 content bytes rounded to the 8-byte alignment
};

struct conjure_script_class_desc {
    uint64_t hash;
    const char *full_name;
    int32_t name_length;
    uint16_t callback_mask;
    uint16_t field_count;
};

/// <summary>
/// One serialised field of a script class. meta_json is {"tooltip","min","max","enumNames","enumValues",
/// "enumFlags","assetType","hidden","layerMask"}, each key present only when it applies: enumValues runs parallel to
/// enumNames with the int32 the ENUM payload carries for each name, enumFlags is true for a [Flags] enum, and
/// assetType is the registered asset type name of the AssetRef tag ("conjure.audio.clip"), absent for an
/// untyped reference. default_json is the canonical JSON of the default value.
/// </summary>
struct conjure_script_field_desc {
    uint64_t hash;
    const char *name;
    int32_t name_length;
    uint8_t kind;
    uint8_t element_kind;
    const char *default_json;
    int32_t default_length;
    const char *meta_json;
    int32_t meta_length;
};

/// <summary>
/// An [EcsComponent] struct: schema_json lists {"fields":[{"name","type","offset"}]} with core::reflect
/// type names.
/// </summary>
struct conjure_managed_component_desc {
    uint64_t name_hash;
    const char *full_name;
    int32_t name_length;
    uint32_t size;
    uint32_t alignment;
    uint64_t layout_hash;
    const char *schema_json;
    int32_t schema_length;
};

/// <summary>
/// Columns of one chunk inside a DOD query scope, valid until query_end.
/// </summary>
struct conjure_chunk_view {
    const uint64_t *entities;
    void *columns[8];
    int32_t count;
};

struct conjure_query_scope {
    uint32_t scope_id;
    int32_t chunk_count;
    const conjure_chunk_view *chunks;
};

/*===========================================================================*/
/*===========================================================================*/
// Bindings records (R26; 15_bindings.md 2.4)

/// <summary>
/// A ray query; flags is a set of conjure_query_flags, and a bit outside it is refused with INVALID_ARGUMENT.
/// </summary>
struct conjure_ray_query {
    conjure_vec3 origin;
    conjure_vec3 direction;
    float max_distance;
    uint32_t layer_mask;
    uint64_t ignore_entity;
    uint32_t flags;
    uint32_t pad;
};

struct conjure_shape_query {
    conjure_ray_query ray;
    uint8_t shape;
    uint8_t pad[3];
    conjure_vec3 half_extents;
    float radius;
    conjure_quat_xyzw rotation;
    uint32_t pad_tail;
};

/// <summary>
/// One query hit. The entity owns the body and part owns the collider, possibly the same object.
/// is_trigger is 1 for a trigger volume (hit only with INCLUDE_TRIGGERS).
/// </summary>
struct conjure_raycast_hit {
    uint64_t entity;
    conjure_vec3 point;
    conjure_vec3 normal;
    float distance;
    int32_t layer;
    uint8_t is_trigger;
    uint8_t pad[7];
    uint64_t part;
};

struct conjure_asset_info {
    uint8_t state;
    uint8_t pad[3];
    uint32_t version;
    uint64_t type_id;
};

struct conjure_module_record {
    uint32_t version_major;
    uint32_t version_minor;
    uint32_t version_patch;
    uint8_t state;
    uint8_t kind;
    uint8_t pad[2];
    uint32_t feature_flags;
};

/// <summary>
/// The last committed engine::frame_sample. The managed_* fields are its managed-heap figures (the main thread's
/// allocations, the heap size and the collections of that frame), 0 in a frame without a ready script host.
/// </summary>
struct conjure_frame_stats_block {
    float frame_ms;
    float phase_ms[10];
    float submit_ms;
    uint32_t fixed_steps;
    uint32_t jobs_executed;
    uint64_t frame_memory_high_water;
    uint64_t managed_allocated_bytes;
    uint64_t managed_heap_bytes;
    uint32_t managed_collections;
    uint32_t managed_full_collections;
};

/// <summary>
/// One component of an entity_spawn request: type_id is the id component_lookup_type or
/// component_register_managed returned, stride the bytes between two entities' values (0: 'data' is one value
/// for every entity) and data the values (nullptr: the registered default value). A stride below the component
/// size and a value of a component that is not blittable are refused; a tag ignores data and stride.
/// </summary>
struct conjure_spawn_component {
    uint32_t type_id;
    uint32_t stride;
    const void *data;
};

/// <summary>
/// An entity_spawn request: 'count' entities (1..65536) holding the 'component_count' components (0..8) each.
/// parent (0: scene roots) needs SCENE_ENTITIES: a non-zero parent without it is refused with INVALID_ARGUMENT,
/// and a parent that is not alive with ENTITY_NOT_ALIVE. flags is a set of conjure_spawn_flags; an unknown bit is
/// refused.
/// </summary>
struct conjure_spawn_desc {
    const conjure_spawn_component *components;
    int32_t component_count;
    int32_t count;
    uint64_t parent;
    uint32_t flags;
    uint32_t pad;
};

/// <summary>
/// What conjure_managed_api::sample_memory reports: thread_allocated_bytes is
/// GC.GetAllocatedBytesForCurrentThread() on the calling (main) thread, heap_bytes GC.GetTotalMemory(false), and
/// the collections GC.CollectionCount(0) and GC.CollectionCount(2). Everything but heap_bytes is cumulative over
/// the life of the managed runtime.
/// </summary>
struct conjure_managed_memory {
    uint64_t thread_allocated_bytes;
    uint64_t heap_bytes;
    uint32_t gen0_collections;
    uint32_t gen2_collections;
};

/// <summary>
/// The anti-aliasing of every view the renderer draws, as rendering_get_anti_aliasing reports it and
/// rendering_set_anti_aliasing takes it (renderer::anti_aliasing_settings, whose layout it shares: 12 bytes, post at
/// 4, fxaa_subpixel at 8). msaa_sample_count is 1 (off), 2, 4 or 8; post is 0 (none) or 1 (FXAA); fxaa_subpixel is
/// in [0, 1], 0 sharpest and 1 softest. The two filters are independent: either, both or neither can be on. pad is
/// written as 0 and ignored when read.
/// </summary>
struct conjure_anti_aliasing {
    uint32_t msaa_sample_count;
    uint8_t post;
    uint8_t pad[3];
    float fxaa_subpixel;
};

/// <summary>
/// conjure_ray_query::flags and the flags of the overlap entries, as bits: NONE (0) skips trigger volumes and
/// hits static bodies; INCLUDE_TRIGGERS (1) also hits trigger volumes, EXCLUDE_STATIC (2) skips static bodies.
/// The values are ABI, pinned by the static_asserts of the layout pins below; a new bit is appended with an
/// explicit value of its own.
/// </summary>
enum class conjure_query_flags : uint32_t {
    NONE = 0,
    INCLUDE_TRIGGERS = 1 << 0,
    EXCLUDE_STATIC = 1 << 1
};
CONJURE_ENUM_FLAGS(conjure_query_flags);

/// <summary>
/// conjure_spawn_desc::flags, as bits: NONE (0) makes bare entities, as entity_create does; SCENE_ENTITIES (1)
/// makes scene entities under conjure_spawn_desc::parent, as entity_create_many does. The values are ABI,
/// pinned by the static_asserts of the layout pins below; a new bit is appended with an explicit value of its own.
/// </summary>
enum class conjure_spawn_flags : uint32_t {
    NONE = 0,
    SCENE_ENTITIES = 1 << 0
};
CONJURE_ENUM_FLAGS(conjure_spawn_flags);

enum class conjure_force_mode : uint8_t {
    FORCE,
    IMPULSE,
    VELOCITY_CHANGE,
    ACCELERATION
};

enum class conjure_cast_shape : uint8_t {
    SPHERE,
    BOX,
    CAPSULE
};

enum class conjure_cursor_mode : uint8_t {
    NORMAL,
    HIDDEN,
    DISABLED,
    CAPTURED
};

enum class conjure_button_action : uint8_t {
    RELEASE,
    PRESS,
    REPEAT
};

enum class conjure_asset_load_priority : uint8_t {
    LOW,
    NORMAL,
    HIGH
};

/// <summary>
/// conjure_ui_event_record::status. PENDING (written by native) is a delivery managed has not handled; managed writes
/// DELIVERED (the handler returned), FAULTED (it threw), DISABLED (the subscription is off: its handler threw for the
/// third time in a row, in this delivery or an earlier one, and runs no more) or TARGET_GONE (the subscription was
/// disposed, or the slot's generation differs, so no handler ran). RELEASED (written by native) asks managed to free
/// the subscription of an instance that is gone; it stays RELEASED. The values are ABI; a new one is appended.
/// </summary>
enum class conjure_ui_event_status : uint8_t {
    PENDING,
    DELIVERED,
    FAULTED,
    DISABLED,
    TARGET_GONE,
    RELEASED
};

/// <summary>
/// conjure_ui_event_record::method: how the event came about (docs/design/19_ui_system.md 7.3). DIRECT is a player's
/// input, SCRIPT a Game script's write or call, INDIRECT the UI itself reacting to a change elsewhere, TOOL the editor
/// or the protocol, RESET a profile reset to a document default. The values are ABI and equal ui::change_method's.
/// </summary>
enum class conjure_ui_change_method : uint8_t {
    DIRECT,
    SCRIPT,
    INDIRECT,
    TOOL,
    RESET
};

/*===========================================================================*/
/*===========================================================================*/
// The two tables

/// <summary>
/// Functions native provides to managed. Every entry defaults to nullptr; the handshake validates the
/// header, and managed throws NotSupportedException for an entry nobody filled (D11).
/// </summary>
struct conjure_native_api {
    uint32_t size = 0;
    uint32_t version = CONJURE_NATIVE_API_VERSION;
    uint64_t layout_hash = CONJURE_NATIVE_API_HASH;
    const conjure_frame_block *frame = nullptr;

#define CONJURE_NATIVE_FN(group, name, ret, args) ret (*group##_##name) args = nullptr;
#include CONJURE_NATIVE_API_TABLE
#undef CONJURE_NATIVE_FN
};

/// <summary>
/// Functions managed provides to native, filled by Conjure.Interop.NativeBridge.Initialize. sample_memory fills
/// a conjure_managed_memory and returns 0 (a negative status when it cannot). set_active(slots, count, active)
/// tells the instances in 'slots' that their entity became active (1) or inactive (0) and returns how many of
/// them changed state (running OnDisable or OnEnable); a free slot is skipped. script_runtime calls it at the
/// points where an activity change takes effect (script_runtime::set_activity_tags). dispatch_ui_events(records,
/// count, payload, payloadSize) runs the handlers of one frame's game UI events in record order, writes each record's
/// status and returns how many handlers returned (DELIVERED), a negative status when it cannot run; 'payload' is the
/// blob every record's payload_offset points into (null when payloadSize is 0). script_runtime::dispatch_ui_events
/// calls it once per frame, from scripting.ui_dispatch. game_event receives a script_game_event even when the
/// world has no scripts and returns zero on success.
/// </summary>
struct conjure_managed_api {
    uint32_t size = 0;
    uint32_t version = 0;
    uint64_t layout_hash = 0;
    int32_t (*load_game_assembly)(const char *utf8Path, int32_t length) = nullptr;
    int32_t (*unload_game_assembly)(void) = nullptr;
    int32_t (*create_instances)(conjure_create_request *requests, int32_t count) = nullptr;
    int32_t (*destroy_instances)(const int32_t *slots, int32_t count, int32_t callOnDestroy) = nullptr;
    int32_t (*run_phase)(uint8_t phase, float deltaTime) = nullptr;
    int32_t (*dispatch_collisions)(const conjure_collision_record *records, int32_t count) = nullptr;
    int32_t (*apply_fields)(int32_t slot, const uint8_t *blob, int32_t size) = nullptr;
    int32_t (*collect_fields)(int32_t slot, uint8_t *buffer, int32_t capacity) = nullptr;
    int32_t (*collect_garbage)(void) = nullptr;
    int32_t (*shutdown)(void) = nullptr;
    int32_t (*sample_memory)(conjure_managed_memory *out) = nullptr;
    int32_t (*set_active)(const int32_t *slots, int32_t count, int32_t active) = nullptr;
    int32_t (*dispatch_ui_events)(
      conjure_ui_event_record *records,
      int32_t count,
      const uint8_t *payload,
      int32_t payloadSize
    ) = nullptr;
    int32_t (*game_event)(uint8_t event) = nullptr;
};

/*===========================================================================*/
/*===========================================================================*/
// Layout pins shared with the C# mirrors

static_assert(std::is_standard_layout_v<conjure_native_api>, "conjure_native_api must be standard layout");
static_assert(std::is_standard_layout_v<conjure_managed_api>, "conjure_managed_api must be standard layout");
static_assert(std::is_standard_layout_v<conjure_frame_block>, "conjure_frame_block must be standard layout");
static_assert(sizeof(conjure_vec2) == 8);
static_assert(sizeof(conjure_vec3) == 12);
static_assert(sizeof(conjure_vec4) == 16);
static_assert(sizeof(conjure_quat_xyzw) == 16);
static_assert(sizeof(conjure_mat4) == 64);
static_assert(sizeof(conjure_transform) == 40);
static_assert(sizeof(conjure_uuid) == 16);
static_assert(sizeof(conjure_gamepad_state) == 40);
static_assert(sizeof(conjure_input_block) == 392);
static_assert(sizeof(conjure_frame_block) == 512);
static_assert(alignof(conjure_frame_block) == 64);
static_assert(offsetof(conjure_frame_block, frame_index) == 32);
static_assert(offsetof(conjure_frame_block, input) == 48);
static_assert(offsetof(conjure_frame_block, screen_width) == 440);
static_assert(offsetof(conjure_frame_block, content_scale_x) == 448);
static_assert(offsetof(conjure_frame_block, ui_scale) == 456);
static_assert(offsetof(conjure_frame_block, window_state) == 460);
static_assert(offsetof(conjure_frame_block, ui_capture) == 461);
static_assert(offsetof(conjure_frame_block, unscaled_delta_time) == 464);
static_assert(offsetof(conjure_frame_block, pending_time_scale) == 468);
static_assert(sizeof(conjure_create_request) == 40);
static_assert(sizeof(conjure_collision_record) == 56);
static_assert(offsetof(conjure_collision_record, step_end) == 48);
static_assert(sizeof(conjure_ui_event_record) == 48);
static_assert(alignof(conjure_ui_event_record) == 8);
static_assert(offsetof(conjure_ui_event_record, call_id) == 32);
static_assert(offsetof(conjure_ui_event_record, player) == 36);
static_assert(offsetof(conjure_ui_event_record, status) == 38);
static_assert(sizeof(conjure_ui_event_status) == 1);
static_assert(static_cast<uint8_t>(conjure_ui_event_status::RELEASED) == 5, "UI event statuses are ABI");
static_assert(sizeof(conjure_ui_change_method) == 1);
static_assert(static_cast<uint8_t>(conjure_ui_change_method::RESET) == 4, "UI change methods are ABI");
static_assert(sizeof(conjure_script_class_desc) == 24);
static_assert(sizeof(conjure_script_field_desc) == 56);
static_assert(sizeof(conjure_managed_component_desc) == 56);
static_assert(sizeof(conjure_chunk_view) == 80);
static_assert(sizeof(conjure_query_scope) == 16);
static_assert(sizeof(conjure_ray_query) == 48);
static_assert(offsetof(conjure_ray_query, flags) == 40);
static_assert(sizeof(conjure_shape_query) == 88);
static_assert(offsetof(conjure_shape_query, rotation) == 68);
static_assert(sizeof(conjure_raycast_hit) == 56);
static_assert(offsetof(conjure_raycast_hit, part) == 48);
static_assert(offsetof(conjure_raycast_hit, is_trigger) == 40);
static_assert(sizeof(conjure_asset_info) == 16);
static_assert(sizeof(conjure_module_record) == 20);
static_assert(sizeof(conjure_frame_stats_block) == 88);
static_assert(offsetof(conjure_frame_stats_block, managed_allocated_bytes) == 64);
static_assert(sizeof(conjure_spawn_component) == 16);
static_assert(sizeof(conjure_spawn_desc) == 32);
static_assert(offsetof(conjure_spawn_desc, parent) == 16);
static_assert(sizeof(conjure_managed_memory) == 24);
static_assert(sizeof(conjure_anti_aliasing) == 12);
static_assert(alignof(conjure_anti_aliasing) == 4);
static_assert(offsetof(conjure_anti_aliasing, post) == 4);
static_assert(offsetof(conjure_anti_aliasing, fxaa_subpixel) == 8);
static_assert(sizeof(conjure_query_flags) == 4);
static_assert(static_cast<uint32_t>(conjure_query_flags::INCLUDE_TRIGGERS) == 1, "query flag bits are ABI");
static_assert(static_cast<uint32_t>(conjure_query_flags::EXCLUDE_STATIC) == 2, "query flag bits are ABI");
static_assert(sizeof(conjure_spawn_flags) == 4);
static_assert(static_cast<uint32_t>(conjure_spawn_flags::SCENE_ENTITIES) == 1, "spawn flag bits are ABI");
static_assert(sizeof(conjure_managed_api) == 16 + 14 * sizeof(void *), "the managed table holds 14 functions");
static_assert(offsetof(conjure_native_api, frame) == 16);
static_assert(offsetof(conjure_native_api, log_write) == 24, "the function table starts right after the header");
static_assert(
  sizeof(conjure_native_api) == 24 + CONJURE_NATIVE_API_ENTRY_COUNT * sizeof(void *),
  "native_api_hash.h is stale: run tools/generate_native_api.py"
);

namespace conjure::scripting {

    /// <summary>
    /// Kind of a serialised script field (field_blob payload and inspector schema).
    /// </summary>
    enum class script_field_kind : uint8_t {
        BOOL,
        INT32,
        INT64,
        FLOAT,
        DOUBLE,
        STRING,
        VEC2,
        VEC3,
        VEC4,
        QUAT,
        COLOR,
        ENTITY,
        ASSET,
        ENUM,
        LIST,
        COUNT
    };

    /// <summary>
    /// Game-wide boundaries for the managed SDK, independent of the lifetime of an individual scene or script.
    /// </summary>
    enum class script_game_event : uint8_t {
        BEGIN_PLAY,
        END_FRAME,
        FORCE_SAVE,
        END_PLAY
    };

    /// <summary>
    /// The three callback phases run_phase takes.
    /// </summary>
    enum class script_phase : uint8_t {
        FIXED_UPDATE,
        UPDATE,
        LATE_UPDATE,
        COUNT
    };

    /// <summary>
    /// Bit index of conjure_script_class_desc::callback_mask and index of the fault counters. Later callbacks are
    /// appended, so the older ones keep their bits: RELOAD (OnReload, which runs instead of OnCreate on an
    /// instance a hot reload recreated), then COLLISION_STAY (OnCollisionStay, every fixed step a solid contact
    /// persists), ENABLE and DISABLE (OnEnable and OnDisable, when the entity becomes active or inactive).
    /// TIMER and TRIGGER_STAY use the last two bits of the 16-bit callback mask.
    /// </summary>
    enum class script_callback : uint8_t {
        CREATE,
        START,
        FIXED_UPDATE,
        UPDATE,
        LATE_UPDATE,
        DESTROY,
        COLLISION_ENTER,
        COLLISION_EXIT,
        TRIGGER_ENTER,
        TRIGGER_EXIT,
        RELOAD,
        COLLISION_STAY,
        ENABLE,
        DISABLE,
        TIMER,     // Guard only. After and Every have no virtual method to register.
        TRIGGER_STAY,
        COUNT
    };

    static_assert(static_cast<unsigned>(script_callback::COUNT) <= 16, "callback_mask is 16 bits");

    /// <summary>
    /// conjure_collision_record::kind. COLLISION_STAY (a solid contact that persists through a fixed step) is
    /// appended, so the older kinds keep their values. TRIGGER_STAY follows for continuing overlaps.
    /// </summary>
    enum class collision_kind : uint8_t {
        COLLISION_ENTER,
        COLLISION_EXIT,
        TRIGGER_ENTER,
        TRIGGER_EXIT,
        COLLISION_STAY,
        TRIGGER_STAY,
        COUNT
    };

    /// <summary>
    /// conjure_create_request::flags bit: the entry already ran OnStart (reload, snapshot restore).
    /// </summary>
    inline constexpr uint8_t CREATE_FLAG_ALREADY_STARTED = 1;

    /// <summary>
    /// conjure_create_request::flags bit: the entry's OnCreate already returned in this entity's lifetime, so the
    /// recreated instance runs OnReload instead of OnCreate, after its fields were applied (hot reload, and a
    /// set read from JSON whose entry says "created" while no instance of it runs, such as a snapshot restore).
    /// </summary>
    inline constexpr uint8_t CREATE_FLAG_ALREADY_CREATED = 2;

    /// <summary>
    /// conjure_create_request::flags bit: the entity is inactive (it or an ancestor is disabled: it carries one of
    /// the tags script_runtime::set_activity_tags named) when the instance is created, so the instance starts
    /// inactive: it runs OnCreate (or OnReload) but no OnEnable, joins no phase and waits for its first
    /// activation to run OnEnable and, when it never ran, OnStart. conjure_managed_api::set_active reports later
    /// changes.
    /// </summary>
    inline constexpr uint8_t CREATE_FLAG_INACTIVE = 4;

    /// <summary>
    /// Column slots of a conjure_chunk_view, and the most component ids a query_begin exclusion list holds.
    /// </summary>
    inline constexpr int32_t QUERY_MAX_COMPONENTS = 8;

    /// <summary>
    /// conjure_frame_block::window_state bit: the window has the input focus.
    /// </summary>
    inline constexpr uint8_t FRAME_WINDOW_FOCUSED = 1;

    /// <summary>
    /// conjure_frame_block::window_state bit: the window is minimised (the screen is then 0 x 0).
    /// </summary>
    inline constexpr uint8_t FRAME_WINDOW_MINIMISED = 2;

    /// <summary>
    /// conjure_frame_block::window_state bit: the window is (borderless) fullscreen.
    /// </summary>
    inline constexpr uint8_t FRAME_WINDOW_FULLSCREEN = 4;

    /// <summary>
    /// conjure_frame_block::ui_capture bit: the game UI holds the pointer (engine::ui_capture_flags::POINTER).
    /// </summary>
    inline constexpr uint8_t FRAME_UI_CAPTURES_POINTER = 1;

    /// <summary>
    /// conjure_frame_block::ui_capture bit: the game UI holds the keyboard (engine::ui_capture_flags::KEYBOARD).
    /// </summary>
    inline constexpr uint8_t FRAME_UI_CAPTURES_KEYBOARD = 2;

    /// <summary>
    /// conjure_frame_block::ui_capture bit: the game UI holds the gamepads (engine::ui_capture_flags::GAMEPAD).
    /// </summary>
    inline constexpr uint8_t FRAME_UI_CAPTURES_GAMEPAD = 4;

    /// <summary>
    /// Entries in the table, core and bindings together.
    /// </summary>
    inline constexpr u32 NATIVE_API_ENTRY_COUNT = CONJURE_NATIVE_API_ENTRY_COUNT;

    /// <summary>
    /// Entries this module implements (everything before the bindings marker in native_api.inl).
    /// </summary>
    inline constexpr u32 NATIVE_API_CORE_ENTRY_COUNT = CONJURE_NATIVE_API_CORE_ENTRY_COUNT;

    /// <summary>
    /// The callback_mask bit of a callback.
    /// </summary>
    [[nodiscard]] constexpr uint16_t callback_bit(script_callback callback) noexcept {
        return static_cast<uint16_t>(1u << static_cast<unsigned>(callback));
    }

    /// <summary>
    /// The stable upper-case name of a field kind ("VEC3"); "COUNT" for out-of-range values.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(script_field_kind kind) noexcept;

    /// <summary>
    /// Parses a name produced by to_string(script_field_kind). COUNT when unknown.
    /// </summary>
    [[nodiscard]] CONJURE_API script_field_kind parse_script_field_kind(std::string_view name) noexcept;

    /// <summary>
    /// The upper-case name of a callback ("UPDATE"); "COUNT" for out-of-range values.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(script_callback callback) noexcept;

    /// <summary>
    /// Parses a name produced by to_string(script_callback). COUNT when unknown.
    /// </summary>
    [[nodiscard]] CONJURE_API script_callback parse_script_callback(std::string_view name) noexcept;

    /// <summary>
    /// The upper-case name of a phase ("FIXED_UPDATE"); "COUNT" for out-of-range values.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(script_phase phase) noexcept;

    /// <summary>
    /// One row of the table as text, as the generator normalised it: signature is "<return> <arguments>"
    /// with single spaces and '*' hugging the parameter name.
    /// </summary>
    struct native_entry_descriptor {
        std::string_view group = {};
        std::string_view name = {};
        std::string_view signature = {};
        u32 index = 0;
    };

    /// <summary>
    /// Every entry of native_api.inl in table order; the bindings entries start at
    /// NATIVE_API_CORE_ENTRY_COUNT.
    /// </summary>
    [[nodiscard]] CONJURE_API std::span<const native_entry_descriptor> native_entry_descriptors() noexcept;

    /// <summary>
    /// FNV-1a 64 over "<group>_<name> <signature>\n" per descriptor, then over "<line>\n" per line of
    /// CONJURE_NATIVE_API_FOR_EACH_RECORD_LINE (the conjure_* records, enumerations and table members of this
    /// header): the generator's algorithm run at runtime over the text it generated. It equals
    /// CONJURE_NATIVE_API_HASH, which proves both implementations agree; whether the generated text still
    /// matches this header is checked by tools/generate_native_api.py --check, not here.
    /// </summary>
    [[nodiscard]] CONJURE_API u64 compute_native_api_hash() noexcept;

    /// <summary>
    /// A fresh table: header filled, every entry nullptr, frame pointing at 'frame' (may be null).
    /// </summary>
    [[nodiscard]] CONJURE_API conjure_native_api make_native_api(const conjure_frame_block *frame) noexcept;

    /// <summary>
    /// Checks the header (size, version, hash) and that every core entry is filled. ABI_MISMATCH or
    /// NOT_INITIALISED naming the first missing entry.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> validate_native_api(const conjure_native_api &api);

    /// <summary>
    /// Checks a managed table a host received: size, version, hash and that every function is set.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> validate_managed_api(const conjure_managed_api &api);

    /// <summary>
    /// The function pointer slots of a table as an array of void pointers (index = descriptor index).
    /// </summary>
    [[nodiscard]] CONJURE_API std::span<void *const> native_api_slots(const conjure_native_api &api) noexcept;

    /// <summary>
    /// Mutable form of native_api_slots for fillers that address entries by index.
    /// </summary>
    [[nodiscard]] CONJURE_API std::span<void *> native_api_slots(conjure_native_api &api) noexcept;

    /// <summary>
    /// Index of the entry named "<group>_<name>", or -1.
    /// </summary>
    [[nodiscard]] CONJURE_API i32 find_native_entry(std::string_view fullName) noexcept;
}
