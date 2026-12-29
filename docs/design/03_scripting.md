# Design C - C# Scripting Host (`conjure::scripting` + `Conjure.Managed`)

Status: **final** (judged design; binding for implementers). Module `conjure_scripting` (wave 3), namespace
`conjure::scripting`. The native *content* of the binding tables (entities, transform, physics, audio, prefab,
scene) is implemented by `conjure_bindings` (wave 4); this document defines the mechanism both share, the
managed SDK, and everything an implementer of either module must agree on.

Backbone: the performance-first proposal (4-byte `script_component`, shared frame block, X-macro ABI table,
binary field blob, C++ fake of the managed side for tests). Grafted from the robustness-first proposal: layout
hash in the handshake, explicit `quat_xyzw` ABI type, "UnmanagedCallersOnly only in Conjure.Managed", edit-mode
vs play-mode ownership of field values, `ref struct` query scope, enum/asset metadata for the inspector,
entity-reference remapping, wrong-thread detection on both sides, missing-class preservation, fault badges.

Third-party facts verified against the .NET hosting docs (`native-hosting.md`, `hostfxr.h`,
`coreclr_delegates.h`, `nethost.h`, unloadability guide) on 2026-11-06:

- `hostfxr_initialize_for_runtime_config` supports framework-dependent configs only ("self-contained
  components are not supported"). `hostfxr_initialize_for_dotnet_command_line` supports both, may be called
  once per process, and its handle supports only `hdt_load_assembly_and_get_function_pointer` and
  `hdt_get_function_pointer`.
- `load_assembly_and_get_function_pointer` **always loads the component into an isolated
  AssemblyLoadContext**. `hdt_load_assembly` (.NET 8+) with `load_context == NULL` loads into the **default**
  ALC and processes the assembly's `.deps.json`; `hdt_get_function_pointer` with `NULL` resolves in the
  default ALC. Only one runtime per process; it can never be unloaded; delegates live for the process.
- `hostfxr_set_error_writer` is **per thread**. `hostfxr_set_runtime_property_value` works only on the first
  context before the runtime loads. `Success_HostAlreadyInitialized` and `Success_DifferentRuntimeProperties`
  are successes. `get_hostfxr_path` returns `0x80008098` when the buffer is too small; `assembly_path` makes
  nethost search as if that assembly were an apphost (finds an app-local hostfxr).
- `[UnmanagedCallersOnly]` methods must be static, non-generic, blittable-only, never called from managed
  code. Collectible ALC unload is cooperative; completion is detected with a `WeakReference` + `GC.Collect`
  loop; statics, GC handles, running threads and fields on the ALC subclass keep it alive.

---

## 1. Overview and decisions

| # | Decision | Rationale |
|---|---|---|
| D1 | **One CLR per process, started once** by a process-wide `hostfxr_runtime` singleton (private). `dotnet_script_host` objects and `script_runtime` objects may be created and destroyed freely on top of it; the managed `Initialize` handshake is idempotent. | CoreCLR cannot be unloaded or restarted. Making that a type invariant lets one test executable run hundreds of cases that each build and tear down a runtime. |
| D2 | **Two hosting paths, one handshake.** Framework-dependent (editor, default export): `initialize_for_runtime_config` -> `hdt_load_assembly(Conjure.Managed.dll, default ALC)` -> `hdt_get_function_pointer`. Self-contained export: `initialize_for_dotnet_command_line({Conjure.Bootstrap.dll})` -> `hdt_get_function_pointer`. Never `load_assembly_and_get_function_pointer`. | The runtime-config path cannot host self-contained layouts, and `load_assembly_and_get_function_pointer` would put `Conjure.Managed` in an isolated ALC, breaking `ScriptBehaviour` type identity for the game ALC. `Conjure.Managed` must live in the default ALC. |
| D3 | **All traffic after the handshake goes through two C-ABI structs of function pointers**: `conjure_native_api` (native provides) and `conjure_managed_api` (managed provides). The native table is declared once in `native_api.inl` (X-macro); `tools/generate_native_api.py` generates `NativeApi.g.cs` and a 64-bit layout hash baked into both sides. Generated files are committed; a CTest check regenerates and diffs. | `delegate* unmanaged` calls are cheap and allocation-free. One source of truth plus size + version + hash validation turns drift into a clean `ABI_MISMATCH` at startup instead of a crash later. No Python needed to build. |
| D4 | **Per-frame hot data is shared memory, not calls**: a native-owned, 64-byte-aligned `conjure_frame_block` (time, frame index, full input snapshot) is written once per frame and read directly by `Time`/`Input` in C#. | `Input.IsKeyDown` in 10k scripts would otherwise cost 10k transitions per key per frame. |
| D5 | **One native->managed call per phase.** Native calls `run_phase(phase, dt)`; managed iterates dense per-class arrays of live instances. Creates, destroys and collision records are each one batched call per phase. | Transition count is O(phases), not O(entities). Per-class loops keep the virtual call site monomorphic and the instruction cache warm. |
| D6 | **`script_component` is a four-byte, trivially copyable handle into `script_store`.** A generation guards each slot. One bit distinguishes the loader's table from the runtime's, leaving room for 524,288 sets in each (2.2). Each set holds up to eight entries with a class hash, a name when known, a managed slot, JSON fields, marked entity fields and flags. | Archetype moves copy the handle. The strings stay in the store. |
| D7 | **Native owns serialised state (JSON in `script_entry`); managed owns the live object.** In **edit mode** JSON is authoritative and no instances exist; in **play mode** the live instance is authoritative and JSON is a snapshot refreshed on reload and on request. A binary `field_blob` is the single wire format for `apply_fields`/`collect_fields`. Amended 2026-12-10 (doc 19 binding): UI-script objects may exist in edit mode for PREVIEW contexts; they hold no serialised state and cannot reach the edit world (`19_ui_system.md` 9.11, D50). | One representation for scene files, prefabs, inspector, undo and reload. The blob is allocation-free and avoids `System.Text.Json` metadata caches, which root game-assembly types and silently defeat ALC unloading. |
| D8 | **Stage the replacement before unloading the running assembly.** A failed load leaves the session intact. Save the fields, destroy the old instances without `OnDestroy` and bound the unload to ten GC passes. In Play, entries whose `OnCreate` returned get `OnReload`. An attempted `OnStart` never repeats (3.8). | A build error must leave the game playable. A surviving load context warrants a warning without blocking reload. |
| D9 | **`[UnmanagedCallersOnly]` entry points exist only in `Conjure.Managed`** (default ALC). Native never stores a pointer, `GCHandle` or function pointer that targets the game assembly; it refers to instances only by integer slot. | Confines every native-visible pointer to the non-collectible SDK so unloadability is enforceable by review. |
| D10 | **All managed execution is on the main thread** inside exclusive scheduler systems. Wrong-thread calls are rejected on both sides (`WRONG_THREAD` natively, `InvalidOperationException` in C#). No `Parallel.For` in the SDK. | User scripts are not thread-safe; the 10k budget is met by batching and the DOD span path, not by threads. |
| D11 | **Exceptions never cross the boundary.** Every `[UnmanagedCallersOnly]` entry is wrapped; the exception is logged through `native.log_write`; three *consecutive* faults of one callback on one instance disable that callback (fault badge in the inspector) until reload. | Engine code never throws or catches; a 60 Hz exception storm is useless to the user. |
| D12 | **DOD escape hatch**: `ref struct ComponentQuery` / `ChunkView` exposing `Span<T>` over native chunk columns inside a structural-locked scope; mirror structs verified by size + layout hash at first use. | `ref struct` keeps spans on the stack at compile time (no class field, box or capture), not inside the scope: a span or a query copy used after `Dispose` is undefined, and the non-Distribution overwrite of the chunk views at `query_end` catches only some cases (sweep F674); the hash turns layout drift into a logged error, not memory corruption. |
| D13 | **`null_script_host` is a C++ fake of the managed side** (implements `conjure_managed_api` in C++, records calls, echoes field blobs, registers fixture classes). | Runtime, store, codecs, reload sequencing and every other module's tests run without .NET; CLR tests carry the CTest label `dotnet`. |
| D14 | **Export** supports framework-dependent (default) and self-contained (`dotnet publish --self-contained` of `Conjure.Bootstrap`). The exported runtime detects the mode from `runtimeconfig.json` (`includedFrameworks` present => self-contained). | Players should not have to install .NET; both layouts converge on the same handshake. Validated by a CI test per platform. |
| D15 | ABI uses only blittable, fixed-width types: `uint64_t` entity ids, `int32_t` slots, UTF-8 `(const char *, int32_t)` pairs, `conjure_vec2/3/4`, `conjure_quat_xyzw` (explicit XYZW, converted from `math::quat` by name), `conjure_mat4` (column-major). C# mirrors are `System.Numerics` types. | No marshalling, no hidden allocations, no dependence on glm's quaternion storage order. |
| D16 | C# follows standard .NET conventions (PascalCase, `_camelCase` private fields). `docs/CODE_STYLE.cpp` governs C++ only. Native C-ABI/POD structs follow the struct example in the style guide (snake_case fields, no `m` prefix); classes use `mCamelCase`. | Game developers expect idiomatic C#; stated so reviews do not argue about it. |

---

## 2. Data model

### 2.1 C ABI tables (`native_api.h`, `native_api.inl`)

All ABI types are standard-layout and `static_assert`ed as such. Calling convention is the platform default
(x64 / arm64 only, so native `extern "C"` pointers and C# `delegate* unmanaged<...>` agree without
`CallConvs`). Every entry defaults to `nullptr`; managed installs a stub for null entries that throws
`NotSupportedException("entry physics_raycast not provided")`, caught by D11.

```cpp
// native_api.inl - one CONJURE_NATIVE_FN invocation per entry; parsed by tools/generate_native_api.py.
//                 group      name                  return     arguments
CONJURE_NATIVE_FN(log,       write,                void,      (uint8_t level, const char *utf8, int32_t length))
CONJURE_NATIVE_FN(script,    register_class,       void,      (const conjure_script_class_desc *desc))
CONJURE_NATIVE_FN(script,    register_field,       void,      (uint64_t classHash, const conjure_script_field_desc *d))
CONJURE_NATIVE_FN(script,    mark_faulted,         void,      (int32_t slot, uint8_t callback))
CONJURE_NATIVE_FN(script,    add,                  int32_t,   (uint64_t entity, uint64_t classHash))
CONJURE_NATIVE_FN(script,    get_slots,            int32_t,   (uint64_t entity, int32_t *slots, int32_t capacity))
CONJURE_NATIVE_FN(entity,    create,               uint64_t,  (const char *utf8Name, int32_t length))
CONJURE_NATIVE_FN(entity,    destroy,              int32_t,   (uint64_t entity))
CONJURE_NATIVE_FN(entity,    is_alive,             int32_t,   (uint64_t entity))
CONJURE_NATIVE_FN(entity,    get_name,             int32_t,   (uint64_t entity, char *utf8, int32_t capacity))
CONJURE_NATIVE_FN(entity,    find_by_name,         uint64_t,  (const char *utf8, int32_t length))
CONJURE_NATIVE_FN(component, lookup_type,          uint32_t,  (uint64_t nameHash, uint32_t size, uint64_t layoutHash))
CONJURE_NATIVE_FN(component, register_managed,     uint32_t,  (const conjure_managed_component_desc *desc))
CONJURE_NATIVE_FN(component, has,                  int32_t,   (uint64_t entity, uint32_t typeId))
CONJURE_NATIVE_FN(component, add,                  int32_t,   (uint64_t entity, uint32_t typeId, const void *data))
CONJURE_NATIVE_FN(component, remove,               int32_t,   (uint64_t entity, uint32_t typeId))
CONJURE_NATIVE_FN(component, get,                  int32_t,   (uint64_t entity, uint32_t typeId, void *out))
CONJURE_NATIVE_FN(component, set,                  int32_t,   (uint64_t entity, uint32_t typeId, const void *data))
CONJURE_NATIVE_FN(component, set_enabled,          int32_t,   (uint64_t entity, uint32_t typeId, int32_t enabled))
CONJURE_NATIVE_FN(component, is_enabled,           int32_t,   (uint64_t entity, uint32_t typeId))
CONJURE_NATIVE_FN(script,    set_enabled,          int32_t,   (int32_t slot, int32_t enabled))
CONJURE_NATIVE_FN(script,    is_enabled,           int32_t,   (int32_t slot))
CONJURE_NATIVE_FN(query, begin, int32_t,
  (const uint32_t *ids, int32_t count, const uint32_t *withoutIds, int32_t withoutCount, conjure_query_scope *out))
CONJURE_NATIVE_FN(query, begin_access, int32_t,
  (const uint32_t *ids, int32_t count, uint32_t writeMask, const uint32_t *withoutIds, int32_t withoutCount,
   uint32_t flags, conjure_query_scope *out))
CONJURE_NATIVE_FN(query,     end,                  void,      (uint32_t scopeId))
// Ownership (R26, R64): the 25 entries above, log_*, script_*, component_*, query_* and five entity_*, are
// implemented in this module (they need only ecs). Everything after the marker line
// `// --- bindings (R26) ---` (transform_*, the hierarchy/tag/layer/guid entity_* entries, scene_*, prefab_*,
// physics_*, audio_*, input_*, asset_*, diagnostics_*, modules_*, camera_*, render_*, rendering_*, time_*, ui_*,
// save_*, application_*, window_*; the full list is 15_bindings.md 2.3) is
// filled by conjure_bindings (wave 4) and lives in this same file so the struct is complete when
// conjure_scripting compiles (R54). Adding an entry = one line here + regenerate (tools/generate_native_api.py
// also emits docs/generated/native_api_manifest.json); appending only, never reordering within a version.
```

```cpp
struct conjure_native_api {
    uint32_t size = 0;                                  // sizeof(conjure_native_api), checked by managed
    uint32_t version = CONJURE_NATIVE_API_VERSION;      // bumped on any removal/reorder/signature change
    uint64_t layout_hash = CONJURE_NATIVE_API_HASH;     // of the entries, the records, and both tables (generated)
    const conjure_frame_block *frame = nullptr;         // shared per-frame block (D4)

#define CONJURE_NATIVE_FN(group, name, ret, args) ret (*group##_##name) args = nullptr;
#include "conjure/scripting/native_api.inl"
#undef CONJURE_NATIVE_FN
};

struct conjure_managed_api {
    uint32_t size = 0;
    uint32_t version = 0;
    uint64_t layout_hash = 0;
    int32_t (*load_game_assembly)(const char *utf8Path, int32_t length) = nullptr;  // 0 ok, else negative
    int32_t (*unload_game_assembly)(void) = nullptr;                                // 0 collected, 1 leaked
    int32_t (*create_instances)(conjure_create_request *requests, int32_t count) = nullptr;
    int32_t (*destroy_instances)(const int32_t *slots, int32_t count, int32_t callOnDestroy) = nullptr;
    int32_t (*run_phase)(uint8_t phase, float deltaTime) = nullptr;
    int32_t (*dispatch_collisions)(const conjure_collision_record *records, int32_t count) = nullptr;
    int32_t (*apply_fields)(int32_t slot, const uint8_t *blob, int32_t size) = nullptr;
    int32_t (*collect_fields)(int32_t slot, uint8_t *buffer, int32_t capacity) = nullptr; // bytes needed
    int32_t (*collect_garbage)(void) = nullptr;
    int32_t (*shutdown)(void) = nullptr;
    int32_t (*sample_memory)(conjure_managed_memory *out) = nullptr;
    int32_t (*set_active)(const int32_t *slots, int32_t count, int32_t active) = nullptr;
    int32_t (*dispatch_ui_events)(conjure_ui_event_record *records, int32_t count,           // version 6 (U1)
                                  const uint8_t *payload, int32_t payloadSize) = nullptr;
    int32_t (*game_event)(uint8_t event) = nullptr;                                 // script_game_event, version 7
};
```

As built, `CONJURE_NATIVE_API_VERSION` is 9: the table holds 184 entries, 25 of them core, and the managed table 14
functions. A `Conjure.Managed.dll` of another version fails the handshake with `ABI_MISMATCH`. What the versions since
4 changed:

- **5** (`19_ui_system.md` 4.6 and 4.2, D37): `time_set_scale`, the one entry of the `time` group (the bindings'
  fourteenth, `15_bindings.md` 2.3), appended last, and the frame block's `ui_capture` and `unscaled_delta_time`, placed
  in its tail padding (below). 138 entries, 21 of them core.
- **6** (U1, amended 2026-12-16; `19_ui_system.md` 8.4, 8.5, D165): the `ui` group's 18 entries, the bindings' fifteenth
  group, are appended last; the managed table's thirteenth function is `dispatch_ui_events`, which takes one 48-byte
  `conjure_ui_event_record` per delivery and one payload blob; and the frame block gains `pending_time_scale` (below).
  156 entries, 21 of them core. `sample_memory` and `set_active` were in the managed table before U1.
- **7** (#236): `transform_set_parent`, `asset_state_of`, and `asset_type_of` go. Within this version 14 entries were
  appended, the `save`, `application`, and `window` groups and the mesh entries of `render`, and `game_event` became the
  managed table's fourteenth function (#446; 3.12). 167 entries, 21 of them core.
- **8** (#427): four switch entries in the core, `component_set_enabled`, `component_is_enabled`, `script_set_enabled`,
  and `script_is_enabled`, before `query_begin`, so every bindings entry moves four slots; `query_begin_access` takes
  `flags` before its output, whose bit 0 includes switched-off rows.
- **9** (#448): each physics hit carries the entity of the collider that was hit, and both overlap entries take an
  optional second buffer for those entities (`15_bindings.md` 2.4). No slot moves.

Records (all in `native_api.h`):

- `conjure_frame_block` (`alignas(64)`): `double time_seconds; double unscaled_time_seconds; float delta_time;
  float fixed_delta_time; float time_scale; uint64_t frame_index; uint32_t fixed_step_index; uint8_t
  current_phase; uint8_t in_play_mode; conjure_input_block input;`. As built it continues with the game screen
  (version 3): `uint32_t screen_width, screen_height; float content_scale_x, content_scale_y, ui_scale; uint8_t
  window_state;` (440 to 460, `FRAME_WINDOW_*` bits), then (version 5, 19_ui_system.md 4.2 and 4.6, LD7)
  `uint8_t ui_capture;` at 461 (`FRAME_UI_CAPTURES_POINTER` 1, `_KEYBOARD` 2, `_GAMEPAD` 4: the flags
  `engine::application::ui_capture()` settled at frame step 3, `06_engine_loop.md` 3.1; 0 until a game UI router
  is installed), `uint8_t reserved[2];` at 462 (written 0; explicit, so the layout hash lists it), `float
  unscaled_delta_time;` at 464 (`engine_time::unscaledDeltaTime`, which moves at a time scale of 0), then (version
  6, U1, amended 2026-12-16) `float pending_time_scale;` at 468 (the scale the next frame runs at: `time_scale` when
  the frame starts, then the scale a script requested) and `uint8_t padding[40];` (explicit tail padding: 472
  content bytes rounded to the alignment; 44 bytes and 468 before version 6). The block stays 512 bytes.
- `conjure_input_block`: `uint64_t keys_down[8]; uint64_t keys_pressed[8]; uint64_t keys_released[8];
  float mouse_x, mouse_y, mouse_dx, mouse_dy, scroll_x, scroll_y; uint32_t mouse_buttons_down,
  mouse_buttons_pressed, mouse_buttons_released; conjure_gamepad_state gamepads[4];`
- `conjure_gamepad_state`: `uint32_t buttons_down, buttons_pressed, buttons_released; float axes[6]; uint8_t
  connected;`
- `conjure_vec2/3/4`, `conjure_quat_xyzw { float x, y, z, w; }`, `conjure_mat4 { float m[16]; }` (column
  major), `conjure_transform { conjure_vec3 position; conjure_quat_xyzw rotation; conjure_vec3 scale; }`.
- `conjure_create_request`: `uint64_t entity; uint64_t class_hash; const uint8_t *fields; int32_t fields_size;
  uint8_t flags; int32_t out_slot;` with `CREATE_FLAG_ALREADY_STARTED = 1`, `CREATE_FLAG_ALREADY_CREATED = 2`
  (`OnReload` runs instead of `OnCreate`) and `CREATE_FLAG_INACTIVE = 4` (no `OnEnable` until its entity and its switch
  are on).
- `conjure_collision_record`: `int32_t slot; uint64_t other; conjure_vec3 point; conjure_vec3 normal; float
  impulse; uint8_t kind;` with `kind` in `COLLISION_ENTER, COLLISION_EXIT, TRIGGER_ENTER, TRIGGER_EXIT,
  COLLISION_STAY, TRIGGER_STAY`.
- `conjure_script_class_desc`: `uint64_t hash; const char *full_name; int32_t name_length; uint16_t
  callback_mask; uint16_t field_count;`
- `conjure_script_field_desc`: `uint64_t hash; const char *name; int32_t name_length; uint8_t kind; uint8_t
  element_kind; const char *default_json; int32_t default_length; const char *meta_json; int32_t meta_length;`
  where `meta_json` is `{"layerMask":true,"tooltip":..,"min":..,"max":..,"enumNames":[..],"enumValues":[..],
  "enumFlags":true,"assetType":..,"hidden":true}` without the keys that have nothing to say.
- `conjure_managed_component_desc`: `uint64_t name_hash; const char *full_name; int32_t name_length; uint32_t
  size; uint32_t alignment; uint64_t layout_hash; const char *schema_json; int32_t schema_length;`
- `conjure_query_scope`: `uint32_t scope_id; int32_t chunk_count; const conjure_chunk_view *chunks;`
- `conjure_chunk_view`: `const uint64_t *entities; void *columns[8]; int32_t count;`, a column for each requested type
  (`conjure::scripting::QUERY_MAX_COMPONENTS = 8`).
- `enum class script_field_kind : uint8_t { BOOL, INT32, INT64, FLOAT, DOUBLE, STRING, VEC2, VEC3, VEC4,
  QUAT, COLOR, ENTITY, ASSET, ENUM, LIST }` (`LIST` carries `element_kind`, which is never `LIST`).
- `enum class script_phase : uint8_t { FIXED_UPDATE, UPDATE, LATE_UPDATE, COUNT }` (argument of `run_phase`).
- `enum class script_callback : uint8_t { CREATE, START, FIXED_UPDATE, UPDATE, LATE_UPDATE, DESTROY,
  COLLISION_ENTER, COLLISION_EXIT, TRIGGER_ENTER, TRIGGER_EXIT, RELOAD, COLLISION_STAY, ENABLE, DISABLE, TIMER,
  TRIGGER_STAY, COUNT }` (bit index of `callback_mask`, index of fault counters). `TIMER` is a fault counter alone,
  since `After` and `Every` have no method to override.
- `enum class script_game_event : uint8_t { BEGIN_PLAY, END_FRAME, FORCE_SAVE, END_PLAY }` (argument of `game_event`,
  3.12).

Strings crossing native->managed by output buffer (`entity_get_name`) return the required length; the caller
retries with a bigger `stackalloc`/pooled buffer. Pointers inside records are valid only for the duration of
the call that carries them.

### 2.2 Native scripting state

`script_component` is a trivially copyable four-byte `setHandle`. A `script_set` holds its owner and a small
vector of entries. Each `script_entry` has a `classHash`, a `className` when known, a `managedSlot`
(`INVALID_SLOT` without a live instance), a JSON document of `fields`, a list of `entityFields`, and flags.
The hash identifies the full C# type name. Moving a source file does not change that identity. The readable
name survives a save without the class, subject to the hash check in the serialisation rules below.

`script_entry_id` pairs `setHandle` with `entryIndex`. The store's `mSlotToEntry` maps a managed slot back
to this pair.

`register_script_component` registers the type with `ops.relocate = nullptr` (plain memcpy when a row moves
between archetypes, so D6 holds) but a custom `ops.copy` (duplicates the `script_set` into a new store entry with
the same JSON) and `ops.destruct` (frees the set), plus a custom `component_serializer` whose `writeJson` /
`readJson` / `remapEntities` hooks go through `script_runtime::active()`, the single runtime per process.
Archives, `entity.duplicate`, prefab instantiation and the editor's play-mode snapshot therefore deep-copy
scripts instead of aliasing store handles, and the scene module needs no dependency on scripting (R29).

Scenes and prefabs parsed in the background (amended 2026-12-23, #362). An asset job used to create and free sets in the
runtime's store while the main thread used it, and could run pending `OnEnable` and `OnDisable` calls on the worker. Now
a worker parses into a process-wide table of immutable sets behind a mutex and tests only whether a runtime exists. The
archive owns its set until it is destroyed, also after the runtime is gone. Taking a set into the world copies it into a
new set of the ordinary store on the main thread, so neither the archive nor an earlier spawn shares it. A queued load
that the main thread runs itself while it waits uses the ordinary store. Reading into a fresh set never delivers
activity; only replacing a set with live instances does.

Replacing the set of a playing object, as every edit of a script in the Inspector does, keeps its instances (amended
2026-12-27, #473; until then all of them were destroyed and made again with `OnReload`, so one changed value started the
game's scripts over). An instance stays when the JSON has a `"created"` entry of its class for it, or any
entry of it when its `OnCreate` threw. With the same classes
in the same places each keeps its place. When scripts were added, removed or moved, the one with the same values is the
one meant among several of a class, then the first. The fields whose values differ go through `apply_fields`; no
callback runs. A script whose callbacks were switched off by exceptions stays switched off. An instance without such an
entry is destroyed with `OnDisable` and `OnDestroy`, and an entry without an instance gets a new one.

Each entry has a switch of its own (#427), written as `"enabled": false` only while it is off. The Inspector's checkbox
and the script's `Enabled` set it. An instance is active while its switch is on and its entity is active; the change
takes effect at the next activity point, through `set_active` with `OnEnable` or `OnDisable`.

The handle keeps its 4 bytes and 12 generation bits. Of the other 20 bits one selects the table, so `MAX_SETS` is
524,288 (it was 1,048,576), for the live sets and for the parsed ones alike. The copies a Play snapshot makes count as
live sets. The first set refused at the limit logs one ERROR with the number, and a freed set allows the next one. No
file format changed.

`script_class_registry`: `std::vector<script_class_info>` indexed by dense class index plus
`std::unordered_map<uint64_t, uint32_t>` hash -> index. It is double buffered (`mActive`, `mStaging`) during
reload and swapped on success.

```cpp
struct script_field_info {
    uint64_t hash = 0;
    std::string name = {};
    script_field_kind kind = script_field_kind::INT32;
    script_field_kind elementKind = script_field_kind::INT32;
    core::json::document defaultValue = {};
    core::json::document meta = {};              // the keys of meta_json (2.1)
    uint32_t order = 0;                          // its place in the C# code, base classes first (3.7, #432)
};

struct script_class_info {
    uint64_t hash = 0;
    std::string fullName = {};
    uint16_t callbackMask = 0;
    std::vector<script_field_info> fields = {};  // sorted by hash for binary search
};
```

`field_blob` layout (little-endian, 4-byte aligned, version 1):

```
header : uint32 magic 'CSFB' | uint16 version | uint16 field_count
field  : uint64 name_hash | uint8 kind | uint8 element_kind | uint16 reserved | uint32 payload_size | payload
payload: BOOL=uint8, INT32/ENUM=int32, INT64=int64, FLOAT=float, DOUBLE=double, STRING=utf8 bytes,
         VEC2/3/4/COLOR=floats, QUAT=xyzw floats, ENTITY=uint64, ASSET=16-byte uuid,
         LIST=uint32 count + element payloads; every field padded to 4 bytes
```

`field_blob_writer` writes into a caller-provided `std::span<uint8_t>` and reports the required size (two-pass,
no allocation); `field_blob_reader` bounds-checks every read. `json_to_blob(classInfo, json, out)` and
`blob_to_json(classInfo, blob)` are pure functions. Missing JSON fields take `defaultValue`; JSON keys not in
the schema are preserved in `script_entry.fields` (so removed-then-restored fields survive) but not sent.

### 2.3 Managed runtime state (`managed/Conjure.Managed/Runtime/`)

- `InstanceTable`: `ScriptBehaviour?[] _instances` + `Stack<int> _freeList` (LIFO reuse); slot = array index.
- `ScriptClassInfo` (owned by the game ALC catalog, dropped on unload): `Type`, `ulong Hash`,
  `ConstructorInfo Constructor`, `FieldAccessor[] Fields` (sorted by hash), and `DeclaredFields` (the same in the order
  of the code, 3.7), `ushort CallbackMask`, one `PhaseList` for each script phase.
- `PhaseList`: dense `ScriptBehaviour[]` + `int Count`; each behaviour stores its index per phase in
  `int[3] PhaseIndices` so removal is swap-remove O(1). Classes iterate in full-name order (deterministic).
- `ScriptBehaviour` internals: `Entity EntityValue`, `int Slot`, `bool Started`, `bool Active`, `FaultCounters
  ConsecutiveFaults` (one byte for each `ScriptCallback`), `ushort DisabledMask`, and the script's timers and UI
  subscriptions, which end with it.
- `GameAssemblyLoadContext : AssemblyLoadContext(isCollectible: true)`: `Load(name)` returns
  `typeof(ScriptBehaviour).Assembly` for `Conjure.Managed`, resolves the game's own dependencies through
  `AssemblyDependencyResolver(gameDllPath)` + `LoadFromStream` (bytes copied, files never locked), returns
  `null` for everything else (framework, default ALC). The main assembly is loaded with
  `LoadFromStream(dllBytes, pdbBytes)` so `dotnet build` can overwrite the output while the editor runs.
  Since U1 (amended 2026-12-16; `19_ui_system.md` 9.6) `Load(name)` also returns the SDK's own assembly for
  `Conjure.Ui`, so the game and `Conjure.Managed` see one `Conjure.Ui`.
- `AssemblyLoader`: `GameAssemblyLoadContext? _current`, `List<WeakReference> _zombies` for diagnostics.
- Amended 2026-12-10 (doc 19 binding): the UI load context (U3b; `19_ui_system.md` 9.7, D48).
  `UiAssemblyLoadContext : AssemblyLoadContext(isCollectible: true)` is a second context of its own for
  `GameUi.dll`, the UI scripts' assembly. It does not depend on `Game.dll`, so a UI-only change reloads without a game
  reload (3.8) and previews run when `Game.dll` does not build. `Load(name)` returns `typeof(UiScript).Assembly` for
  `Conjure.Ui`, `null` for approved .NET assemblies and satellites, and the verified bytes of its closure
  (`GameShared` and admitted package assemblies) by simple name; any other name throws `FileLoadException`, and
  `LoadUnmanagedDll` refuses every native library. `GameUi.dll` loads from bytes with its `.pdb`, as the game
  assembly does. `UiAssemblyLoader` reads and verifies each closure file once before anything loads, then works as
  `AssemblyLoader` does: new context first, old catalogue dropped, bounded unload, zombies counted.
- `NativeBridge`: `static NativeApi* Api`, `static FrameBlock* Frame`, `static int MainThreadId`.

---

## 3. Algorithms and flow

### 3.1 Hosting sequence (`hostfxr_runtime`, `dotnet_script_host`)

Anchor files, produced by `managed/Conjure.Bootstrap` (`OutputType=Exe`, references `Conjure.Managed`, `Main`
returns 0 and is never run): `Conjure.Bootstrap.dll`, `Conjure.Bootstrap.runtimeconfig.json`,
`Conjure.Bootstrap.deps.json`, `Conjure.Managed.dll` (+ `.pdb`). One `dotnet publish` of the bootstrap yields
a correct framework-dependent or self-contained layout; `script_host_config.managed_directory` points at it.

1. **Locate hostfxr.** `get_hostfxr_parameters params{ sizeof(params), assembly_path = <dir>/Conjure.Bootstrap.dll,
   dotnet_root = config.dotnet_root_override or nullptr }`. Call `get_hostfxr_path(nullptr, &size, &params)`,
   expect `0x80008098`, allocate `size` `char_t`, call again. `libnethost` is linked statically through
   `conjure::thirdparty::nethost` (`NETHOST_USE_AS_STATIC`, provided by `cmake/FindNetHost.cmake`) on GCC and
   Clang; on MSVC the host pack's `libnethost.lib` is a `/MT` release-only archive that cannot link into the
   engine's `/MD` / `/MDd` objects, so `engine/src/scripting/CMakeLists.txt` links the `nethost.lib` import
   library and copies `nethost.dll` next to the executables as a declared build output (target
   `conjure_scripting_nethost`, a dependency of `conjure_scripting`, so a cleaned `bin/` is repopulated and
   the export layout can depend on it).
   Failure -> `scripting_error::RUNTIME_NOT_FOUND` with the download URL in the message.
2. **Load hostfxr** with `core::dynamic_library` and resolve `hostfxr_initialize_for_runtime_config`,
   `hostfxr_initialize_for_dotnet_command_line`, `hostfxr_get_runtime_delegate`,
   `hostfxr_set_runtime_property_value`, `hostfxr_set_error_writer`, `hostfxr_close`. Missing symbol ->
   `HOSTFXR_INCOMPATIBLE`. `char_t` is `wchar_t` on Windows; `hostfxr_api.h` (private) owns conversions.
3. **Error writer.** `hostfxr_set_error_writer(&forward_to_log)` on the calling (main) thread; it emits
   `CONJURE_LOG_ERROR(scripting, ...)`. Registration is per thread, which is why all hosting is main-thread.
4. **Mode detection.** Parse `Conjure.Bootstrap.runtimeconfig.json` with `core::json`:
   `runtimeOptions.includedFrameworks` present => `host_mode::SELF_CONTAINED`, else `FRAMEWORK_DEPENDENT`.
5. **Initialise.** `hostfxr_initialize_parameters init{ sizeof(init), host_path = executable path, dotnet_root }`.
   - FRAMEWORK_DEPENDENT: `hostfxr_initialize_for_runtime_config(runtimeConfigPath, &init, &handle)`; accept
     `0`, `Success_HostAlreadyInitialized (1)`, `Success_DifferentRuntimeProperties (2)`.
   - SELF_CONTAINED: `hostfxr_initialize_for_dotnet_command_line(1, { bootstrapDllPath }, &init, &handle)`.
     `HostInvalidState` means a runtime already exists (only possible in tests) -> `HOST_ALREADY_RUNNING`.
6. **Properties** (first context only, before step 7): `APP_CONTEXT_BASE_DIRECTORY = managed_directory`,
   `CONJURE_ENGINE_VERSION`. GC knobs live in `runtimeconfig.template.json`: `System.GC.Server=false`,
   `System.GC.Concurrent=true`, `System.GC.RetainVM=true`, `System.Runtime.TieredPGO=true`,
   `rollForward=Major`.
7. **Delegates.** `hostfxr_get_runtime_delegate(handle, hdt_get_function_pointer, &getFn)`. In
   FRAMEWORK_DEPENDENT mode also `hdt_load_assembly` and call `loadAssembly(managedDllPath, nullptr, nullptr)`
   so `Conjure.Managed` and its `.deps.json` are loaded into the **default** ALC. In SELF_CONTAINED mode the
   bootstrap `.deps.json` already places it on the TPA. This step starts CoreCLR.
8. **Entry point.** `getFn("Conjure.Interop.NativeBridge, Conjure.Managed", "Initialize",
   UNMANAGEDCALLERSONLY_METHOD, nullptr, nullptr, &initFn)`.
9. `hostfxr_close(handle)`: delegates have process lifetime; the context is not needed again.
10. **Handshake.** `int32_t rc = initFn(&nativeApi, &managedApi)`. Managed checks `size`, `version`,
    `layout_hash` against `NativeApi.g.cs`, records the main thread id, installs stubs for null entries,
    fills `managedApi`, sets `GCSettings.LatencyMode = SustainedLowLatency`, hooks
    `AppDomain.CurrentDomain.UnhandledException` to log through native. Non-zero `rc` -> `ABI_MISMATCH`
    (message carries both hashes). Native then validates `managedApi` the same way.
11. `script_host::status() == READY`. Steps 1-9 run once per process (`hostfxr_runtime`); step 10 runs for
    every `dotnet_script_host::initialise`, and managed `Initialize` is idempotent (re-validates, refills).

Shutdown: `managed.shutdown()` destroys instances (`OnDestroy`), unloads the game ALC and clears tables. The
CLR stays resident until process exit by design.

### 3.2 Frame flow (engine loop, main thread, all exclusive systems)

```
(before)        engine scripting_subsystem::begin_frame writes frame_block (time, input snapshot from platform::input,
                the UI capture flags)
FRAME_BEGIN     scripting.frame_begin (EXCLUSIVE): hot_reload_controller::tick, flush_pending (pending OnCreate)
FIXED_UPDATE    scripting.collision_dispatch (EXCLUSIVE, before scripting.fixed_update): one dispatch_collisions
  x N steps     call over physics_world::contact_events() of the previous fixed step (R6)
                scripting.fixed_update (EXCLUSIVE): run_phase(FIXED_UPDATE) -> flush_pending()
PHYSICS_STEP    physics.push_transforms, physics.step           (no managed code)
FIXED_END       physics.pull_transforms, physics.contact_events (fills the span read in the next step)
UPDATE          scripting.ui_dispatch (EXCLUSIVE, before scripting.update; U1): one dispatch_ui_events call
                scripting.update (EXCLUSIVE): run_phase(UPDATE) -> flush_pending()
LATE_UPDATE     scripting.late_update (EXCLUSIVE): run_phase(LATE_UPDATE) -> flush_pending()
SYNC            engine.ui_update (EXCLUSIVE | RUNS_WHILE_PAUSED; an engine system): runs UI scripts
FRAME_END       scripting.frame_end (EXCLUSIVE): flush_pending (deferred OnDestroy, pending entity destroys)
```

Phase names are `ecs::system_phase` values (R1); the six systems are registered by
`register_script_systems(ecs::scheduler &, script_runtime &)` from the engine's `scripting_subsystem` (R27).

For keys, mouse buttons, and gamepads, every `OnFixedUpdate` in the first actual step sees the presses and
releases since the preceding step. A tap can set both bits while `IsKeyDown` is false. Pause, zero time scale,
and loss of focus discard waiting changes. `OnUpdate` still sees the current frame (06_engine_loop.md).

Amended 2026-12-10 (doc 19 binding): U1 adds a seventh scripting system, `scripting.ui_dispatch`, which delivers the
frame's UI events to Game scripts in one batched call and is needed with or without UI scripts; it does not run while
the editor is PAUSED, so the events stay queued (`19_ui_system.md` 4.1, 4.3). The SYNC row is not a scripting system.
The engine's `ui_subsystem` registers `engine.ui_update` (U1), which runs the UI data frontend and, from U3b, the UI
scripts in batched calls; an idle frame makes none (`19_ui_system.md` 4.1, 4.4, 9.10). It is EXCLUSIVE, as every system
that runs managed code is (D10), and RUNS_WHILE_PAUSED, so UI scripts also run while the editor is PAUSED;
FIXED_UPDATE, UPDATE and LATE_UPDATE scripts still do not (`19_ui_system.md` 4.5, 9.11).

Managed `RunPhase(phase, dt)`: if phase is FIXED_UPDATE or UPDATE, drain `_pendingStart` first (`OnStart`
once each, `Started = true`, native informed through `out_slot` flags on the next `flush_pending` snapshot:
`collect_started(slots)` is folded into `run_phase`'s return value as a count and native marks entries by
reading `started` from `conjure_create_request` order - simpler: native sets `ENTRY_STARTED` for every entry
created before this phase ran, because Start is attempted exactly once regardless of exceptions). Then
`for each class: for i < list.Count: list[i].InvokeUpdate(dt)`. Lists may shrink during iteration (swap
remove, loop re-checks `Count`); an instance removed mid-phase is skipped, never double-called. No
allocations, no dictionary lookups.

Script systems are exclusive: no other system runs concurrently, and the managed loop iterates its own
arrays, so structural changes inside a phase apply **immediately** to the world unless a query scope is
open (then they go to the command buffer and apply at `query_end`).

### 3.3 Creating scripts

`script_runtime::add_script(entity, classHash, initialFields)`: ensures `script_component` exists (immediate
add), appends a `script_entry`, and - only in play mode - pushes `pending_create{ setHandle, entryIndex }`.
Scene load in play mode and `enter_play()` push one pending create per entry.

`flush_pending()`: for each pending create whose class exists in the active registry, `json_to_blob` into a
`core::memory::frame_allocator` buffer, fill `conjure_create_request` (flag `ALREADY_STARTED` when
`ENTRY_STARTED`), then **one** `create_instances` call. Managed per request: `Factory()`, set
`Entity`/`Slot`, `ApplyFields`, insert into phase lists for overridden callbacks only, `OnCreate` under the
guard, queue `OnStart` unless `ALREADY_STARTED`. Native stores `out_slot` and the reverse map entry. Missing
class -> `ENTRY_CLASS_MISSING`, JSON kept, one warning per class with the name of the first object.

`Prefab.Instantiate` / `Entity.Create` from C# return a live entity immediately (structural change applied
directly, D10/3.2); their scripts are created in the `flush_pending` of the current phase, so `OnCreate` runs
the same frame and `OnStart` before the next update phase.

Entity names: `entity_create`'s name, `entity_get_name` and `entity_find_by_name` go through
`script_runtime::set_entity_name` / `entity_name` / `find_entity_by_name`. While an installed `entity_name_source`
(`set_entity_name_source`) answers `keeps_names_of(world)` for the attached world, those calls go to it and the
runtime's own table is neither read nor written. The bindings install one over the active scene's `scene::name`
component when they fill the table with the entity group available (`15_bindings.md` 2.3), so the scene is the one
source of truth: a name a scene file authored is found before any script named the entity, a name `entity_create`
gives is interned into the scene (`core::string_id`), a lookup hashes the queried text without interning it, and
`find` answers the first entity `scene::find_by_name` lists, which is world order (archetype by archetype, then
chunk rows), neither creation nor hierarchy order. Without an installed source, or once it stops keeping the
world's names (no active scene or bindings context, for example after the bindings shut down), the runtime answers
from its own table, so `Entity.Create(name)` / `Entity.Find(name)` work with ecs alone: there `find` returns any
live match, in no particular order, and a name lives until its entity is destroyed by any path or the world is
detached.

### 3.4 Destroying scripts and entities

- `Entity.Destroy()` from C#: `entity_destroy` checks for a `script_component` with live slots. If present it
  records the entity in `mPendingEntityDestroys` and returns; otherwise the entity is destroyed immediately.
  `flush_pending()` then calls `destroy_instances(slots, callOnDestroy = 1)` (**entity still alive** during
  `OnDestroy`), frees the set, and destroys the entity.
- Destroys initiated natively (editor delete, native systems): a `world::observe(scriptComponentId, REMOVED, ...)`
  observer (fires before the data is destroyed, R5/R29) calls `script_runtime::on_component_removed(entity, component)`, which detaches the set and queues its
  slots; the next `flush_pending` runs `OnDestroy` with `Entity.IsAlive == false`. Documented: `OnDestroy`
  releases script-owned resources; it must not assume components exist.
- Scene unload: `scene_manager::on_before_unload` fires while the unloading roots are alive, and the engine's
  `scripting_subsystem` asks `scene_manager::unload_leaves_nothing_alive(id, roots, unloading)`. When it answers
  false (an additive unload, or any unload that leaves other entities alive) only the unloading subtrees' instances
  go, through `destroy_entities(unloading, callOnDestroy = true)`; the instances, pending creates and recorded
  activity changes of every other entity are untouched. When it answers true (`unload_all`'s final
  `SCENE_ID_AUTHORED` pass, or subtrees that make up the whole world) `destroy_all(callOnDestroy = true)` runs.
  Entities that belong to no scene record, an unsaved editor scene's authored entities and the roots scripts spawn
  at run time (`Entity.Create`, `Prefab.Instantiate` without a parent), therefore keep their instances through the
  last record's unload, until `unload_all`'s final pass; an entity spawned under a scene's root goes with that scene.
- `exit_play()` (`set_mode(EDIT)`) and `shutdown()`: `destroy_all(callOnDestroy = true)`. Every bulk path runs
  before the entities are torn down, so it sees alive entities. `remove_script(entity, id)` destroys one entry the
  same way.

### 3.5 Collision dispatch

Physics exposes `physics::physics_world::contact_events() -> std::span<const contact_event>` (`{ entity a, b;
vec3 point, normal; float impulse; kind }`, sorted by body-id pair, filled by `physics.contact_events` in
FIXED_END and cleared at the next PHYSICS_STEP; the ECS has no event queue, R6). `scripting.collision_dispatch`
(exclusive, first system of FIXED_UPDATE, so callbacks see the previous step's contacts) looks up both
participants' `script_set`s, emits one `conjure_collision_record` per entry whose class `callback_mask` has
the matching bit (normal flipped for `b`), builds the array in the frame allocator and sends **one**
`dispatch_collisions`. Managed indexes `_instances[record.slot]` directly and calls
`OnCollisionEnter(in Collision)`, `OnCollisionStay`, `OnCollisionExit`, `OnTriggerEnter(Entity)`,
`OnTriggerStay(Entity)`, or `OnTriggerExit(Entity)`.

Amended 2026-12-29 (#461). Bit 15 of the callback mask selects `TRIGGER_STAY`. If a loaded class
subscribes, the engine appends continuing trigger pairs after the ordinary contacts in the same
batch. The main thread dispatches them before `OnFixedUpdate`. The pair carries the two entity
handles. A trigger stay requires no manifold or impulse. See `14_physics.md` 3.6 for the separate cap.

### 3.6 Fields: apply, collect, inspector

`ApplyFields` walks the blob with `FieldBlobReader`, binary-searches `ScriptClassInfo.Fields` by hash and
calls `FieldAccessor.Set` (cached `FieldInfo`, boxing acceptable at load time). Unknown hashes are counted
and logged once per class in Debug. `CollectFields` writes with `FieldBlobWriter`; if `capacity` is too
small it returns the needed size and native retries once with a grown frame buffer.

Inspector contract (editor, area D): schema from `script_class_registry`, values from `script_entry.fields`.
Edit mode: `set_field(id, fieldHash, json)` rewrites the JSON only. Play mode: `set_field` rewrites the JSON
*and* sends a single-field blob through `apply_fields`; `collect_entry_fields(id)` refreshes the JSON from
the live instance for display. Entity fields hold `uint64_t` ids; `remap_entity_fields(entity, remapFn)`
rewrites them during scene load / prefab instantiation using the class schema (LIST of ENTITY included) and
re-applies when live.

As built (2026-12-26, #421): in edit mode the inspector lists every field of the class that is not
`[HideInInspector]`, at `field_value(field, own)`: the entry's own value where it fits, else the class default. It
writes only the member that was edited, with `component.set`, so the entry, `component.get` and the scene file hold
the fields somebody set and no others. `play_edit_log`, the Persist panel and the asset references of a scene read the
same `field_value`. An `AssetRef` field, or a list of them, is drawn as asset slots that take the meta's `assetType`
(#417), an `Entity` as an entity slot, an enum as its `enumNames` (a `[Flags]` enum as a checkbox for each) and a
`LayerMask` as the project's 32 collision layers. A valid `[Range]` limits the numbers the inspector writes, those of a
list included, and `[Tooltip]` is the label's help (#308). Values from code or files are never clamped. `commit_staging`
stores the numbers of a DOUBLE default as reals (`field_numbers`), as it did those of the single-precision kinds.

An entry keeps its class's name (`script_entry::className`) while the class is not loaded: read from `"class"` when it
fits the `"hash"` beside it (a name that does not is dropped, the hash decides), given by `add_script`'s form that takes
a name, and written back as `"class"`. A loaded class always writes its own name.

Marked entity fields (`script_entry::entityFields`) keep references right while the class's metadata is not loaded (the
null host, a class missing from the assembly). Three things mark a field: `add_script`'s `entityFields` argument; the
first remap of an archive, whose references are archive-local ids no other field kind writes (`find_archive_references`:
a whole number, or a list with at least one such number, whatever stands beside it: the real id of a deleted entity, or
of one outside the prefab, does not hide the others); and an assembly load that takes away the class or the field that
described a reference.

A saved script entry (the `{"scripts":[...]}` form `serialize_entity_scripts` and the serializer's `writeJson` write)
names fields as `"entityFields"`, sorted and only when there is at least one. A field with entity references is named
when no loaded class describes it, or when it holds at least one real id (not null, not archive-local). The second half
is for the live form: undo, a restore or a copy may read it back after a reload took the class away, and then nothing
else tells a real id from a number. A scene file written with its classes loaded names no field, unless one refers to an
entity that is not in the file. An archive's own form lists its undescribed references the same way, so a prefab
instance and its asset give the same text.

`remap_entity_fields`, the serializer's `remapEntities` and the archive paths rewrite such a field through
`remap_marked_entity_fields_json` when the class schema does not describe it: a number is one packed id, an array is
remapped element by element (an element that is not a number becomes the null entity), any other value is left alone; a
field the loaded class describes follows its schema instead. On read (`deserialize_entity_scripts`, `readJson`) a
missing key marks nothing, an empty array marks nothing and is not written back, repeats are dropped and the names
sorted; `null`, any other non-array, or an array holding a non-string or an empty name is `INVALID_ARGUMENT`, and the
set is left untouched.

Two limits:

- A field whose type changed in the code follows its new type. When it was an `Entity` and is a `long` now, the file's
  number is no reference any more, and a save does not renumber it. Changed back later, the field may name another
  entity.
- A file written before entries kept their class's name can hold an empty `"class"`. While the class is not loaded, a
  prefab instance and its asset can then differ in that name, and the instance shows an override. It goes when the class
  is loaded and the file is saved again.

### 3.7 Field discovery (managed reflection, per assembly load)

For each non-abstract, non-generic `ScriptBehaviour` subclass with a public parameterless constructor:
fields in `MetadataToken` order, included when (`IsPublic` or `[SerializeField]`) and not `static`,
`readonly`, `const`, `[NonSerialized]`. Kind from the field type: `bool, int, long, float, double, string,
Vector2/3/4, Quaternion, Color, Entity, AssetRef<T>, enum, List<E>/E[]` with `E` a non-LIST kind. A `LayerMask` is
an `INT32` whose meta says `layerMask`. Anything else, an enum backed by `long` or `ulong` included, is skipped with an
INFO log. `[Range]`, `[Tooltip]`, `[HideInInspector]`, and enum names populate
`meta_json`; the default value is read from a throwaway instance. Overridden callbacks:
`type.GetMethod(name, Instance|NonPublic|Public).DeclaringType != typeof(ScriptBehaviour)`. Each class and
field is reported to native through `script_register_class` / `script_register_field` into the staging
registry. The catalog is owned by the ALC and dropped at unload (D9).

As built (2026-12-26, #432): the fields are reported in the order of the C# code, base classes first, and the native
registry keeps that place (`script_field_info::order`, `script_class_info::fields_in_order`); the Inspector lists a
script's fields by it, and values the class has no field for after them by name. Blobs, lookups and the managed
`Fields` stay sorted by hash, and scene files are not touched. The order is that of the `Field` rows of the assembly's
metadata. ECMA-335 keeps a type's rows together; that the compiler writes them in the order of the declarations is what
Roslyn does, not a rule of the C# language, but `[StructLayout(LayoutKind.Sequential)]` rests on the same order. For a
class in several files the language gives no order between the files: each file's fields stay together, the files in the
order they are given to the compiler. An exported game reads the same assembly and lists no fields, so nothing depends
on the order there.

### 3.8 Hot reload (`hot_reload_controller`, main thread, frame boundary)

The controller coalesces `request()` calls for 200 ms by default. An immediate request bypasses the delay.
`scripting.frame_begin` ticks the controller. Its optional output DLL watch is off by default. The editor
tracks source changes itself (04_editor.md 3.2). Its `script_build` installs `script_runtime::set_load_check`.
Both initial load and reload pass through `reload_internal` before replacing any classes. The editor
requires the current build from 3.10. A native module reload may reuse the bytes already running after
a source edit. The explicit `script.reload` command checks freshness first. When no eligible source remains,
the editor can call `unload_game_assembly` before Play to retire the previous classes.

The reload sequence follows.

1. Load the new assembly into a collectible context and stage its classes. On failure discard the staged
   registry and leave the running assembly and its instances alone.
2. Refresh each live entry's JSON with the active schema. Keep unknown keys and record which fields hold
   entity references so they survive a change to the schema.
3. Clear pending creates and destroy the old slots without `OnDisable` or `OnDestroy`.
4. Unload the previous context. After at most ten GC passes, a surviving context increments
   `zombieAssemblies` and produces a warning. Look for statics, timers and threads holding references.
5. Commit the new registry. In Play, recreate instances with the new schema and the saved fields. An entry
   whose `OnCreate` returned gets `OnReload` and skips `OnEnable`. If creation was queued or `OnCreate`
   threw, it gets `OnCreate`. An entry with `STARTED` skips `OnStart`. A missing class keeps its JSON.
6. Notify listeners through `on_reloaded`. In edit mode the registry changes without creating instances.

The serialised fields of 3.7 carry over. Private, non-serialised instance fields start at their initial
values. The field format represents a null string as `""` and a null list or array as an empty collection.
Test `Count` or `Length` after reload.

A Distribution game has no hot reload. Its scripting subsystem creates no controller, and `script_runtime` asks
the runtime-loading gate (`conjure/core/runtime_loading.h`, CONVENTIONS.md section 9) before it loads any game
assembly: once a gated run's startup has ended, a load or reload is `NOT_SUPPORTED` and nothing changes. The load goes
through the hostfxr that startup admitted, where `runtime_loading::admit()` never sees it, so the runtime asks
itself (#222).

Amended 2026-12-10 (doc 19 binding): the UI reload (U3b; `19_ui_system.md` 9.12, 9.17). UI scripts live in their own
context (2.3), so a UI-only change rebuilds `GameUi.csproj` alone, and this controller runs the UI reload in the next
FRAME_BEGIN, in Play, under PAUSED and in edit mode:

1. Verify and load the new `GameUi.dll` into a new UI context; on failure nothing changes.
2. Drop every UI-script object and native handler registration, edit-mode preview objects included (D7).
3. Unload the old context with the bounded loop of step 4 above; a survivor is a zombie WARN.
4. Create new script objects, check each class's frontend hash against its document and register its handlers.
5. Run `OnReloaded` in that frame's `engine.ui_update` (3.2).

Game scripts keep their private state and their UI subscriptions, because the game context does not reload. A change
to the helper library `GameShared` reloads both contexts in one FRAME_BEGIN, the game context first.

### 3.9 DOD escape hatch (`Conjure.Dod`)

```csharp
using var query = ComponentQuery.Begin<LocalTransform, Velocity>();
while (query.NextChunk(out ChunkView chunk)) {
    Span<LocalTransform> transforms = chunk.Get<LocalTransform>(0);
    ReadOnlySpan<Velocity> velocities = chunk.Get<Velocity>(1);
    for (int i = 0; i < chunk.Count; ++i) { transforms[i].Position += velocities[i].Linear * Time.DeltaTime; }
}
```

`ComponentQuery` and `ChunkView` are `ref struct`s: they and their spans cannot be boxed, captured or stored in a
field, so the compiler keeps them on the stack, not inside the scope. A span taken before `Dispose`, or a copy
of the (mutable) `ComponentQuery` made before the original's `Dispose`, still points at the scope's memory
afterwards; using either after `Dispose` is undefined (sweep F674). `ComponentType<T>.Id` is resolved once per class
load through `component_lookup_type(nameHash, Unsafe.SizeOf<T>(), layoutHash)` where both sides compute
`core::reflect::type_info::layout_hash()` (`10_core.md` 2.11: FNV-1a 64 over `(name, kind, offset, size)` of every
field in declaration order; C# derives names by lower-casing the first letter and kinds from the field type,
`15_bindings.md` B10; fields named `Pad*` are padding and excluded; R61);
`0` means mismatch and `Begin` throws `InvalidOperationException` (caught by D11, logged once). `query_begin` is
rejected (`WRONG_THREAD` / `NOT_IN_PHASE`) unless called on the main thread during a script phase; it holds an
`ecs::iteration_scope` from `world::lock_iteration()` (the ECS refuses structural calls while locked; while the scope is
open every structural request arriving through the bindings is routed into the script runtime's `command_buffer` and
flushed at `query_end`, R5), fills a native-owned `conjure_chunk_view[]` valid until `query_end`, and stamps as changed
the column of every requested type it does not leave read-only. `ComponentQuery.Begin` opens every scope through
`query_begin_access` (native API version 4), whose write mask has a bit per requested type; a `QueryReadOnly` argument
clears the bits of the types it names, so their columns keep their change versions and `ChunkView.Get` on them throws
(`ChunkView.GetReadOnly` reads them). `query_begin` is the same entry with every bit set (`15_bindings.md` 10; amended
2026-12-11, code sweep F610). A scope still open at phase end is force-closed with a WARN naming the class. Outside
Distribution `query_end` overwrites the chunk view array (0xDD), which catches some uses after `Dispose` (a stale copy's
next chunk) but not a span already handed out, whose column memory is untouched.

Amended 2026-12-23 (code sweep F196): a column declared `scoped`, as in `scoped Span<LocalTransform> column =
chunk.Get<LocalTransform>(0);`, cannot leave the method, because the compiler refuses to return it (CS8352). The CTest
`managed.scoped_query_span_cannot_return` holds that: it builds a game script that reads a scoped column inside a query,
which must compile, and a copy that returns the column, which must fail with CS8352 at the return. It guards that
explicit pattern only. A plain span can still outlive its query, because `Dispose` gives the compiler no lifetime to
check against.

Mirrors of native components are `[NativeComponent("conjure.scene.local_transform")]` (the registered component
name, R61) blittable structs
with `StructLayout(LayoutKind.Sequential)`; the layout test in 10 catches drift. User-defined
`[EcsComponent] unmanaged struct` types are registered at assembly load through `component_register_managed`
(name, size, alignment, layout hash, field schema JSON): `native_api_core.cpp` parses the schema into
`ecs::dynamic_field_desc`s and calls `component_registry::register_dynamic` (same name -> same id across
reloads), making them ECS component types usable in queries and `Add/Get/SetComponent<T>` (copy in/out). The
ABI `typeId` is `component_id.value` widened to 32 bits; 0 is never handed out (it is `unresolved_components`)
and means failure (R4). A layout change across reload with live instances keeps their values: their bytes are copied,
then `remove_from_all -> redefine_dynamic -> add_raw`, and each field that still has its name and type gets its value
back wherever it lies now (`ecs::convert_component`); a new field has its default value. A field that was removed,
renamed or given another type loses its value: one WARN names the component, those fields and how many objects had one,
and `on_component_values_dropped` marks the open scene as changed in an editor, so closing it asks before anything is
lost (while playing, the scene is marked when Play ends). Nothing dropped, no WARN, and the scene stays as saved as it
was. Undo steps from before the reload still apply; the step of a dropped field fails once and is then passed over.
Without instances `redefine_dynamic` alone suffices (amended 2026-12-26, #424: until then every value of such a
component was set to 0). A redefinition needs a quiescent registry
(`01_ecs.md` 2.2), so `component_register_managed` first holds it (`component_registry::hold_for_redefinition`) and
keeps the hold until the instances are back: readers of component descriptions on other threads (the scene and
prefab loaders on asset jobs) wait meanwhile, and none can start between the check and the swap. A hold this thread
already has covers it (`run_frame` holds the registry while it applies module requests, a module reload's game
assembly reload among them). When the hold is refused (`REGISTRY_BUSY`: a world locked for iteration or owned by
another thread, a reader open, another thread's hold), the type is not redefined: one WARN says the layout changed at
a non-quiescent point, the entry answers 0 and the SDK logs that the struct was not registered, and the old layout and
the live instances' data stay as they were, untouched rather than half stripped (amended 2026-12-11, code sweep
F257).

### 3.10 Building managed projects (`managed_build.h`, `cmake/ConjureManaged.cmake`)

- `conjure_add_managed_project(NAME <n> PROJECT <csproj> OUTPUT <dir> SOURCES <cs files...> [CONFIGURATION ...]
  [PROPERTIES ...] [DEPENDS ...] [SKIP_SOURCES_CHECK] [CLEAN_OUTPUT])` creates target `conjure_managed_<n>` running
  `dotnet build <csproj> -c <configuration> -o <dir> --artifacts-path <calling directory's build dir>/artifacts/<n>
  --nologo -clp:NoSummary` (the configuration defaults to Debug for the Debug build type and Release otherwise). It
  never passes `ContinuousIntegrationBuild` (code sweep F776: debug information keeps this machine's real paths); only
  an export sets it. `CLEAN_OUTPUT` empties `OUTPUT` before every build, for an output the project alone writes, so a
  file an earlier build left there that the project no longer produces does not survive (amended 2026-12-15). The target
  runs behind a stamp file depending on the listed sources, the csproj and every project file it reaches through
  `<ProjectReference>` (each also a configure dependency; a missing referenced project is a configure error) (no
  globbing in CMake). `conjure_managed_sources_match` compares the listed sources with the project's `Compile`
  items. The one wildcard it expands is `Include="assets/**/*.cs" Exclude="assets/**/bin/**;assets/**/obj/**"`.
  `-o` redirects the assemblies. Restore and compile intermediates follow `--artifacts-path`, one directory
  per managed target of the build tree. Concurrent trees and `ScriptVariant` builds have separate `obj/`
  directories, and nothing is written
  beside the projects (`managed/Directory.Build.props` defaults `ArtifactsPath` to `build/managed_artifacts` for builds
  run by hand; the CTest check `conjure_managed_source_tree_clean` fails when an `obj/` or `bin/` appears in
  `managed/`). On multi-config generators the stamp carries `$<CONFIG>` and the shared output holds the configuration
  built last. `conjure_scripting` depends on `conjure_managed_sdk` when `CONJURE_BUILD_MANAGED`. A .NET host pack
  missing with `CONJURE_WITH_SCRIPTING=ON` only warns: the root `CMakeLists.txt` turns scripting off, the configuration
  summary shows it, and `-DCONJURE_WITH_SCRIPTING=OFF` makes the choice silent. `dotnet` missing with
  `CONJURE_BUILD_MANAGED=ON`, or a `global.json` SDK that is missing or older than `CONJURE_DOTNET_MIN_MAJOR`, is a
  configure error. The root `CMakeLists.txt` runs `include(ConjureManaged)` before `add_subdirectory(managed)`, so
  `managed/` and `samples/` (feature_test's game assembly) share its settings. The include sets
  `CONJURE_MANAGED_CMAKE_FILE` and `CONJURE_DOTNET_EXECUTABLE` as variables of the including directory, while the
  function is visible everywhere: a call from a directory that `include(ConjureManaged)` does not enclose reads them
  empty and stops the configure with a `FATAL_ERROR`, instead of a build step that only touches its stamp and CTest
  checks that run `cmake -P ""` and pass without checking anything.
- CLR cases such as `test_dotnet_script_host.cpp` require `precondition::DOTNET_RUNTIME`.
- `managed_build_runner::build(request, onComplete)` runs `dotnet build` through `core::process` on the
  `dotnet-build` dedicated thread, or inline without a running job system. It posts the build report to the
  main thread in either case. Compiling and loading are separate operations.

**The game project (amended 2026-12-26).** `Game.csproj` lives in the project's folder, beside the `.cnjr` file.
The engine writes a missing file from the template for `script.create`, `script.write`, a compile with eligible sources,
or the standard game build in an export. The template disables default items and uses the glob above, substituting
the configured `assets_root`, which must be a subfolder of the project. New scripts default to
`assets://scripts`. Any folder in the project's assets can hold sources, including generated UI code.

`engine::find_project_scripts` lists present, unshadowed primary records in the `assets` mount, matching
`.cs` without regard to case. It uses the source hash or hashes the file if the record has none. For the
default glob, `bin` and `obj` at any depth are excluded and the ending must be lower-case outside Windows.
The list keeps excluded sources so callers can explain omissions.

`conjure/engine/script_source.h` reads the classes those files declare without compiling them. `read_source` scans one
text, `read_project_source` a listed script, and `find_script_classes` marks the classes that derive from
`ScriptBehaviour`. `source_file::isComplete` is false for a file that cannot be read, has changed since the asset scan
or ends inside a comment, string or scope. It is false too when the branches of an `#if` leave different namespaces or
enclosing types. The editor's script commands, the Inspector and the export share this reader
(04_editor.md 3.2).

The editor runs the build in the project root with `--artifacts-path .conjure/scripts` and a relative
`OutDir` of `.conjure/scripts/bin/<configuration>/`. It supplies `ConjureManagedDir` for the SDK assemblies
and writes `.conjure/scripts/Conjure.props` for an IDE. A manual build can also pass the property explicitly.
The editor updates a recognised `Conjure.props` wrapper if it is older or names another SDK folder. It leaves an
up-to-date file in place and refuses to overwrite a customised one.

1. Before starting dotnet, check script locations. Refuse paths the asset database cannot represent, scripts
   reached through linked folders, and file links escaping the assets.
2. The editor and the standard export inject `managed_build.targets`. With `ConjureAssetsDir` set it
   rejects `ProjectReference` (`CONJURE002`) and checks `Compile` items before and after `CoreCompile`
   (`CONJURE001`). SDK sources in the intermediate directory are allowed, except package inputs under
   `NuGet`. DLL references and library packages are allowed. The check deletes the intermediate assembly
   before compilation so a previous rejected output cannot be reused.
3. Read the fresh `ConjureBuildList`. Compare actual sources with the asset list and warn about omissions.
   The editor tries to register newly seen files. A missing list or an unresolvable source prevents use
   of the build.
4. For the editor, `build.json` beside `Game.dll` records content hashes for the assembly, scripts,
   `Game.csproj` and its `.user` file, build settings, and references. Settings include `Directory.Build.props`,
   `Directory.Build.targets`, `Directory.Build.rsp`, `Directory.Packages.props`, NuGet configuration,
   `packages.lock.json`, and `global.json` in the project and its ancestors. The list includes resolved DLLs
   and in-project resources, additional files, and analysers, excluding framework and package entries.
   A custom import or a newly matching DLL wildcard can escape this check. It is a freshness check for
   a trusted project. A save during compilation can invalidate the result even if the old bytes return.
   The editor handles retries as described in 04_editor.md 3.2.

**Planned UI builds.** The separate UI and shared projects below belong to the UI design. Their sources must
remain under the assets root and outside the game glob (19_ui_system.md D48).

- Amended 2026-12-10 (doc 19 binding): the `GameUi` build (`Conjure.Ui` in U1, the rest in U3b;
  `19_ui_system.md` 9.5, 9.6, 9.8, 9.17). `Conjure.Ui` is built like `Conjure.Managed` and ships beside it (4.1); the
  verifier tool `Conjure.UiVerifier.dll` and `Conjure.UiVerifier.targets` ship with the SDK. A project's UI scripts
  build from `<project>/ui_scripts/GameUi.csproj` (written by `ui.script.create`) to
  `ui_scripts/bin/<configuration>/GameUi.dll`, against `Conjure.Ui.dll`, the .NET libraries, the optional helper
  library `<project>/shared/GameShared.csproj` and admitted NuGet packages; `Game.dll` and `GameUi.dll` never
  reference each other. `GameUi.csproj` and `GameShared.csproj` import the targets, which run the IL verifier after
  every build and print refusals in the `path(line,col): error CUIxxxx: message` form that `managed_build_runner`
  already parses. The editor's file watcher builds whichever project's sources changed; whenever `GameShared.csproj`
  exists, every Game, UI and Shared build goes through one queue that runs one build at a time, and a change that
  touches several projects runs `GameUi.csproj` then `Game.csproj`.

### 3.11 Export

The standalone runtime reads `scripting.assembly` from the project file. The editor builds its own copy (3.10).
For an export, `export_pipeline` publishes the bootstrap or stages a prebuilt SDK, then builds the game's
`Game.csproj` in Release against that SDK when there are scripts. It writes the managed output under
`<export>/managed` with separate intermediates. The standard game project uses the same source checks as
the editor. See `06_engine_loop.md` 3.6 for discovery, refusals, warnings, and the exported assembly path.

For a framework-dependent run without an available .NET runtime, required scripting fails startup with
`SCRIPT_RUNTIME_NOT_FOUND`. With optional scripting the standalone engine warns and continues without scripts.

Amended 2026-12-10 (doc 19 binding): the `GameUi` export (`19_ui_system.md` 9.5, 9.6, 9.17, 9.18). `scripting` gains
`ui_assembly`, which the exported `project.json` sets to `managed/ui/GameUi.dll`. When the project has
`GameUi.csproj`, the export restores it in locked mode and builds it with the Game build's artifacts path and
settings, so `GameShared` compiles once; it verifies the exact bytes of the closure (`GameUi.dll`, `GameShared.dll`,
admitted package assemblies), copies them into `<export>/managed/ui/` with `ui_closure.json`, and writes
`PACKAGE_NOTICES.txt` (U3b). A refused UI assembly, helper or package fails the export, and so does a
`managed/GameShared.dll` that differs from `managed/ui/GameShared.dll`. The prebuilt-SDK check gains `Conjure.Ui.dll`
always (U1), and `Conjure.UiVerifier.dll` and `Conjure.UiVerifier.targets` when the project has `GameUi.csproj` or
`GameShared.csproj`.

### 3.12 Saved data (`Save`)

`Api/Save.cs` keeps a game's settings, a flat JSON object of booleans, integers, floats, and strings in `settings.json`,
and whole UTF-8 text files under `files/`. `save_get_directory` answers the folder: `.conjure/play-data` in the project
for an editor's Play, so a test never touches a player's data, and `Games/<project name>` in the per-user configuration
folder (`11_platform.md` P16) for an exported game. A name that is not plain becomes a readable part and a hash.

Settings are read once per Play and written together. `script_runtime::flush_saved_data` sends `game_event`: `END_FRAME`
from `scripting.frame_end`, where the SDK writes changed settings at most once a second, and `FORCE_SAVE` when a scene
was loaded or unloads and when Play ends; the managed `Shutdown` and a reload save too. `BEGIN_PLAY` and `END_PLAY`
clear what the SDK holds between two Plays, the random stream and the window overrides included. `WriteText` writes its
file at once.

`Runtime/SaveFiles.cs` writes a temporary file beside the target and moves it into place, resolves every link of the
path so that none leads outside the save folder, and refuses names one system could not create. `settings.json` is
limited to 1 MiB, a text file to 8 MiB. A damaged `settings.json` is moved to `settings.damaged.json` and the game
starts from its defaults. A file that cannot be read or written is one WARN, never an exception, and calls from another
thread are ignored.

---

## 4. Public API (`engine/include/conjure/scripting/`)

| Header | Main types |
|---|---|
| `log_category.h` | `CONJURE_DECLARE_LOG_CATEGORY(scripting)` |
| `native_api.h`, `native_api.inl` | `conjure_native_api`, `conjure_managed_api`, `conjure_frame_block`, `conjure_input_block`, records and enums of 2.1, `CONJURE_NATIVE_API_VERSION`, `CONJURE_NATIVE_API_HASH` |
| `scripting_error.h` | `enum class scripting_error : u16`, `scripting_error_name`, `status_of`, and the `scripting` error category |
| `script_host.h` | `script_host` (interface), `script_host_config`, `script_host_status`, `script_backend`, `host_mode`, `host_capabilities`, `create_script_host`, `is_runtime_available()` (static hostfxr probe without starting the CLR; used as a test precondition, R28) |
| `dotnet_script_host.h` | `class dotnet_script_host final : public script_host` |
| `null_script_host.h` | `class null_script_host final : public script_host`, `null_host_recorder` |
| `script_fields.h` | `field_blob_writer`, `field_blob_reader`, `json_to_blob`, `blob_to_json`, `remap_entity_fields_json` |
| `script_class_registry.h` | `script_field_info`, `script_class_info`, `class script_class_registry` |
| `script_component.h` | `script_component`, `script_entry`, `script_set`, `script_entry_id`, `class script_store`, `register_script_component(ecs::component_registry &)` |
| `script_runtime.h` | `class script_runtime`, `script_runtime_config`, `script_mode`, `collision_event`, `entity_name_source` (3.3) |
| `script_system.h` | `register_script_systems(ecs::scheduler &, script_runtime &)` (the EXCLUSIVE systems of 3.2: seven since U1, with `scripting.ui_dispatch`) |
| `hot_reload.h` | `class hot_reload_controller`, `enum class reload_state : uint8_t` |
| `managed_build.h` | `class managed_build_runner`, `build_diagnostic`, `build_report` |

Private sources (`engine/src/scripting/`): `hostfxr_api.h`, `hostfxr_runtime.{h,cpp}`,
`dotnet_script_host.cpp`, `null_script_host.cpp`, `script_runtime.cpp`, `script_component.cpp`,
`script_fields.cpp`, `script_class_registry.cpp`, `script_system.cpp`, `hot_reload.cpp`, `managed_build.cpp`,
`native_api_core.cpp` (log_*, script_*, entity_*, component_*, query_* entries owned by this module, R26), `README.md`.

```cpp
namespace conjure::scripting {

    enum class scripting_error : u16 {
        RUNTIME_NOT_FOUND = 1, HOSTFXR_INCOMPATIBLE, RUNTIME_CONFIG_INVALID, MANAGED_SDK_MISSING,
        HOST_ALREADY_RUNNING, ABI_MISMATCH, ASSEMBLY_LOAD_FAILED, ASSEMBLY_LEAKED, CLASS_NOT_FOUND,
        FIELD_NOT_FOUND, FIELD_BLOB_INVALID, INSTANCE_NOT_FOUND, WRONG_THREAD, NOT_IN_PHASE, BUILD_FAILED,
        NOT_INITIALISED, NOT_SUPPORTED, COUNT
    };

    enum class script_backend : uint8_t { DOTNET, NULL_HOST };
    enum class script_host_status : uint8_t { UNINITIALISED, READY, DISABLED };
    enum class script_mode : uint8_t { EDIT, PLAY };

    struct script_host_config {
        script_backend backend = script_backend::DOTNET;
        std::filesystem::path managed_directory = {};       // Conjure.Bootstrap.* and Conjure.Managed.dll
        std::filesystem::path dotnet_root_override = {};    // empty = nethost default lookup
        bool wait_for_debugger = false;
    };

    class script_host {
        public:
            script_host();
            virtual ~script_host();

        public:
            /// <summary>Starts (or attaches to) the runtime and performs the ABI handshake. Main thread only.</summary>
            [[nodiscard]] virtual core::result<void> initialise(
              const script_host_config &config,
              conjure_native_api &nativeApi
            ) = 0;

            /// <summary>Stops managed execution for this host. The CLR stays resident until process exit.</summary>
            virtual void shutdown() = 0;

            [[nodiscard]] virtual const conjure_managed_api &managed_api() const noexcept = 0;
            [[nodiscard]] virtual script_host_status status() const noexcept = 0;
            [[nodiscard]] virtual script_backend backend() const noexcept = 0;
    };

    /// <summary>Creates the host for the backend; NULL_HOST never fails.</summary>
    [[nodiscard]] std::unique_ptr<script_host> create_script_host(script_backend backend);

    struct script_runtime_config {
        script_host_config host = {};
        std::filesystem::path game_assembly_path = {};     // optional at initialise time
        script_mode initial_mode = script_mode::EDIT;
    };

    /// <summary>
    /// Where the core entity_* names live when the engine keeps them elsewhere (3.3): the bindings install one over
    /// the active scene's scene::name.
    /// </summary>
    class entity_name_source {
        public:
            virtual ~entity_name_source();

        public:
            // false: the runtime's own table answers
            [[nodiscard]] virtual bool keeps_names_of(const ecs::world &world) const noexcept = 0;
            [[nodiscard]] virtual std::string_view name_of(ecs::entity entity) const noexcept = 0;
            [[nodiscard]] virtual ecs::entity find(std::string_view name) = 0;
            virtual void assign(ecs::entity entity, std::string_view name) = 0;
    };

    class script_runtime {
        private:
            std::unique_ptr<script_host> mHost = nullptr;
            conjure_native_api mNativeApi = {};
            alignas(64) conjure_frame_block mFrameBlock = {};
            script_class_registry mClasses = {};
            script_store mStore = {};
            std::vector<pending_create> mPendingCreates = {};
            std::vector<int32_t> mPendingDestroySlots = {};
            std::vector<ecs::entity> mPendingEntityDestroys = {};
            ecs::world *mWorld = nullptr;
            ecs::command_buffer mDeferredCommands = {};   // Structural requests made inside a DOD query scope (R5, R54).
            script_mode mMode = script_mode::EDIT;
            script_phase mCurrentPhase = script_phase::COUNT;

        public:
            explicit script_runtime(std::unique_ptr<script_host> host);
            ~script_runtime();

            script_runtime(const script_runtime &) = delete;
            script_runtime &operator=(const script_runtime &) = delete;

        public:
            /// <summary>
            /// Bindings must have filled native_api() before this call. Fills the core entries, then runs
            /// on_core_entries_filled over the complete table, before validation, the handshake and the game assembly
            /// load. A host or validation failure leaves the runtime DISABLED.
            /// </summary>
            [[nodiscard]] core::result<void> initialise(const script_runtime_config &config);
            void shutdown();
            void attach_world(ecs::world *world);

            [[nodiscard]] core::result<void> load_game_assembly(const std::filesystem::path &assemblyPath);
            [[nodiscard]] core::result<void> reload_game_assembly(const std::filesystem::path &assemblyPath);

            /// <summary>EDIT -> PLAY creates every instance; PLAY -> EDIT destroys them with OnDestroy.</summary>
            void set_mode(script_mode mode);
            void run_phase(script_phase phase, float deltaTime);
            void flush_pending();
            void dispatch_collision_events(std::span<const collision_event> events);
            void destroy_all(bool callOnDestroy);
            /// <summary>destroy_all for the listed entities only (an unload leaving others alive, 3.4).</summary>
            void destroy_entities(std::span<const ecs::entity> entities, bool callOnDestroy);

            [[nodiscard]] script_entry_id add_script(ecs::entity entity, uint64_t classHash, core::json::value fields);
            void remove_script(ecs::entity entity, script_entry_id id);
            [[nodiscard]] core::result<void> set_field(
              script_entry_id id,
              uint64_t fieldHash,
              const core::json::value &value
            );
            [[nodiscard]] core::result<core::json::value> collect_entry_fields(script_entry_id id);
            [[nodiscard]] core::result<core::json::value> serialize_entity_scripts(ecs::entity entity) const;
            [[nodiscard]] core::result<void> deserialize_entity_scripts(
              ecs::entity entity,
              const core::json::value &scripts
            );
            void remap_entity_fields(ecs::entity entity, const std::function<ecs::entity(ecs::entity)> &remap);

            /// <summary>Called by the REMOVED observer on script_component; defers OnDestroy to the next flush.</summary>
            void on_component_removed(ecs::entity entity, const script_component &component);

            /// <summary>The names of the core entity_* entries (3.3); nullptr uninstalls.</summary>
            void set_entity_name_source(entity_name_source *source) noexcept;
            [[nodiscard]] entity_name_source *name_source() const noexcept;

            [[nodiscard]] conjure_native_api &native_api() noexcept;
            [[nodiscard]] conjure_frame_block &frame_block() noexcept;
            [[nodiscard]] const script_class_registry &classes() const noexcept;
            [[nodiscard]] script_store &store() noexcept;
            [[nodiscard]] script_host_status status() const noexcept;
            [[nodiscard]] script_mode mode() const noexcept;

            /// <summary>Phase being run, or COUNT outside a script phase (query_begin is refused with NOT_IN_PHASE then; the bindings entries check the thread only, 15 3.2; R54).</summary>
            [[nodiscard]] script_phase current_phase() const noexcept;
            /// <summary>The buffer bindings record structural requests into while world::is_locked(); flushed at query_end and at the phase-end force-close (R5, R54).</summary>
            [[nodiscard]] ecs::command_buffer &deferred_commands() noexcept;

            core::delegate<void()> on_reloaded;
            /// <summary>Once per initialise(), never on a load or reload: the counting wrap (15 3.1).</summary>
            core::delegate<void(conjure_native_api &table)> on_core_entries_filled;
    };

    [[nodiscard]] core::result<std::size_t> json_to_blob(
      const script_class_info &classInfo,
      const core::json::value &fields,
      std::span<uint8_t> output
    );
    [[nodiscard]] core::result<core::json::value> blob_to_json(
      const script_class_info &classInfo,
      std::span<const uint8_t> blob
    );

    class hot_reload_controller {
        private:
            script_runtime *mRuntime = nullptr;
            std::filesystem::path mAssemblyPath = {};
            reload_state mState = reload_state::IDLE;
            double mRequestTime = 0.0;
            double mDebounceSeconds = 0.2;

        public:
            hot_reload_controller(script_runtime &runtime, std::filesystem::path assemblyPath);
            ~hot_reload_controller();

        public:
            void request(bool immediate = false);
            /// <summary>Call once per frame before the first script phase; performs a due reload.</summary>
            void tick(double nowSeconds);
            [[nodiscard]] reload_state state() const noexcept;
    };

    class managed_build_runner {
        public:
            managed_build_runner();
            ~managed_build_runner();

        public:
            /// <summary>Spawns dotnet build on a job; the callback runs on the main thread.</summary>
            void build(
              const std::filesystem::path &projectPath,
              std::string_view configuration,
              std::function<void(const build_report &)> onComplete
            );
            [[nodiscard]] bool is_building() const noexcept;
            [[nodiscard]] static std::vector<build_diagnostic> parse_output(std::string_view msbuildOutput);
    };
}
```

### 4.1 `Conjure.Managed` SDK layout (`managed/`)

```
Conjure.Managed/                      net10.0 class library; AllowUnsafeBlocks, Nullable, TreatWarningsAsErrors,
                                      InvariantGlobalization, EnableDefaultCompileItems=false
  Generated/NativeApi.g.cs            GENERATED struct NativeApi + delegate* unmanaged fields + LayoutHash
  Interop/ManagedApi.cs               struct ManagedApi; [UnmanagedCallersOnly] entry points
  Interop/NativeBridge.cs             Initialize(NativeApi*, ManagedApi*), Api, Frame, MainThreadId, stubs
  Interop/FrameBlock.cs, Records.cs   blittable mirrors of 2.1 (StructLayout.Sequential)
  Runtime/ScriptRuntime.cs            InstanceTable, PhaseLists, Create/Destroy, RunPhase, DispatchCollisions
  Runtime/ScriptClassInfo.cs          discovery (3.7), FieldAccessor
  Runtime/FieldBlob.cs                FieldBlobReader/Writer (ref struct, span based)
  Runtime/GameAssemblyLoadContext.cs  collectible ALC (2.3)
  Runtime/AssemblyLoader.cs           load/unload state machine, WeakReference tracking
  Runtime/Guard.cs                    try/catch wrapper, consecutive fault counters, native logging
  Runtime/NameHash.cs                 FNV-1a 64 identical to core::hash::fnv1a64 (shared test vectors)
  Api/ScriptBehaviour.cs Entity.cs Component.cs Transform.cs Input.cs Key.cs MouseButton.cs GamepadButton.cs
  Api/Time.cs Log.cs Physics.cs Audio.cs Prefab.cs Scene.cs Attributes.cs AssetRef.cs
  Api/Timer.cs Rng.cs Ease.cs         After and Every of ScriptBehaviour; the game's random stream; easing
  Api/Save.cs Runtime/SaveFiles.cs    saved settings and text files (3.12)
  Api/Application.cs GameWindow.cs    Quit; the running game's window (Play keeps it apart from the editor's)
  Api/MeshRenderer.cs                 mesh, material slots, shadows, and colour of one object
  Api/UI/*.cs                         UI, UiInstance, UiInstances, IUiContract, UiEvent, UiEventInfo, UiSubscription
                                      and the two UI exceptions (U1, 19_ui_system.md 8)
  Runtime/UiDispatcher.cs             dispatch_ui_events: handlers by slot and generation (19 8.5)
  Api/Components/*.cs                 [NativeComponent] mirrors (LocalTransform, Name, Tag, ...; bindings add more)
  Api/Dod/ComponentQuery.cs ChunkView.cs ComponentType.cs QueryExclude.cs
Conjure.Ui/                           net10.0 class library (U1, 19_ui_system.md 9.6), referenced by Conjure.Managed
                                      and Game.csproj; Conjure.Managed forwards the types that moved:
  Color.cs UiChangeMethod.cs          Color moved from Conjure.Managed; the UI change methods
  UiNativeApi.g.cs                    GENERATED mirror of the native table's ui group
  UiStatusMapping.cs Exceptions/      the UI statuses' exceptions (READ_ONLY -> UiReadOnlyException)
  Interop/BindingStatus.g.cs ConjureNativeException.cs UiNative.cs   moved from Conjure.Managed / the table
Conjure.TestScripts/                  probe scripts the [dotnet] native cases load (no xunit project, 08 5.3)
Conjure.Bootstrap/                    OutputType Exe hosting anchor; runtimeconfig.template.json
Conjure.Templates/Game/               Game.csproj and assets/scripts/Player.cs
Conjure.Templates/Scripts/            Behaviour.cs.template, Empty.cs.template ({NAMESPACE}, {NAME})
```

Amended 2026-12-10 (doc 19 binding): `Conjure.Ui` (U1; `19_ui_system.md` 9.6) is a class library built like
`Conjure.Managed` and shipped beside it. It references only the .NET libraries; `Conjure.Managed` references it, never
the reverse. It holds the value types both sides use (`Color` and `ConjureNativeException` move here from
`Conjure.Managed` with their full names, and `Conjure.Managed` keeps `[TypeForwardedTo]` lines so an old `Game.dll`
still binds), the UI-script surface (`UiScript`, the element views) and the generated `UiNativeApi` mirror of the
`ui` group; it holds no `[UnmanagedCallersOnly]` entry (D9). The `Game.csproj` template gains a reference to
`Conjure.Ui.dll`.

The engine embeds `Conjure.Templates/Game/Game.csproj` in `engine/game_project_template.h`.
The editor embeds `Scripts/Behaviour.cs.template` and `Scripts/Empty.cs.template` in
`editor/script_templates.h`. `script.create` substitutes `{NAMESPACE}` and `{NAME}` in the chosen source
template and writes `<name>.cs` into its `location`, a folder under the assets, `assets://scripts` without one. The
project template is shared with export (3.10).

`ScriptBehaviour` gives a script its `Entity`, `Transform`, `HasStarted`, `Enabled` (its own switch), `IsActive` and
`DisabledCallbacks`. The component helpers `GetComponent<T>`, `HasComponent<T>`, `AddComponent<T>`, `SetComponent<T>`,
`RemoveComponent<T>`, `IsComponentEnabled<T>`, and `SetComponentEnabled<T>` take an unmanaged type. `GetScript<T>` looks
up a `ScriptBehaviour` and `Destroy` destroys the entity. The protected virtual callbacks cover creation and reload
(`OnCreate` and `OnReload`), `OnStart`, `OnEnable`, `OnDisable`, fixed, regular, and late updates, destruction,
and enter, stay, and exit for both collisions and triggers.

`After` and `Every` return a `Timer`. They run in UPDATE, after `OnStart` and before `OnUpdate`, on game time or, with
`unscaled`, on real time. They wait while the script is inactive and end with the script, with Play, and with a reload,
which logs how many ended. An exception in a timer counts towards the `TIMER` fault counter, whose third in a row stops
all timers of the script.

---

## 5. Threading and ownership

- **Threading.** Hosting, handshake, every `managed_api` call, every `native_api` callback, reload and
  `flush_pending` are main-thread only. Native asserts `core::jobs::is_main_thread()` (`CONJURE_ASSERT`)
  and returns `WRONG_THREAD` in Development; managed compares `Environment.CurrentManagedThreadId` with the
  recorded id and throws `InvalidOperationException`. The three script systems and the collision system are
  exclusive scheduler systems. `managed_build_runner` runs `dotnet` on its dedicated thread "dotnet-build", never a
  job worker, and marshals results via `core::jobs::post_to_main_thread` (amended 2026-12-11, code sweep F134). GC
  threads belong to the CLR. Scripts may spawn `Task`s for pure computation only; the SDK logs unhandled exceptions
  on such threads before .NET terminates the process.
- **Ownership.** `engine::application` owns one `script_runtime` (asserted single live instance per process).
  `script_runtime` owns the host, registry, store, frame block and pending queues; `attach_world` is a
  non-owning pointer and the owner must `destroy_all` before destroying the world (the engine's
  `scripting_subsystem` destroys the unloading entities' instances from the `scene_manager::on_before_unload` event,
  through `destroy_entities` or, when `unload_leaves_nothing_alive`, `destroy_all` (3.4), so `scene` never calls into
  scripting, R29). The `hostfxr_runtime` singleton owns the `core::dynamic_library` handle and lives until process
  exit. Managed instances are owned by `InstanceTable` and referenced from native only by slot (D9).
  `conjure_chunk_view` memory is owned by the ECS and valid only inside a query scope. No raw owning
  pointers anywhere.
- **Re-entrancy.** Native bindings called during a phase may mutate the world directly (3.2). `flush_pending`
  is not re-entrant: creates/destroys requested from inside `OnCreate`/`OnDestroy` are appended and handled
  by the same flush loop (bounded by `MAX_FLUSH_ITERATIONS = 8`, then WARN).

---

## 6. Failure handling

| Failure | Behaviour |
|---|---|
| .NET runtime not installed / hostfxr missing | The editor puts the null host in its place: the runtime is `READY`, runs nothing, and every entry keeps its JSON with slot -1. One WARN says that scripts can't run, again in the Console once a project is open; no class is reported as missing. `script.reload` and `script.gc` answer `NOT_AVAILABLE`. With `scripting.required`, as an exported game has it, the start fails with `SCRIPT_RUNTIME_NOT_FOUND`. |
| .NET runtime found, but it does not start | `initialise` fails; the editor keeps the `script_runtime`, which stays `DISABLED`, and entries keep their JSON with slot -1. One WARN with the error, again in the Console without it. With `scripting.required` the start fails with `SCRIPT_RUNTIME_INIT_FAILED`. |
| ABI size/version/hash mismatch (stale `Conjure.Managed.dll`) | `ABI_MISMATCH` logged with both hashes; runtime `DISABLED`. |
| Managed load fails | `ASSEMBLY_LOAD_FAILED` leaves the previous assembly running. The editor checks for the file and a current build before `script.reload` (04_editor.md 3.2). |
| Class absent from the active registry at creation | The runtime sets `script_entry_flags::CLASS_MISSING` and keeps the JSON. It warns once per class and names the first object that has it, unless a null host has no assembly. A later load can restore the class. |
| Field JSON unknown / type mismatch / blob corrupt | Default value, WARN naming entity, class, field; `FIELD_BLOB_INVALID` creates the instance with defaults. |
| Exception in a callback | Logged with stack via `log_write(ERROR)`; third consecutive fault of that callback disables it (`script_mark_faulted` -> `ENTRY_FAULTED`, inspector badge). A success resets the counter. |
| Exception in `OnCreate` | Instance kept (so `OnDestroy` symmetry holds) and all callbacks disabled. |
| Previous load context survives collection | Reload proceeds with a warning. `script.gc` reports the cumulative count as `zombies`. |
| Null native entry (module disabled) | C# API throws `NotSupportedException` naming the entry (caught by the guard). |
| Mirror layout mismatch | `component_lookup_type` returns 0; `ComponentQuery.Begin` throws `InvalidOperationException`; logged once. |
| Wrong thread | `WRONG_THREAD` natively, `InvalidOperationException` in C#. |
| Dead entity passed to a binding | Returns 0/false; Debug logs once per call site (rate-limited). |
| `collect_fields` buffer too small | Returns needed size; native retries once with a grown frame buffer. |
| `dotnet build` fails | `build_report.succeeded == false`, diagnostics in the console; no reload requested. |

`script_runtime` and `script_host` APIs return `core::result<T>` built from `scripting_error`; nothing in the
module throws or catches.

---

## 7. Headless / null behaviour

`null_script_host` implements `conjure_managed_api` in C++: `create_instances` assigns slots from a LIFO free
list and records requests, `destroy_instances` frees them, `run_phase` records `(phase, dt)` and increments
per-slot counters, `apply_fields` stores the blob per slot and `collect_fields` echoes it (or a test-supplied
override), `dispatch_collisions` records, `load_game_assembly` succeeds when the path is empty or exists and
registers classes from `null_script_host::add_fake_class(script_class_info)` and from an optional
`<assembly>.classes.json` fixture through `native.script_register_class/register_field` (so registry, blob
and reload paths run), `unload_game_assembly` returns a configurable 0/1. Since U1 (amended 2026-12-16) it also
implements `dispatch_ui_events`: it logs every record and answers each PENDING delivery through a hook standing in for
the managed handlers (DELIVERED without one); a RELEASED record calls no hook. `null_host_recorder` exposes the call log
for assertions. It is used by every scripting/scene/engine/editor test, by `conjure_editor --headless` when the runtime
is unavailable, and by `conjure_runtime` when the project file has no scripting section. `dotnet_script_host` is itself
headless (no window/GPU); its tests run in CI whenever the SDK is present (`actions/setup-dotnet` 10.0.x on all three
runners) and print `SKIPPED (no dotnet)` otherwise.

---

## 8. Integration points

Needs:

- **core**: `result/error`, `slot_map`, `small_vector`, `delegate`, `json`, `uuid`, `hash::fnv1a64` (with
  published test vectors), `core::dynamic_library` (the single dlopen/LoadLibrary RAII wrapper, also used by
  `modules`; R30), `process` (spawn + capture stdout; **new requirement**),
  `jobs::post_to_main_thread`, `memory::frame_allocator`, `jobs::is_main_thread`, `core::reflect` field
  offsets for component layout hashing, log sink capture (tests). Names per R30.
- **ecs** (area A): trivially copyable 64-bit `entity`; O(1) `is_alive`; `world::observe(id, REMOVED)` firing
  before storage removal (R5); exclusive main-thread systems in FRAME_BEGIN / FIXED_UPDATE / UPDATE /
  LATE_UPDATE / FRAME_END that may mutate the world directly; `world::lock_iteration()` + `is_locked()` so the
  bindings can route structural ops into the script command buffer while a query scope is open (R5); chunk
  enumeration (`query::chunk(i)`, `chunk_view::column_data`) exposing entity array + raw column pointers for a
  type-id list; `register_dynamic` / `redefine_dynamic` / `has_instances` for `[EcsComponent]` (R4);
  `component_registry::find(name)` for name -> id lookup; custom `component_ops` and `component_serializer`
  hooks for `script_component` (R29).
- **scene**: `local_transform` layout stable and mirrored; scripts travel inside scene/prefab JSON as the
  `script_component` serializer's own output (R29), so scene makes no scripting call; `entity_remap` reaches the
  serializer's `remapEntities` hook on prefab instantiation and scene load; prefab/scene entry points for the
  `prefab_*` / `scene_*` bindings; the `scene_manager::on_before_unload` event and
  `scene_manager::unload_leaves_nothing_alive`, so the unloading entities' instances go while they are alive
  (`destroy_entities`, or `destroy_all` when nothing survives, 3.4).
- **platform**: `platform::input::snapshot()` (`input_state`) copyable into `conjure_input_block`.
  **physics**: `physics_world::contact_events()` span (R6); body/raycast functions. **audio**: play/stop/source
  parameters. **assets**: `file_watcher`, `asset_ref` uuid.
- **engine** (wave 4): owns `script_runtime`, writes `frame_block`, registers systems, sequences
  `flush_pending`, `set_mode` on play/stop, loads the project file, runs the export steps of 3.11.
- **bindings** (wave 4): fills every non-core `conjure_native_api` entry before `initialise()` by adding
  lines to `native_api.inl` and regenerating; adds `[NativeComponent]` mirrors beyond transform. It binds
  `on_core_entries_filled` to its counting wrap, which `initialise()` runs once after the core fill and before
  validation, the handshake and the game assembly load (never on a load or reload; `15_bindings.md` 3.1), and
  installs the active scene's `entity_name_source` (3.3).
- **editor** (area D) tracks the game build through `script_build` (04_editor.md 3.2). The Inspector
  reads the class registry and the entry's JSON. Initial values go in `script.attach`. Use `component.set`
  with a path such as `script.scripts[0].fields.speed` to edit a stored field. For the script commands,
  including `script.open`, `script.compile` and `script.reload`, see 04_editor.md 4.4.
- **modules** (area G): plugins may ship C# assemblies; they are loaded into the same game ALC (listed in the
  module manifest; a module reload of scope MANAGED_ONLY is `reload_game_assembly`, R36). The native table
  layout is fixed at engine build time: a plugin's `scripting::native_binding_desc { static constexpr
  core::string_id EXTENSION_POINT{"scripting.binding"}; const char *entryName; void *function; }` extension
  record fills an existing null slot by name; new slots need an `.inl` line in the engine tree (R36).

Offers: `script_runtime`, `register_script_systems`, `script_class_registry` schema, `field_blob` codecs,
`null_script_host` for every other module's tests, `managed_build_runner`, `hot_reload_controller`,
`Conjure.Managed`, the game project template, the generator.

---

## 9. Implementation plan (ordered)

1. `log_category.h`, `scripting_error.h`, `native_api.h` + `native_api.inl` with the core entries of 2.1 and the
   X-macro struct; `tools/generate_native_api.py` (emits `NativeApi.g.cs`, `CONJURE_NATIVE_API_HASH` into
   `native_api_hash.h`, `--check` mode); CTest `conjure_scripting_api_generated_up_to_date`.
2. `script_fields.h/.cpp`: blob writer/reader, `json_to_blob`, `blob_to_json`, `remap_entity_fields_json`;
   tests `test_script_fields.cpp`.
3. `script_class_registry.h/.cpp` (staging/active swap); `script_component.h/.cpp` (`script_store`, reverse
   map, `register_script_component`); tests.
4. `script_host.h`, `null_script_host.h/.cpp`, `null_host_recorder`; tests.
5. `script_runtime.h/.cpp` against the null host: add/remove, modes, flush, phases, collisions, destroy
   ordering, serialise/deserialise/remap, `on_component_removed`; `script_system.cpp`; tests
   `test_script_runtime.cpp`.
6. `hot_reload.h/.cpp` (debounce, frame boundary, sequence of 3.8 using the null host); tests.
7. `managed_build.h/.cpp` (parser first, then `core::process` spawn); tests.
8. `cmake/ConjureManaged.cmake` (`conjure_add_managed_project`, `conjure_managed_sources_match`), `managed/`
   projects: `Conjure.Managed` (Interop, Runtime, Api), `Conjure.Bootstrap`, `Conjure.TestScripts` (v1/v2/v3 variants
   built from one project with `-p:ScriptVariant=`), and the source check for `Conjure.Templates/Game`.
   The project and script templates have separate generated headers (4.1).
9. `hostfxr_api.h`, `hostfxr_runtime.{h,cpp}`, `dotnet_script_host.cpp` (3.1, both modes); tests
   `test_dotnet_script_host.cpp` `[dotnet]`.
10. End-to-end `[dotnet]` tests: lifecycle, fields round trip through reflection, exceptions, reload v1->v2->v3,
    collisions, query scope + layout mismatch, self-contained publish spike.
11. `[EcsComponent]` managed component registration and `Add/Get/SetComponent<T>` (needs ECS dynamic types).
12. Benchmarks `tests/benchmarks/bench_scripting.cpp`; `engine/src/scripting/README.md`; template `Player.cs`
    exercising the whole SDK (consumed by `samples/feature_test`).

---

## 10. Tests

`tests/scripting/` (doctest, `conjure_scripting_tests`; `[dotnet]` cases are skipped without the SDK):

- `test_script_fields.cpp`: `blob_roundtrip_every_kind`, `blob_rejects_truncated_payload`,
  `blob_rejects_bad_magic_and_version`, `json_to_blob_uses_defaults_for_missing_fields`,
  `blob_to_json_preserves_unknown_json_keys`, `list_fields_roundtrip`, `writer_reports_size_without_writing`,
  `empty_blob_is_valid`, `remap_rewrites_entity_and_list_of_entity`.
- `test_script_component.cpp`: `component_is_trivially_copyable_and_4_bytes`, `store_add_and_remove_entry`,
  `eight_scripts_per_entity_max`, `set_handle_invalid_after_free`, `reverse_map_updates_on_remove`.
- `test_script_class_registry.cpp`: `register_and_lookup_by_hash`, `duplicate_class_rejected_in_staging`,
  `swap_staging_replaces_active`, `fields_sorted_by_hash`, `callback_mask_preserved`.
- `test_native_api.cpp`: `struct_is_standard_layout`, `entry_count_matches_inl`, `all_entries_null_before_fill`,
  `hash_constant_matches_generator_output`, `validate_fails_on_missing_core_entries`.
- `test_null_script_host.cpp`: `initialize_fills_managed_api`, `slots_reused_lifo`, `collect_echoes_apply`,
  `run_phase_recorded_in_order`, `load_registers_fake_and_fixture_classes`, `unload_leak_configurable`.
- `test_script_runtime.cpp`: `edit_mode_creates_no_instances`, `enter_play_creates_all`,
  `add_script_creates_after_flush`, `on_create_before_first_phase`, `start_once_before_first_update_or_fixed`,
  `entity_destroy_from_script_runs_on_destroy_while_alive`, `native_remove_defers_on_destroy`,
  `exit_play_calls_on_destroy_once`, `collision_records_resolve_both_sides`,
  `collision_skips_classes_without_callback`, `reload_preserves_fields`, `reload_keeps_started_flag`,
  `reload_failure_keeps_old_assembly`, `reload_missing_class_preserves_json`,
  `disabled_runtime_keeps_entries_with_invalid_slot`, `serialize_deserialize_entity_roundtrip`,
  `frame_block_is_64_byte_aligned`, `flush_handles_creates_requested_during_on_create`.
- `test_hot_reload.cpp`: `debounce_coalesces_events`, `reload_runs_only_in_tick`,
  `state_idle_pending_reloading_idle`, `immediate_request_bypasses_debounce`.
- `test_managed_build.cpp`: `parse_error_and_warning_lines`, `parse_paths_with_spaces_and_columns`,
  `command_line_per_configuration`, `[dotnet] build_test_scripts_succeeds`.
- `test_dotnet_script_host.cpp` `[dotnet]`: `initialize_real_runtime_and_handshake`,
  `second_host_initialize_reuses_runtime`, `abi_mismatch_detected_when_hash_differs`, `wrong_managed_dir_fails`,
  `load_test_scripts_registers_classes_and_fields`, `conjure_managed_is_in_default_alc`,
  `self_contained_publish_hosts`.
- `test_script_lifecycle.cpp` `[dotnet]`: `create_start_update_counters_match`, `fixed_update_per_step`,
  `late_update_after_update`, `destroy_from_script_entity_alive_in_on_destroy`, `prefab_instantiate_scripts_same_frame`,
  `10k_instances_update_under_2ms` (loose), `shutdown_calls_on_destroy`.
- `test_script_hot_reload.cpp` `[dotnet]` covers serialised and private state, `OnReload` in place of
  a completed `OnCreate`, class removal and recovery, unload, leaking and collected contexts, pending
  creates and destroys, and a failed replacement load.
- `test_script_exceptions.cpp` `[dotnet]`: `throwing_update_logged_and_disabled_after_three_consecutive`,
  `success_resets_fault_counter`, `throwing_on_create_marks_faulted`, `wrong_thread_call_throws`,
  `null_entry_throws_not_supported`.
- `test_script_fields_inspector.cpp` `[dotnet]`: `set_field_live_visible_via_collect`, `unknown_field_error`,
  `type_mismatch_defaults_and_warns`, `enum_names_in_meta`.
- `test_script_collisions.cpp` `[dotnet]`: `enter_exit_trigger_dispatched_to_overriders_only`,
  `one_record_per_instance_per_pair`.
- `test_dod_query.cpp` `[dotnet]`: `span_writes_visible_to_native`, `layout_mismatch_throws_and_logs_once`,
  `forgotten_dispose_force_closed_with_warn`, `structural_op_inside_scope_is_deferred`,
  `ecs_component_registered_and_roundtrips`.
- `tests/benchmarks/bench_scripting.cpp`: `10k_scripts_update_phase` (< 2 ms excluding user work),
  `10k_transform_set_via_facade`, `10k_transform_set_via_span`, `reload_10k_instances` (< 250 ms).
- `tests/integration/test_scripting_scene.cpp`: `scene_json_with_scripts_roundtrips`,
  `prefab_instantiate_remaps_entity_fields`, `scene_unload_calls_on_destroy_alive`.
- Per-scene teardown and names (3.3, 3.4): `test_script_runtime.cpp` "destroy_entities destroys the listed entities'
  instances and leaves the others" and "an installed name source keeps the names while it keeps the attached
  world's"; `tests/engine/test_scripting_subsystem.cpp` "an additive unload destroys only that scene's scripts" (the
  other scene's instances keep ticking, the last record's unload destroys every instance, an entity of no scene
  record keeps its instance until `unload_all`, one spawned under the last scene's root goes with it).
- Planned as `managed/Conjure.Managed.Tests` (xunit): `FieldBlobRoundTrip`, `ClassDiscoveryFieldRules`,
  `OverrideDetectionCallbackMask`, `InstanceTableSlotReuse`, `PhaseListSwapRemove`, `NameHashMatchesNativeVectors`,
  `GameAlcResolvesConjureManagedToSdkAssembly`, `GameAlcUnloadsWhenUnreferenced`, `GuardDisablesAfterThreeConsecutive`,
  `InputBlockBitReads`, `NativeApiLayoutHashMatchesGenerated`. Amended 2026-12-23 (code sweep F196): the project was
  never made; `[dotnet]` native cases over `Conjure.TestScripts` cover these, except `InstanceTableSlotReuse` and
  `PhaseListSwapRemove`, and 08 5.3 names each one's case.
- CTest checks: `conjure_scripting_api_generated_up_to_date`, `conjure_managed_sources_match`.

---

## 11. Out of scope / future

- Job-parallel managed code (`Parallel.For` over chunks) - would need a non-`ref struct` query handle and
  thread-safe bindings; the single-threaded span path meets the 10k target.
- Native AOT of the SDK or game assembly; ReadyToRun (ignored in collectible contexts anyway).
- Managed debugger attach helpers beyond `wait_for_debugger` (VS/Rider attach to the editor process works
  out of the box because the CLR is in-process).
- Serialising properties, nested user structs, dictionaries or polymorphic references in script fields.
- Script-defined ECS systems (managed systems scheduled by the native scheduler); scripts use
  `ComponentQuery` inside `OnUpdate` instead.
- Multiple simultaneous `script_runtime`s / multiple managed worlds; an editor that needs a separate
  play-world copy swaps `attach_world` and `set_mode` instead.
- Forced unload of leaked ALCs (impossible in .NET); only diagnostics are provided.
- Source-generated bindings for the SDK wrappers (the table is generated; wrappers stay hand-written).
