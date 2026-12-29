# 15 - Bindings module design (`conjure::bindings`, wave 4)

Status: **binding** (owner: lead architect). Expands `ARCHITECTURE.md` 4.6 and resolutions R4-R6, R26-R29,
R36 into an implementable design for module `conjure_bindings`. Headers in `engine/include/conjure/bindings/`,
sources in `engine/src/bindings/`, tests in `tests/bindings/`, managed files under `managed/Conjure.Managed/`
(listed in 4.3). Depends on `scripting`, `scene`, `physics`, `audio`, `assets`, `engine` (and transitively
`ecs`, `platform`, `modules`, `core`); `renderer` only through `engine_context::renderer` for debug draw.

The *mechanism* of the native/managed boundary (tables, handshake, frame block, `[UnmanagedCallersOnly]` entries,
guard, hot reload, DOD scope) is `03_scripting.md` and is not repeated. This document owns the *content*: every
non-core entry of `conjure_native_api`, its C# mirror, the `[NativeComponent]` mirrors beyond `LocalTransform`,
call counters, marshalling rules and the subsystem that installs it all before `script_runtime::initialise`.

---

## 1. Overview and decisions

| # | Decision | Rationale |
|---|---|---|
| B1 | **One `.inl`, one generator, one hash.** Every non-core entry is a line in `conjure/scripting/native_api.inl` under the comment `// --- bindings (R26) ---`, appended in group order `transform, entity, scene, prefab, physics, audio, input, asset, diagnostics, modules` (as built, later entries are appended at the end whatever their group: `entity_get_tag_text`, `entity_spawn`, then the `camera`, `render`, `rendering` and `time` groups, in U1 the `ui` group, and since then `save`, `application`, `window`, the mesh entries of `render`, and later entries including `ui_present`, 2.3). Bindings PRs edit that section and the record block of `native_api.h`; `tools/generate_native_api.py` regenerates `NativeApi.g.cs`, `native_api_hash.h` and (new) `docs/generated/native_api_manifest.json`. | The struct must be complete when `conjure_scripting` compiles (it is a member of `script_runtime`), so the lines cannot live in a wave-4 header. Splitting the table would need a second hash and a second handshake. |
| B2 | **Filtered X-macro.** `conjure/bindings/native_api_entries.h` re-expands the same `.inl` through `CONJURE_BINDINGS_ENTRY_<group>` macros so bindings code enumerates *only* the groups it owns (declarations, fill loop, descriptors) while `call_counters.h` enumerates *all* entries for `native_function_id`. | Zero duplication of names; a new line in the `.inl` without an implementation is a link error, not a null slot. |
| B3 | **Table is complete after `startup` in every configuration.** A compiled-out or disabled subsystem (`CONJURE_WITH_PHYSICS=OFF`, `rendering.enabled == false`, null audio) gets *stub* entries that return `-NOT_SUPPORTED` and set the last-error message naming the entry. No slot is ever left null for managed to stub (03 2.1 keeps that fallback for safety only). | `test_native_table_complete` holds on every CI job; C# always receives a status it can map, and the counter still increments so `feature_test` exclusions are about reachability, not configuration. |
| B4 | **Status convention for every bindings-owned `int32_t` entry: `>= 0` success (0, a count, a bool, a needed length), `< 0` failure = `-static_cast<int32_t>(bindings_error)`.** `uint64_t`-returning entries return `0` (`NULL_ENTITY`) on failure. Every failure writes the main-thread last-error buffer read by `diagnostics_last_error`. | One return value per call (no out-status parameter), no allocation, and the message is available only when the caller asks. Core-owned entries keep 03's semantics. |
| B5 | **Marshalling is blittable or (pointer, length).** Math types memcpy (core guarantees `math::quat` is stored x,y,z,w: glm 1.0.1 default, no define, `static_assert` on `offsetof`; recorded as R58), entity = `uint64_t`, uuid = `conjure_uuid {high, low}`, strings in = UTF-8 pointer + byte length (never NUL-terminated), strings out = caller buffer + capacity, return needed length. No `BSTR`, no `IntPtr` to managed memory held past the call. | D15 of 03; nothing allocates on the hot path; truncation is impossible to miss because the return value says so. |
| B6 | **Call counters are template thunks, not edits to implementations.** When `!CONJURE_DISTRIBUTION`, `startup` replaces every filled slot (core-owned ones included, through `script_runtime::on_core_entries_filled` inside `initialise`, 3.1) with `counting_thunk<Id, Ret(Args...)>::invoke`, a unique forwarding function per entry that increments `sCounters[Id]` and calls the original. In Distribution the raw pointers are installed and `call_counters()` is an empty span. | Scripting's `native_api_core.cpp` needs no bindings dependency (acyclic graph) and no `CONJURE_BINDING_ENTER` macro; the `.inl` already carries `ret` and `args`, which form a function type the template can decompose. |
| B7 | **R5 routing lives in one helper.** `structural_guard` checks `world.is_locked()`; when locked, structural requests (`prefab_*` instantiate, `entity_create_many/set_enabled/set_tag/set_layer`, `transform_set_parent_ex`, component add/remove performed by bindings) are recorded into `script_runtime::deferred_commands()` and flushed at `query_end`; non-structural writes (`transform_set_local`, velocities) go straight to the column. Entries that cannot be expressed as commands return `-STRUCTURE_LOCKED` instead of silently doing nothing: `entity_duplicate`, because capturing the subtree is itself refused on a locked world (`entity_archive::capture`); scripts duplicate outside the scope (sweep F165). | The ECS refuses structural calls while locked (01 D6); scripts should not need to know which API is structural, except for the few that are impossible to defer. |
| B8 | **Audio playback is data, not a side channel.** `audio_play/stop/pause/resume` write the `playbackRequest` field of `audio::audio_source` (`12_audio.md` 2.6, R50); `engine.audio_sync` (SYNC) consumes the request, talks to the mixer and writes `isPlaying` back. One-shots with no entity go to `audio_engine::play(clip, play_params{ retain = false })` directly. | Bindings cannot reach the engine's private `audio_subsystem` and must not own an entity -> voice map of its own; the component already is that map (R7). Latency: request in UPDATE, mixer command in SYNC of the same frame. |
| B9 | **Asset residency from scripts is owned by the subsystem.** `asset_load` stores the returned `asset_handle` in `script_residency` keyed by uuid; `asset_release` erases it; `scene_manager::on_before_unload` clears it only when the unload leaves no entity alive (`scene_manager::unload_leaves_nothing_alive`), and the subsystem's `shutdown` clears it. A hold records no scene, so an additive unload keeps every hold (3.7). The PLAY -> EDIT clear this row once named is not implemented: the editor's play stop restores the scene snapshot without an unload. `asset_ref_get` never loads; `AssetRef<T>.Get`-style payload access does not exist in C# (payloads are native). | Scripts get Unity-like `Load()`/`IsLoaded`, and the engine keeps the invariant "residency is owned by handles" (05 D-section). |
| B10 | **`[NativeComponent]` mirrors are verified by `core::reflect::type_info::layout_hash()`** (`10_core.md` 2.11: FNV-1a 64 over `(name, kind, offset, size)` per field in order). C# computes the same hash with field names derived by lower-casing the first letter of the C# field (`LinearVelocity` -> `linearVelocity`, R31) and kinds derived from the C# field type. The informal "(offset, size) + total size" of 03 3.9 is superseded by this single definition. | One hash definition, owned by core, already implemented there. |
| B11 | **C# exceptions carry the status and the native message.** `NativeCheck.ThrowIfFailed(status)` reads `diagnostics_last_error` and throws `ConjureNativeException` or a subclass (`EntityNotAliveException`, `AssetNotLoadedException`, `NotSupportedException`, `InvalidOperationException` for `WRONG_THREAD`/`NOT_IN_PHASE`/`STRUCTURE_LOCKED`). Predicates (`IsAlive`, `IsPlaying`, `HasComponent`) never throw for dead entities; they return false. Since U1 (amended 2026-12-16; `19_ui_system.md` 8.7) `NativeCheck` asks `Conjure.Ui`'s `UiStatusMapping` first (`READ_ONLY` -> `UiReadOnlyException`), maps `INSTANCE_NOT_ALIVE` and `CONTRACT_MISMATCH` to `UiInstanceNotAliveException` and `UiContractMismatchException`, and leaves `KIND_MISMATCH` to `ConjureNativeException`. | Unity-like ergonomics; the D11 guard turns unhandled exceptions into logged faults, never crashes. |
| B12 | **`Conjure.Modules.Registry` is read-only and index-based.** Four entries (`count`, `find`, `info`, `name`) over `modules::module_registry`; no load/unload from scripts. | Loading modules is an editor command with undo semantics (R14); scripts only need "is feature X present". |
| B13 | **A `modules_*` group exists.** ARCHITECTURE 4.6 listed eight non-core prefixes; the registry needs a ninth, named for what it is rather than hidden under `diagnostics_`. With the hierarchy half of `entity_*` (2.3) bindings owns ten groups (R64 amends R26). As built it owns eighteen (`BINDINGS_GROUP_COUNT`): wave 3 added `camera`, `render` and `rendering`, U0 `time`, U1 `ui`, and then came `save`, `application` and `window` (2.3; amended 2026-12-28). | Prefix = C# static class; `Diagnostics.Modules` would mislead. |
| B14 | **Debug drawing is `diagnostics_draw_*`.** Lines, boxes, spheres and text go to `renderer::debug_draw`, which `engine_context::debugDraw` publishes outside Distribution (no-op success when null). Arguments are checked either way (amended 2026-12-25, #367; 3.2). | The `feature_test` `DebugDrawProbe` needs it; debug draw is a diagnostic facility, not gameplay rendering. |

Rejected: a second generated table for bindings (two hashes, two handshakes); source-generated C# wrappers (03 11);
per-entry `std::function` thunks (allocation and an indirect call per binding); exceptions as the status channel
(engine code never throws); `System.Guid` for uuids (mixed-endian byte layout differs from `core::uuid`).

---

## 2. Data model

### 2.1 Marshalling rules (`marshal.h`)

| Native concept | ABI type | C# type | Rule |
|---|---|---|---|
| `ecs::entity` | `uint64_t` (`entity::to_u64()` = `generation << 32 \| index`) | `readonly struct Entity { ulong Id; }` | `0` is `NULL_ENTITY` and `default(Entity)`. Never a pointer. |
| `core::uuid` / `assets::asset_id` | `conjure_uuid { uint64_t high; uint64_t low; }` (16 bytes, by pointer) | `readonly struct AssetId { ulong High, Low; }` | `AssetId.ToString()` / `Parse` produce the canonical lower-case form of `uuid::to_string`. Not `System.Guid`. |
| `math::vec2/3/4` | `conjure_vec2/3/4` | `Vector2/3/4` | memcpy; `static_assert(sizeof(conjure_vec3) == sizeof(math::vec3))`. |
| `math::quat` | `conjure_quat_xyzw` | `Quaternion` | memcpy; core static_asserts the x,y,z,w storage of glm 1.0.1 (R58, no define) and `tests/core/math/test_math.cpp` plus `test_marshal::quat_storage_is_xyzw` enforce it (a layout hash cannot: a QUAT is 16 bytes either way). |
| `math::mat4` (column-major) | `conjure_mat4 { float m[16]; }` | `Matrix4x4` | memcpy. glm's column-major/column-vector matrix and `System.Numerics`' row-major/row-vector matrix have identical bytes for the same transformation; C# uses `Vector3.Transform(v, m)`. |
| `math::transform` | `conjure_transform { vec3 position; quat_xyzw rotation; vec3 scale; }` (40 bytes) | `struct TransformData` | memcpy; also the `LocalTransform` mirror. |
| string in | `(const char *utf8, int32_t length)` | `ReadOnlySpan<char>` -> `Utf8Marshal.Encode` into `stackalloc byte[256]` or `ArrayPool` | `length` is bytes, not code points; `nullptr` with `length > 0` -> `-INVALID_ARGUMENT`; `length == 0` is the empty string. |
| string out | `(char *utf8, int32_t capacity) -> int32_t needed` | `Utf8Marshal.Read(Func<Span<byte>, int>)` | Writes `min(needed, capacity)` bytes, no terminator, returns `needed`; caller retries once with `needed` bytes. Mirrors `entity_get_name` of 03. |
| `core::string_id` | `uint64_t` hash | `readonly struct StringId { ulong Hash; }` | Tags and audio groups cross as hashes; `NameHash.Fnv1a64` is the managed twin (shared test vectors). |
| colours | `uint32_t rgba` (0xRRGGBBAA) | `Color` (floats) | `Color.ToRgba32()` in C#. |
| bools | `int32_t` (0/1) in and out | `bool` | Never a C `bool` in the ABI. |
| enums | `uint8_t` with the value list fixed in `native_api.h` | `enum : byte` | `conjure_force_mode`, `conjure_cursor_mode`, `conjure_button_action`, `conjure_cast_shape`, `conjure_asset_load_priority`. The flag sets `conjure_query_flags` and `conjure_spawn_flags` are `uint32_t`. |
| results | `int32_t` status (B4) + `diagnostics_last_error` | exception via `NativeCheck` | 2.2. |
| arrays out | `(T *out, int32_t capacity) -> int32_t count` | `Span<T>` | Writes `min(count, capacity)` elements, returns the full count; a `capacity == 0` call is a count query. |

Pointers inside records are valid for the duration of the call only (03 2.1). Every record is standard-layout,
`static_assert`ed for size, and mirrored in `Interop/BindingRecords.cs` with `StructLayout(LayoutKind.Sequential)`.

### 2.2 Status codes and the last-error buffer (`bindings_error.h`)

```cpp
enum class bindings_error : u16 {
    NONE = 0,
    NOT_SUPPORTED,          // subsystem compiled out, disabled, or null backend cannot answer
    ENTITY_NOT_ALIVE,
    COMPONENT_MISSING,      // entity lacks the component the entry operates on (rigid_body, audio_source, ...)
    INVALID_ARGUMENT,       // null pointer with non-zero length, negative capacity, bad enum value
    NOT_FOUND,              // path, name, layer, module, guid
    BUFFER_TOO_SMALL,       // only from record-array entries that cannot report a count
    WRONG_THREAD,
    NOT_IN_PHASE,           // reserved, never returned (bindings check the thread only, 3.2); keeps the codes stable
    STRUCTURE_LOCKED,       // structural request inside a query scope that cannot be deferred (B7)
    ASSET_NOT_LOADED,
    ASSET_TYPE_MISMATCH,
    SCENE_NOT_FOUND,
    PREFAB_INVALID,         // asset loaded but payload is not an entity archive / archive fails validate()
    TABLE_INCOMPLETE,       // startup: an owned slot could not be filled (only reachable in tests)
    INTERNAL,               // any other core::error from a called module; message carries error.to_string()
    READ_ONLY,              // U1: a game script writes a UI member that is not its to write (19 8.7)
    INSTANCE_NOT_ALIVE,     // U1: the UI instance handle names no live instance
    CONTRACT_MISMATCH,      // U1: a UI facade's contract hash differs from its document's
    KIND_MISMATCH           // U1: a UI value of another kind than the member's
};
[[nodiscard]] std::string_view bindings_error_name(bindings_error code) noexcept;
CONJURE_DECLARE_ERROR_CATEGORY(bindings_error, "bindings", bindings_error_name);

[[nodiscard]] constexpr int32_t to_status(bindings_error code) noexcept;          // -static_cast<int32_t>(code)
[[nodiscard]] int32_t fail(bindings_error code, std::string_view entry, std::string_view detail = {}) noexcept;
[[nodiscard]] int32_t fail(const core::error &failure, std::string_view entry) noexcept;
[[nodiscard]] bindings_error last_error_code() noexcept;
[[nodiscard]] std::string_view last_error_message() noexcept;
void clear_last_error() noexcept;
```

The main thread stores the last error code, length, and a 512-byte text buffer. For a `core::error`, `fail`
uses `map_error` to choose the status. It writes the entry name, category, code name, and any message into
the buffer with `std::format_to_n`, leaving room for the terminating zero.

For example, `ecs_error::ENTITY_NOT_ALIVE`, `STRUCTURE_LOCKED`, and `WRONG_THREAD` keep their names.
`ecs_error::COMPONENT_NOT_PRESENT` becomes `COMPONENT_MISSING`. The assets codes `assets_error::NOT_FOUND`
and `assets_error::TYPE_MISMATCH` become `NOT_FOUND` and `ASSET_TYPE_MISMATCH`. In a build with physics,
`physics_error::WRONG_BODY_KIND` becomes `INVALID_ARGUMENT`. See `bindings_error.cpp` for the other
mappings. Unmapped errors return `INTERNAL`.

`bindings_error.inl` lists the enumerators once so the generator can emit `Interop/BindingStatus.g.cs`; the
status list is append-only and is **not** part of the ABI layout hash.

### 2.3 Native API entries owned by this module

These entries follow `// --- bindings (R26) ---` in `native_api.inl`. B4 defines the return values.
"struct." = structural request routed by B7 when the world is locked.

```cpp
// transform_*  (scene::local_transform / world_transform; get_world* compose locals up the parent chain, O(depth))
CONJURE_NATIVE_FN(transform, get_local,            int32_t,  (uint64_t entity, conjure_transform *out))
CONJURE_NATIVE_FN(transform, set_local,            int32_t,  (uint64_t entity, const conjure_transform *value))
CONJURE_NATIVE_FN(transform, get_world_matrix,     int32_t,  (uint64_t entity, conjure_mat4 *out))
CONJURE_NATIVE_FN(transform, get_world,            int32_t,  (uint64_t entity, conjure_transform *out))
CONJURE_NATIVE_FN(transform, set_world,            int32_t,  (uint64_t entity, const conjure_transform *value))  // local = inverse(parentWorld) * value
CONJURE_NATIVE_FN(transform, set_parent_ex,        int32_t,  (uint64_t entity, uint64_t parent, int32_t keepWorld, int32_t index))  // struct.
CONJURE_NATIVE_FN(transform, get_interpolated,     int32_t,  (uint64_t entity, conjure_transform *out))          // the world pose drawn this frame; the simulation's in a fixed step (3.2)

// entity_* beyond core (hierarchy, tag, layer, guid, enabled: need scene::scene)
CONJURE_NATIVE_FN(entity,    set_name,             int32_t,  (uint64_t entity, const char *utf8, int32_t length))   // scene::name (interned); see the names paragraph below
CONJURE_NATIVE_FN(entity,    get_parent,           uint64_t, (uint64_t entity))
CONJURE_NATIVE_FN(entity,    get_root,             uint64_t, (uint64_t entity))
CONJURE_NATIVE_FN(entity,    get_children,         int32_t,  (uint64_t entity, uint64_t *out, int32_t capacity))  // count
CONJURE_NATIVE_FN(entity,    set_enabled,          int32_t,  (uint64_t entity, int32_t enabled))              // struct. (tag add/remove)
CONJURE_NATIVE_FN(entity,    is_enabled,           int32_t,  (uint64_t entity))
CONJURE_NATIVE_FN(entity,    get_tag,              uint64_t, (uint64_t entity))                               // string_id hash, 0 = none
CONJURE_NATIVE_FN(entity,    set_tag,              int32_t,  (uint64_t entity, const char *utf8, int32_t length))  // struct. when tag component absent
CONJURE_NATIVE_FN(entity,    get_layer,            int32_t,  (uint64_t entity))                               // layer index
CONJURE_NATIVE_FN(entity,    set_layer,            int32_t,  (uint64_t entity, int32_t layer))                // struct. when layer component absent
CONJURE_NATIVE_FN(entity,    get_guid,             int32_t,  (uint64_t entity, conjure_uuid *out))
CONJURE_NATIVE_FN(entity,    find_by_guid,         uint64_t, (const conjure_uuid *guid))
CONJURE_NATIVE_FN(entity,    find_by_tag,          int32_t,  (const char *utf8, int32_t length, uint64_t *out, int32_t capacity))
CONJURE_NATIVE_FN(entity,    find_by_layer,        int32_t,  (int32_t layer, uint64_t *out, int32_t capacity))
CONJURE_NATIVE_FN(entity,    duplicate,            uint64_t, (uint64_t entity))                               // subtree, scripts deep-copied (R29); STRUCTURE_LOCKED in a scope (3.3)
CONJURE_NATIVE_FN(entity,    create_many,          int32_t,  (int32_t count, uint64_t parent, uint64_t *out)) // scene::create_entities; struct.

// scene_*  (scene::scene_manager; loads are requests applied at FRAME_BEGIN, never immediate)
CONJURE_NATIVE_FN(scene,     request_load,         int32_t,  (const char *utf8Path, int32_t length, int32_t additive))
CONJURE_NATIVE_FN(scene,     request_load_asset,   int32_t,  (const conjure_uuid *scene, int32_t additive))
CONJURE_NATIVE_FN(scene,     request_unload,       int32_t,  (const char *utf8Path, int32_t length))
CONJURE_NATIVE_FN(scene,     is_loaded,            int32_t,  (const char *utf8Path, int32_t length))
CONJURE_NATIVE_FN(scene,     is_load_pending,      int32_t,  (const char *utf8Path, int32_t length))
CONJURE_NATIVE_FN(scene,     active_path,          int32_t,  (char *utf8, int32_t capacity))
CONJURE_NATIVE_FN(scene,     loaded_count,         int32_t,  (void))
CONJURE_NATIVE_FN(scene,     loaded_path,          int32_t,  (int32_t index, char *utf8, int32_t capacity))
CONJURE_NATIVE_FN(scene,     entity_count,         int32_t,  (void))
CONJURE_NATIVE_FN(scene,     structure_version,    uint64_t, (void))
CONJURE_NATIVE_FN(scene,     roots,                int32_t,  (uint64_t *out, int32_t capacity))

// prefab_*  (conjure.scene.prefab assets; spawns need a complete published payload, also during a reload,
// else ASSET_NOT_LOADED; 3.7)
CONJURE_NATIVE_FN(prefab,    instantiate,          int32_t,  (const conjure_uuid *prefab, uint64_t parent, const conjure_transform *localOrNull, uint64_t *outRoot))  // struct.
CONJURE_NATIVE_FN(prefab,    instantiate_many,     int32_t,  (const conjure_uuid *prefab, uint64_t parent, int32_t count, uint64_t *outRoots))              // struct.
CONJURE_NATIVE_FN(prefab,    source_of,            int32_t,  (uint64_t entity, conjure_uuid *outPrefab))      // prefab_instance component
CONJURE_NATIVE_FN(prefab,    is_instance_root,     int32_t,  (uint64_t entity))

// physics_*  (physics::physics_world; body entries need rigid_body, character entries need character_controller)
CONJURE_NATIVE_FN(physics,   raycast,              int32_t,  (const conjure_ray_query *query, conjure_raycast_hit *outHit))                    // 1 hit / 0 miss
CONJURE_NATIVE_FN(physics,   raycast_all,          int32_t,  (const conjure_ray_query *query, conjure_raycast_hit *outHits, int32_t capacity))  // count, by distance
CONJURE_NATIVE_FN(physics,   shape_cast,           int32_t,  (const conjure_shape_query *query, conjure_raycast_hit *outHit))
CONJURE_NATIVE_FN(physics,   overlap_sphere,       int32_t,  (const conjure_vec3 *center, float radius, uint32_t layerMask, uint32_t flags, uint64_t ignoreEntity, uint64_t *out, int32_t capacity, uint64_t *outParts))  // flags, ignoreEntity: version 3; outParts (may be null): version 9
CONJURE_NATIVE_FN(physics,   overlap_box,          int32_t,  (const conjure_vec3 *center, const conjure_vec3 *halfExtents, const conjure_quat_xyzw *rotation, uint32_t layerMask, uint32_t flags, uint64_t ignoreEntity, uint64_t *out, int32_t capacity, uint64_t *outParts))  // as overlap_sphere
CONJURE_NATIVE_FN(physics,   get_linear_velocity,  int32_t,  (uint64_t entity, conjure_vec3 *out))
CONJURE_NATIVE_FN(physics,   set_linear_velocity,  int32_t,  (uint64_t entity, const conjure_vec3 *value))
CONJURE_NATIVE_FN(physics,   get_angular_velocity, int32_t,  (uint64_t entity, conjure_vec3 *out))
CONJURE_NATIVE_FN(physics,   set_angular_velocity, int32_t,  (uint64_t entity, const conjure_vec3 *value))
CONJURE_NATIVE_FN(physics,   add_force,            int32_t,  (uint64_t entity, const conjure_vec3 *force, uint8_t mode))    // conjure_force_mode -> physics_world add_force / add_impulse (14_physics.md 8, R49)
CONJURE_NATIVE_FN(physics,   add_force_at,         int32_t,  (uint64_t entity, const conjure_vec3 *force, const conjure_vec3 *worldPoint, uint8_t mode))
CONJURE_NATIVE_FN(physics,   add_torque,           int32_t,  (uint64_t entity, const conjure_vec3 *torque, uint8_t mode))
CONJURE_NATIVE_FN(physics,   move_kinematic,       int32_t,  (uint64_t entity, const conjure_transform *target))   // applied by physics.push_transforms
CONJURE_NATIVE_FN(physics,   teleport,             int32_t,  (uint64_t entity, const conjure_transform *target))   // resets velocities
CONJURE_NATIVE_FN(physics,   is_sleeping,          int32_t,  (uint64_t entity))
CONJURE_NATIVE_FN(physics,   wake,                 int32_t,  (uint64_t entity))
CONJURE_NATIVE_FN(physics,   get_gravity,          int32_t,  (conjure_vec3 *out))
CONJURE_NATIVE_FN(physics,   set_gravity,          int32_t,  (const conjure_vec3 *value))
CONJURE_NATIVE_FN(physics,   layer_index,          int32_t,  (const char *utf8, int32_t length))             // index or -NOT_FOUND
CONJURE_NATIVE_FN(physics,   layer_name,           int32_t,  (int32_t layer, char *utf8, int32_t capacity))
CONJURE_NATIVE_FN(physics,   layers_collide,       int32_t,  (int32_t layerA, int32_t layerB))
// character_move and character_velocity: the character's own velocity; the step adds the horizontal velocity of
// the ground that carries it (14_physics.md P20)
CONJURE_NATIVE_FN(physics,   character_move,       int32_t,  (uint64_t entity, const conjure_vec3 *velocity))   // desired velocity for the next step
CONJURE_NATIVE_FN(physics,   character_is_grounded,int32_t,  (uint64_t entity))
CONJURE_NATIVE_FN(physics,   character_velocity,   int32_t,  (uint64_t entity, conjure_vec3 *out))

// audio_*  (B8: entity entries write audio_source.playbackRequest; the engine's SYNC system applies them)
CONJURE_NATIVE_FN(audio,     play,                 int32_t,  (uint64_t entity))
CONJURE_NATIVE_FN(audio,     stop,                 int32_t,  (uint64_t entity))
CONJURE_NATIVE_FN(audio,     pause,                int32_t,  (uint64_t entity))
CONJURE_NATIVE_FN(audio,     resume,               int32_t,  (uint64_t entity))
CONJURE_NATIVE_FN(audio,     is_playing,           int32_t,  (uint64_t entity))                               // audio_source.isPlaying (one frame old)
CONJURE_NATIVE_FN(audio,     play_one_shot,        int32_t,  (const conjure_uuid *clip, const conjure_vec3 *positionOrNull, float volume, float pitch, uint64_t groupHash))
CONJURE_NATIVE_FN(audio,     set_group_gain,       int32_t,  (uint64_t groupHash, float gain))
CONJURE_NATIVE_FN(audio,     get_group_gain,       int32_t,  (uint64_t groupHash, float *out))
CONJURE_NATIVE_FN(audio,     set_master_gain,      int32_t,  (float gain))
CONJURE_NATIVE_FN(audio,     get_master_gain,      int32_t,  (float *out))
CONJURE_NATIVE_FN(audio,     clip_duration,        int32_t,  (const conjure_uuid *clip, float *outSeconds))   // ASSET_NOT_LOADED until the clip is resident

// input_*  (everything readable per frame is in conjure_input_block, D4; these are the rest)
CONJURE_NATIVE_FN(input,     set_cursor_mode,      int32_t,  (uint8_t mode))                                  // platform::cursor_mode values (R56); works on the null window (R57)
CONJURE_NATIVE_FN(input,     get_cursor_mode,      int32_t,  (void))
CONJURE_NATIVE_FN(input,     gamepad_name,         int32_t,  (int32_t index, char *utf8, int32_t capacity))
CONJURE_NATIVE_FN(input,     inject_key,           int32_t,  (uint16_t key, uint8_t action))                  // platform::input::inject; visible next frame
CONJURE_NATIVE_FN(input,     inject_mouse_button,  int32_t,  (uint8_t button, uint8_t action))
CONJURE_NATIVE_FN(input,     inject_mouse_move,    int32_t,  (float x, float y))
CONJURE_NATIVE_FN(input,     inject_gamepad_button,int32_t,  (int32_t index, uint8_t button, uint8_t action))
CONJURE_NATIVE_FN(input,     inject_gamepad_axis,  int32_t,  (int32_t index, uint8_t axis, float value))
CONJURE_NATIVE_FN(input,     clipboard_get,        int32_t,  (char *utf8, int32_t capacity))                  // "" (0 bytes) for an empty or refused clipboard
CONJURE_NATIVE_FN(input,     clipboard_set,        int32_t,  (const char *utf8, int32_t length))

// asset_*  (assets::asset_manager; typeId = assets::asset_type_id of the type name)
CONJURE_NATIVE_FN(asset,     ref_get,              int32_t,  (const conjure_uuid *id, uint64_t typeId, conjure_asset_info *out))  // state/version, never loads
CONJURE_NATIVE_FN(asset,     ref_bind,             int32_t,  (const conjure_uuid *id, uint64_t typeId, const void **outSlot))     // asset_manager::bind_slot; for AssetRef fields in mirrors
CONJURE_NATIVE_FN(asset,     find,                 int32_t,  (const char *utf8Path, int32_t length, conjure_uuid *outId))
CONJURE_NATIVE_FN(asset,     path_of,              int32_t,  (const conjure_uuid *id, char *utf8, int32_t capacity))           // NOT_SUPPORTED in cooked builds without a path table
CONJURE_NATIVE_FN(asset,     load,                 int32_t,  (const conjure_uuid *id, uint64_t typeId, uint8_t priority))      // B9 residency
CONJURE_NATIVE_FN(asset,     load_blocking,        int32_t,  (const conjure_uuid *id, uint64_t typeId))                        // R23: WARN once per frame in Development
CONJURE_NATIVE_FN(asset,     release,              int32_t,  (const conjure_uuid *id))
CONJURE_NATIVE_FN(asset,     type_id,              uint64_t, (const char *utf8TypeName, int32_t length))                       // make_asset_type_id; 0 = unknown

// diagnostics_*
CONJURE_NATIVE_FN(diagnostics, check,              int32_t,  (const char *utf8Name, int32_t nameLength, int32_t passed, const char *utf8Detail, int32_t detailLength))
CONJURE_NATIVE_FN(diagnostics, last_error,         int32_t,  (int32_t *outStatus, char *utf8, int32_t capacity))              // needed length; clears nothing
CONJURE_NATIVE_FN(diagnostics, draw_line,          int32_t,  (const conjure_vec3 *a, const conjure_vec3 *b, uint32_t rgba, float seconds))
CONJURE_NATIVE_FN(diagnostics, draw_box,           int32_t,  (const conjure_vec3 *center, const conjure_vec3 *halfExtents, const conjure_quat_xyzw *rotation, uint32_t rgba, float seconds))
CONJURE_NATIVE_FN(diagnostics, draw_sphere,        int32_t,  (const conjure_vec3 *center, float radius, uint32_t rgba, float seconds))
CONJURE_NATIVE_FN(diagnostics, draw_text,          int32_t,  (const conjure_vec3 *position, const char *utf8, int32_t length, uint32_t rgba, float seconds))
CONJURE_NATIVE_FN(diagnostics, frame_stats,        int32_t,  (conjure_frame_stats_block *out))
CONJURE_NATIVE_FN(diagnostics, call_count,         int32_t,  (int32_t functionIndex))                                         // -NOT_SUPPORTED in Distribution

// modules_*  (read-only view of modules::module_registry, B12)
CONJURE_NATIVE_FN(modules,   count,                int32_t,  (void))
CONJURE_NATIVE_FN(modules,   find,                 int32_t,  (const char *utf8Name, int32_t length))          // index in load order or -NOT_FOUND
CONJURE_NATIVE_FN(modules,   info,                 int32_t,  (int32_t index, conjure_module_record *out))
CONJURE_NATIVE_FN(modules,   name,                 int32_t,  (int32_t index, char *utf8, int32_t capacity))

// As built: appended after the wave-4 list, whatever their group (entries are never reordered within a version)
CONJURE_NATIVE_FN(entity,    get_tag_text,         int32_t,  (uint64_t entity, char *utf8, int32_t capacity))   // code sweep OWN-TAG
CONJURE_NATIVE_FN(entity,    spawn,                int32_t,  (const conjure_spawn_desc *desc, uint64_t *outEntities))  // version 3 (GAP-CSHARP): desc->count entities with their components in one call; count or -status

// camera_*  (version 3; renderer::camera_component; current world pose; pixels, origin top-left)
CONJURE_NATIVE_FN(camera,    main,                 uint64_t, (void))
CONJURE_NATIVE_FN(camera,    screen_ray,           int32_t,  (uint64_t camera, const conjure_vec2 *screenPixels, conjure_vec3 *outOrigin, conjure_vec3 *outDirection))
CONJURE_NATIVE_FN(camera,    screen_to_world,      int32_t,  (uint64_t camera, const conjure_vec3 *screenPixelsAndDepth, conjure_vec3 *outWorld))
CONJURE_NATIVE_FN(camera,    world_to_screen,      int32_t,  (uint64_t camera, const conjure_vec3 *world, conjure_vec3 *outScreenPixelsAndDepth))

// render_*  (wave 3 GAP-RENDER-SETTINGS): the project, scene and camera layers of the rendering settings as one
// renderer::render_settings_component image, with each group's source and ambiguity in outSources
CONJURE_NATIVE_FN(render,    resolve_settings,     int32_t,  (uint64_t camera, void *outSettings, int32_t size, uint64_t layoutHash, uint32_t *outSources))
CONJURE_NATIVE_FN(render, particles_emit, int32_t, (uint64_t entity, int32_t count))

// rendering_*  (wave 3 anti-aliasing): get reads the value in effect; set holds a run-time override above the project
// and scene layers until renderer::clear_anti_aliasing_override
CONJURE_NATIVE_FN(rendering, get_anti_aliasing,    int32_t,  (conjure_anti_aliasing *out))
CONJURE_NATIVE_FN(rendering, set_anti_aliasing,    int32_t,  (const conjure_anti_aliasing *value))
CONJURE_NATIVE_FN(rendering, supported_msaa_sample_counts, uint32_t, (void))      // mask whose bit value is the sample count (bit 1 always set, 1 alone without a renderer), never a status

// time_*  (version 5, U0; 19_ui_system.md 4.6, D37): a game script's time scale (application::request_time_scale,
// 06_engine_loop.md 3.1 step 1)
CONJURE_NATIVE_FN(time,      set_scale,            int32_t,  (float scale))      // from the next frame on

// ui_*  (version 6, U1): 18 entries, listed in 19_ui_system.md 8.4

// save_*, application_*, window_* and the mesh entries of render_*  (appended within version 7)
CONJURE_NATIVE_FN(save,      get_directory,        int32_t,  (char *utf8, int32_t capacity))   // the game's save folder (03 3.12); does not create it
CONJURE_NATIVE_FN(application, quit,               int32_t,  (void))                           // ends an exported game, stops Play in the editor
CONJURE_NATIVE_FN(window,    get_state,            int32_t,  (int32_t *width, int32_t *height, int32_t *fullscreen))  // logical units; in the editor the project's defaults
CONJURE_NATIVE_FN(window,    get_title,            int32_t,  (char *utf8, int32_t capacity))
CONJURE_NATIVE_FN(window,    set_title,            int32_t,  (const char *utf8, int32_t length))  // set_*: 1 in the editor's Play, whose SDK keeps the value until Stop
CONJURE_NATIVE_FN(window,    set_size,             int32_t,  (int32_t width, int32_t height))
CONJURE_NATIVE_FN(window,    set_fullscreen,       int32_t,  (int32_t fullscreen))
CONJURE_NATIVE_FN(render,    mesh_exists,          int32_t,  (uint64_t entity))
CONJURE_NATIVE_FN(render,    mesh_get_asset,       int32_t,  (uint64_t entity, int32_t slot, conjure_uuid *out))  // slot -1 = the mesh, 0..7 = the materials
CONJURE_NATIVE_FN(render,    mesh_set_asset,       int32_t,  (uint64_t entity, int32_t slot, const conjure_uuid *value))
CONJURE_NATIVE_FN(render,    mesh_get_shadow,      int32_t,  (uint64_t entity, int32_t shadow))                  // 0 = casts, 1 = receives
CONJURE_NATIVE_FN(render,    mesh_set_shadow,      int32_t,  (uint64_t entity, int32_t shadow, int32_t enabled))
CONJURE_NATIVE_FN(render,    mesh_get_colour,      int32_t,  (uint64_t entity, conjure_vec4 *out))
CONJURE_NATIVE_FN(render,    mesh_set_colour,      int32_t,  (uint64_t entity, const conjure_vec4 *value))
```

Version 5 held 117 bindings and 21 core entries. Version 6 (U1, `19_ui_system.md` 8.4, D165) appended
the 18 `ui` entries. They cover instances, values, subscriptions and `ui_show_screen`.

Version 7 (#236) removes `transform_set_parent`, `asset_state_of` and `asset_type_of`. The 21 core entries
stay in place. The 132 remaining bindings keep their order, with `ui` initially last, for 153 entries in all.
`Transform.SetParent` uses `transform_set_parent_ex` (keep the world pose and append by default).
`asset_ref_get` supplies both state and type. The generated `NativeFunction` enum loses the same three members.
Recompile scripts that call `Diagnostics.CallCount` because compiled enum values can now name a different entry.
Still within version 7, the `save`, `application`, `window`, and `render_mesh_*` entries above were appended.

Version 8 (#427) adds four core entries for the switches of components and scripts, before `query_begin` (03 2.1), so
the 146 bindings entries keep their order four slots further on. Version 9 (#448) moves nothing: the hit record grows
(2.4) and the overlap entries take `outParts`, for the entities of the colliders found.

Amended 2026-12-29. Version 9 now holds **184 entries**, 25 core and 159 bindings. Slots 139–156
(zero-based) hold the original UI functions. The mesh entries end at 170 and `ui_present` follows
at 171. The last entry is `render_particles_emit` at 183. Use the generated UI index list to find
the UI functions. Entries in a group can be separated by entries from other groups.

Append within a version. Removing, reordering or changing a signature bumps `CONJURE_NATIVE_API_VERSION`
(03 D3). The handshake rejects an SDK of another version (`ABI_MISMATCH`).
An older export keeps its matching binaries. Export again to upgrade the runtime and managed libraries together.

`time_set_scale`, the only entry of the `time` group, the fourteenth the bindings own, never writes `engine_time`
itself: it asks the application for the scale of the frames from the next one on, so the frame that asked keeps its
scale and the configured scale stays for the editor's next Play. A negative or non-finite scale is
`-INVALID_ARGUMENT` and changes nothing; without an application the entry is `-NOT_SUPPORTED`. The frame block's
`time_scale` shows the new scale from the next frame on (03 2.1), and C#'s `Time.TimeScale` setter reads its own
write before that.

Entity names have one source of truth, the active scene's `scene::name` component. `fill_native_table` installs the
entity group's scene name source on the runtime (`script_runtime::set_entity_name_source`, 03 3.3) while that group
is available, and none otherwise. The core `entity_create` name, `entity_get_name` and `entity_find_by_name` then
read and write the scene's names, like `entity_set_name` here: a name a scene file authored is found before any
script named the entity, and a name `entity_create` or `entity_set_name` gives is interned into the scene. A lookup
hashes the queried text without interning it, and `entity_find_by_name` answers the first entity
`scene::find_by_name` lists, which is world order (archetype by archetype, then chunk rows), neither creation nor
hierarchy order. The source reads the active context on every call: without an active scene or bindings context
(after the bindings shut down, or a table filled without the entity group) the core entries fall back to the
runtime's own name table, where `entity_find_by_name` returns any live match.

`input_clipboard_get` reads an empty clipboard as success with `""` (0 bytes) on every backend. `platform::window`
reports an empty clipboard and a read the system refused with the same `CLIPBOARD_UNAVAILABLE`, so the refused read
also answers `""`; any other clipboard error fails, and without a window the entry is `-NOT_SUPPORTED`.

### 2.4 ABI records added to `native_api.h` (section `// bindings records (R26)`)

```cpp
struct conjure_uuid              { uint64_t high; uint64_t low; };                                  // 16
struct conjure_ray_query         { conjure_vec3 origin; conjure_vec3 direction; float max_distance; uint32_t layer_mask; uint64_t ignore_entity; uint32_t flags; uint32_t pad; };  // 48
struct conjure_shape_query       { conjure_ray_query ray; uint8_t shape; uint8_t pad[3]; conjure_vec3 half_extents; float radius; conjure_quat_xyzw rotation; uint32_t pad_tail; };  // 88
struct conjure_raycast_hit       { uint64_t entity; conjure_vec3 point; conjure_vec3 normal; float distance; int32_t layer; uint8_t is_trigger; uint8_t pad[7]; uint64_t part; };   // 56
struct conjure_asset_info        { uint8_t state; uint8_t pad[3]; uint32_t version; uint64_t type_id; };                        // 16
struct conjure_module_record     { uint32_t version_major; uint32_t version_minor; uint32_t version_patch; uint8_t state; uint8_t kind; uint8_t pad[2]; uint32_t feature_flags; };  // 20
struct conjure_frame_stats_block { float frame_ms; float phase_ms[10]; float submit_ms; uint32_t fixed_steps; uint32_t jobs_executed; uint64_t frame_memory_high_water;
                                   uint64_t managed_allocated_bytes; uint64_t managed_heap_bytes; uint32_t managed_collections; uint32_t managed_full_collections; };          // 88
struct conjure_spawn_component   { uint32_t type_id; uint32_t stride; const void *data; };                                      // 16
struct conjure_spawn_desc        { const conjure_spawn_component *components; int32_t component_count; int32_t count; uint64_t parent; uint32_t flags; uint32_t pad; };  // 32
struct conjure_anti_aliasing     { uint32_t msaa_sample_count; uint8_t post; uint8_t pad[3]; float fxaa_subpixel; };             // 12

enum class conjure_query_flags : uint32_t { NONE = 0, INCLUDE_TRIGGERS = 1, EXCLUDE_STATIC = 2 };       // conjure_ray_query::flags and the overlaps
enum class conjure_spawn_flags : uint32_t { NONE = 0, SCENE_ENTITIES = 1 };
enum class conjure_force_mode : uint8_t   { FORCE, IMPULSE, VELOCITY_CHANGE, ACCELERATION };
enum class conjure_cast_shape : uint8_t   { SPHERE, BOX, CAPSULE };
enum class conjure_cursor_mode : uint8_t  { NORMAL, HIDDEN, DISABLED, CAPTURED };                      // platform::cursor_mode values (11_platform.md 2.4, R56)
enum class conjure_button_action : uint8_t { RELEASE, PRESS, REPEAT };                                // platform::button_action values (R56); "tap" is C# sugar = PRESS now, RELEASE queued for the next frame by Input.Inject
enum class conjure_asset_load_priority : uint8_t { LOW, NORMAL, HIGH };
```

Snake_case fields are the documented C-ABI exception (R31). Sizes are `static_assert`ed natively and checked against the
C# records by a `[dotnet]` case (`BindingRecordSizesMatchDocumented` in 08 5.3); the generator does not parse records
(03 4.1), so this table is the contract. Without query flags a query skips trigger volumes and includes static bodies
(the `physics::query_filter` defaults). `INCLUDE_TRIGGERS` and `EXCLUDE_STATIC` change that, and a hit's `is_trigger`
says whether it met a trigger volume (version 3, sweep F622). `entity` names the body, `part` the entity whose collider
was hit: the body itself or one of its child colliders (version 9, #448).

### 2.5 C# facade types (`Conjure.Managed/Api`)

Facades are `readonly struct`s holding one `Entity` (03 4.1) or `static` classes; members that return text allocate it.
Every call is `NativeBridge.Api->group_name(...)` then `NativeCheck.ThrowIfFailed(status)`. `Rigidbody`,
`CharacterController`, `AudioSource`, and `Camera` also have `Exists` and `Enabled`, the component's own switch.

| Type | Surface (per-call native entry) |
|---|---|
| `Transform` | `Local {get;set;}` (`transform_get_local`/`set_local`), `Position`/`Rotation`/`Scale` (get + set = two calls, documented), `World {get;set;}`, `WorldMatrix`, `Forward/Right/Up` (computed from `Rotation`), `Parent` (`entity_get_parent`), `SetParent(Entity, bool keepWorld = true, int index = -1)`, `ChildCount`, `GetChildren(Span<Entity>)`, `Translate`, `Rotate`, `LookAt`, `Interpolated` |
| `Rigidbody` (03's `RigidBody`, renamed here) | `LinearVelocity`, `AngularVelocity`, `AddForce(Vector3, ForceMode = Force)`, `AddForceAtPosition`, `AddTorque`, `MoveKinematic(TransformData)`, `Teleport(TransformData)`, `IsSleeping`, `WakeUp()`, `Data` (`RigidBodyData` mirror via `component_get/set`) |
| `CharacterController` | `Move(Vector3 velocity)`, `IsGrounded`, `Velocity`, `Data` (`Move` and `Velocity` are the character's own velocity: the step adds the horizontal velocity of the ground that carries it, `14_physics.md` P20) |
| `Physics` (static) | `Raycast(Vector3 origin, Vector3 dir, float maxDistance, out RaycastHit, LayerMask mask = All, Entity ignore = default)`, `RaycastAll(..., Span<RaycastHit>)`, `SphereCast/BoxCast/CapsuleCast`, `OverlapSphere(center, radius, Span<Entity>, mask)`, `OverlapBox`, `Gravity {get;set;}`, `LayerMask Layer(string)`, `LayerIndex(string)`, `LayerName(int)`, `LayersCollide(int, int)`; each query has an overload with `QueryFlags`, each overlap one that also fills a `Span<Entity>` with the parts; `readonly struct LayerMask { uint Bits; }`, `readonly struct RaycastHit` = `conjure_raycast_hit` (`Part`, `IsTrigger`) |
| `AudioSource` | `Play()`, `Stop()`, `Pause()`, `Resume()`, `IsPlaying`, `Clip/Volume/Pitch/Loop {get;set;}` (component field set on the `AudioSourceData` mirror), `Data` |
| `Audio` (static) | `PlayOneShot(AssetRef<AudioClipAsset>, Vector3? position = null, float volume = 1, float pitch = 1, string group = null)`, `MasterGain`, `GetGroupGain(string)`, `SetGroupGain(string, float)`, `ClipDuration(AssetRef<AudioClipAsset>)` |
| `Prefab` | `AssetRef<PrefabAsset> Asset`, `IsLoaded`, `Load()`, `Entity Instantiate(Entity parent = default, TransformData? local = null)`, `int InstantiateMany(int count, Span<Entity> roots, Entity parent = default)`, `static Prefab Find(string path)`, `static AssetRef<PrefabAsset> SourceOf(Entity)`, `static bool IsInstanceRoot(Entity)` |
| `Scene` (static) | `Load(string path, bool additive = false)` (request), `Load(AssetRef<SceneAsset>, bool additive)`, `Unload(string)`, `IsLoaded`, `IsLoadPending`, `ActivePath` (Unity's active scene: the first entry of `loaded_scenes()`, i.e. the last REPLACE load or the oldest additive one; additive loads never change it, sweep F438), `LoadedCount`, `LoadedPath(int)`, `EntityCount`, `StructureVersion`, `GetRoots(Span<Entity>)` |
| `Input` (static partial; the frame-block half is scripting's) | `CursorMode {get;set;}`, `GamepadName(int)`, `Clipboard {get;set;}`, nested `Input.Inject`: `Key(Key, ButtonAction)`, `MouseButton`, `MouseMove`, `GamepadButton`, `GamepadAxis` |
| `AssetRef<T> where T : struct, IAssetType` | `AssetId Id`, `IsValid`, `State` (`AssetState`), `IsLoaded`, `Version`, `Load(AssetLoadPriority = Normal)`, `LoadBlocking()`, `Release()`, `Path`, `static AssetRef<T> Find(string path)`; `IAssetType { static abstract string TypeName; }` with tags `TextureAsset`, `MeshAsset`, `MaterialAsset`, `ModelAsset`, `EnvironmentAsset`, `AudioClipAsset`, `PrefabAsset`, `SceneAsset`, `CollisionMeshAsset` (`conjure.physics.collision_mesh`, R44); `AssetTypeId<T>.Value` cached once per class load through `asset_type_id` |
| `Diagnostics` (static) | `Check(string name, bool passed, string detail = "")`, `Diagnostics.Draw.Line/Box/Sphere/Text(..., Color, float seconds = 0)`, `FrameStats Stats`, `int CallCount(NativeFunction)` (`NativeFunction` is the generated enum of `.inl` indices) |
| `Modules.Registry` (static) | `Count`, `ModuleInfo Get(int)`, `ModuleInfo? Find(string)`, `bool IsLoaded(string)`; `readonly struct ModuleInfo { string Name; Version Version; ModuleState State; ModuleKind Kind; uint FeatureFlags; }` |
| `Entity` (partial, hierarchy half) | `Name {set;}`, `Parent`, `Root`, `GetChildren`, `Enabled {get;set;}`, `Tag {get;set;}` (`StringId` / string), `Layer {get;set;}`, `Guid`, `Duplicate()`, `static Entity FindByGuid`, `static int FindByTag(string, Span<Entity>)`, `static int FindByLayer`, `static int CreateMany(int, Span<Entity>, Entity parent = default)`, `static int Spawn<T1..T4>` (`entity_spawn`) |
| `Camera` | `static Camera Main`, `Settings`, `ScreenPointToRay`, `ScreenToWorld`, `ScreenToPlane`, `ScreenToWorld2D`, `WorldToScreen` |
| `MeshRenderer` | `Exists`, `Mesh`, `GetMaterial(int)`, `SetMaterial(int, AssetRef<MaterialAsset>)`, `CastsShadows`, `ReceivesShadows`, `Colour` (`render_mesh_*`; a mesh or material that is still loading replaces the old one only once it can be drawn) |
| `Rendering`, `RenderSettings` (static) | `Rendering.AntiAliasing {get;set;}`, `SupportedMsaaSampleCounts`; `RenderSettings.Resolve()` and `Resolve(Entity camera)` (`render_resolve_settings`) |
| `Application`, `GameWindow` (static) | `Application.Quit()`; `GameWindow.Size`, `Title`, `IsFullscreen {get;set;}` (in the editor's Play the values are kept apart and the editor's window stays as it is) |
| `Save` (static) | `GetBool/GetInt/GetFloat/GetString`, `Set`, `Has`, `Delete`, `ReadText`, `WriteText`: managed code over the one entry `save_get_directory` (03 3.12) |

Amended 2026-12-10 (doc 19 binding): in U1 `Color` and `ConjureNativeException` (3.4) move from `Conjure.Managed` to
`Conjure.Ui`, the restricted SDK UI scripts build against, with their full names `Conjure.Color` and
`Conjure.Interop.ConjureNativeException`. `Conjure.Managed` keeps `[TypeForwardedTo]` lines so an old `Game.dll` still
binds, and `Game.csproj` references `Conjure.Ui.dll` (19 9.6). As built (amended 2026-12-16), `BindingStatus` moves
with `ConjureNativeException`, and `BindingStatusNames` stays in `Conjure.Managed`.

### 2.6 `[NativeComponent]` mirrors (`Api/Components/`)

`[NativeComponent("<registered name>")] [StructLayout(LayoutKind.Sequential)] public struct X : IComponent`.
`ComponentType<T>.Id` resolves through `component_lookup_type(nameHash, size, layoutHash)` (03 3.9) on first use
and again after every native handshake (`NativeBridge.Generation`). An unknown type or a layout mismatch gives
id 0. The lookup retries on the next access, and `RequireId()` throws `InvalidOperationException` for id 0.

The layout hash (B10) maps C# `PascalCase` to native `camelCase`. Field kinds include
`float` F32, `int` I32, `uint` U32, `byte` U8, `short` I16, `ushort` U16, `ulong` U64,
`NativeBool` (1 byte) BOOL, `Vector2/3/4`, `Quaternion` QUAT, `Matrix4x4` MAT4, `TransformData` TRANSFORM,
`EntityHandle` ENTITY (8 bytes, 4-aligned; a script-facing `Entity` would shift the following fields), `StringId`
STRING_ID, `AssetId` UUID, `AssetRef<T>` ASSET_REF (24 bytes), enums ENUM (size of the underlying integer),
and nested renderer records STRUCT. Empty tag structs have a one-byte placeholder in C# and zero bytes of
component data in the ECS. The lookup passes size and layout hash 0 for a tag.

The table includes the seven renderer mirrors in `Conjure.Components`. Sizes are native bytes. Registered
names omit the common `conjure.` prefix here. The engine's `renderer_subsystem` registers its components
even when rendering is disabled at run time. A build without the renderer leaves those seven types unregistered.

| Mirror | Native type (registering module) | Fields (declaration order) | Size |
|---|---|---|---|
| `LocalTransform` | `scene.local_transform` (scene; already in 03) | `Vector3 Position; Quaternion Rotation; Vector3 Scale` | 40 |
| `WorldTransform` | `scene.world_transform` (read-only by convention) | `Matrix4x4 Matrix` | 64 |
| `InterpolatedTransform` | `scene.interpolated_transform` | `TransformData Previous; TransformData Current` | 80 |
| `Parent` | `scene.parent` | `EntityHandle Value; uint SiblingIndex` (`13_scene.md` 2.1, R55; `ecs::entity` is 4-aligned, so the mirror has no padding and the struct is 12 bytes, wave 3 integration) | 12 |
| `Name` | `scene.name` | `StringId Value` | 8 |
| `Tag` | `scene.tag` | `StringId Value` | 8 |
| `Layer` | `scene.layer` | `byte Index` (`u8` natively, R55) | 1 |
| `EntityGuid` | `scene.guid` | `AssetId Value` (two `ulong`) | 16 |
| `Disabled`, `TransformDirty` | `scene.disabled`, `scene.transform_dirty` | tags | 0 |
| `Inactive` | `scene.inactive` | Tag maintained by the scene on descendants of disabled entities. Scripts can exclude it from queries. | 0 |
| `PrefabInstance` | `scene.prefab_instance` | `AssetRef<PrefabAsset> Prefab` (the instance root is the carrying entity; R55) | 24 |
| `RigidBodyData` | `physics.rigid_body` (`14_physics.md` 2.3, R48) | `MotionType MotionType (byte); byte Layer; RigidBodyFlags Flags (ushort); float Mass; float LinearDamping; float AngularDamping; float GravityFactor; float MaxLinearVelocity; Vector3 LinearVelocity; Vector3 AngularVelocity; NativeBool IsSleeping; byte Pad0..2` | 52 |
| `BoxColliderData` | `physics.box_collider` | `Vector3 HalfExtents; Vector3 Offset; Quaternion Rotation; NativeBool IsTrigger; byte Pad0..2` | 44 |
| `SphereColliderData` | `physics.sphere_collider` | `float Radius; Vector3 Offset; NativeBool IsTrigger; byte Pad0..2` | 20 |
| `CapsuleColliderData` | `physics.capsule_collider` | `float Radius; float HalfHeight; Vector3 Offset; Quaternion Rotation; NativeBool IsTrigger; byte Pad0..2` | 40 |
| `ConvexColliderData` | `physics.convex_collider` | `AssetRef<CollisionMeshAsset> Mesh; Vector3 Offset; Quaternion Rotation; float ConvexRadius; NativeBool IsTrigger; byte Pad0..2; uint Pad3` | 64 |
| `MeshColliderData` | `physics.mesh_collider` | `AssetRef<CollisionMeshAsset> Mesh; NativeBool IsTrigger; byte Pad0..2; uint Pad3` | 32 |
| `PhysicsMaterialData` | `physics.physics_material` (registered under its struct name like every physics component, sweep F629) | `float Friction; float Restitution` | 8 |
| `CharacterControllerData` | `physics.character_controller` | `float Radius; float Height; float MaxSlopeAngleRadians; float StepHeight; float Mass; float MaxStrength; float Padding; byte Layer; CharacterFlags Flags (byte); NativeBool RideMovingGround; PlatformLeave WhenLeavingAPlatform (byte); Vector3 Velocity; GroundState Ground (byte); byte Pad2..4; Vector3 GroundNormal; EntityHandle GroundEntity` (68 bytes natively: the 4-aligned entity handle needs no `Pad5`, `14_physics.md` as implemented) | 68 |
| `MovingPlatformData` | `physics.moving_platform` | `byte Reserved` (stays 0; having the component is what counts) | 1 |
| `JointData` | `physics.joint` (#429) | `EntityHandle Other; JointBody Body (byte); NativeBool ToWorld; NativeBool CollideConnected; JointKind Kind (byte); Vector3 Anchor; Vector3 Axis; NativeBool Limits; JointDrive Drive (byte); NativeBool Spring; byte Pad1; float MinimumAngle; float MaximumAngle; float MinimumTravel; float MaximumTravel; float AngularSpeed; float Speed; float Frequency; float Damping; float MaxForce; float MinimumLength; float MaximumLength; Vector3 OtherAnchor; Vector3 WorldOffset` | 108 |
| `AudioSourceData` | `audio.audio_source` (`12_audio.md` 2.6; registered by the engine's `audio_subsystem`, R7, R50) | `AssetRef<AudioClipAsset> Clip; float Volume; float Pitch; NativeBool Loop; NativeBool Spatial; NativeBool PlayOnStart; NativeBool OneShot; StringId Group; AttenuationModel Attenuation (byte); byte Pad0..2; float MinDistance; float MaxDistance; float Rolloff; AudioPlaybackRequest PlaybackRequest (byte); NativeBool IsPlaying; byte Pad3..4; SourceHandle Handle` (opaque 16 bytes: `VoiceId Voice; uint ClipVersion; byte Flags; byte Pad0..2`) | 88 |
| `AudioListenerData` | `audio.audio_listener` | `float Gain` (the old `Active` is the component's own switch since #427, and using it is a compile error that says so) | 4 |
| `Sprite` | `renderer.sprite` | `AssetRef<TextureAsset> Texture`, `Vector4 UvRect`, `Vector4 Colour`, `Vector2 Size`, `SpriteSpace Space` (byte), `short Layer`, `short Order` | 72 |
| `SpriteAnimationData` | `renderer.sprite_animation` | `StringId Frame`, `StringId Clip`, `float Speed`, `NativeBool Loop` | 24 |
| `CameraSettings` | `renderer.camera` | `CameraData CameraData`, `uint LayerMask`, `int Priority`, `NativeBool IsMain`, `NativeBool PostProcess` | 32 |
| `Light` | `renderer.light` | `LightData LightData` | 80 |
| `RenderSettingsData` | `renderer.render_settings` | `int Priority`, `NativeBool OverridePostProcess`, `NativeBool OverrideShadows`, `NativeBool OverrideSsao`, `NativeBool OverrideAntiAliasing`, `PostProcessSettings PostProcess`, `ShadowSettings Shadows`, `SsaoSettings Ssao`, `AntiAliasingSettings AntiAliasing` | 100 |
| `PostProcessData` | `renderer.post_process` | `NativeBool OverridePostProcess`, `NativeBool OverrideSsao`, `byte Pad0`, `byte Pad1`, `PostProcessSettings PostProcess`, `SsaoSettings Ssao` | 56 |
| `ParticleEmitter` | `renderer.particle_emitter` | `AssetRef<TextureAsset> Texture`, `Vector4 StartColour, EndColour`, `Vector3 Gravity`, `float Rate`, `uint BurstCount`, `float BurstInterval, Lifetime, LifetimeVariation, Speed, SpeedVariation, SpreadRadians, StartSize, EndSize`, `uint Seed, MaxParticles`, and `NativeBool Additive` | 120 |

**Particle bursts.** `ParticleEmitter.Default` supplies the native authoring defaults. The mirror holds
no live particles. `Particles.Emit(Entity emitter, int count)` calls `render_particles_emit` on the main
thread. Counts outside 1 to 4,096 throw `ArgumentOutOfRangeException`. A dead entity or a missing component
fails the call. A disabled emitter, an inactive object, or a pending time scale of zero ignores a valid
request. Otherwise the engine records the call's world pose for the next fixed step. Success acknowledges
the request without promising capacity. See [Particle Simulation And Drawing](02_renderer.md#particle-simulation-and-drawing).

The proposed `ScriptComponentHandle` has no managed mirror. The native `script_component` uses a custom
serialiser and has no reflection description.

**Nested renderer records.** The component hash covers each top-level field's name, kind, offset, and size.
Changing the order of two fields inside `CameraData` can therefore leave the `CameraSettings` hash unchanged.
The `[dotnet]` test in `tests/bindings/test_bindings_managed.cpp` uses `NativeStructHashProbe` to compare each
`[NativeStruct]` layout hash with its own registered native struct when the renderer is built.

| Nested type | Registered name (without `conjure.`) | Bytes |
|---|---|---|
| `CameraData` | `renderer.camera_data` | 20 |
| `LightData` | `renderer.light_data` | 80 |
| `PostProcessSettings` | `renderer.post_process_settings` | 36 |
| `ShadowSettings` | `renderer.shadow_settings` | 28 |
| `SsaoSettings` | `renderer.ssao_settings` | 16 |
| `Conjure.AntiAliasingSettings` | `renderer.anti_aliasing_settings` | 12 |

`Api/Components/Renderer/RendererMirrors.cs` and `RenderSettingsMirrors.cs` follow
`conjure/renderer/components.h` (see `02_renderer.md` 4.2). `Conjure.AntiAliasingSettings` lives in
`Api/Rendering.cs`. Each override flag replaces a whole group. A camera's `PostProcessData` can override
post-processing and SSAO. Shadows and anti-aliasing apply across views.

**Keeping the mirrors in sync.** Update the component table and the mirror in the same change as the native
struct (R48, R50, R55). The other field definitions are in `13_scene.md` 2.1, `14_physics.md` 2.3, and
`12_audio.md` 2.6. For each new mirror, add `Check<T>()` to `BindingMirrorProbe` in
`managed/Conjure.TestScripts/BindingProbes.cs` and a round trip to `samples/feature_test/assets/scripts/ComponentApi.cs`.
The managed bindings test checks each component lookup, including the unresolved renderer types in a build
without the renderer.

`ecs::entity` is `{u32, u32}` with 4-byte alignment (`09_cross_area_resolutions.md` 3, wave 2 integration), so an
entity handle inside a mirror is 4-aligned and introduces no 8-byte padding: `Parent` is 12 bytes and
`CharacterControllerData` 68, as the layout-hash test pins. Fields named `Pad<digits>` make the managed blittable
layout (what `Span<T>`, `sizeof(T)` and the get/set copies use) match the C++ struct; `Marshal.OffsetOf` is never
used (it widens bool to 4 bytes). Both layout hashes exclude padding (R61). `LightData.Pad0` reserves the
unreflected `light::entityId` field. Leave it zero in scripts. Extraction sets it in the renderer's copy.
Use `entity_get_children` for `children` (a `small_vector` with no mirror).
Before `AddComponent<T>` or `SetComponent<T>` copies a mirror, `AssetRefBinder<T>` calls `asset_ref_bind` for each
`AssetRef` field with a non-null id (R25). A null id or failed bind leaves the slot pointer null.

Amended 2026-12-17 (#239; note added 2026-12-21). This section was rewritten in place to match the code. The six
mirrors added since it was written (`Inactive`, `Sprite`, `CameraSettings`, `Light`, `RenderSettingsData` and
`PostProcessData`) joined the table, and the nested renderer records got a table of their own. The
`ScriptComponentHandle` row, a mirror that was never written, gave way to the paragraph on `script_component`
above. `CharacterControllerData`'s `MaxSlopeAngleDegrees` became `MaxSlopeAngleRadians`, `AudioSourceData`'s
padding `Pad3` to `Pad8` became `Pad3` and `Pad4`, and `SourceHandle`'s field `Voice` changed type from `ulong` to
`VoiceId`, as the native structs are. The lookup text now
says that id 0 is retried on the next access and that `RequireId()` throws, and the field kinds gain `short`,
`ushort` and STRUCT.

### 2.7 Call counters (`call_counters.h`)

```cpp
enum class native_function_id : u16 {
#define CONJURE_NATIVE_FN(group, name, ret, args) group##_##name,
#include "conjure/scripting/native_api.inl"
#undef CONJURE_NATIVE_FN
    COUNT
};
inline constexpr u32 NATIVE_FUNCTION_COUNT = static_cast<u32>(native_function_id::COUNT);

struct native_entry_descriptor { native_function_id id; std::string_view group; std::string_view name; std::string_view signature; bool ownedByBindings; };
[[nodiscard]] std::span<const native_entry_descriptor> native_entry_descriptors() noexcept;   // .inl order
[[nodiscard]] std::span<const u32> call_counters() noexcept;      // NATIVE_FUNCTION_COUNT entries; empty in Distribution
[[nodiscard]] u32 call_count(native_function_id id) noexcept;     // 0 in Distribution
void reset_call_counters() noexcept;
[[nodiscard]] std::string_view function_name(native_function_id id) noexcept;   // "transform_get_local"
```

Storage: `static std::array<u32, NATIVE_FUNCTION_COUNT> sCounters` (plain `u32`: every call but `log_write` is
main-thread, below). A function's index is its `.inl` line order, identical to the C# `NativeFunction` enum and the
manifest's `index`.

One slot is shared across threads: `log_write`, a core entry that a script may call on a worker while the main thread
logs too. Its increment, its read and its reset use a relaxed `std::atomic_ref<u32>` on the same `u32`, so the layout
and every other slot stay as they are, and the count publishes no other state. Read it live through
`call_count(native_function_id::log_write)` (C# `Diagnostics.CallCount`); read the raw span's slot only while no script
can log. `reset_call_counters()` clears that slot atomically, but the table as a whole is no snapshot (amended
2026-12-23, #83, foundation sweep L-conc-2).

---

## 3. Algorithms and flow

### 3.1 Startup: filling the table (step 16, before `script_runtime::initialise` at step 17; R27)

```
application::initialise
  14  scripting_subsystem::startup      -> script_runtime constructed; native_api() has only core entries filled
  15  modules_subsystem::startup        -> plugins may fill still-null slots by name (native_binding_desc, R36)
  16  scripting_bindings_subsystem::startup(context)
        1. context.scripting == nullptr  -> INFO "scripting disabled", return ok (nothing to fill)
        2. build binding_context from engine_context (world, scenes, physics, audio, assets, input, renderer,
           checks, modules, scripting, app) - all non-owning, nulls allowed
        3. fill_native_table(api, bindingContext):
             for each bindings-owned entry (CONJURE_BINDINGS_FOR_EACH_ENTRY):
               implementation = subsystem compiled in and context pointer non-null ? real function : stub_<entry>
               if (slot != nullptr && group is compiled in)  WARN "slot already filled, overriding"  (B3)
               if (slot != nullptr && group is compiled out)  keep (plugin-provided), continue
               slot = implementation
        4. #if !CONJURE_DISTRIBUTION: wrap_with_counters(api): for every entry with a non-null slot
             counting_thunk<Id, Fn>::sTarget = slot; slot = &counting_thunk<Id, Fn>::invoke
             (the core slots are still null here, so they are skipped; see 7)
        5. validate: every bindings-owned slot non-null, else fail(TABLE_INCOMPLETE, names) -> startup error
           (unwinds 06 3.4); the core slots are scripting's business at step 17
        6. subscribe scene_manager::on_before_unload -> script_residency.clear() when
           scene_manager::unload_leaves_nothing_alive(id, roots) answers true (3.7); store subscription
        7. context.scripting->on_core_entries_filled = wrap_with_counters
  17  scripting_subsystem::post_startup -> script_runtime::initialise:
        fill_core_native_entries -> on_core_entries_filled (counting thunks on the core slots, query_end hook)
        -> validate_native_api -> handshake (size, version, hash) -> load game assembly (its script_register_class,
        script_register_field and component_register_managed calls go through the thunks and are counted)
```

`fill_native_table` is a free function so a test can fill a stack `conjure_native_api` from a hand-built
`binding_context` with no `application`. As built, "context pointer non-null" is `group_available(group, context)`,
each group's own requirement; the `time` group (U0) needs `binding_context::app`, so such a table gets the
`time_set_scale` stub. `application` needs `app` and `config`, `save` needs `config`, `window` needs `config` and,
outside the editor, a window, and `ui` needs the UI runtime. `wrap_with_counters` is idempotent (a slot already
pointing at a thunk is skipped) so a second `startup` in tests does not double-count.

The core slots are wrapped inside `script_runtime::initialise`, once per call: `on_core_entries_filled` runs after
the core fill and before validation, the handshake and the game assembly load, so every call the load makes is
counted. A load or a hot reload refills nothing and does not run the hook, so nothing is wrapped twice; a runtime
initialised again after `shutdown()` runs it again. There is no re-wrap in `post_startup`. `begin_frame` re-wraps
only as a fallback, when `is_scope_hook_installed(api)` answers false because something refilled the core slots
outside `initialise` (`fill_core_native_entries` called on the live table by a tool or a test). `shutdown` unbinds
the hook.

### 3.2 One call end to end

```
C#  transform.Position = p
    -> TransformData local = Local;                       // Api->transform_get_local(entity.Id, &local)
    -> local.Position = p; Local = local;                 // Api->transform_set_local(entity.Id, &local)
    -> NativeCheck.ThrowIfFailed(status)                  // status >= 0: return; < 0: read last error, throw

native  counting_thunk<transform_set_local, int32_t(uint64_t, const conjure_transform *)>::invoke
    -> ++sCounters[id]; return sTarget(entity, value)
    -> transform_set_local(entity, value):
         if (!is_main_thread()) return fail(WRONG_THREAD)            // CONJURE_ASSERT in Debug too
         if (value == nullptr) return fail(INVALID_ARGUMENT, "value")
         auto *local = world.get<scene::local_transform>(marshal::to_entity(entity))   // stamps the column
         if (local == nullptr) return is_alive ? fail(COMPONENT_MISSING, "local_transform") : fail(ENTITY_NOT_ALIVE)
         *local = marshal::to_transform(*value); return 0             // memcpy after the xyzw static_assert
```

Non-structural writes go straight to the column even inside a query scope (chunks do not move while locked; this
is what `Span<T>` does). The guard checks the thread only (sweep F166): there is no phase check, because the
`OnCreate`/`OnDestroy` run by the flushes of `frame_begin`, `frame_end` and `set_mode` run with no phase
(`current_phase() == COUNT`) and must reach every entry. Managed code installs no `SynchronizationContext`, so a
`Task` continuation lands off the main thread and gets `WRONG_THREAD`. No bindings entry returns `NOT_IN_PHASE`:
`NOT_IN_PHASE` is the status of scripting's `query_begin` (`scripting_error`, 03 3.9), and the bindings enumerator
stays reserved in `bindings_error.inl`, since removing it would renumber the codes the C# side maps. A main-thread
phase guard (a "managed callback in progress" depth on `script_runtime`) is the follow-up if a main-thread
`SynchronizationContext` is ever installed.

**Physics on a switched-off object.** Once the entity and component are resolved, the bindings check the component's
own switch, `scene::disabled` and `scene::inactive`. For an object with no live body they also follow the parent links,
which can precede the inactive tag on a prefab spawned inside a query. While off, `AddForce`,
`AddForceAtPosition`, `AddTorque`, `MoveKinematic`, `Teleport`, `Sleep`, `WakeUp`, and `CharacterController.Move` return
success for valid arguments without queuing a command or changing the stored motion. The switch check
precedes the body kind check. A finite linear or angular velocity setter writes the corresponding field on
the component. With the entity off, `physics_is_sleeping` and `physics_character_is_grounded` both return zero
when the respective components are present.

The first ignored command warns with the native entry, the object's name and ID, and the reason.
The name read uses the const world and leaves the column's change version alone. The physics world tracks
warnings separately for the entity, rigid body, and character. A switch back on rearms the warning for
that part even if no command arrived while it was on.

Every entry that takes a pose checks it after its existing lookups and before it writes, queues a physics operation or
instantiates: `transform_set_local`, `transform_set_world`, `physics_teleport`, `physics_move_kinematic`, and the local
transform of `prefab_instantiate`, before both its immediate and its deferred path (amended 2026-12-23, #105, #110, code
sweep F591, F682).
Position and scale must be finite and the rotation usable (`13_scene.md` 2.1). The usual pose passes one inline test,
`pose_ready` (the six vector components summed in double are finite, and the rotation's squared length is within
`scene::ROTATION_UNIT_TOLERANCE` of 1), and is stored as supplied. Any other goes through `check_slow_pose`, which
either normalises a usable rotation into a copy or returns `-INVALID_ARGUMENT` naming the first bad field: "position (x,
y, z) must be finite", then the scale, then "rotation (x, y, z, w) is not a rotation". A refused call changes nothing,
so a bad rotation leaves position and scale as they were. `transform_set_local` reads the live component only on that
slow path, through a read that stamps nothing, and keeps an unusable rotation already on the entity when all 16 bytes
match: `Position`, `Scale` and `Translate` write the whole pose back, so they still work on an object whose rotation
needs repair, and a refused write leaves the column unstamped. `transform_set_world` lets the scene report a missing
transform before it judges the pose. `physics_raycast` and `physics_raycast_all` refuse a non-finite origin; shape
queries still require a rotation within the same tolerance. The check allocates nothing, and the 10,000-write allocation
test of `transform_set_local` is unchanged. For commands that reach it, the physics queue checks velocities,
forces, torques, and gravity and refuses non-finite values with `INVALID_ARGUMENT` (14 P18). The
shape-cast and overlap entries check their own floats and rotation; only writes through a `ComponentQuery` span bypass
every check.

`transform_get_interpolated` gives the world pose the scene draws in this frame (amended 2026-12-25, #372; until then it
gave `interpolated_transform.current`, the last step's pose, so a camera that followed a body moved in steps). Propagation
runs after `Update` and `LateUpdate`, so the entry cannot read `render_world_transform`, which still holds the last
frame. It walks up to the nearest entity, itself included, that holds `interpolated_transform`, blends that component's
two poses with the frame's `interpolationAlpha`, and carries the result down through the local transforms:

- The position comes from the composed matrices, as the picture does, so it is right below a rotated and scaled parent
  too. Rotation and signed scale compose as in `World`, since a matrix loses the axis of a mirrored scale and the
  rotation of an axis scaled to 0. A pose cannot express shear.
- It equals `World` when no entity in the chain holds the component, in a fixed step, and while interpolation is off for
  the frame (`13_scene.md` 3.4), so in the editor too before the first step after Play or Resume.
- `COMPONENT_MISSING` means no `local_transform`, as for `World`. An entity physics does not move is no error any more.

The walk allocates nothing. `physics` is not asked, so a build without that module answers the same way.

**Debug drawing checks its arguments** (amended 2026-12-25, #367). A vector or a duration that is not finite is
`INVALID_ARGUMENT` naming the argument, and so are a negative duration or radius, and a box rotation that
`scene::storable_rotation` refuses, the rule of the transform writes above; a usable rotation outside tolerance is
normalised, so it no longer stretches the box. The entries check before they look for a drawer, so a mistake shows in a
Distribution build and without a renderer too. Colours are packed in C#: `Diagnostics.Draw.Pack` refuses a channel that
is not finite, which the packing would have turned into 0, and clamps the rest to 0 to 1.

### 3.3 Structural routing while a query scope is open (R5)

```cpp
struct structural_guard {               // marshal.h; constructed per structural entry
    ecs::world &world; scripting::script_runtime &runtime;
    [[nodiscard]] bool deferred() const noexcept { return world.is_locked(); }
    [[nodiscard]] ecs::command_buffer &commands() noexcept { return runtime.deferred_commands(); }
};
```

| Entry | Unlocked | Locked (world.is_locked()) |
|---|---|---|
| `prefab_instantiate` | `scene::prefab::instantiate(scene, asset, options{ parent, rootTransform })` -> root (`13_scene.md` 3.12) | `commands().instantiate(archive)` -> reserved real id (01 D6); then `commands().add_raw<scene::parent>(root, {parent, APPEND_CHILD})`, `set<scene::local_transform>` when given; scripts inside the archive are deep-copied by `script_component`'s `ops.copy` at flush (R29); returned id is alive immediately, components appear at `query_end`; `scene.apply_hierarchy_changes` links it into the tree the same frame (13 3.7) |
| `prefab_instantiate_many` | `scene::prefab::instantiate_many` | one `instantiate` command per root (same buffer, same flush) |
| `entity_duplicate` | `scene::duplicate_subtree(entity)` (R55) | `-STRUCTURE_LOCKED`, nothing recorded: capturing a subtree is refused on a locked world (`entity_archive::capture`), so the copy has no command form; scripts duplicate outside the scope (sweep F165; a deferred form is planned, 11) |
| `entity_create_many` | `scene::create_entities(count, NULL_ENTITY, parent, out)` (R55) | `count` x `commands().create_entity()` + `add<scene::local_transform>` + parent |
| `transform_set_parent_ex` | `scene::set_parent(child, parent, keepWorld, index)` | `scene::deferred_set_parent(commands(), child, parent, keepWorld, index)` (`13_scene.md` 3.7/4.3, R55): records `set_raw/add_raw/remove_raw<parent>`, the `keepWorld` local transform and `transform_dirty`; `scene.apply_hierarchy_changes` (TRANSFORM, same frame) rebuilds `children` and depth tags without a WARN |
| `entity_set_enabled`, `set_tag`/`set_layer` without the component | `add`/`remove` | `commands().add_raw/remove_raw` |
| `entity_destroy` (core-owned) | per 03 3.4 | scripting's own entry defers already |
| `scene_request_*` | request applied at FRAME_BEGIN (never structural now) | identical |

The buffer is `script_runtime::deferred_commands()` (one `ecs::command_buffer` owned by the runtime, required of
03 by this document, see 8); `query_end` flushes it, and 03's "scope still open at phase end is force-closed"
flushes it too. Commands on an entity dead at flush are skipped and counted (01 6). A locked request whose
result cannot be expressed as commands (`entity_duplicate` today) returns `-STRUCTURE_LOCKED`.

Generic component writes check a pose too (amended 2026-12-23, #105, #110, code sweep F591, F682). `component_add` and
`component_set` are core entries, and scripting does not depend on scene, so the bindings put interposers in front of
them that check a `scene::local_transform` payload first, also for an id reserved in the open scope, before the core
entry applies or queues it. The payload is copied before it is read, since a caller's pointer need not be aligned. A
refused pose records `-INVALID_ARGUMENT` with the reason and is counted once without reaching the target, because the
interposer sits outside the counting thunk; a rotation outside tolerance is normalised in the copy; every other
component passes through unchanged. The scene is looked up once per call. A core entry that fails for a missing or
duplicate component records no error, so the C# side reads the detail only when the status is `INVALID_ARGUMENT` and the
message starts with this entry's name, and the interposer clears a last error left by the same entry when the core entry
fails: an earlier refusal is never given as the reason for a later failure. It compares
the resolved component id, not the C# type, so a script's own mirror of `LocalTransform` gets the same
`InvalidOperationException`, "... rejected <T>: <reason>", and on a reserved entity the hint that the entity will exist
when the query closes and needs a valid pose.

A script's write of `Parent` keeps the hierarchy right (amended 2026-12-25, #283). An add and a remove fire the scene's
observers. A set of a live component fires none, so the interposer reads the old link, forwards the call, and on success
hands both to `scene::repair_reported_parent_write` (`13_scene.md` 3.7): the lists are repaired before the frame's
transforms, also inside a query scope, and the local transform stays. The WARN names the calling script and comes once
per script type and loaded assembly: `ScriptCall` notes the class whose callback runs, nested callbacks and UI handlers
included, and `Entity.AddComponent`, `SetComponent` and `RemoveComponent` report through it. The native hook keeps its
WARN of once per frame only for a caller without the .NET host.

`entity_spawn` checks every supplied local transform, with the caller's stride or a broadcast, before it binds an asset,
reserves an id or creates an entity; a bad one is `-INVALID_ARGUMENT` "components[i]: ..." and nothing is created.
Nothing is staged unless a rotation needs normalising; the first such row copies every row into the per-part staging
buffer, and a broadcast stays a broadcast. The caller's memory is never changed, and each row is copied into an aligned
local before it is read (amended 2026-12-23, #105, #110).

### 3.4 Error propagation to managed exceptions

1. Native entry fails: `fail(code, detail)` formats `"<entry>: <detail>"` into the 512-byte buffer, stores the
   code, returns `-code`; in Debug one `CONJURE_LOG_DEBUG(LOG_BINDINGS, ...)` per entry per frame (bit in
   `std::bitset<NATIVE_FUNCTION_COUNT>`, cleared in `begin_frame`) so a dead-entity loop cannot flood the console.
2. `NativeCheck.ThrowIfFailed(int status)`: `status >= 0` returns; otherwise `diagnostics_last_error` into a
   `stackalloc byte[512]`, then `throw BindingStatusMap.Create((BindingStatus)(-status), message)`: `ENTITY_NOT_ALIVE ->
   EntityNotAliveException`, `ASSET_NOT_LOADED -> AssetNotLoadedException`, `NOT_SUPPORTED -> NotSupportedException`,
   `WRONG_THREAD/NOT_IN_PHASE/STRUCTURE_LOCKED -> InvalidOperationException`, `INVALID_ARGUMENT -> ArgumentException`,
   `NOT_FOUND/SCENE_NOT_FOUND -> KeyNotFoundException`, rest -> `ConjureNativeException { BindingStatus Status; }`.
   Since U1 (amended 2026-12-16) the UI statuses come first: `READ_ONLY -> UiReadOnlyException` (through
   `Conjure.Ui`'s `UiStatusMapping`), `INSTANCE_NOT_ALIVE -> UiInstanceNotAliveException`, `CONTRACT_MISMATCH ->
   UiContractMismatchException`; `KIND_MISMATCH` takes the rest's `ConjureNativeException`.
3. The exception unwinds to the `[UnmanagedCallersOnly]` guard of the phase (03 D11): logged with class and
   callback, consecutive-fault counter, disabled after three. Nothing crosses the boundary.
4. Predicates never throw on dead entities (B11): `IsAlive`, `HasComponent`, `IsPlaying`, `IsSleeping` return
   `false` on `-ENTITY_NOT_ALIVE`; `GetChildren` and `FindBy*` return 0.

### 3.5 Incrementing and reading a counter

Increment: `counting_thunk<Id, Ret(Args...)>::invoke(Args... args) { ++sCounters[Id]; return sTarget(args...); }`, one
plain `u32` increment (a relaxed atomic one for `log_write`, 2.7; amended 2026-12-23, foundation sweep L-conc-2),
blittable args forwarded by value, inlined target call through a static pointer. Read: C++
`bindings::call_count(native_function_id::transform_set_local)` or the span; C#
`Diagnostics.CallCount(NativeFunction.TransformSetLocal)`. On frame 600 the `feature_test` `FeatureChecklist` script
reports the informational `feature_test.call_counts`, whose detail names every entry not called so far; it fails nothing
and never reads the exclusions. The gate is `tests/downloaded/test_feature_test_scene.cpp` (10): it reads the native
span after its 600-frame run and applies `tests/binding_exclusions.json`. The core slots get their thunks inside
`script_runtime::initialise` (3.1 step 7), so the handshake and the game assembly load are counted too.
`reset_call_counters()` is called by `headless_engine` fixtures between cases. Overflow at 2^32 is irrelevant (10k
calls/frame = 119 h).

### 3.6 Regenerating `NativeApi.g.cs` and checking it

`tools/generate_native_api.py` (defaults: `--inl engine/include/conjure/scripting/native_api.inl --out-cs
managed/Conjure.Managed/Generated/NativeApi.g.cs --out-hash engine/include/conjure/scripting/native_api_hash.h
--out-manifest docs/generated/native_api_manifest.json`; `--check` diffs the committed outputs instead of writing
them; the `--status engine/include/conjure/bindings/bindings_error.inl` option that emits `BindingStatus.g.cs` is
the wave-4 extension of step 2 in section 9) (no Python at build time; outputs are committed). It parses the `CONJURE_NATIVE_FN` lines, maps C types to C#
(`uint64_t -> ulong`, `const char * -> byte*`, `conjure_transform * -> TransformData*`, ...), emits the
`delegate* unmanaged<...>` fields in order, the `NativeFunction` enum, `UiNativeApi.g.cs` with its index list and
layout hash, `BindingStatus.g.cs`, `BindingStatusNames.g.cs`, and the manifest
`{ "hash", "version", "entries": [{ "index", "group", "name", "returns", "args": [{"type","name"}], "signature" }] }`
where `signature` is the normalised `"<ret> <args>"` text (single spaces, `*` hugging the name), the same
normalisation `native_entry_descriptors()` applies to the stringified macro arguments. Checks: CTest
`conjure_scripting_api_generated_up_to_date` (03) compares all six outputs with the committed files. The doctest
`test_generated_manifest_matches` compares the committed manifest (via `core::json`) with `native_entry_descriptors()`
and `CONJURE_NATIVE_API_HASH` on count, order, names, groups, signatures and hash.

Amended 2026-12-29 (#461). The table adds `physics_ignore_collision`, `physics_sleep`,
`physics_shape_cast_all`, `audio_fade_to`, `audio_set_group_paused`, and `scene_keep`. `audio_fade_to` is real without
an audio engine (audio disabled) as well, where it sets the target volume at once. The rest of its group keeps the stubs
of B3 there. List casts return the count within the larger of 1,024 and the requested capacity. Only the hits that fit
are copied out. Stick helpers read the existing snapshot. Trigger stays use collision dispatch.

### 3.7 Asset residency from scripts (B9)

Amended 2026-12-29 (#393). A serialised `AssetRef<PrefabAsset>` field requests the prefab before
`OnCreate`, but completion of the scene's `asset_load_batch` does not guarantee that the prefab is ready.
Check `IsLoaded` before calling `Prefab.Instantiate`. Spawning an unloaded prefab fails with
`ASSET_NOT_LOADED`. Reading the reference (`asset_ref_get`) never starts a load.

**Field holds.** Before creating managed instances, `script_asset_holds::prepare` collects asset IDs
from the new scripts' fields and lists. It dispatches one level of the prefab graph at a time, including
references in the prefabs' scripts. It queues each ID once per pass, so a cycle terminates. Scene IDs
remain export references, but this walk never requests the scene or its dependencies. `Scene.Load`
requests the level when the game needs it.

The creation batches in one `script_runtime::flush_pending` share the asset manager's blocking deadline
(30 seconds by default). With an application progress callback the wait budget is at most 25 seconds.
Work already running on the caller can take longer. A timeout warns with the script or prefab name,
field, and asset ID, leaves the request on the asynchronous queue, and lets creation proceed.

The scripting subsystem updates field holds at the beginning and end of a frame. Managed `EndFrame`
publishes changed references through `asset_update_script_refs`, including edits inside a list. An empty
snapshot supersedes the saved values too. New assignments load asynchronously. Rebuilding from live
owners drops unreachable graphs, even cycles. During scene replacement the holds cover the outgoing
`OnDestroy` calls. The refresh accounts for writes to kept roots before collecting unused assets.
To defer a large asset, leave it out of the initial fields, lists, and reachable prefabs and assign
it when needed.

**Explicit holds.** `asset_load(id, typeId, priority)` checks a nonzero type ID against the known type
(`ASSET_TYPE_MISMATCH` on disagreement). `Load()` requests the asset asynchronously. `LoadBlocking()`
waits on the caller. Both use one `script_residency` handle per UUID, shared by all scripts. Repeating
`Load()` on a held asset does nothing. One `Release()` removes that explicit hold. It leaves the field
holds and the permanent slot intact.

A reload keeps the published payload usable (amended 2026-12-23, code sweep F661): `IsLoaded` answers true while the
slot is `LOADED` or `RELOADING`, and a spawn takes the payload published at the call, so a reload that ends between the
check and the call gives the new version. `IsLoaded` reads residency and type in one call and answers false on another
type; `State` and `Version` still throw there. A module change is the exception. It strips the component values that ran
the module's code out of the cached payload (`asset_slot::componentValuesStripped`), and until a read succeeds
`asset_ref_get` answers 1 instead of 0: `State` and `Version` still read, `IsLoaded` is false, and a spawn fails with
`-ASSET_NOT_LOADED` naming the prefab. When that read fails, scripts see `FAILED`, although the manager keeps the
incomplete payload for a retry at the next module change, and `LoadBlocking` refuses it before it takes a hold. Scene
loads from the asset, placing, comparing and reverting a prefab, and the editor's Apply refuse such a payload too (#376,
`13_scene.md` 3.12).

**Lifetime of explicit holds** (amended 2026-12-29, #461). `asset_load` takes no entity. The bindings
subsystem cannot attribute a request to a scene, so its `on_before_unload` subscription clears
`script_residency` only when `scene_manager::unload_leaves_nothing_alive` returns true. That happens
when the departing subtrees cover the world or in the final `SCENE_ID_AUTHORED` pass with no kept roots.
Another scene, an unsaved entity, or a root spawned by a script can keep the explicit holds through an
individual unload. A kept root does the same across replacement.

Stopping Play restores a snapshot without an unload, so the explicit holds survive. The bindings
subsystem clears them at shutdown. A game that streams levels additively should call `Release()`
when the last user finishes with an asset. Collection can free the payload once all owners let go.
Per-scene explicit holds remain backlog ticket #241.

### 3.8 Audio commands through component fields (B8)

`audio_play(entity)`: `world.get<audio::audio_source>(target)` (missing -> `COMPONENT_MISSING`), then
`source->playbackRequest = audio_playback_request::PLAY` (stamps the column). `engine.audio_sync` (SYNC) walks
`changed<audio_source>` chunks, issues the mixer command for each non-NONE request, resets it to NONE and writes
`isPlaying`; `engine.audio_finish_one_shots` (FRAME_END) writes `isPlaying = false` when a voice ends (`12_audio.md`
8, R50).

Amended 2026-12-29 (#461). PLAY releases the old voice and starts a new one.
A fade requested after PLAY follows the new voice. With no audio engine, a fade sets the source
volume immediately. Group pause needs an audio engine. Hash zero selects the master group.
An unknown group returns `NOT_FOUND`.

`audio_play_one_shot` requires a LOADED clip and calls
`audio_engine::play(clipRef, play_params{ retain = false, spatial = position != nullptr, volume, pitch, group =
find_group(groupHash) })` followed by `set_position` when a position is given; the audio engine owns that voice and
releases it in `end_frame()`.

---

## 4. Public API (`engine/include/conjure/bindings/`)

### 4.1 Headers

| Header | Main types |
|---|---|
| `log_category.h` | `CONJURE_DECLARE_LOG_CATEGORY(LOG_BINDINGS)` (defined in `log_category.cpp` as `"bindings"`) |
| `bindings_error.h` (+ `bindings_error.inl`) | `bindings_error`, `bindings_error_name`, `CONJURE_DECLARE_ERROR_CATEGORY`, `to_status`, `fail`, `last_error_code`, `last_error_message`, `clear_last_error` |
| `native_api_entries.h` | `CONJURE_BINDINGS_FOR_EACH_ENTRY(X)` filtered X-macro, `CONJURE_BINDINGS_OWNS_GROUP(group)`, declarations of every owned entry (`int32_t transform_get_local(uint64_t, conjure_transform *)` ... in `namespace conjure::bindings::entries`) and their stubs (`namespace stubs`), `binding_context`, `fill_native_table`, `wrap_with_counters` |
| `call_counters.h` | `native_function_id`, `NATIVE_FUNCTION_COUNT`, `native_entry_descriptor`, `native_entry_descriptors`, `call_counters`, `call_count`, `reset_call_counters`, `function_name`, `counting_thunk` |
| `marshal.h` | `namespace marshal`: `to_entity/from_entity`, `to_uuid/from_uuid`, `to_vec2/3/4`, `to_quat/from_quat`, `to_mat4`, `to_transform/from_transform`, `read_utf8(const char *, int32_t) -> result<std::string_view>`, `write_utf8(std::string_view, char *, int32_t) -> int32_t`, `write_entities(std::span<const ecs::entity>, uint64_t *, int32_t) -> int32_t`, `rgba_to_color`, `structural_guard`, `layout static_asserts` |
| `bindings_subsystem.h` | `class scripting_bindings_subsystem final : public engine::engine_subsystem`, `script_residency` |
| `bindings.h` | umbrella |

Private (`engine/src/bindings/`): `bindings_subsystem.cpp`, `call_counters.cpp`, `bindings_error.cpp`, `marshal.cpp`,
`native_api_fill.cpp` (fill, stubs, counter wrap), one `entries_<group>.cpp` per group of 2.3 (`entries_game.cpp` holds
`save`, `application`, and `window`, `entries_render.cpp` also `rendering`, `entries_mesh.cpp` the `render_mesh_*`
entries, `entries_spawn.cpp` `entity_spawn`), `log_category.cpp`, `README.md`. An `entries_*.cpp` whose module is
compiled out (physics, audio, the camera entries) is not built, and the fill gives its slots stubs.

### 4.2 Key signatures

```cpp
namespace conjure::bindings {

    struct binding_context {                          // non-owning view of engine_context; nulls mean "stub"
        ecs::world *world = nullptr;
        ecs::component_registry *components = nullptr;
        scene::scene_manager *scenes = nullptr;
        physics::physics_world *physics = nullptr;
        audio::audio_engine *audio = nullptr;
        assets::asset_manager *assets = nullptr;
        assets::asset_database *assetDatabase = nullptr;                // asset_path_of; null in cooked projects
        platform::input *input = nullptr;
        platform::window *window = nullptr;           // cursor mode, clipboard
        renderer::renderer *renderer = nullptr;       // rendering_*; null = one sample and the default anti-aliasing
        renderer::debug_draw *debugDraw = nullptr;    // diagnostics_draw_*; null = silent success
        engine::diagnostics::check_registry *checks = nullptr;
        const modules::module_registry *modules = nullptr;
        scripting::script_runtime *scripting = nullptr;
        const engine::frame_stats *stats = nullptr;
        const engine::engine_time *time = nullptr;    // the frame index of diagnostics_check records
        const renderer::render_defaults *renderDefaults = nullptr;      // render_resolve_settings
        engine::application *app = nullptr;           // as built (U0): time_set_scale's request_time_scale; application_quit
        ui::ui_runtime *ui = nullptr;                 // U1: the ui_* entries
        const engine::project *project = nullptr;     // save_get_directory, the window's defaults
        const engine::engine_config *config = nullptr;
        detail::mesh_assignments *meshAssignments = nullptr;            // render_mesh_set_asset; the subsystem's own
        [[nodiscard]] static binding_context from(const engine::engine_context &context) noexcept;
    };

    /// <summary>Fills every bindings-owned slot (real or stub). Idempotent; never touches core-owned slots.</summary>
    [[nodiscard]] core::result<void> fill_native_table(conjure_native_api &api, const binding_context &context);

    /// <summary>As built: whether a group's real implementations have what they need in 'context' (3.1 step 3);
    /// "time" needs app (U0). Unknown groups are never available.</summary>
    [[nodiscard]] bool group_available(std::string_view group, const binding_context &context) noexcept;

    /// <summary>Wraps every non-null slot with a counting thunk (no-op in Distribution). Idempotent.</summary>
    void wrap_with_counters(conjure_native_api &api) noexcept;

    class script_residency { /* flat_hash_map<uuid, asset_handle>; hold(id, handle), release(id), clear(), size() (B9) */ };

    class scripting_bindings_subsystem final : public engine::engine_subsystem {
        private:
            binding_context mContext = {};
            script_residency mResidency = {};
            std::unique_ptr<detail::mesh_assignments> mMeshAssignments{};   // render_mesh_set_asset's waiting loads
            core::event_subscription mUnloadSubscription = {};
            bool mFilled = false;

        public:
            scripting_bindings_subsystem();
            ~scripting_bindings_subsystem() override;

        public:
            [[nodiscard]] std::string_view name() const noexcept override;           // "bindings"
            [[nodiscard]] core::result<void> startup(engine::engine_context &context) override;   // 3.1
            void begin_frame(engine::engine_context &context) override;              // clears per-frame log bits, last error; applies finished mesh loads; re-wraps after a core refill outside initialise (3.1)
            void shutdown(engine::engine_context &context) override;                 // unbinds on_core_entries_filled; residency.clear(); safe after failed startup
            [[nodiscard]] const binding_context &context() const noexcept;
            [[nodiscard]] script_residency &residency() noexcept;
    };

    template <native_function_id Id, typename Fn> struct counting_thunk;                 // specialised on Ret(Args...), 3.5
}
```

`register_systems` is not overridden: bindings add no scheduler systems (audio requests ride the engine's SYNC system, B8).

### 4.3 C# files owned by this module (`managed/Conjure.Managed/`)

```
Interop/Records.cs               as built, beside scripting's records: the mirrors of 2.4 (UuidData, RayQuery, ShapeQuery, RaycastHit, AssetInfo, ModuleRecord, FrameStatsBlock, SpawnComponent, SpawnDesc)
Interop/BindingStatusNames.g.cs  GENERATED from bindings_error.inl (the BindingStatus enum is in Conjure.Ui since U1)
Interop/NativeCheck.cs           ThrowIfFailed, ReadLastError, BindingStatusMap
Interop/BindingExceptions.cs     EntityNotAliveException, AssetNotLoadedException (ConjureNativeException is in
                                 Conjure.Ui since U1; TypeForwards.cs forwards it, BindingStatus and Color)
Interop/Utf8Marshal.cs           Encode(ReadOnlySpan<char>, Span<byte>) with pooled fallback, Read(needed-length protocol)
Api/Transform.cs Rigidbody.cs CharacterController.cs Physics.cs LayerMask.cs RaycastHit.cs
Api/AudioSource.cs Audio.cs Prefab.cs Scene.cs Input.Bindings.cs (partial) Entity.Hierarchy.cs (partial)
Api/AssetRef.cs AssetId.cs AssetTypes.cs (IAssetType + tags) AssetState.cs
Api/Diagnostics.cs (Check, Draw, Stats, CallCount) Modules.cs (Registry, ModuleInfo)
Api/Components/Scene/*.cs Physics/*.cs Audio/*.cs Renderer/*.cs   the mirrors of 2.6 (LocalTransform stays scripting's)
Api/Rendering.cs RenderSettings.cs MeshRenderer.cs Camera.cs     AntiAliasingSettings and Rendering, the resolved settings, the facades
Api/Entity.Spawn.cs Application.cs GameWindow.cs                 entity_spawn, application_quit, window_*
Api/Components/NativeBool.cs StringId.cs
```

Shared, scripting-owned and consumed here: `Interop/NativeApi.g.cs` (whole table), `NativeBridge`, `Records.cs`,
`FrameBlock.cs`, `Attributes.cs` (`[NativeComponent]`), `Dod/ComponentType.cs` (layout hash), `Runtime/NameHash.cs`.
`Conjure.TestScripts` gains the binding probes the `[dotnet]` cases of 10 load (no xunit project, 08 5.3). The csproj
lists every file explicitly (03 3.10).

---

## 5. Threading and ownership

- **Threading.** Every bindings-owned entry runs on the main thread inside one of the `EXCLUSIVE` scripting systems
  (seven since U1; R27, 03 D10) or the flushes of `frame_begin`, `frame_end` and `set_mode`; `WRONG_THREAD` off the main
  thread, the only check (3.2: no entry returns `NOT_IN_PHASE`). The world is unlocked there (01 4.7) except inside a
  DOD scope (B7). Counters, the last-error buffer and the per-frame log bits are plain statics because nothing else
  touches them; the one exception is the `log_write` counter, which that core entry bumps from any thread through an
  atomic reference (2.7); `module_registry` reads happen at a sync point (07 4.6); debug draw appends are mutex-guarded
  by the renderer. No bindings code runs on a job thread; no threads are created. Amended 2026-12-10 (doc 19 binding):
  U1 adds a seventh `EXCLUSIVE` scripting system, `scripting.ui_dispatch` (UPDATE, before `scripting.update`), which
  delivers UI events to Game scripts and is needed with or without UI scripts; the `ui` entries UI scripts call run
  inside `engine.ui_update`, an `EXCLUSIVE` engine system in SYNC (19 4.3, 9.10, 9.11).
- **Ownership.** `engine::application` owns the subsystem (step 16); the subsystem owns `script_residency` and one
  event subscription. `binding_context` pointers are non-owning and stable from `initialise()` to `shutdown()`
  (06 2.5). Thunk targets point into `conjure_scripting`/`conjure_bindings` code, never into managed memory (03 D9).
  `conjure_native_api` is owned by `script_runtime`; bindings only writes slots. Nothing native is referenced from
  C# after a call returns except the opaque, never-freed `asset_slot *` in `AssetRef<T>.Slot` (05).
- **Re-entrancy.** Entries never call back into managed code; scripts created by `prefab_instantiate` are
  instantiated by the runtime's `flush_pending` of the current phase (03 3.3), not inside the binding call.

---

## 6. Failure handling

| Situation | Behaviour |
|---|---|
| Dead or null entity to any entity-taking entry | `-ENTITY_NOT_ALIVE`; predicates return 0; Debug log once per entry per frame |
| Entity lacks the component (`rigid_body`, `audio_source`, `character_controller`, `local_transform`) | `-COMPONENT_MISSING` naming the component |
| Body request the entity's kind of body cannot take (force or torque on a non-dynamic body, velocity on a static body, `physics_move_kinematic` on anything but a kinematic body without `KINEMATIC_MOVES_WITH_TRANSFORM`; `physics_error::WRONG_BODY_KIND`, 14 P18) | `-INVALID_ARGUMENT`, C# `ArgumentException`; nothing is queued and the `rigid_body` mirror is not written. A body still pending accepts the request and the push drops it, counted in `physics_stats::droppedCommands` |
| Subsystem compiled out / disabled / backend cannot answer (e.g. `physics_*` with `CONJURE_WITH_PHYSICS=OFF`, `asset_path_of` on a cooked pack; the `null` window answers clipboard and cursor calls, R57) | stub returns `-NOT_SUPPORTED` naming the entry; C# `NotSupportedException`; counter still increments. A facade's `Exists` (`AudioSource`, `Rigidbody`, `CharacterController`, `Camera`) answers false when its component type does not resolve (not registered, or a drifted mirror), while `Entity.HasComponent<T>` keeps throwing and drift logs a native ERROR, so a drifted mirror stays loud (sweep F676) |
| Null pointer with non-zero length, negative capacity, enum out of range, `count < 0` | `-INVALID_ARGUMENT` |
| Pose with a non-finite position or scale, or a rotation that is non-finite or 1e-6 long or less, to a transform, teleport, kinematic, prefab, spawn or generic `LocalTransform` write; a non-finite raycast origin | `-INVALID_ARGUMENT` naming the field and its value, nothing written, queued or created (the generic writes return 0 and record it; C# `InvalidOperationException`); a usable rotation off unit length is normalised instead (3.2, 3.3; amended 2026-12-23, #105, #110) |
| Output buffer too small (strings, arrays) | writes what fits, returns the full needed length/count; never an error |
| Structural request inside a query scope | deferred to `deferred_commands()` (B7); `-STRUCTURE_LOCKED` only for a request with no command form |
| Request on an entity dead at flush time | skipped and counted in `flush_report::skipped` (01), DEBUG log |
| Prefab asset without a complete published payload (never loaded, or stripped by a module change, 3.7) / wrong type / payload not an archive | `-ASSET_NOT_LOADED` / `-ASSET_TYPE_MISMATCH` / `-PREFAB_INVALID` |
| `asset_load_blocking` inside a frame | permitted on main (R23), `WARN` once per frame in Development, `TIMEOUT` -> `-INTERNAL` with the assets message |
| Scene path unknown | `-SCENE_NOT_FOUND`; `scene_request_unload` of a scene not loaded is a no-op returning 0 |
| Layer name unknown / module name unknown / asset path unknown | `-NOT_FOUND` |
| Wrong thread | `-WRONG_THREAD` (+ `CONJURE_ASSERT` in Debug); a main-thread call outside a script phase is served (3.2), `NOT_IN_PHASE` is reserved |
| `fill_native_table` leaves an owned slot null (only possible with a broken build of `entries_*.cpp`) | `TABLE_INCOMPLETE` error from `startup`; application startup unwinds (06 3.4) |
| Plugin `native_binding_desc` names a bindings-owned slot | bindings overrides it at step 16 with a `WARN` naming the module (B3) |
| Component mirror layout drift | `component_lookup_type` logs an error once and returns 0 for a size or top-level layout mismatch. `RequireId()` throws `InvalidOperationException`. The managed bindings tests check nested renderer records separately (2.6). |
| Generated files stale | `conjure_scripting_api_generated_up_to_date` and `test_generated_manifest_matches` fail; the handshake would report `ABI_MISMATCH` at runtime |

All asserts compile out in Distribution; every asserted path also returns a status. The module never throws or
catches; `core::result` is used only by `startup`/`fill_native_table`.

---

## 7. Headless and null behaviour

Bindings have no backend of their own. With `null` platform/rhi/audio backends and `null_script_host` (03 7) every
group has real implementations (Jolt runs headless; `null_backend_stats` records play requests after
`engine.audio_sync`; assets use `memory_file_system`; the `null` window keeps clipboard text, cursor mode and gamepad
names in memory, `11_platform.md` 3.5, so `input_clipboard_*`, `input_set/get_cursor_mode` and `input_gamepad_name`
are real implementations there too, R57); only `diagnostics_draw_*` are silent successes when `renderer == nullptr`
and `asset_path_of` is `NOT_SUPPORTED` on a cooked pack without a path table. Because the
null host never calls back, a C++ test exercises an entry by calling through the table it just filled:

```cpp
conjure::testing::headless_engine engine(headless_engine_desc{}.with_subsystem<scripting_bindings_subsystem>());
conjure_native_api &api = engine.context().scripting->native_api();
const uint64_t player = api.entity_create(u8"Player", 6);
conjure_transform local = {};
CHECK(api.transform_get_local(player, &local) == 0);
local.position.y = 3.0f;
CHECK(api.transform_set_local(player, &local) == 0);
CHECK(bindings::call_count(native_function_id::transform_set_local) == 1);
```

Without an application, `fill_native_table(api, context)` over a `binding_context` built from a bare `ecs::world`
+ `scene::scene_manager` + `asset_manager` exercises the same code with every other pointer null (stubs). The
`[dotnet]` integration tests (`test_bindings_managed.cpp`) drive the C# facades through `Conjure.TestScripts`
and are skipped without the SDK, which CI treats as a failure where the SDK is installed (08 3.2).

---

## 8. Integration points

**Needs from `scripting` (03):** the `.inl` section and record block reserved for bindings (03 2.1, R54);
`script_runtime::deferred_commands() -> ecs::command_buffer &` (the buffer `query_end` flushes, R5) and
`script_runtime::current_phase()` (both in 03 4 now, R54; the entries do not check the phase, 3.2);
`script_runtime::on_core_entries_filled` (the core slots' counting wrap, 3.1) and `set_entity_name_source` with
`entity_name_source` (the scene's names for the core `entity_*` entries, 2.3);
`generate_native_api.py` extended with `--status` (`--out-manifest` exists since wave 3); `[NativeComponent]` and `ComponentType<T>` hashing per B10 (03 3.9, R61); `NameHash`; `null_script_host`.

**Needs from `core` (10):** the x,y,z,w quaternion storage guarantee in `core/math` (B5, R58; otherwise mirrors need an explicit
`NativeQuaternion` and transforms stop being memcpy-able) with a `static_assert`/`offsetof` check in `tests/core/test_math.cpp`;
the byte-level `type_info::layout_hash()` definition (`10_core.md` 2.11), which the `[dotnet]` mirror cases compare with
C# against the live native hash, not stored test vectors (08 5.3); `flat_hash_map<uuid, ...>`,
`event_subscription`, the error-category macro.

**Needs from `ecs` (01):** `world::get<T>` stamping, `*_raw`, `is_locked`, `command_buffer::instantiate/create_entity/
add_raw/set_raw/remove_raw`, `entity_archive::capture`, `component_registry::find`.

**Needs from `scene` (`13_scene.md`, R55):** hierarchy API (`set_parent`, `tree().parent_of/children_of/root_of`,
`name_of/set_name`, `guid_of/find_guid`, `find_by_tag/find_by_layer`, `create_entities(count, NULL_ENTITY, parent, out)`,
`structure_version`); `deferred_set_parent(command_buffer &, child, parent, keepWorld, index)` and
`duplicate_subtree(entity)` (13 4.3); `prefab::instantiate(scene, asset, instantiate_options{ parent, rootTransform })`
returning the root and `prefab::instantiate_many`; the `prefab_instance { asset_ref<prefab_asset> prefab }` layout
(24 bytes; the carrying entity is the instance root); `scene_manager::request_load(asset_id, mode)` /
`request_unload(scene_id)` / `is_loaded` / `is_load_pending(asset_id)` / `loaded_scenes()` (`loaded_scene_info::path`
is the string the `scene_*` entries return; path arguments resolve through `asset_manager::find(path)`),
`on_before_unload` with `unload_leaves_nothing_alive` (3.7), `scene::find_by_name` (world order, 2.3).

**Needs from `physics` (`14_physics.md` 4.2, R49):** entity-keyed `physics_world` API: `set_linear/angular_velocity`
(reads come from the `rigid_body` mirror), `add_force(_at)`, `add_impulse(_at)`, `add_torque`, `add_angular_impulse`
`add_velocity_change`, `add_acceleration` (the `conjure_force_mode` mapping, and when it reads the mass, is 14 8),
`move_kinematic`, `teleport`, `is_sleeping`, `wake`, `gravity()/set_gravity`, `raycast`, `raycast_all(span<hit>)`,
`shape_cast`, `overlap_sphere/box(span<entity>)`, `layers().find/name/collides` (from the project's
`extensions.physics_layers`), `character_move`, `character_ground`; component field lists are 14 2.3 and the mirrors of
2.6 follow them (R48).

**Needs from `audio` (`12_audio.md`) and the engine's `audio_subsystem` (R7, R50):** the `audio_source` fields
`playbackRequest : audio_playback_request` and `isPlaying : bool` (12 2.6; hidden, never serialised); `engine.audio_sync`
consumes requests and writes `isPlaying`; `audio_engine::play(clipRef, play_params)`, `find_group(string_id)`,
`set_group_gain(group_id, f32)` / `group(group_id)->gain`, `set_master_gain` / `group(MASTER_GROUP)->gain`,
`audio_clip::duration_seconds()` from the payload.

**Needs from `assets` (05 8):** `asset_manager::load(id, priority) -> asset_handle`, `load_blocking`, `bind_slot(id)`,
`state_of`, `type_of`, `version_of`, `find(path)`, `path_of(id)` (dev; cooked packs without a path table ->
`NOT_SUPPORTED`), `make_asset_type_id`.

**Needs from `platform` (`11_platform.md`, R56, R57):** `input::inject(event)` on both backends,
`window::set_cursor_mode/current_cursor_mode`, `window::clipboard_text/set_clipboard_text` and `window::gamepad_name(index)`
(all implemented in memory by `null_backend`; `CLIPBOARD_UNAVAILABLE`, an empty clipboard or a refused read, makes
`input_clipboard_get` answer `""`, 2.3); `button_action` and `cursor_mode` values are passed through unchanged.
**From `modules` (07):** the
`module_registry` getters of 4.6; the scripting consumer applies `native_binding_desc` at step 15 (B3 decides precedence at 16).

**Needs from `engine` (06):** `engine_subsystem`, `engine_context` including `const frame_stats *stats` (06 2.5, R51),
`check_registry::report`, `debug_overlay_layer::draw_text` (non-Distribution); `editor/main.cpp` and `runtime/main.cpp`
call `application.add_subsystem(std::make_unique<scripting_bindings_subsystem>())` before `initialise()` (06 3.4 step 16).

**Offers:** a complete `conjure_native_api` to `scripting` before `initialise`; `call_counters()` to `08_testing` 7.2
and `samples/feature_test`; `Conjure.Diagnostics.Check` to every sample script; the facades of 2.5 to game code and
`Conjure.Templates/Game/assets/scripts/Player.cs`; `fill_native_table` + `binding_context` to other modules' tests;
`docs/generated/native_api_manifest.json` to the tests that hold the table to the generated C# (3.6, 10). The manifest
is not an input of the `editor-ai-control` skill generator (`tools/generate_agent_skills.py` reads only the editor's
protocol dump and help text): a reference of the native scripting API belongs to the documentation's C# generator.

CMake: `conjure_add_module(bindings SOURCES ... PUBLIC_DEPS conjure_scripting conjure_scene conjure_assets
conjure_engine PRIVATE_DEPS conjure_modules $<$<BOOL:${CONJURE_WITH_PHYSICS}>:conjure_physics>
$<$<BOOL:${CONJURE_WITH_AUDIO}>:conjure_audio> $<$<BOOL:${CONJURE_WITH_RENDERER}>:conjure_renderer>)`; the module is
excluded when `CONJURE_WITH_SCRIPTING=OFF`. `conjure_add_test_module(bindings ENGINE SOURCES ...)`.

---

## 9. Implementation plan (ordered; each step lands with its tests green)

1. `log_category.h`, `bindings_error.h/.inl/.cpp`, `marshal.h/.cpp` (layout `static_assert`s, xyzw check);
   `test_bindings_error.cpp`, `test_marshal.cpp`.
2. Append the 106 lines and the records of 2.3/2.4 to `native_api.inl`/`native_api.h` (scripting PR); extend
   `generate_native_api.py` (`NativeFunction`, `BindingStatus.g.cs`, manifest); regenerate and commit.
3. `call_counters.h/.cpp` (ids, descriptors with normalised signatures, counters, `counting_thunk`);
   `test_call_counters.cpp`; `test_generated_manifest_matches`.
4. `native_api_entries.h` + `native_api_fill.cpp` with **stubs for every owned entry**, `fill_native_table`,
   `wrap_with_counters`; `test_native_table_complete`.
5. `entries_transform.cpp`, `entries_entity.cpp`; their tests against a bare `scene::scene`.
6. `structural_guard` and the locked paths of 3.3; `test_span_scope_routing.cpp` (null host + `deferred_commands()`).
7. `entries_scene.cpp`, `entries_prefab.cpp`, `entries_asset.cpp` (residency); `test_prefab_scene_bindings.cpp`,
   `test_asset_bindings.cpp`.
8. `entries_physics.cpp`, `entries_audio.cpp`, `entries_input.cpp`; their tests on null backends (audio asserted
   through `null_backend_stats` after one SYNC step).
9. `entries_diagnostics.cpp`, `entries_modules.cpp`; their tests.
10. `bindings_subsystem.h/.cpp`; `test_bindings_subsystem.cpp`; wire `add_subsystem` into both executables.
11. Managed side (4.3); `[dotnet]` `test_bindings_managed.cpp` over `Conjure.TestScripts` (08 5.3).
12. `samples/feature_test` scripts covering every entry (10), `tests/binding_exclusions.json`, `test_feature_test_scene`
    counter assertion, `engine/src/bindings/README.md`, `bench_bindings.cpp`.

---

## 10. Tests (`tests/bindings/`, target `conjure_bindings_tests`, `ENGINE`, all null backends)

One file per public header plus the topic files of `08_testing.md` 5.2 (`test_binding_tables` is realised as
`test_native_api_entries`; `test_logging_bindings` is covered by scripting's `log_*` tests; `test_dod_span_bindings` is
`test_span_scope_routing`). Case names are the minimum.

| File | Cases |
|---|---|
| `test_bindings_error.cpp` | `status_is_negative_code`, `fail_sets_message_without_allocating`, `message_truncates_at_511_bytes`, `core_error_mapping_table` (every row of 2.2), `clear_resets_state`, `every_enumerator_has_a_name` |
| `test_marshal.cpp` | `entity_roundtrip_u64`, `null_entity_is_zero`, `uuid_high_low_roundtrip`, `quat_storage_is_xyzw`, `transform_memcpy_equals_by_name_conversion`, `mat4_column_major_bytes`, `read_utf8_rejects_null_with_length`, `write_utf8_returns_needed_and_truncates`, `write_entities_count_protocol` |
| `test_call_counters.cpp` | `count_matches_inl_line_count`, `descriptor_order_is_inl_order`, `thunk_increments_and_forwards_return`, `thunk_forwards_every_argument_kind`, `wrap_is_idempotent`, `reset_zeroes_all`, `function_name_matches_descriptor`, `distribution_span_is_empty`; one offline case over `tests/binding_exclusions.json`, which needs no downloaded assets and no scene run: "binding_exclusions.json names existing entries, each once, with a one-line reason" (the committed file, read through `testing::load_binding_exclusions`: `schema` 1, an `exclusions` array, every `function` names a native entry and appears once, every `reason` is non-empty and on one line). The rules themselves are `tests/support/tests/engine/test_binding_exclusions.cpp` (inline documents: a schema other than 1, no array, a stale name, a repeat, a missing, empty or multi-line reason, each refused with its own message; a missing or broken file) |
| `test_native_api_entries.cpp` | `test_native_table_complete` (null context: every slot non-null, every stub returns `-NOT_SUPPORTED` naming the entry; full headless context: no stub for a compiled-in group), `native_api_entries - owned groups are exactly the documented set`, `core_slots_untouched_by_fill`, `test_generated_manifest_matches` (count, order, names, groups, signatures, hash against `docs/generated/native_api_manifest.json`), `override_of_filled_owned_slot_warns`, `plugin_fill_kept_for_compiled_out_group` |
| `test_bindings_subsystem.cpp` | `startup_before_scripting_post_startup`, `startup_without_scripting_is_noop`, `table_incomplete_fails_startup_and_unwinds`, "a scene unload clears the residency" (one additive scene holds the world's only entities, so its unload leaves nothing alive), "an additive unload keeps the residency of the others" (the holds outlive an additive unload and end with the last scene's; an entity of no scene record keeps them past the last record's unload until `unload_all`; an entity spawned under the last scene's root dies with it and ends them; `unload_all` ends them), "the game assembly load at startup is counted" (the hook wraps before the load, a hot reload counts each call once, a runtime initialised again is wrapped before its load, `shutdown` unbinds the hook), "a core refill outside initialise gets the hook and the counters back at begin_frame", `shutdown_safe_after_failed_startup`, `begin_frame_clears_rate_limit_bits` |
| `test_transform_bindings.cpp` | `get_set_local_roundtrip`, `set_local_stamps_change_detection`, `world_matrix_composes_parent_chain_depth_8`, `set_world_computes_local_against_parent`, `set_parent_keeps_world_by_default`, `set_parent_ex_index_and_no_keep`, "transform - interpolated gives World without physics and blends the two physics poses", the "regression - #372 ..." cases (fixed updates and stale poses, mirrored and flat children, a deep child against the drawn matrix without allocating), `dead_entity_status_and_single_debug_log`, `10k_set_local_allocation_free` |
| `test_entity_bindings.cpp` | "Entity.Find and Name answer a scene's authored names" (2.3), `set_name_find_roundtrip`, `parent_root_children_protocol_with_small_buffer`, `enabled_toggles_disabled_tag`, `tag_hash_equals_fnv1a64`, `layer_set_get_find`, `guid_get_find`, `find_by_tag_counts_without_buffer`, `duplicate_copies_subtree_and_scripts_deep`, `create_many_parents_all` |
| `test_prefab_scene_bindings.cpp` | `request_load_applies_at_frame_begin_not_immediately`, `additive_keeps_existing_entities`, `is_load_pending_until_batch_complete`, `unknown_path_scene_not_found`, `loaded_paths_and_roots_protocol`, `prefab_instantiate_requires_loaded`, `instantiate_with_local_and_parent`, `instantiate_many_roots_distinct`, `source_of_and_is_instance_root`, `payload_not_archive_is_prefab_invalid` |
| `test_span_scope_routing.cpp` | `structural_requests_inside_scope_land_in_deferred_commands` (prefab, create_many, set_parent, set_enabled: `command_count` grows, world unchanged; duplicate is refused with `STRUCTURE_LOCKED` and records nothing), `span_over_1000_transforms_stays_valid_until_query_end` (column pointer identity before/after the requests, 08 5.2), `query_end_flushes_in_request_order`, `non_structural_writes_apply_immediately_inside_scope`, `instantiate_inside_scope_returns_alive_id`, `dead_at_flush_is_skipped`, `phase_end_force_close_flushes` |
| `test_physics_bindings.cpp` | `raycast_hits_ground_within_1mm`, `raycast_all_sorted_by_distance`, `ignore_entity_and_layer_mask`, `shape_cast_sphere_box_capsule`, `overlap_counts`, `velocity_set_get_after_step`, `force_modes_change_velocity_as_expected`, `move_kinematic_applied_in_push_transforms`, `teleport_resets_velocity`, `sleep_wake`, `gravity_roundtrip`, `layer_index_name_collide_from_project_json`, `character_move_and_grounded`, `no_body_is_component_missing`, a command the kind of body cannot take is `INVALID_ARGUMENT` and changes nothing (14 P18), `compiled_out_physics_all_not_supported` |
| `test_audio_bindings.cpp` | `play_sets_request_and_sync_starts_voice` (`null_backend_stats`), `stop_pause_resume_states`, `is_playing_reflects_previous_sync`, `play_on_playing_restarts`, `one_shot_requires_loaded_clip`, `group_and_master_gain_roundtrip`, `clip_duration_from_payload`, `no_source_is_component_missing` |
| `test_input_bindings.cpp` | `inject_key_visible_next_frame_block` (pressed one frame, then held), `inject_mouse_and_gamepad`, `cursor_mode_roundtrip_on_null_window`, `cursor_mode_bad_value_is_invalid_argument`, `gamepad_name_protocol` (connected slot named, disconnected slot empty), `clipboard_roundtrip_on_null_window` (R57), "an empty clipboard reads as zero bytes, not NOT_FOUND", "without a window the clipboard read fails NOT_SUPPORTED" |
| `test_asset_bindings.cpp` | `ref_get_state_version_without_loading`, `load_holds_handle_release_drops_it`, `load_twice_is_noop`, `type_mismatch_rejected`, `find_and_path_of_roundtrip`, `load_blocking_warns_once_per_frame`, `ref_bind_returns_stable_slot`, `type_id_matches_make_asset_type_id`, `unload_event_releases_everything` |
| `test_camera_bindings.cpp`, `test_entity_spawn_bindings.cpp`, `test_render_bindings.cpp`, `test_time_bindings.cpp`, `test_ui_bindings.cpp`, `test_window_bindings.cpp` | the entries appended after the wave-4 list: what each gives, and each refusal with its status. `test_camera_managed.cpp`, `test_spawn_managed.cpp`, `test_time_managed.cpp` and `test_ui_managed.cpp` hold `[dotnet]` cases over the same entries; those of `render_mesh_*` are in `test_bindings_managed.cpp` |
| `test_diagnostics_bindings.cpp` | `check_reports_into_registry_with_frame`, `last_error_code_and_message_protocol`, `draw_without_renderer_is_silent_success`, the "regression - #367 ..." cases (bad arguments named without a drawer, a box rotation normalised, 10k lines without an allocation), `draw_with_null_device_appends_expected_vertex_counts`, `frame_stats_block_matches_latest_sample`, `call_count_entry_matches_span` |
| `test_modules_bindings.cpp` | `count_and_load_order`, `find_known_unknown`, `info_record_fields`, `name_protocol`, `manifest_only_static_modules_listed` (R18) |
| `test_bindings_managed.cpp` `[dotnet]` | `facade_calls_increment_counters`, `exception_type_per_status`, `dead_entity_predicates_false_setters_throw`, `assetref_find_load_isloaded`, component lookups and nested layout hashes (2.6, including five unresolved component ids without the renderer), `setcomponent_with_assetref_binds_slot`, `modules_registry_lists_sample_plugin`, `input_inject_seen_next_frame` |
| `tests/downloaded/test_feature_test_scene.cpp` (08 6.1; `[downloaded][scripting]`) | "feature_test_scene - 600 frames: every component type present, every binding called, every check passed": after 600 headless frames with the real CLR, every `native_function_id` not listed in `tests/binding_exclusions.json` has `call_count > 0`, and every listed one has `call_count == 0` (an excluded entry that is called fails: it is reachable, so its exclusion is removed; Distribution keeps no counters and skips this part); no ERROR logged; `checks().all_passed()` with at least 120 checks. It reads the file through the shared `testing::binding_exclusions` helper, so a broken rule fails it too |
| Planned as `Conjure.Managed.Tests/Bindings/`; covered by the `[dotnet]` cases and CTest checks 08 5.3 names (amended 2026-12-23, code sweep F196, F669) | `BindingRecordSizesMatchDocumented`, `Utf8MarshalRoundTripAndRetry`, `NativeCheckMapsEveryStatus`, `LayoutHashMatchesNativeVectors`, `FieldNameMappingPascalToCamel`, `SpanCannotEscapeQueryScope` (CS8352 compile fixture), `AssetIdCanonicalString`, `NativeFunctionEnumMatchesManifest` |
| `tests/benchmarks/bench_bindings.cpp` | `10k_transform_set_via_facade` (< 1.5 ms, two calls each), `10k_transform_set_via_span` (< 0.1 ms), `1k_raycasts` (< 1 ms), `counter_thunk_overhead` (< 2 ns/call against the unwrapped pointer) |

The `feature_test` scripts that exercise the bindings (`samples/feature_test/assets/scripts/`, 08 7.2 table; API areas in
brackets, as each script's summary names them):

- transforms and hierarchy: `CameraOrbit` (`camera_*`, the transform's local, world and world-matrix entries,
  input, cursor mode), `ChainWiggle` (`entity_get_children`, `entity_get_parent`, `entity_get_root`,
  `transform_set_parent_ex`, the interpolated pose), `Spinner` (`Transform.Rotate`);
- entities: `CameraToggle` (`entity_find_by_name`, `entity_is_enabled`, `entity_set_enabled`), `QueryApi` (the
  finders by name, tag, layer and guid, the tag, name and layer getters, a `ComponentQuery` over `Tag`, then
  `entity_set_tag`, `entity_set_name` and `entity_set_layer` on its own entity, each found under the new value and
  restored), `EventSender` + `EventReceiver` (a game's own custom events through the sample's `EventBus`), `Churner`
  (`entity_create`, `entity_create_many`, `entity_spawn`), `LifecycleProbe` (`entity_create_many`, `script_add`,
  `script_get_slots`, `entity_set_enabled`, `entity_destroy` and the callback order);
- components: `ComponentApi` (the component mirrors of 2.6 but `JointData` and `MovingPlatformData`, and the sample's
  own `ParticleMotion`, through Has/Add/Get/Set/Remove, `asset_ref_bind` via `AudioSourceData.Clip`, and the switches
  of a component and of the script itself), `DayCycle` (`component_get` /
  `component_set` on the sun's light), `SpriteFlipper` (the sprite's `UvRect` through `component_get` /
  `component_set`, `asset_ref_bind`);
- physics: `ForceApplier` (gravity, velocities, impulses, torque, wake), `PlatformMover` (MoveKinematic, Teleport),
  `PlayerController` (CharacterController, raycast, `AudioSource.Play` on collision), `RaycastProbe` (raycast,
  raycast all, shape casts, overlaps, layer masks), `LayerAsserter` (layer index/name/collide), `TriggerLogger`
  (`entity_spawn`, trigger events);
- audio: `AudioParams` + `OneShotTrigger` (the `audio_*` entries);
- prefabs and scenes: `SpriteGridSpawner` + `CoinSpawner` + `ParticleSpawner` (instantiate, instantiate many,
  `prefab_is_instance_root`, `prefab_source_of`, destroy, `entity_duplicate`), `DodSpanMover` (`ComponentQuery` with
  `Prefab.Instantiate` inside the scope: the routing path), `SceneLoader` (the `scene_*` entries);
- assets: `FieldZoo` (`asset_find`, `asset_path_of`, `asset_type_id`, `asset_ref_get`, `asset_load`,
  `asset_release`, `asset_load_blocking`);
- modules, input, rendering and diagnostics: `PluginProbe` (`Modules.Registry`, the module component through
  generic `GetComponent`), `InputProbe` (every `input_inject_*`, gamepad name, cursor mode and clipboard round
  trips - all real on `null`, R57), `RenderingProbe` (`rendering_*` anti-aliasing, `render_resolve_settings`,
  `render_mesh_*`), `UiProbe` (the `ui_*` entries),
  `DebugDrawProbe` (`diagnostics_draw_*`), `TimeProbe` (the frame clock, `diagnostics_frame_stats`), `LogProbe`
  (`log_write`), `FeatureChecklist` (`Diagnostics.Check`, `diagnostics_call_count`, `diagnostics_last_error` by
  provoking one `EntityNotAliveException`, `time_set_scale`, `save_get_directory`, and `window_*`; on frame 600 it
  reports `feature_test.call_counts`, naming every entry not called so far).

`HotReloadProbe` and `MustNotRun` report checks of their own; `FeatureCheck`, `FeatureScript`, `FieldZooMode`,
`ParticleMotion` and `PluginCounter` are support types. The managed API has no custom-events API, so `EventBus` is
a support type too: the sample's own static typed bus (`EventBus<TEvent>`: `Subscribe`, `Unsubscribe`, `Send`),
which shows how a game builds one; `EventSender` sends one event on frame 5 and checks it reached one handler
(`EventBus.send`), and `EventReceiver` checks on the next frame that it arrived once, from the sender, with its text
(`EventBus.receive`). The bus is plain managed code and calls no native entry.

`tests/binding_exclusions.json` lists the three entries a clean `feature_test` run cannot reach (08 7.2, R62).
Each reason, abridged here, names the test that covers the entry.

```json
{
  "schema": 1,
  "exclusions": [
    { "function": "application_quit",     "reason": "..." },
    { "function": "script_mark_faulted",  "reason": "..." },
    { "function": "query_begin",          "reason": "..." }
  ]
}
```

- `application_quit`: it would end the run. Covered by the two "Application.Quit" cases, one for a headless game and one
  for the editor's Play.
- `script_mark_faulted` (a scripting core entry): only a script that faults three times in a row reaches it, and
  every fault logs an ERROR, which a clean run never logs (the scene gate requires zero ERROR, 08 6.1).
  Covered by `tests/scripting/test_script_exceptions.cpp`,
  "a throwing update is disabled after three faults" (`[dotnet]`).
- `query_begin` (a scripting core entry): no managed API reaches it. `ComponentQuery.Begin` opens every query through
  `query_begin_access` with its write mask (native API version 4); `query_begin` stays in the table as that entry with
  every column written. Covered by `tests/scripting/test_dod_query.cpp`, "query_begin passes the exclusion list
  through the native table" (amended 2026-12-11, code sweep F610).

Game scripts built with the template cannot call `query_begin` directly. `NativeBridge.Api` is a pointer
and the template's `Game.csproj` does not set `AllowUnsafeBlocks`.

Rules: `schema` is 1; `function` names an entry of the manifest, once; `reason` is mandatory and on one line, and
names the covering test (and the ticket, when the gap is open work). One shared helper keeps the rules:
`conjure/testing/binding_exclusions.h` in `tests/support/engine` (`read_binding_exclusions`,
`load_binding_exclusions`, parsed with `core::json`; its own cases are
`tests/support/tests/engine/test_binding_exclusions.cpp`). The offline case of `test_call_counters.cpp` (table
above) holds the committed file to them, so a stale or malformed entry fails on every leg that builds the bindings
tests. An excluded entry that is called fails: the entry is reachable, so its exclusion is removed. The scene gate
`tests/downloaded/test_feature_test_scene.cpp` enforces this: it reads the file through the same helper (each broken
rule fails it, and the entry that breaks one is left out) and, outside Distribution, requires `call_count == 0` for
every listed entry after its 600-frame run, with a message to remove the exclusion. An entry a run reaches is
therefore never listed: `asset_path_of` (`FieldZoo` reads `AssetRef<T>.Path` in the staged, uncooked project) and
`diagnostics_call_count` (`FeatureChecklist`, frame 2) are not excluded. The list is reviewed in the PR that adds an
entry. The scene gate is the only test that applies the exclusions to counters. The C# `FeatureChecklist` reports
the uncalled entries unconditionally and never reads the file.

---

## 11. Out of scope / future

- Source-generated C# facades from the manifest (wrappers stay hand-written so semantics such as "two calls per
  `Position` set" are explicit); job-parallel managed code or bindings callable off the main thread (03 11).
- Scripts loading/unloading modules, applying/unpacking prefabs, saving scenes or importing assets: editor
  commands with undo (04 4.4), not runtime bindings.
- Audio automation (fades, curves) above component fields; debug text in Distribution; a 3D text renderer.
- Script writes to `interpolated_transform` (read-only mirror; physics owns it, R47).
- A deferred `entity_duplicate` inside a query scope (planned, sweep F165 option C): reserve the copy's root at
  once and copy the subtree onto it when the scope ends, a new scene operation designed together with the prefab
  guid fix (sweep F164). Until then the entry answers `-STRUCTURE_LOCKED` there (3.3).
- Physics query flags from C# (sweep F622): `uint32_t flags` (`INCLUDE_TRIGGERS`, `EXCLUDE_STATIC`) on
  `conjure_ray_query` (40 -> 48 bytes), a flags parameter on `physics_overlap_sphere/box`, `is_trigger` on
  `conjure_raycast_hit`, optional C# parameters and `RaycastHit.IsTrigger`; done with the next ABI revision (2.4).
  As built, done in native API version 3 (2.3's overlap signatures).
- Per-call-site rate limiting of dead-entity logs (native sees entries, not managed call sites).
- A stable ABI across engine versions: `CONJURE_NATIVE_API_VERSION` bumps on any signature change and the editor
  rebuilds the game assembly; no shim layer.
