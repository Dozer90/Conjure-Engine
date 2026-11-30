---
kind: header
---

[Editor](../../editor.md) → [Applications](../applications.md)

# editor_module_consumer.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/editor_module_consumer.h` |
| API ↗ | [Headless mode and the command model](../../../api/editor/headless-and-commands.md), [The editor](../../../api/editor/index.md) |

<p>The editor&#x27;s module consumer (04b_editor_widget_kit.md 3.16.9): turns <code>editor.command</code> records into <code>command_descriptors</code> owned by the module, and keeps the module&#x27;s editor <code>UI</code> records for the <code>UI</code> (panels, kit icons and kit drawers); detach removes them all. Each <code>UI</code> record is copied at attach, its texts into strings of its own, so nothing reads the module&#x27;s text after its entry returned; the callbacks and their user data stay the module&#x27;s, valid until it detaches, and the <code>UI</code> calls them only while it draws that module&#x27;s panel or row. <code>A</code> module whose panels use the legacy <code>editor.panel</code> record (the raw ImGui context) is told once at each attach, in an <code>INFO</code>, that they draw in <code>COMPAT</code> and the record is deprecated. It vetoes an unload with <code>UNLOAD_BLOCKED</code> while the editor plays, because scripts and systems of the module may be live.</p>

## Structs

| File | Description |
|---|---|
| [`module_drawer_entry`](editor-module-consumer/module-drawer-entry.md) | <code>A</code> property drawer a loaded module provides (<code><a href="kit-panel-desc/kit-drawer-desc.html">kit_drawer_desc</a></code>), its type name copied. |
| [`module_icon_entry`](editor-module-consumer/module-icon-entry.md) | An icon a loaded module adds to the kit&#x27;s registry (<code><a href="kit-panel-desc/kit-icon-desc.html">kit_icon_desc</a></code>), its texts copied. |
| [`module_panel_entry`](editor-module-consumer/module-panel-entry.md) | <code>A</code> panel a loaded module provides. The texts are copies; in <code>kit</code> and <code>legacy</code> only the callback, its user data and openByDefault are meaningful (their text pointers are cleared). |

## Classes

| File | Description |
|---|---|
| [`editor_module_consumer`](editor-module-consumer/editor-module-consumer.md) |  |

## Enumerations

### `module_panel_record` {#symbol-module-panel-record}

```cpp
enum class module_panel_record : u8 {
    KIT = 0,            // kit_panel_desc: drawn with the widget kit through its panel shell
    LEGACY              // panel_desc: the raw ImGui context, drawn in COMPAT (deprecated)
};
```

Which record a module panel came from.

## Forward Declarations

### `play_controller` {#symbol-play-controller}

```cpp
class play_controller;
```

## Functions

### Public

#### `to_string` {#function-to-string}

<div class="function-declaration" id="function-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="editor-module-consumer.html#symbol-module-panel-record">module_panel_record</a> record) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;kit&quot;, &quot;legacy&quot;; &quot;&quot; outside the enumeration.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="editor_module_consumer"></a>
<a id="editor_module_consumerattach"></a>
<a id="editor_module_consumerattached"></a>
<a id="editor_module_consumercan_detach"></a>
<a id="editor_module_consumerdetach"></a>
<a id="editor_module_consumereditor_module_consumer"></a>
<a id="editor_module_consumereditor_module_consumer_1"></a>
<a id="editor_module_consumerlive_use_count"></a>
<a id="editor_module_consumermattached"></a>
<a id="editor_module_consumermmodulenames"></a>
<a id="editor_module_consumermonpanelschanged"></a>
<a id="editor_module_consumermpanels"></a>
<a id="editor_module_consumermplay"></a>
<a id="editor_module_consumermregistry"></a>
<a id="editor_module_consumername"></a>
<a id="editor_module_consumeron_panels_changed"></a>
<a id="editor_module_consumerpanels"></a>
<a id="editor_module_consumerrestore"></a>
<a id="editor_module_consumervalidate"></a>
<a id="extension-points"></a>
<a id="internals-and-algorithms"></a>
<a id="module_panel_entry"></a>
<a id="module_panel_entrydesc"></a>
<a id="module_panel_entrymodule"></a>
<a id="module_panel_entryowner"></a>
<a id="module_panel_entrytitle"></a>
<a id="play_controller"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
