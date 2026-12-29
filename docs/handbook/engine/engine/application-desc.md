---
kind: header
---

[Engine](../../engine.md) → [Engine](../engine.md)

# application_desc.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/engine/application_desc.h` |
| C++ guides | [Engine: the application and the frame](guides/index.md), [Running the engine](guides/running-the-engine.md) |

<p>The application descriptor: the final, validated configuration plus the loaded project and an optional clock override. application never re-reads configuration.</p>

## Structs

| File | Description |
|---|---|
| [`application_desc`](application-desc/application-desc.md) |  |
| [`startup_activity`](application-desc/startup-activity.md) | A host covering a hidden main window while it starts. Workers can independently report a build or a failed cover. Only the main thread decides when a frame contains the host&#x27;s interface. |

## Enumerations

### `application_progress` {#symbol-application-progress}

```cpp
enum class application_progress : u8 {
    LOADING,
    READY,
    FRAME
};
```

Milestones a host can report to a supervisor. <code>FRAME</code> follows a completed update, never an attempt.

### `startup_stage` {#symbol-startup-stage}

```cpp
enum class startup_stage : u8 {
    STARTING,
    SCANNING,
    COMPILING
};
```

What is happening now, without any estimate of the work left.

## Forward Declarations

### `engine_context` {#symbol-engine-context}

```cpp
struct engine_context;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="application_desc"></a>
<a id="application_descclockoverride"></a>
<a id="application_descconfig"></a>
<a id="application_descfrom_command_line"></a>
<a id="application_descfrom_options"></a>
<a id="application_descproject"></a>
<a id="application_descshowhelp"></a>
<a id="application_descunrecognisedarguments"></a>
<a id="classes"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="functions"></a>
<a id="internals-and-algorithms"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
