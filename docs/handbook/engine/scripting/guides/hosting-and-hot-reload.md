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

`script_host` is the interface: `initialize(config, nativeApi)` starts or attaches the runtime and performs the
ABI handshake, `shutdown()` stops managed execution for this host, `managed_api()` is the table the managed side
filled, `status()` is `UNINITIALIZED`, `READY` or `DISABLED` (initialise failed; everything then is a no-op).
`script_host_config` names the `backend`, the `managedDirectory`, an optional `dotnetRootOverride` and
`waitForDebugger`.

`dotnet_script_host` runs the real CLR once per process: it locates `hostfxr` through `nethost`, initialises it
for `Conjure.Bootstrap.runtimeconfig.json` (`host_mode::FRAMEWORK_DEPENDENT`) or the self-contained command
line (`SELF_CONTAINED`), loads `Conjure.Bootstrap` and calls its `Initialize` export, which fills the managed
table. Failures are `RUNTIME_NOT_FOUND`, `HOSTFXR_INCOMPATIBLE`, `RUNTIME_CONFIG_INVALID`, `MANAGED_SDK_MISSING`,
`HOST_ALREADY_RUNNING` (a runtime of another mode already lives in the process) and `ABI_MISMATCH`.
`is_runtime_started()` says whether a CLR is resident.

`null_script_host` is the C++ fake every scripting, scene, engine and editor test uses: slots come from a free
list, `apply_fields` stores the blob per slot and `collect_fields` echoes it, `run_phase` and
`dispatch_collisions` are logged, and `load_game_assembly` registers the fake classes you added
(`add_fake_class(info)`, or a `<assembly>.classes.json` fixture parsed with `parse_classes_fixture`). Hooks
stand in for script code: `set_create_hook`, `set_destroy_hook`, `set_phase_hook`, `set_collision_hook` run inside
the managed call and may call back into the runtime like a script would. `recorder()` lists every call, create,
destroy, phase and collision it saw; `live_slot_count()`, `slot_fields(slot)`, `slot_phase_count(slot, phase)`
inspect one slot. Each recorder list keeps at most `null_host_recorder::MAX_RECORDS` (65,536) entries and counts
the rest in `dropped_count()`, so a long-running null host (the headless editor runs one by default) stays
bounded; `set_recording(false)` records nothing at all and builds no record (the counters keep counting,
`reset_recorder()` keeps the setting), so recording adds no allocation to a managed call under an allocation gate;
only the slot state the host keeps (a new slot, a slot's fields) may still grow. `recorder().count(call)` scans the
kept calls, so it too stops at `MAX_RECORDS` and counts no call made while recording is off.

> [!IMPORTANT]
> The managed directory (`script_host_config::managedDirectory`, by default `managed/` next to the executable)
> must hold `Conjure.Bootstrap.dll`, its `runtimeconfig.json` and `Conjure.Managed.dll`; the build lays them out
> there (`conjure_managed_sdk`). `validate_managed_directory` names the first missing file.

## The native API

`conjure_native_api` is a table of function pointers the engine fills and the managed SDK calls; `conjure_managed_api`
is the table the managed side fills (`load_game_assembly`, `create_instances`, `destroy_instances`, `run_phase`,
`dispatch_collisions`, `apply_fields`, `collect_fields`, `collect_garbage`, `shutdown`). Both carry a size, a
version and a layout hash that the handshake compares on both sides, so a stale `Conjure.Managed.dll` fails with
`ABI_MISMATCH` instead of calling the wrong function. The native table is at version 5
(`CONJURE_NATIVE_API_VERSION`), so an SDK built for version 4 fails the handshake. The entry list is the X-macro
table `native_api.inl`: 138 entries, the 21 core entries the scripting module implements, then the fourteen groups
of the bindings, the last of them `time` (`time_set_scale`). `native_api_hash.h` is generated from it
(`CONJURE_NATIVE_API_HASH`, `CONJURE_NATIVE_API_ENTRY_COUNT`, `CONJURE_NATIVE_API_CORE_ENTRY_COUNT`) and
`tools/generate_native_api.py` regenerates it together with the C# `NativeApi.g.cs` and the manifest under
`docs/generated/`. `native_entry_descriptors()`, `find_native_entry(fullName)`, `validate_native_api(api)` and
`validate_managed_api(api)` let tools check a table.

The records that cross the boundary are plain C structs with snake_case fields: `conjure_vec3`,
`conjure_quat_xyzw`, `conjure_transform`, `conjure_uuid`, the `conjure_frame_block` (the frame's time, the input
snapshot, the game screen and the game UI's capture flags; below), `conjure_create_request`,
`conjure_collision_record`, `conjure_script_class_desc` and `conjure_script_field_desc` (what a loading assembly
registers), the DOD `conjure_chunk_view` / `conjure_query_scope`, and the query, asset and module records of the
bindings.

### The frame block

`conjure_frame_block` is 512 bytes and 64-byte aligned, and C# reads it in place (`Time`, `Input`, `Screen`, `UI`).
`static_assert`s in `native_api.h` pin its size and offsets, and the managed side checks the size and seven of the
offsets again at the handshake, `ui_capture` and `unscaled_delta_time` among them. The engine's scripting subsystem
writes it once per frame, before `FRAME_BEGIN`; each phase runner then rewrites `delta_time` and `fixed_step_index`
for its phase, and `script_runtime` writes `current_phase` and `in_play_mode`.

| Offset | Field | Holds |
|---|---|---|
| 0, 8 | `time_seconds`, `unscaled_time_seconds` (`double`) | `engine_time::time` and `unscaledTime` |
| 16, 20, 24 | `delta_time`, `fixed_delta_time`, `time_scale` (`float`) | the scaled delta, the fixed delta and the time scale |
| 32, 40 | `frame_index` (`uint64_t`), `fixed_step_index` (`uint32_t`) | the frame and the fixed step |
| 44, 45 | `current_phase`, `in_play_mode` (`uint8_t`) | the running script phase (`script_phase::COUNT` outside one), and 1 in `PLAY` mode |
| 48 | `input` (`conjure_input_block`, 392 bytes) | the input snapshot |
| 440 to 456 | `screen_width`, `screen_height`, `content_scale_x`, `content_scale_y`, `ui_scale` | the game screen, `engine::game_screen_of(window)` |
| 460 | `window_state` (`uint8_t`) | the `FRAME_WINDOW_*` bits |
| 461 | `ui_capture` (`uint8_t`) | what the game UI holds this frame, `engine::application::ui_capture()`: `FRAME_UI_CAPTURES_POINTER` (1), `FRAME_UI_CAPTURES_KEYBOARD` (2), `FRAME_UI_CAPTURES_GAMEPAD` (4); 0 without a UI router |
| 462 | `reserved[2]` | always 0: the gap before `unscaled_delta_time` made explicit, so the layout hash lists it |
| 464 | `unscaled_delta_time` (`float`) | `engine_time::unscaledDeltaTime`, the delta before the time scale, which still moves at a scale of 0 |
| 468 | `padding[44]` | explicit tail padding to 512 bytes |

Version 5 placed `ui_capture`, `reserved` and `unscaled_delta_time` in what was tail padding, so the block kept its
size. C# has no field for `reserved`: its sequential layout aligns `UnscaledDeltaTime` to 464 by itself.

## Hot reload

`hot_reload_controller(runtime, assemblyPath)` coalesces `request()`s inside a debounce window
(`set_debounce_seconds`, 0.2 s by default), reloads on the next `tick(nowSeconds)` (`request(true)` bypasses the
window) and can poll the write time of the assembly and of the `.pdb` next to it itself
(`set_watch_interval_seconds`; the newer of the two stamps counts). A reload the watch requested that fails with
`ASSEMBLY_LOAD_FAILED` (the build may still be writing or locking the files) is retried up to three times, one
debounce window apart, with a WARN each; a reload asked for with `request()` is not retried. `state()` is `IDLE`,
`PENDING` or `RELOADING`; `reload_count()` (every attempt, retries included), `request_count()` and `last_result()`
report what happened.

The reload itself (`script_runtime::reload_game_assembly`) loads the new assembly into a fresh collectible
context, collects every live instance's fields, destroys the instances, unloads the old context, swaps the class
registries and recreates the instances with their fields applied. The old instances are destroyed without
`OnDisable` or `OnDestroy`. Each recreated one carries `CREATE_FLAG_ALREADY_CREATED` and runs `OnReload` in place
of `OnCreate`, with no `OnEnable` and no second `OnStart`. An instance whose `OnCreate` threw runs `OnCreate` again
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
| `void null_script_host::add_fake_class(script_class_info)`, `set_create_hook(...)`, `set_destroy_hook(...)`, `set_phase_hook(...)`, `set_collision_hook(...)`, `const null_host_recorder &recorder() const`, `void set_recording(bool)`, `static null_script_host *active()` | the fake |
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
