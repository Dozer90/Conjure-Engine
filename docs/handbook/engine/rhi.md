---
kind: module
---

[Engine](../engine.md)

# RHI
<!-- doc-template:module -->

|---|---|
| Type | Module |
| Namespace | `conjure::rhi` |
| Include Folder Path | `engine/include/conjure/rhi` |
| Source Folder Path | `engine/src/rhi` |

<!-- doc-content:purpose:start -->
`conjure::rhi` is the graphics device layer: one `nvrhi::IDevice` per process behind `rhi::device`, a
`swapchain` per window, and the `shader_library` that serves the blobs `conjure_add_shaders()` compiled.
This chapter is for people changing the module, adding a backend or touching the shader pipeline. It covers
how the public classes sit over the private backend interfaces, what each backend does differently, how the
null device records enough to test a whole renderer, how shaders get built and indexed, and how the module is
tested with and without a GPU.

See `engine/src/rhi/README.md` for additional implementation notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![RHI module dependencies](../../assets/diagrams/engine-rhi-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [backend.h](rhi/backend.md) | Graphics backends of the rhi module. | [`device_capabilities`](rhi/backend/device-capabilities.md) |
| [device.h](rhi/device.md) | The graphics <code><a href="rhi/device/device.html">device</a></code>. | [`device`](rhi/device/device.md)<br>[`device::create_tag`](rhi/device/device-create-tag.md)<br>[`device_desc`](rhi/device/device-desc.md) |
| [log_category.h](rhi/log-category.md) | Log category of the rhi module. |  |
| [native_window.h](rhi/native-window.md) | The operating-system window a swapchain presents to, as opaque handles. | [`native_window`](rhi/native-window/native-window.md) |
| [null_device_stats.h](rhi/null-device-stats.md) | What the <code>null</code> backend recorded. | [`null_device_stats`](rhi/null-device-stats/null-device-stats.md) |
| [rhi_error.h](rhi/rhi-error.md) | Errors of the rhi module. |  |
| [shader_library.h](rhi/shader-library.md) | Compiled shader blobs. | [`shader_blob`](rhi/shader-library/shader-blob.md)<br>[`shader_key`](rhi/shader-library/shader-key.md)<br>[`shader_library`](rhi/shader-library/shader-library.md)<br>[`shader_library::create_tag`](rhi/shader-library/shader-library-create-tag.md) |
| [swapchain.h](rhi/swapchain.md) | The <code><a href="rhi/swapchain/swapchain.html">swapchain</a></code>. | [`swapchain`](rhi/swapchain/swapchain.md)<br>[`swapchain::create_tag`](rhi/swapchain/swapchain-create-tag.md)<br>[`swapchain_desc`](rhi/swapchain/swapchain-desc.md) |
| [texture_format.h](rhi/texture-format.md) | Texture formats the engine uses. |  |

## Breakdown

<!-- doc-content:breakdown:start -->
### Purpose and position

module; static library `conjure::rhi` built by `conjure_add_module(rhi ...)` in
`engine/src/rhi/CMakeLists.txt` when `CONJURE_WITH_RENDERER` is on. It depends publicly on `conjure::core`
and privately on `conjure::thirdparty::nvrhi` (plus the Vulkan headers with `VK_NO_PROTOTYPES` when
`CONJURE_RHI_VULKAN`). It does not link `conjure::platform`: `rhi::native_window` mirrors
`platform::native_window_handle` field for field and the engine copies one into the other. Above it sit the
renderer, which records into `device::native_device()`, and the engine, which owns the
device, swapchain and shader library and destroys them in reverse order.

| Option | Default | Effect |
|---|---|---|
| `CONJURE_WITH_RENDERER` | ON | builds this module, `engine/shaders` and the renderer |
| `CONJURE_RHI_D3D12` | ON on Windows, forced OFF elsewhere | compiles `backends/d3d12/` and the DXIL column of every shader |
| `CONJURE_RHI_VULKAN` | OFF on Windows, ON elsewhere | compiles `backends/vulkan/` and the SPIR-V column |
| `CONJURE_SPIRV_COMPILER` | `glslang` | `dxc` switches the SPIR-V step to `dxc -spirv` |

At least one real backend must be on when the renderer is built; the null backend is always compiled. A
backend that is off never reaches the compiler, and `device::create` answers `UNSUPPORTED` for it.

### Public headers

| Header (`conjure/rhi/`) | Contents | Wiki page |
|---|---|---|
| `backend.h` | `graphics_backend`, `device_capabilities`, `to_string`, `parse_graphics_backend`, `is_backend_compiled`, `default_graphics_backend` | [Devices and swapchains](rhi/guides/devices-and-swapchains.md) |
| `device.h` | `null_fault`, `device_desc`, `device` | same |
| `swapchain.h` | `swapchain_desc`, `swapchain` | same |
| `native_window.h` | `native_window_kind`, `native_window` | same |
| `texture_format.h` | `texture_format` and its `constexpr` helpers | same |
| `null_device_stats.h` | `null_device_stats` | same |
| `shader_library.h` | `shader_stage`, `shader_key`, `shader_blob`, `shader_library` | [Shaders](rhi/guides/shaders.md) |
| `rhi_error.h` | `rhi_error`, category `"rhi"` | errors are met through `result<T>` |
| `log_category.h` | `LOG_RHI` | - |

NVRHI never appears in a public header: `device.h` and `swapchain.h` forward-declare `nvrhi::IDevice`
and `nvrhi::ITexture` and expose non-owning `native_device()` / `back_buffer()` accessors.

### Internals

### 3.1 Layout

```
engine/src/rhi/
  device.cpp, device_impl.h        public device over a device_backend; validation wrapper when enableDebugLayer
  device_backend.h/.cpp            device_backend + swapchain_backend interfaces; submission_wait;
                                   validate_swapchain_desc, is_presentable_format
  swapchain.cpp                    public swapchain over a swapchain_backend
  shader_library.cpp               index.json parsing, lazy blob loading, reload
  message_callback.h/.cpp          nvrhi::IMessageCallback -> LOG_RHI; NVRHI's "Device Removed!" Error or a
                                   Fatal -> lost flag
  texture_format.cpp, texture_format_mapping.h   names, parsing, constexpr NVRHI mapping (static_assert round trip)
  backends/null/                   null_device, null_resources, null_command_list, null_swapchain
  backends/d3d12/                  device_d3d12, swapchain_d3d12 (DXGI + nvrhi::d3d12)
  backends/vulkan/                 device_vulkan, swapchain_vulkan, vulkan_loader, vulkan_common.h,
                                   vulkan_device_rules.h (header-only device rules, tested on every platform),
                                   vulkan_swapchain_rules.h (header-only surface-format choice and acquire/present
                                   result classes, tested on every platform)
```

### 3.2 Device over `device_backend`

`device::impl` (`device_impl.h`) holds the `device_desc`, a `message_callback`, the `device_backend` and the
`nvrhi::DeviceHandle` the renderer sees, declared in reverse destruction order: the validation wrapper
releases the backend's device first, the backend then destroys the API objects, and the callback outlives
both because NVRHI may still report during teardown. `swapchain.cpp` is a friend so it can reach
`impl->backend->create_swapchain()` without the public header exposing `device_backend`.

`device::create` validates the description (out-of-range backend, `enableGpuValidation` without
`enableDebugLayer`), refuses an uncompiled backend, builds the backend through a `switch` guarded by the
`CONJURE_RHI_*` macros, and wraps the backend's device in `nvrhi::validation::createValidationLayer` when
`enableDebugLayer` is set, on every backend including the null one. `is_lost()` is the message callback's
atomic flag or, failing that, a cheap `poll_device_removed()` on the backend whose positive answer is latched into
the flag: `GetDeviceRemovedReason() != S_OK` on D3D12, and on Vulkan a `vkGetSemaphoreCounterValue` on the graphics
queue's timeline semaphore (NVRHI's `getQueueSemaphore(Graphics)`) that answers `VK_ERROR_DEVICE_LOST`. Vulkan has no
removed-device query, and that semaphore read is the one NVRHI's garbage collection makes through vulkan.hpp, which
throws `vk::DeviceLostError` on a lost device, so the poll sees the loss before a collection would throw. The null
device is never removed by a poll.

The polling `is_lost()` guards every path that would wait on the GPU or collect:

- `run_garbage_collection()` returns at once on a lost device. A lost device has nothing left to collect, and the
  engine catches no exception, so a collection after a failed frame must never reach NVRHI.
- `~device` waits only on a device that is not lost. A `waitForIdle` that fails there is NVRHI catching a loss: the
  destructor logs an ERROR, marks the device lost and skips `flush_queues()` and `runGarbageCollection()`. The
  Vulkan backend's destructor and `vulkan_swapchain`'s also wait only on a device that is not lost and collect only
  after a wait that succeeded, marking the device lost (without a log line) when it fails; the D3D12 backend's never
  waits on a device the flag or `GetDeviceRemovedReason` reports removed.
- `~swapchain`, on a device that is not lost, calls `wait_idle()`, which logs an ERROR and marks the device lost
  when the wait fails, and then the guarded `run_garbage_collection()`, which does nothing after such a failure.

| `device_backend` method | Contract |
|---|---|
| `nvrhi_device()` | the device built over the API objects, never the validation wrapper |
| `capabilities()` | discovered once at creation |
| `create_swapchain(window, desc)` | the description was already validated by `validate_swapchain_desc` |
| `poll_device_removed()` | ask the API: D3D12 `GetDeviceRemovedReason`, Vulkan the timeline-semaphore read above; the null backend returns false |
| `flush_queues()` | wait for what the API queued outside NVRHI; only D3D12 implements it (see [D3D12 backend](#35-d3d12-backend)) |
| `wait_for_submission(submissionId)` | wait, without a call that throws on loss, until graphics-queue submission `submissionId` has finished; answers a `submission_wait`: `FINISHED`, `DEVICE_LOST` or `USE_EVENT_QUERY` (the default: the backend has no wait of its own) |
| `as_null()` | the null device or nullptr; drives `null_stats`, `reset_null_stats`, `inject_null_fault` |

`device::wait_for_submission(submissionId, query)` is the renderer's frames-in-flight wait (see
[The frame](renderer.md#the-frame) in the renderer chapter). `submissionId` is the value `executeCommandLists`
returned (0 is none) and `query` an event query set on the graphics queue right after that submission. A device
already lost is not waited on. Otherwise the backend's own wait comes first:

| Backend | Wait |
|---|---|
| Null | `USE_EVENT_QUERY`, so `waitEventQuery` runs and returns at once; an armed `SUBMISSION_WAIT` fault answers `DEVICE_LOST` instead |
| D3D12 | `USE_EVENT_QUERY`: NVRHI's D3D12 event-query wait returns on a removed device, whose fence reads `UINT64_MAX` |
| Vulkan | a raw `vkWaitSemaphores` on the graphics queue's timeline semaphore for `submissionId` (id 0 is `FINISHED` at once), because NVRHI's Vulkan event-query wait throws `vk::DeviceLostError` on a lost device; any result but `VK_SUCCESS` is `DEVICE_LOST`, and one that is not a loss result is logged with its `VkResult` |

A `DEVICE_LOST` answer logs an ERROR naming the submission and marks the device lost. After the wait the polling
`is_lost()` is asked again, so a removal that ended an event-query wait is seen too; either way the call fails with
`rhi_error::DEVICE_LOST`.

### 3.3 Message callback and validation layer

`message_callback` is one `nvrhi::IMessageCallback` per device. `Info`, `Warning` and `Error` go to
`LOG_RHI` at the same level prefixed `nvrhi:`. NVRHI reports a removed device as an `Error`, not a `Fatal`: the
pinned NVRHI sends the text `Device Removed!` (`NVRHI_DEVICE_REMOVED_MESSAGE`) when a Vulkan queue submit catches
`vk::DeviceLostError` and when D3D12's `GetDeviceRemovedReason` fails after `executeCommandLists`. An `Error` whose
text is exactly that string sets the lost flag (`mark_lost()`, release/acquire atomics, safe from any thread) and is
logged as `nvrhi: Device Removed! (device lost)`; the match is exact, so a validation message that quotes the text,
or a `Warning` carrying it, keeps the device. The pinned NVRHI sends no `Fatal` message; one from a later NVRHI is
logged as an error and also sets the flag. An NVRHI update must keep the spelling of the removal report or change
the constant with it.

`device::simulate_device_loss()` logs an INFO line and routes NVRHI's own `Device Removed!` `Error` through the
callback, so the engine's device-loss tests take the path a real removal takes, on every backend. Backends call
`mark_lost()` when a present or resize sees `DXGI_ERROR_DEVICE_REMOVED` / `VK_ERROR_DEVICE_LOST`, and
`device::wait_idle()` calls it when `waitForIdle()` returns false.

### 3.4 Null backend

`null_device` (`backends/null/null_device.h`) is a complete `nvrhi::RefCounter<nvrhi::IDevice>`:

| Area | Behaviour |
|---|---|
| Resources | every `create*` stores the descriptor and returns a live handle; invalid descriptors (zero-sized texture, empty shader blob, pipeline without a vertex shader) return `nullptr` and an `Error` message like a real backend. `null_backend::make_resource` (`null_resources.h`) is the single `new` site, because `RefCounter::Release` deletes the object itself |
| Buffers and staging textures | buffers own zero-filled CPU storage so `mapBuffer` / `writeBuffer` / `copyBuffer` round-trip for buffers created with CPU access; an out-of-range `writeBuffer` / `copyBuffer`, or a `copyBuffer` between overlapping ranges of one buffer, reports an `Error` and stores nothing (`bufferWriteBytes` counts only stored bytes); mapping a GPU-only buffer or staging texture (`CpuAccessMode::None`) returns `nullptr` with an `Error`, as on D3D12, while a different map mode or a second map stays legal. Staging textures map to zero-filled memory with a tight row pitch, so readback is zero |
| Command lists | count draws, instances, dispatches, clears, writes, copies and keep `beginMarker` names in recording order (once armed, see Statistics); do not check for misuse (recording on a closed list, a second `open()` and a draw without a graphics state all succeed); that is NVRHI's validation layer's job: tests that want misuse caught create the null device with `enableDebugLayer`, as the renderer fixtures do; track the explicitly set states (`beginTracking*State`, `set*State`, `setPermanent*State`) so `getTextureSubresourceState` / `getBufferState` report them. The implicit transitions of automatic barriers (`setGraphicsState`, clears, copies, writes) are not modelled; an untracked resource reports its `initialState` with `keepInitialState`, `Unknown` otherwise. Per-list tracking resets on `open()`; a permanent state lives on the `null_texture` / `null_buffer` itself, visible to every list and gone with the resource. `executeCommandLists` returns an increasing fence, refuses an open list and drops the references the recording held (the null GPU has finished a list the moment it is executed, which is when NVRHI's queue lets go of what the list used) |
| Format support | `queryFormatSupport` answers like a D3D12 device: every known format is `Texture` and `ShaderLoad`; non-integer formats are `ShaderSample`; depth formats add `DepthStencil` only; uncompressed formats add `RenderTarget`, `Buffer` and `VertexBuffer` (plus UAV load/store unless sRGB); `Blendable` excludes integer and compressed formats |
| Features | `queryFeatureSupport` is true for `ComputeQueue`, `CopyQueue`, `ConstantBufferRanges`, `DeferredCommandLists`, `VirtualResources`, `WaveLaneCountMinMax` (32 lanes); every GPU-only feature is false. `getGraphicsAPI()` reports `D3D12` so API-dependent code takes the zero-based `SV_InstanceID` path |
| Statistics | `record(fn)` applies `fn(null_device_stats &)` under `mStatsMutex`; `stats()` snapshots; `reset_stats()` clears. Marker names are stored only after the first `reset_stats()` armed the recording and at most `MAX_RECORDED_MARKER_NAMES` (4096) per reset, the rest counted in `markerNamesDropped`, so a headless run that never resets allocates nothing per frame (the renderer's allocation gates measure through this device) |
| Faults | `inject_fault(fault, matchingCallsToSkip)` (`device::inject_null_fault`) arms one `null_fault`, replacing any armed one; `NONE` disarms. Fault and skip count share one atomic word, so arming and consuming never mix two faults. `consume_fault(fault)` is false while `fault` is not the armed one and for each matching call still to let through (counting it down), then true once, which disarms. `waitForIdle` consumes `WAIT_IDLE` (the wait fails, so `wait_idle()` marks the device lost); the null swapchain's acquire consumes `ACQUIRE_OUT_OF_DATE` (refused as `OUT_OF_DATE`), and its present `PRESENT` (`DEVICE_LOST`, device marked lost), `PRESENT_FAILED` (refused as `PRESENT_FAILED`) and `PRESENT_OUT_OF_DATE` (refused as `OUT_OF_DATE`), the last two keeping the device and the back-buffer index; `null_device_backend::wait_for_submission` consumes `SUBMISSION_WAIT` (answers `DEVICE_LOST`); `createEventQuery` consumes `EVENT_QUERY`, `createGraphicsPipeline` `GRAPHICS_PIPELINE` and `createTexture` `TEXTURE`, each returning `nullptr` with an `Error` and keeping the device (a call refused for its own reasons, such as a pipeline without a vertex shader or a zero-sized texture, does not count, nor do staging textures and native-texture handles) |
| Event and timer queries | work completes the moment it is executed, so `waitEventQuery` never blocks; `setEventQuery` counts `eventQueriesSet`, and a wait counts `eventQueryWaits` only on a query that was set, which stands for submitted work. A timer query polls ready once it has begun and ended, and `getTimerQueryTime` returns 0. `null_device::defer_timer_queries(pollCount)`, a test hook in the private `backends/null/null_device.h` that the renderer's timer-ring tests use, makes the next `pollCount` polls of an ended query answer not ready, as a GPU does for a command list it has not finished. `beginTimerQuery` on a query that ended and was not reset since reports an `Error` (and still begins it): NVRHI's Vulkan backend asserts that a started query is not begun again, which would abort a Debug Vulkan run |
| Back buffers without transfers | `device_desc::nullBackBufferTransferDestination = false` (kept by `null_device_backend`) makes every `null_swapchain` report `back_buffer_transfer_destination()` false and mark its back buffers `null_texture::transfer_destination()` false, also when a resize recreates them. `null_command_list::check_transfer_destination` then reports a `clearTextureFloat`, `clearTextureUInt`, `copyTexture`, `resolveTexture` or `writeTexture` into one as an `Error` naming the operation and the buffer, and still counts the call, the way the Vulkan validation layer reports a transfer into an image without `TRANSFER_DST`. Every other texture keeps taking transfers. The message is formatted only on that error path, so the allocation gates never pay for it |
| Texture limit | `device_desc::nullMaxTextureDimension2d` (16384 unless set; 0 is `INVALID_DESC`, checked by `device::create` before the backend exists) is the `maxTextureDimension2d` the capabilities report, so a test stands in for a GPU with a smaller limit, such as Vulkan's 4096 minimum. It is only reported: the null device does not refuse a larger texture |
| Recorded values | `lastTextureClearColour` keeps the colour of the last `clearTextureFloat`, and `lastPushConstants` / `lastPushConstantBytes` the bytes of the last `setPushConstants` (up to NVRHI's 128), copied into fixed arrays inside `record(fn)` so recording stays allocation-free; both are zero until recorded and after `reset_stats()` |

Capabilities report `"Conjure Null Device"`, `device_desc::nullMaxTextureDimension2d` (16384 by default), 0 bytes
of video memory, compute queue and timer queries true, `softwareAdapter` true. `create_null_backend` never fails.

### 3.5 D3D12 backend

`device_d3d12.cpp` creates a DXGI factory (with `DXGI_CREATE_FACTORY_DEBUG` when the debug layer is on and
available; a missing debug layer is a warning, not a failure), enumerates hardware adapters by GPU
preference skipping software adapters so `adapterIndex` counts GPUs, takes WARP through `EnumWarpAdapter`
when `preferSoftwareAdapter`, creates a feature level 11_0 device with one DIRECT, COMPUTE and COPY queue
each and hands them to `nvrhi::d3d12::createDevice`. `poll_device_removed()` is `GetDeviceRemovedReason() != S_OK`.

`flush_queues()` (a `device_backend` virtual that only D3D12 implements) signals a private fence on the graphics
queue and waits for it. NVRHI's `waitForIdle` stops at the last command list NVRHI executed and never sees the DXGI
present queued behind it, so `device::wait_idle()`, `~device`, `~d3d12_swapchain` and `d3d12_swapchain::resize` all
call it before a back buffer may be released; without it the debug layer reports
`OBJECT_DELETED_WHILE_STILL_IN_USE` and breaks with exception `0x87D`. The wait polls for
device removal every 100 ms and never blocks on a removed device.

The debug layer is process-wide: once a device enabled it, every later D3D12 device of the process runs under it
(`debug_layer_inherited()`, shown in the "created d3d12 device" line). While it is on, its messages are routed to
`LOG_RHI` through `ID3D12InfoQueue1` (Windows 11): errors and corruption as `ERROR`, warnings as `WARN`. A
validation error therefore fails every test case that holds a `log_capture`.

### 3.6 Vulkan backend

`vulkan_loader` loads `vulkan-1.dll` / `libvulkan.so.1` / `libvulkan.1.dylib` or `libMoltenVK.dylib` through
`core::dynamic_library` and initialises vulkan.hpp's dynamic dispatcher in three stages (global, instance,
device), so nothing links against the Vulkan loader and a machine without it fails `device::create` with
`DEVICE_CREATION_FAILED` naming the libraries tried. `device_vulkan.cpp` builds instance (surface extensions
chosen from `device_desc::window.kind`), physical device, device and queues over `nvrhi::vulkan::createDevice`.

Vulkan 1.3 is the floor. NVRHI records every command list with the 1.3 core commands `vkCmdPipelineBarrier2` and
`vkCmdBeginRendering` / `vkCmdEndRendering`, and builds its graphics pipelines with no render pass. A driver
returns 1.3 commands only to an instance that asked for 1.3; a spec-conforming driver such as Mesa's returns no
pointer for a core command above the instance's version, and the first barrier would call a null dispatcher slot.
One constant, `REQUIRED_API_VERSION`, drives the loader check, the instance's `apiVersion` and the physical-device
filter. Device creation runs these steps:

| Step | Rule |
|---|---|
| Loader | `vkEnumerateInstanceVersion` must exist and report 1.3 or later, else `DEVICE_CREATION_FAILED` |
| Instance | `VkApplicationInfo::apiVersion` is 1.3 |
| Physical device | a candidate reports API 1.3 or later, has a queue family with graphics and compute, and offers `timelineSemaphore` (NVRHI's queues wait on timeline semaphores), `dynamicRendering` and `synchronization2`. CPU devices are candidates only when `preferSoftwareAdapter` is set, and then the only ones; candidates rank discrete, integrated, virtual, then any other type |
| Features | `timelineSemaphore`, `dynamicRendering` and `synchronization2` are enabled, beside the descriptor-indexing and buffer-device-address features the device offers |
| Extensions | `select_device_extensions` in `vulkan_device_rules.h`: `VK_KHR_swapchain` for a device created with a window only (the instance enables `VK_KHR_surface`, which the swapchain extension requires, for a window only), `VK_KHR_portability_subset` whenever offered (mandatory on MoltenVK), `VK_EXT_debug_marker` when offered and the debug layer is on. A windowed device without `VK_KHR_swapchain` is `DEVICE_CREATION_FAILED` |
| Entry points | after `vkCreateDevice` and the dispatcher's device stage, `first_missing_entry_point` checks `vkCmdPipelineBarrier2`, `vkCmdBeginRendering` and `vkCmdEndRendering`; the first one the dispatcher holds null destroys the device and fails creation with `DEVICE_CREATION_FAILED` naming it |

`swapchain::create` on a Vulkan device created headless is `SWAPCHAIN_CREATION_FAILED`: create the device with the
window it presents to. The SPIR-V the shader build writes still targets `vulkan1.2`, which a 1.3 device accepts.

### 3.7 Shader library

`shader_library.cpp` parses `index.json` with `core::json`: `version` must be 1, `shaders` an array, every
entry an object with string `name`, `entry` and `stage` (`defines`, `dxil` and `spirv` default to empty); an
unknown stage or a duplicate `name/entry/defines` is `PARSE_FAILURE` naming the entry. `open` picks the
column for the device's backend (DXIL on D3D12, SPIR-V on Vulkan; the null device takes DXIL and falls back
to SPIR-V). `get` loads a blob once into a cache keyed by entry and returns a span into it; the file is read
in one call into a buffer sized by `std::filesystem::file_size`, and an empty file is `IO_FAILURE`. `reload`
parses into a fresh table and swaps it in only on success, dropping the cache. `sourceHash` is ignored (it
serves the build's incremental rebuilds). The index's UTF-8 blob paths become paths through a local
`path_from_utf8()` (`std::u8string`), and paths in messages and log lines go back through `display_path()`
(`path::u8string()`): on Windows a narrow string is decoded in the ANSI code page, and `path::string()` throws
for a character outside it.

### Swapchains per backend

`swapchain::create` runs `validate_swapchain_desc` (non-zero size, 2..16 buffers, a presentable format:
`RGBA8_UNORM`, `RGBA8_SRGB`, `BGRA8_UNORM`, `BGRA8_SRGB`, `RGBA16_FLOAT`), checks `is_lost()` and asks the backend,
and logs the chain as the backend created it (`desc()`), which on Vulkan may carry a substituted format. The
public wrapper adds the `DEVICE_LOST` short-circuit on `acquire`, `present` and `resize`, logs a present that
observed loss, and rejects a zero resize before the backend sees it. On every backend `buffer_count()` is the
number of back buffers that exist now, 0 after a failed resize until one succeeds; while it is, `acquire` and
`present` return `OUT_OF_DATE`.

| | Null | D3D12 | Vulkan |
|---|---|---|---|
| API object | `bufferCount` null textures in `Present` state with `keepInitialState` | flip-discard `IDXGISwapChain3`, buffers wrapped with `createHandleForNativeTexture` | `VkSurfaceKHR` + `VkSwapchainKHR`, images wrapped the same way; binary semaphores through `queueWaitForSemaphore` / `queueSignalSemaphore` |
| `NONE` window | ignored | composition swapchain never attached to a visual: the real present path without a window (the `[gpu]` tests) | `INVALID_DESC` (also `COCOA` until MoltenVK surfaces land) |
| Format and vsync | mapped directly | flip model forbids sRGB buffers: created `UNORM`, the NVRHI wrapper carries the sRGB format; `BGRA8_UNORM` is `DXGI_FORMAT_B8G8R8A8_UNORM` | the requested format when the surface offers it in the sRGB non-linear colour space, else its same-class partner (`RGBA8_SRGB` and `BGRA8_SRGB`, `RGBA8_UNORM` and `BGRA8_UNORM`: the same values in the other channel order) with a WARN, else `SWAPCHAIN_CREATION_FAILED` naming both; X11 surfaces offer only the BGRA8 pair. `RGBA16_FLOAT` is `INVALID_DESC`: it needs the extended sRGB linear colour space, which the backend does not enable. Only the first creation substitutes: `desc().format` reports the format as created, the renderer builds its pipelines for it once, and a resize asks for that format and fails with `SWAPCHAIN_CREATION_FAILED` when the surface no longer offers it. Present mode FIFO with vsync, else mailbox, then immediate |
| `acquire` | returns the current index; consumes an `ACQUIRE_OUT_OF_DATE` fault as `OUT_OF_DATE` | `GetCurrentBackBufferIndex`; `OUT_OF_DATE` while a failed resize left no back buffers | `vkAcquireNextImageKHR` with the frame slot's semaphore; `OUT_OF_DATE` when no usable swapchain exists, the surface changed (`VK_ERROR_OUT_OF_DATE_KHR`) or was lost (`VK_ERROR_SURFACE_LOST_KHR`, which also marks the surface for recreation); `VK_ERROR_DEVICE_LOST` or `VK_ERROR_INITIALIZATION_FAILED` marks the device lost, anything else is `PRESENT_FAILED` |
| `present` | advances the index (`0, 1, 2, 0, ...`); consumes a `PRESENT` fault as `DEVICE_LOST`, `PRESENT_FAILED` and `PRESENT_OUT_OF_DATE` as those errors without advancing | `Present`, tearing only with `vsync = false` and DXGI support; `DXGI_ERROR_DEVICE_REMOVED` marks lost, `DXGI_ERROR_INVALID_CALL` is `PRESENT_FAILED`; `OUT_OF_DATE` while a failed resize left no back buffers | `vkQueuePresentKHR`, its result classified as the acquire's; `VK_SUBOPTIMAL_KHR` is success |
| `resize` | refuses with `SWAPCHAIN_CREATION_FAILED`, changing nothing, while a back buffer is referenced outside the swapchain (as `ResizeBuffers` does); otherwise recreates buffers, restarts at 0 | waits idle, `flush_queues()` for the last present, releases wrappers, `ResizeBuffers` (refused while the caller still holds a framebuffer over a back buffer), re-wraps | flushes a pending acquire (its semaphore wait is submitted empty), waits idle (a failed wait marks the device lost and is `DEVICE_LOST`). A surface marked lost, or found lost by the resize's own capabilities query, is recreated first: the wrappers are released, the swapchain and then the surface destroyed (the order `VK_KHR_swapchain` requires), a new surface made from the `native_window` kept since creation (so the window must outlive the swapchain), present support checked again, and a WARN logged; a failed recreation leaves the mark for the next resize. It then queries the surface and returns `OUT_OF_DATE` for a zero extent without touching the old swapchain, passes the old `VkSwapchainKHR` (none after a recreation) as `oldSwapchain` and destroys it exactly once; new semaphores are built before the old set is destroyed. The surface recreation has no test yet |
| Back-buffer usage | transfers allowed unless `device_desc::nullBackBufferTransferDestination` is false | render target; transfers always allowed (`back_buffer_transfer_destination()` is the default `true` of `swapchain_backend`) | `COLOR_ATTACHMENT` guaranteed; `TRANSFER_DST` only when the surface offers it, recorded at every create and resize for `back_buffer_transfer_destination()`; without it a WARN says `clearTextureFloat` cannot be used on a back buffer, and the renderer clears through a render pass |

### Shader pipeline

### 5.1 `cmake/ConjureShaders.cmake`

`conjure_add_shaders(TARGET OUTPUT_DIR [SOURCE_DIR] [INCLUDE_DIRS] [DEPENDENCIES] SHADERS ...)` expands each
`source;entry;stage;defines` entry with `conjure_shader_permutations` (cartesian product of `NAME=v1,v2`
axes, axis order preserved; an empty define string is carried as `__NONE__` because a CMake list cannot hold
an empty element) and registers one custom command per blob. The blob stem is
`<name>.<entry>[.<NAME_value>...]`.

| Column | Compiler and flags |
|---|---|
| DXIL (`CONJURE_RHI_D3D12`) | `dxc -T <vs|ps|cs>_6_5 -E <entry> -HV 2018 -Zpr -WX -D CONJURE_D3D12=1 -D<defines> -I <dirs> -Fo <out>.dxil`; `-Zi -Qembed_debug` outside Distribution, `-O3` in it |
| SPIR-V, glslang (default) | `glslang -D -S <vert|frag|comp> -e <entry> -V --target-env vulkan1.2 --hlsl-iomap --auto-map-locations --shift-texture-binding 0 --shift-sampler-binding 128 --shift-ubo-binding 256 --shift-uav-binding 384 --shift-ssbo-binding 0 -DCONJURE_VULKAN=1 -DCONJURE_GLSLANG=1 ... -o <out>.spv`; `-g` in Debug and no optimisation flag in any configuration: the fetched glslang is built with `ENABLE_OPT OFF`, so `-Os` would fail with "optimizer not linked", and the driver optimises the SPIR-V when it builds the pipeline |
| SPIR-V, `CONJURE_SPIRV_COMPILER=dxc` | `dxc -spirv -fspv-target-env=vulkan1.2 -fvk-t-shift 0 all -fvk-s-shift 128 all -fvk-b-shift 256 all -fvk-u-shift 384 all ...` |

The shifts equal NVRHI's default `VulkanBindingOffsets`; read-only `StructuredBuffer` (SSBO class in
glslang) shares offset 0 with textures, which is where NVRHI binds `StructuredBuffer_SRV`. Configuration
flags are one generator expression per flag with `COMMAND_EXPAND_LISTS`, because a `;` inside one expression
would be split before evaluation.

The glslang build needs three things from the shader sources, so that the DXIL and SPIR-V blobs read their
resources alike. The first two live in `engine/shaders/shared/common.hlsli`, and the
[Shaders](rhi/guides/shaders.md#writing-hlsl-that-compiles-on-every-backend) page shows how a shader uses them:

- **Matrix layout.** glslang has no counterpart of dxc's `-Zpr`, and would read every buffer matrix with HLSL's
  column-major default, the transpose of what D3D12 sees. `common.hlsli` declares
  `#pragma pack_matrix(row_major)` when `CONJURE_D3D12` or `CONJURE_VULKAN` is defined, before any matrix is
  declared, so both blob sets read matrices row by row. The DXIL build still passes `-Zpr`, and its output is
  unchanged.
- **Push constants.** `CONJURE_PUSH_CONSTANTS(name, slot)` is a function-like macro. Under `CONJURE_D3D12` it is
  `cbuffer name : register(slot, space0)`, root constants through NVRHI. Under `CONJURE_VULKAN` it is
  `[[vk::push_constant]] cbuffer name` with no register: a push-constant block has no descriptor binding, and
  `--hlsl-iomap` would give a registered block one, which SPIR-V for Vulkan does not allow.
- **No optimizer.** Without its optimizer glslang cannot legalise HLSL: a texture or sampler passed to a function
  becomes a store into a function-local variable, which Vulkan refuses. Shared headers therefore reach their
  resources through functions the including shader defines (`shadows.hlsli` reads the shadow maps through four
  such hooks). The glslang command alone defines `CONJURE_GLSLANG`, for the one read the sources still shape for
  it: `forward_pbr.hlsl` reads the shadow maps' stored depths through a second declaration of the same binding.
  `dxc -spirv` legalises on its own.

`tests/renderer/test_shader_asset.cpp` scans every SPIR-V blob of the built index for all three: matrices laid
out as the DXIL build reads them, no descriptor binding on a push-constant block and no texture or sampler stored
into a variable.

Compilers: `dxc` through `CONJURE_DXC_EXECUTABLE`, then the newest Windows SDK (`Windows Kits/10/bin/<version>/x64`
from the registry root, Program Files and `CMAKE_WINDOWS_KITS_10_DIR`), the Vulkan SDK and `PATH`; `glslang`
through the fetched `glslang-standalone` target, `CONJURE_GLSLANG_EXECUTABLE` or `PATH`. A compiler an
enabled backend needs but nobody can find is a configure error. `OUTPUT_DIR` must lie inside the build
directory and may hold `$<CONFIG>` (no other generator expression), which `engine/shaders/CMakeLists.txt` adds on a
multi-configuration generator; `CONJURE_SHADER_OUTPUT_DIR` then holds it too and is read only where generator
expressions are evaluated. `-Fo` / `-o` paths are relative to `PROJECT_BINARY_DIR` (the custom commands' working
directory) so depfiles contain the paths Ninja expects.

### 5.2 Depfiles and rebuild triggers

Under Ninja and Makefile generators every custom command carries `DEPFILE <out>.d`. glslang writes it in the
same run (`--depfile`). dxc 1.8 treats `-MF` / `-MD` as dependency-only modes that compile nothing, so the
DXIL command runs dxc twice: once to compile, once with `-MF <out>.dxil.d`. Other generators (the
`windows-vs` preset) rebuild only on `DEPENDS "${sourcePath}" ${ARG_DEPENDENCIES}`, which is why
`engine/shaders/CMakeLists.txt` lists every shared `.hlsli` under `DEPENDENCIES`.

### 5.3 `cmake/ConjureShaderIndex.cmake`

`conjure_add_shaders` writes one tab-separated line per permutation (`name entry stage defines dxil spirv
sourcePath [dependencyPath...]`) into `<TARGET>_entries.txt` through a `configure_file(... COPYONLY)`
staging copy, so an unchanged list does not rebuild the index. A custom command runs
`cmake -D CONJURE_SHADER_ENTRIES=... -D CONJURE_SHADER_INDEX=... -P ConjureShaderIndex.cmake` at build time
with `DEPENDS` on the entries file, the script, every source and every dependency. The script reads the
entries as UTF-8 (a non-ASCII checkout path would otherwise be truncated), splits by regex rather than
`list()` so empty fields and paths with `;` survive, and computes `sourceHash` as the SHA-256 over the source
file's SHA-256 followed by the SHA-256 of every `DEPENDENCIES` file in order. A missing source or dependency
is a build error, never an empty hash; headers found only through depfiles are not part of the hash. The
index is written only when its content changed. Blob paths are relative to `OUTPUT_DIR`, empty for a backend
that is off. The `TARGET` gets the property `CONJURE_SHADER_OUTPUT_DIR`, which `tests/rhi/CMakeLists.txt`
reads into the `CONJURE_TEST_SHADER_DIR` compile definition.

`engine/CMakeLists.txt` includes `ConjureShaders` and adds `engine/shaders` when `CONJURE_WITH_RENDERER`;
the target `conjure_shaders` compiles `fullscreen_triangle.hlsl` (`vs_main`, `ps_main`) with
`shared/common.hlsli` as its dependency. It is independent of the module directories; `conjure_rhi_tests`
and `conjure_renderer` depend on it.

### Failure handling

| Condition | Code | Where |
|---|---|---|
| Backend not compiled | `core::error_code::UNSUPPORTED` | `device::create` |
| Out-of-range backend, `enableGpuValidation` without debug layer, zero swapchain size, buffer count outside 2..16, non-presentable format, window kind the backend cannot present to, `RGBA16_FLOAT` on Vulkan | `rhi_error::INVALID_DESC` (message names the field) | `device::create`, `swapchain::create`, `resize` |
| API refuses the device (no adapter at `adapterIndex`, no Vulkan loader, no Vulkan 1.3 device with `dynamicRendering` and `synchronization2`, a windowed Vulkan device without `VK_KHR_swapchain`, a recording entry point the driver withheld) | `rhi_error::DEVICE_CREATION_FAILED` with the API's text or the missing name | `device::create` |
| API refuses to create or resize the swapchain, a Vulkan device created without a window is asked for one, a Vulkan surface offers neither the requested format nor its partner, or no longer offers the format as created when it is resized | `rhi_error::SWAPCHAIN_CREATION_FAILED` | `swapchain::create`, `resize` |
| Device removed: NVRHI's `Device Removed!` report (or a `Fatal` message), an API poll that answers removal, a present, acquire or resize that saw it, a failed `waitForIdle`, a loss during `wait_for_submission` | `rhi_error::DEVICE_LOST`; `is_lost()` sticky; `run_garbage_collection()` does nothing from then on | every swapchain call and `wait_for_submission` afterwards |
| Surface changed, lost or empty (Vulkan; a lost one is recreated by the next `resize`), or a failed resize left no back buffers (every backend) | `rhi_error::OUT_OF_DATE` | `acquire`, `present`, `resize` |
| Acquire or present refused for another reason (`DXGI_ERROR_INVALID_CALL`, unexpected `VkResult`) | `rhi_error::PRESENT_FAILED` | `present`, `acquire` |
| Missing index, unreadable index, corrupt index | `NOT_FOUND`, `IO_FAILURE`, `PARSE_FAILURE` | `shader_library::open`, `reload` (old table kept) |
| Unknown key or no blob for this backend, missing or empty blob | `NOT_FOUND`, `IO_FAILURE` | `shader_library::get` |

Programmer errors (a null pointer, use after `reload()`) assert; nothing throws.

### Open items

| Item | State |
|---|---|
| Vulkan at run time | device creation and command recording run on a CPU driver (Mesa's lavapipe) in `conjure_rhi_tests`, the renderer's `[gpu]` cases and the golden tests; the swapchain path is still compile-checked only (Windows CI builds with `CONJURE_RHI_VULKAN=OFF`). Treat every Vulkan swapchain behaviour above as the intended contract, not a proven one |
| macOS surfaces | `COCOA` handles are `INVALID_DESC` on Vulkan until a `VK_EXT_metal_surface` / MoltenVK path exists |
| Device-loss recovery | v1 marks the device lost and the engine quits; recreating device, swapchain and GPU mirrors is a v2 item |
| Block-compressed formats | `BC1_SRGB`, `BC5_UNORM`, `BC7_SRGB` are reserved; nothing produces them until the cook step |
| Style exceptions | the NVRHI header includes in the four null-device tests need a `third_party_in_tests` section in `tools/style_exceptions.json` |
| glslang HLSL front-end | deprecated upstream; the pinned tag keeps it, `CONJURE_SPIRV_COMPILER=dxc` is the exit |
| Skip accounting | `tools/ctest_check_skips.py` flags a *Not Run* outside the allow-list in CI; the `SOFTWARE_GPU_ADAPTER` and `SOFTWARE_VULKAN_ADAPTER` cases carry no label, so a machine that silently skips every `[gpu]` case is flagged only through the JUnit report |

### Related

- module README: `engine/src/rhi/README.md`
- handbook: [Building and Configuration](../development/building-and-configuration.md) (options, third-party pinning), [Testing and Benchmarks](../development/testing-and-benchmarks.md) (preconditions and skipping), Architecture (module map)
- C++ guide: [Graphics device layer](rhi/guides/index.md), [Devices and swapchains](rhi/guides/devices-and-swapchains.md), [Shaders](rhi/guides/shaders.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
Everything belongs to the render thread (the main thread in v1): `device::create` and destruction,
`run_garbage_collection` (which does nothing once the device is lost), `wait_idle`, `wait_for_submission`, every
swapchain call and every `shader_library` call.
`device::is_lost()` is an atomic flag plus a cheap API poll and may be read from any thread. The null
device's statistics are mutex-protected, so several command lists may record from different threads at once
(`test_null_device.cpp` `[parallel]` case) and `null_stats()` may be read anywhere. The message callback is
safe from any thread because NVRHI's validation layer and the drivers call it from wherever they like.
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
| To add... | Do |
|---|---|
| A backend | implement `device_backend` and `swapchain_backend` under `backends/<name>/`, add a `graphics_backend` enumerator before `COUNT`, extend `to_string` / `parse_graphics_backend` / `is_backend_compiled` in `backend.cpp`, the `switch` in `device.cpp`, a `CONJURE_RHI_<NAME>` option and the source list in `CMakeLists.txt`, and a shader column in `ConjureShaders.cmake`, `ConjureShaderIndex.cmake` and `shader_library.cpp` |
| A texture format | add the enumerator before `COUNT`, a row in every `constexpr` helper of `texture_format.h`, `to_string` / parsing in `texture_format.cpp`, the NVRHI mapping (the `static_assert` round trip fails until it is complete) and the expectation row in `test_texture_format.cpp` |
| A shader stage | extend `shader_stage`, `to_string` / `parse_shader_stage`, the `stage` branch of `conjure_add_shaders` (dxc profile and glslang stage) |
| A null-device fault | add a `null_fault` enumerator and a `consume_fault()` call at the failure site |
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/rhi/` builds `conjure_rhi_tests` with `conjure_add_test_module(rhi ... DEPS conjure::thirdparty::nvrhi)`:
one `test_<header>.cpp` per public header plus the topic files (`test_null_device.cpp`,
`test_device_lost.cpp`, `test_null_swapchain.cpp`, `test_shader_library.cpp`). `rhi_test_support.h` provides
`null_device_desc()`, `software_device_desc()` (D3D12 + `preferSoftwareAdapter`), `software_vulkan_device_desc()`
(Vulkan + `preferSoftwareAdapter`), `make_null_device()`, `make_software_device()`,
`make_software_vulkan_device()`, `small_swapchain_desc()` and `headless_window()`.

| Aspect | How |
|---|---|
| GPU-free default | every case runs on the null device; `conjure_rhi_tests` is green on every CI platform |
| `[gpu]` cases | start with `CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER)`; `rhi_test_support.cpp` installs the probe from a static initialiser (tries WARP once per process, console muted) so they skip with exit 77 where no software adapter or no D3D12 backend exists ([Testing and Benchmarks](../development/testing-and-benchmarks.md) section 6). They create a WARP device, clear and present a headless composition swapchain for six frames, resize it, force a failed resize (32768 x 32768, past the D3D12 limit) to check `OUT_OF_DATE` until the next resize succeeds, and open the built index to check the DXIL column is selected |
| Vulkan on a CPU driver | where the Vulkan backend is compiled, `test_swapchain.cpp` holds a `[gpu]` case under `precondition::SOFTWARE_VULKAN_ADAPTER` (probe in `rhi_test_support.cpp`: one CPU Vulkan device per process, console muted; Mesa's lavapipe, which `VK_DRIVER_FILES` can select). It records barriers, a clear, a render pass with the fullscreen triangle and a read-back, which crashed at the first barrier under a 1.2 instance. It skips where the loader finds no CPU driver and is not compiled on Windows, where Vulkan is off. `test_device.cpp` runs the header-only rules of `vulkan_device_rules.h` on every platform: the extension choice for headless and windowed devices, and the entry-point check naming the first entry point the driver withheld |
| Shader pipeline | `add_dependencies(conjure_rhi_tests conjure_shaders)`; `test_shader_library.cpp` opens the real `index.json` from `CONJURE_TEST_SHADER_DIR` and checks the blob magic (`DXBC` or `0x07230203`); every other case writes its own index into a `temp_directory` |
| NVRHI in tests | `test_null_device.cpp`, `test_null_swapchain.cpp`, `test_device_lost.cpp` and `test_swapchain.cpp` include `<nvrhi/nvrhi.h>` because the null device is an `nvrhi::IDevice` reachable only through `native_device()`: the sanctioned exception to "no third-party headers in tests", to be listed in `tools/style_exceptions.json` once a `third_party_in_tests` section exists |
| Null-device switches and probes | `test_null_swapchain.cpp` checks that back buffers take transfers by default and that, with `nullBackBufferTransferDestination = false`, `back_buffer_transfer_destination()` stays false across a resize and every transfer into a back buffer logs an error naming the operation while other textures take theirs quietly; `test_device.cpp` checks the reported `nullMaxTextureDimension2d` and `INVALID_DESC` for 0; `test_null_device.cpp` and `test_null_device_stats.cpp` check `lastTextureClearColour` and `lastPushConstants`, their zero defaults and their reset |
| Device loss | `test_device_lost.cpp` sends NVRHI's `Device Removed!` report and checks that only that exact `Error` text loses the device, that `simulate_device_loss()` sends it, that a lost device's garbage collection and a swapchain teardown after the report reach no NVRHI collection, that a device whose last `waitForIdle` fails is destroyed without one (`null_device_stats::waitsForIdle` and `garbageCollections`), and the three outcomes of `wait_for_submission`: a healthy wait on the event query, a loss during the wait (`SUBMISSION_WAIT`) and a lost device that is not waited on. The Vulkan poll, the Vulkan semaphore wait and the Vulkan destructors are compile-checked only |
| Queries and faults | `test_null_device.cpp` checks event-query sets and waits, the `EVENT_QUERY` fault, and that deferred timer queries answer not ready while a begin before the reset reports an `Error`; `test_swapchain.cpp` checks `ACQUIRE_OUT_OF_DATE` and `PRESENT_OUT_OF_DATE` |
| Vulkan swapchain rules | `test_swapchain.cpp` runs the header-only rules of `vulkan_swapchain_rules.h` on every platform: the same-class pairs, the format kept when offered, the partner substituted, a refusal when neither is offered, a resize that keeps the format as created or fails, `RGBA16_FLOAT` refused, and a lost surface classified apart from an out-of-date one |
| Format mapping | proven by `static_assert`s in `texture_format.cpp`, not by a test |
| Leaks | `memory_guard` around device, swapchain and library lifetimes with `LOG_RHI` muted (captured log lines allocate) |
| Regressions | `TEST_CASE("regression - review F<n> ...")` for review findings and `TEST_CASE("regression - F<n>...")` for findings, next to the behaviour they pin |

```
python tools/build.py --build-dir build/mod_rhi --target conjure_rhi_tests --test -R rhi
build/mod_rhi/bin/conjure_rhi_tests
```

To compile-check the Vulkan backend on Windows configure a second build directory with
`-DCONJURE_RHI_VULKAN=ON` and build `conjure_rhi` (glslang is fetched for the SPIR-V step; linking needs no
Vulkan SDK because every entry point is loaded at runtime).

> [!NOTE]
> `tests/rhi/CMakeLists.txt` returns early when `conjure::rhi` does not exist, so a build with
> `CONJURE_WITH_RENDERER=OFF` has no rhi tests rather than a configure error.
<!-- doc-content:testing:end -->

<!-- doc-legacy-anchors:start -->
<a id="1-purpose-and-position"></a>
<a id="10-open-items"></a>
<a id="2-public-headers"></a>
<a id="3-internals"></a>
<a id="4-swapchains-per-backend"></a>
<a id="5-shader-pipeline"></a>
<a id="6-threading"></a>
<a id="7-extension-points"></a>
<a id="8-failure-handling"></a>
<a id="9-tests"></a>
<a id="rhi-module"></a>
<!-- doc-legacy-anchors:end -->
