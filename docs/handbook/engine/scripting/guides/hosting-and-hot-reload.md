[Engine](../../../engine.md) → [Scripting](../../scripting.md) → [Scripting](index.md)

# Hosting, the native API and hot reload
<!-- doc-template:guide -->

|---|---|
| Name | Hosting, the native API and hot reload |
| Module | Scripting |
| `#include` | `conjure/scripting/dotnet_script_host.h`, `conjure/scripting/hot_reload.h`, `conjure/scripting/managed_build.h`, `conjure/scripting/native_api.h`, `conjure/scripting/native_api_hash.h`, `conjure/scripting/null_script_host.h`, `conjure/scripting/script_host.h` |
| Overview | [Scripting](../../scripting.md) |

<!-- doc-content:purpose:start -->
How the .NET runtime is started (or faked), what the managed directory must contain, what the two ABI tables
are and how their hash protects you, how a game assembly is reloaded while playing, and how the engine builds
it. Headers: `conjure/scripting/script_host.h`, `conjure/scripting/dotnet_script_host.h`,
`conjure/scripting/null_script_host.h`, `conjure/scripting/native_api.h`, `conjure/scripting/native_api_hash.h`,
`conjure/scripting/hot_reload.h` and `conjure/scripting/managed_build.h`. Everything is in `namespace
conjure::scripting`; the C ABI records are global `conjure_*` structs.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/scripting/hot_reload.h"
#include "conjure/scripting/managed_build.h"

using namespace conjure;

void rebuild_and_reload(scripting::managed_build_runner &builder, scripting::hot_reload_controller &reload,
  const std::filesystem::path &project) {
    builder.build(project, "Debug", [&reload](const scripting::build_report &report) {
        if (!report.succeeded) {
            for (const scripting::build_diagnostic &diagnostic : report.diagnostics) {
                CONJURE_LOG_ERROR(LOG_SCRIPTING, "{}({}): {} {}", diagnostic.file, diagnostic.line,
                  diagnostic.code, diagnostic.message);
            }
            return;
        }
        reload.request();                      // coalesced; the next frame's tick performs it
    });
}
```

The engine drains `core::jobs::post_to_main_thread` before every frame, which is where `onComplete` runs, and the
`scripting.frame_begin` system ticks the controller.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Make a host | `create_script_host(script_backend::DOTNET)` or `NULL_HOST` |
| Know whether a .NET runtime exists without starting one | `is_runtime_available()` |
| Check a managed directory before initialising | `validate_managed_directory(dir)`, `detect_host_mode(dir)` |
| Fake the managed side in a test | `null_script_host`: `add_fake_class`, `set_create_hook`, `set_phase_hook`, `recorder()` |
| Answer game UI events in a test | `null_script_host::set_ui_event_hook(hook)`, then `recorder().ui_events()` |
| Reload the game assembly when it changes | `hot_reload_controller(runtime, assemblyPath)`: `request()`, `tick(now)`; or `runtime.reload_game_assembly(path)` directly |
| Build the C# project from the engine | `managed_build_runner`: `build(request, onComplete)` or `run_blocking(request, dotnet)` |
| Read the native API's identity | `CONJURE_NATIVE_API_HASH`, `native_entry_descriptors()`, `find_native_entry(name)` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Hosts

`script_host` is the interface: `initialise(config, nativeApi)` starts or attaches the runtime and performs the
ABI handshake, `shutdown()` stops managed execution for this host, `managed_api()` is the table the managed side
filled, `status()` is `UNINITIALISED`, `READY` or `DISABLED` (initialise failed; everything then is a no-op).
`script_host_config` names the `backend`, the `managedDirectory`, an optional `dotnetRootOverride` and
`waitForDebugger`.

`dotnet_script_host` runs the real CLR once per process: it locates `hostfxr` through `nethost`, initialises it
for `Conjure.Bootstrap.runtimeconfig.json` (`host_mode::FRAMEWORK_DEPENDENT`) or the self-contained command
line (`SELF_CONTAINED`), loads `Conjure.Bootstrap` and calls its `Initialize` export, which fills the managed
table. Failures are `RUNTIME_NOT_FOUND`, `HOSTFXR_INCOMPATIBLE`, `RUNTIME_CONFIG_INVALID`, `MANAGED_SDK_MISSING`,
`HOST_ALREADY_RUNNING` (a runtime of another mode already lives in the process) and `ABI_MISMATCH`.
`is_runtime_started()` says whether a CLR is resident.

`null_script_host` is the C++ fake every scripting, scene, engine and editor test uses: slots come from a free list,
`apply_fields` stores the blob per slot and `collect_fields` echoes it, `run_phase`, `dispatch_collisions`, `set_active`
and `dispatch_ui_events` are logged, `sample_memory` reports the figures `set_managed_memory` gave it, and
`load_game_assembly` registers the fake classes you added (`add_fake_class(info)`, or a `<assembly>.classes.json`
fixture parsed with `parse_classes_fixture`). Hooks stand in for script code: `set_create_hook`, `set_reload_hook`,
`set_destroy_hook`, `set_phase_hook`, `set_collision_hook` and `set_activity_hook` run inside the managed call and may
call back into the runtime like a script would. `set_ui_event_hook` stands in for the managed UI dispatcher: it runs for
every `PENDING` record of a `dispatch_ui_events` call, with the record's payload bytes, and returns the status written
back; without a hook every `PENDING` record is `DELIVERED`, and a `RELEASED` record calls no hook and stays `RELEASED`.
`recorder()` lists every call, create, destroy, phase, collision, activity change and UI event record it saw;
`live_slot_count()`, `slot_fields(slot)`, `slot_phase_count(slot, phase)` inspect one slot. Each recorder list keeps at
most `null_host_recorder::MAX_RECORDS` (65,536) entries and counts the rest in `dropped_count()`, so a long-running null
host (the headless editor runs one by default) stays bounded; `set_recording(false)` records nothing at all and builds
no record (the counters keep counting, `reset_recorder()` keeps the setting), so recording adds no allocation to a
managed call under an allocation gate; only the slot state the host keeps (a new slot, a slot's fields) may still grow.
`recorder().count(call)` scans the kept calls, so it too stops at `MAX_RECORDS` and counts no call made while recording
is off.

> [!IMPORTANT]
> The managed directory (`script_host_config::managedDirectory`, by default `managed/` next to the executable)
> must hold `Conjure.Bootstrap.dll`, its `runtimeconfig.json`, `Conjure.Managed.dll` and `Conjure.Ui.dll`, which
> `Conjure.Managed` references; the build lays them out there (`conjure_managed_sdk`). `validate_managed_directory`
> fails with `MANAGED_SDK_MISSING` naming the first missing file.

## The native API

`conjure_native_api` is a table of function pointers the engine fills and the managed SDK calls;
`conjure_managed_api` is the table the managed side fills. Both carry a size, a version and a layout hash that the
handshake compares on both sides, so a stale `Conjure.Managed.dll` fails with `ABI_MISMATCH` instead of calling the
wrong function. The managed table holds 14 functions, in this order:

| Function | What the engine asks |
|---|---|
| `load_game_assembly(utf8Path, length)`, `unload_game_assembly()` | load a game assembly into a fresh collectible context, or unload it |
| `create_instances(requests, count)`, `destroy_instances(slots, count, callOnDestroy)` | create or destroy script instances, one slot each |
| `run_phase(phase, deltaTime)` | run one script phase over every live instance |
| `dispatch_collisions(records, count)` | deliver the previous fixed step's collision records |
| `apply_fields(slot, blob, size)`, `collect_fields(slot, buffer, capacity)` | write or read one instance's serialised fields |
| `collect_garbage()`, `shutdown()` | a full collection; the end of managed execution |
| `sample_memory(out)` | the CLR's figures for the frame statistics: `conjure_managed_memory {thread_allocated_bytes, heap_bytes, gen0_collections, gen2_collections}` |
| `set_active(slots, count, active)` | mark instances active or inactive, running `OnEnable` or `OnDisable` for each one whose state changed; returns how many changed |
| `dispatch_ui_events(records, count, payload, payloadSize)` | deliver the game UI's events to their C# handlers ([below](#game-ui-events)) |
| `game_event(event)` | tell the SDK where the game is, as a `script_game_event`: `BEGIN_PLAY` and `END_PLAY` clear the saved settings it holds and the window values Play set (`BEGIN_PLAY` also restarts the random stream), `END_FRAME` lets it write changed settings, and `FORCE_SAVE` makes it write them now |

The native table is at version 9 (`CONJURE_NATIVE_API_VERSION`), so an SDK built for version 8 fails the handshake.
Version 8 added the four switch entries, `component_set_enabled`, `component_is_enabled`, `script_set_enabled`, and
`script_is_enabled`, and version 9 the collider's entity in each query hit and overlap. The entry
list is the X-macro table `native_api.inl`: 171 entries, the 25 core entries the scripting module implements, then
the 146 of the bindings' eighteen groups ([the native
table](../../bindings/guides/native-table.md)). `native_api_hash.h` is generated
from it (`CONJURE_NATIVE_API_HASH`, `CONJURE_NATIVE_API_ENTRY_COUNT`, `CONJURE_NATIVE_API_CORE_ENTRY_COUNT`) and
`tools/generate_native_api.py` regenerates it together with the C# `NativeApi.g.cs`, the manifest under
`docs/generated/`, `UiNativeApi.g.cs`, and the two status files, `BindingStatus.g.cs` and `BindingStatusNames.g.cs`.
`native_entry_descriptors()`, `find_native_entry(fullName)`, `validate_native_api(api)` and
`validate_managed_api(api)` let tools check a table.

`Conjure.Ui.dll` is the restricted SDK: the types game code and UI code share (`Color`, `ConjureNativeException`,
`BindingStatus`, `UiReadOnlyException`), and `UiNativeApi`, its own table of the entries it may call (`log_write`,
`diagnostics_last_error` and the `ui` group) with a layout hash of its own. `Conjure.Managed` references it, keeps
type forwarders for the types that moved there, so an assembly built against an older SDK still binds, and fills
`UiNativeApi` from the native table during the handshake. A `Conjure.Ui.dll` generated from another native table
than the loaded `Conjure.Managed.dll` fails the handshake (an ERROR names the file, then `ABI_MISMATCH`). The game
assembly's load context resolves `Conjure.Ui` to the one copy already loaded.

The records that cross the boundary are plain C structs with snake_case fields: `conjure_vec3`,
`conjure_quat_xyzw`, `conjure_transform`, `conjure_uuid`, the `conjure_frame_block` (the frame's time, the input
snapshot, the game screen and the game UI's capture flags; below), `conjure_create_request`,
`conjure_collision_record`, `conjure_script_class_desc` and `conjure_script_field_desc` (what a loading assembly
registers), the DOD `conjure_chunk_view` / `conjure_query_scope`, and the query, asset and module records of the
bindings.

### The frame block

`conjure_frame_block` is 512 bytes and 64-byte aligned, and C# reads it in place (`Time`, `Input`, `Screen`, `UI`).
`static_assert`s in `native_api.h` pin its size and offsets, and the managed side checks the size and eight of the
offsets again at the handshake, `ui_capture`, `unscaled_delta_time` and `pending_time_scale` among them. The engine's
scripting subsystem writes it once per frame, before `FRAME_BEGIN`; each phase runner then rewrites `delta_time` and
`fixed_step_index` for its phase, and `script_runtime` writes `current_phase` and `in_play_mode`.

| Offset | Field | Holds |
|---|---|---|
| 0, 8 | `time_seconds`, `unscaled_time_seconds` (`double`) | `engine_time::time` and `unscaledTime` |
| 16, 20, 24 | `delta_time`, `fixed_delta_time`, `time_scale` (`float`) | the scaled delta, the fixed delta and the time scale |
| 32, 40 | `frame_index` (`uint64_t`), `fixed_step_index` (`uint32_t`) | the frame and the fixed step |
| 44, 45 | `current_phase`, `in_play_mode` (`uint8_t`) | the running script phase (`script_phase::COUNT` outside one), and 1 in `PLAY` mode |
| 48 | `input` (`conjure_input_block`, 392 bytes) | the input snapshot |
| 440 to 456 | `screen_width`, `screen_height`, `content_scale_x`, `content_scale_y`, `ui_scale` | the game screen, `engine::application::current_game_screen()` |
| 460 | `window_state` (`uint8_t`) | the `FRAME_WINDOW_*` bits |
| 461 | `ui_capture` (`uint8_t`) | what the game UI holds this frame, `engine::application::ui_capture()`: `FRAME_UI_CAPTURES_POINTER` (1), `FRAME_UI_CAPTURES_KEYBOARD` (2), `FRAME_UI_CAPTURES_GAMEPAD` (4); 0 without a UI router |
| 462 | `reserved[2]` | always 0: the gap before `unscaled_delta_time` made explicit, so the layout hash lists it |
| 464 | `unscaled_delta_time` (`float`) | `engine_time::unscaledDeltaTime`, the delta before the time scale, which still moves at a scale of 0 |
| 468 | `pending_time_scale` (`float`) | the time scale the next frame runs at: the frame's own `time_scale` until a request moves it |
| 472 | `padding[40]` | explicit tail padding to 512 bytes |

Version 5 placed `ui_capture`, `reserved` and `unscaled_delta_time` in what was tail padding, and version 6 placed
`pending_time_scale` there, so the block kept its size. C# has no field for `reserved`: its sequential layout aligns
`UnscaledDeltaTime` to 464 by itself.

`pending_time_scale` is what C#'s `Time.TimeScale` reads, so a script sees a scale it set at once although the frame
that set it keeps running at its own. The scripting subsystem writes it with the frame's `time_scale` before
`FRAME_BEGIN`, and an accepted `time_set_scale` writes the new value at once. When the engine installed a source with
`script_runtime::set_time_scale_source(source)` (the engine binds `engine::application::pending_time_scale()`, a
request no frame applied yet, else the current scale), the runtime refreshes the field from it before each managed
call that runs script code in a frame: `flush_pending`, `run_phase`, `dispatch_collision_events` and
`dispatch_ui_events`. So an `OnCreate` that runs after a Stop and a Play in the same frame reads the scale Play
restored. `OnDisable` and `OnDestroy` from `destroy_all` and from a reload read the value as last written. A runtime
without a frame block zero-initialises its own, with a pending scale of 1.

### Game UI events

`dispatch_ui_events(records, count, payload, payloadSize)` is how a game UI event reaches C#. Each record is a
48-byte `conjure_ui_event_record`: the subscribed `instance`, its `context`, the `member` (event or property), the
`subscription` and its generation (the managed slot and generation `ui_subscribe` was given), where the event's
arguments lie in `payload` (`payload_offset`, `payload_size`), a `call_id`, the `player`, the
`conjure_ui_change_method` (`DIRECT`, `SCRIPT`, `INDIRECT`, `TOOL`, `RESET`) and a `status`. Native writes `PENDING`,
or `RELEASED` for a subscription whose instance has gone; the managed `UiDispatcher` writes the outcome in place:

| Status | Meaning |
|---|---|
| `DELIVERED` | the handler ran and returned |
| `FAULTED` | the handler threw: one ERROR per fault; a success resets the subscription's count |
| `DISABLED` | the handler threw for the third time in a row (one WARN), or did so before: it is not called again, and `UiSubscription.IsActive` reads false |
| `TARGET_GONE` | the slot and generation name no live subscription (it was disposed or dropped since) |
| `RELEASED` | the subscription's slot was freed without calling the handler |

A handler runs whether the script that subscribed is active or not. Destroying that script, a hot reload and
`shutdown` drop its subscriptions, so a script that wants its events after a reload subscribes again in `OnReload`.
Steady dispatch allocates nothing on either side. When and in what order the runtime calls it is in
[Scripts, components and the runtime](scripts-and-components.md#game-ui-events).

## Hot reload

`hot_reload_controller(runtime, assemblyPath)` coalesces `request()`s inside a debounce window
(`set_debounce_seconds`, 0.2 s by default), reloads on the next `tick(nowSeconds)` (`request(true)` bypasses the
window) and can poll the write time of the assembly and of the `.pdb` next to it itself
(`set_watch_interval_seconds`; the newer of the two stamps counts). No program in this repository sets an interval, and
the project's `scripting.hot_reload` is not read yet; the editor and its `script.reload` don't use the controller, they
call `script_runtime::reload_game_assembly`. A reload the watch requested that fails with
`ASSEMBLY_LOAD_FAILED` (the build may still be writing or locking the files) is retried up to three times, one
debounce window apart, with a WARN each; a reload asked for with `request()` is not retried. The interval is 0, which
watches nothing, until you set it, and the controller the engine makes for `scripting.hot_reload` leaves it there, so
that project setting has no effect yet. `state()` is `IDLE`,
`PENDING` or `RELOADING`; `reload_count()` (every attempt, retries included), `request_count()` and `last_result()`
report what happened.

The reload itself (`script_runtime::reload_game_assembly`) loads the new assembly into a fresh collectible
context, collects every live instance's fields, destroys the instances, unloads the old context, swaps the class
registries and recreates the instances with their fields applied. The old instances are destroyed without
`OnDisable` or `OnDestroy`. Each recreated one carries `CREATE_FLAG_ALREADY_CREATED` and runs `OnReload` in place
of `OnCreate`, with no `OnEnable` and no second `OnStart`. The timers of `After` and `Every` end, and one WARN says how
many. An instance whose `OnCreate` threw runs `OnCreate` again
instead (and then `OnStart`), and a creation still queued at the reload runs `OnCreate` on the new assembly.
A failed load leaves the running game untouched; a context that survives unloading is logged as
`ASSEMBLY_LEAKED` and counted in `stats().zombieAssemblies`. A class that disappeared leaves its entries with
`CLASS_MISSING` and their JSON intact, so adding the class back revives them.

## Building managed code

`managed_build_runner(jobs)` runs `dotnet build <project> -c <configuration>` and posts the `build_report` to the
main-thread queue. The report holds `succeeded`, `timedOut`, `exitCode`, `diagnostics` (`build_diagnostic {file,
line, column, isError, code, message}` parsed from MSBuild's output), `output`, `elapsedSeconds` and `launch` (the
failure when `dotnet` could not be started). `build_request` adds an output directory, `-p:Name=Value` properties
and a timeout; `is_building()` and `set_dotnet_executable` round it out, and `run_blocking(request, dotnet)` is the
synchronous form tools use. Paths reach `dotnet` (and the game assembly path reaches the managed side) as UTF-8 on
every platform, so a project under a non-ASCII directory builds and loads.

Where the build runs depends on the `jobs` the runner was given:

- With a running job system, on a [dedicated thread](../../core/guides/jobs.md#dedicated-threads) of its own named
  `dotnet-build`, never on a worker. `dotnet` blocks for seconds, which would hold a worker that long and stall any
  frame that helps with the pool's jobs meanwhile.
- With no job system, or one that is not running, inline: `build()` returns once the build ended.

The report reaches the queue either way, so the callback runs on the main thread at the next drain. `wait()` joins
the build thread, and the destructor waits too. One build runs at a time: `build()` while `is_building()` asserts
and is ignored.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `unique_ptr<script_host> create_script_host(script_backend)` | a host |
| `bool is_runtime_available()`, `host_capabilities query_host_capabilities()` | probes |
| `result<host_mode> detect_host_mode(const path &)`, `result<void> validate_managed_directory(const path &)` | directory checks |
| `result<void> script_host::initialise(const script_host_config &, conjure_native_api &)`, `void shutdown()`, `const conjure_managed_api &managed_api() const`, `script_host_status status() const`, `script_backend backend() const` | the interface |
| `host_mode dotnet_script_host::mode() const`, `const path &managed_directory() const`, `static bool is_runtime_started()` | the CLR host |
| `void null_script_host::add_fake_class(script_class_info)`, `set_create_hook(...)`, `set_destroy_hook(...)`, `set_phase_hook(...)`, `set_collision_hook(...)`, `set_activity_hook(...)`, `const null_host_recorder &recorder() const`, `void set_recording(bool)`, `static null_script_host *active()` | the fake |
| `void null_script_host::set_ui_event_hook(ui_event_hook)`, `void set_managed_memory(const conjure_managed_memory &)`, `const vector<ui_event_record> &null_host_recorder::ui_events() const` | the fake's UI events and memory figures |
| `hot_reload_controller(script_runtime &, path)`, `void request(bool immediate = false)`, `void tick(f64 nowSeconds)`, `reload_state state() const` | reloads |
| `managed_build_runner(core::jobs::job_system * = nullptr)`, `void build(const path &project, string_view configuration, function<void(const build_report &)>)`, `void build(const build_request &, ...)`, `static build_report run_blocking(const build_request &, string_view dotnet)` | builds |
| `span<const native_entry_descriptor> native_entry_descriptors()`, `u64 compute_native_api_hash()`, `i32 find_native_entry(string_view)`, `result<void> validate_native_api(const conjure_native_api &)`, `validate_managed_api(const conjure_managed_api &)` | `native_api.h` |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Scripts, components and the runtime](scripts-and-components.md), [Jobs and threading](../../core/guides/jobs.md), [Processes, libraries and images](../../core/guides/system.md)
- 🛠 Handbook: [Scripting module](../../scripting.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
