---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# widget.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/widget.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md) |

<p>The widget authoring API, used by the kit&#x27;s own widgets and by modules alike. Every widget has four parts: a props struct, a pure measure, a draw through a <code><a href="widget/kit-widget-scope.html">widget_scope</a></code>, and a free function that ties them together.</p>

## Structs

| File | Description |
|---|---|
| [`kit::edit_result`](widget/kit-edit-result.md) | What a text, number or vector field reports in a frame, which feeds the undo stack&#x27;s coalescing: started (an edit began), changed (the edit text changed), committed (the edit ended with a new value) or cancelled (it ended without one, Escape or the same text). submitted is <code>true</code> when Enter (or the keypad&#x27;s) ended the edit, committed or not: a form submits on it, as ImGui&#x27;s EnterReturnsTrue did. refused, of a number field alone, is a cancelled edit whose text was no number, and no sum, that the field&#x27;s type holds. |
| [`kit::layout_state`](widget/kit-layout-state.md) | The layout cursor of the current window as its last item left it: the position and the line state ImGui keeps for the next item. A composite widget (a vector field, a segmented control) or a container places its parts at explicit rectangles, each of which moves the cursor; it saves the state after taking its own rectangle and puts it back when it closes, so what follows is laid out as if the composite were one item. |
| [`kit::widget_options`](widget/kit-widget-options.md) | How a widget takes part in ImGui&#x27;s behaviour. |

## Classes

| File | Description |
|---|---|
| [`kit::disabled_scope`](widget/kit-disabled-scope.md) | Disables the widgets inside for its lifetime (ImGui&#x27;s disabled stack) when <code>disabled</code> is <code>true</code>. ImGui&#x27;s own dimming is off inside it (DisabledAlpha 1): the kit&#x27;s widgets draw the disabled look themselves, content in faint. |
| [`kit::id_scope`](widget/kit-id-scope.md) | Pushes a key (or an index) on ImGui&#x27;s id stack for its lifetime, so widgets inside get distinct ids. A key hashes as an ImGui label does; an empty one asserts (in a build without asserts it pushes what ImGui&#x27;s empty label does, the current seed). An index hashes as data, its eight bytes. |
| [`kit::layout_guard`](widget/kit-layout-guard.md) | Saves the layout state when made and restores it when it ends. Cannot be copied or moved. |
| [`kit::layout_host`](widget/kit-layout-host.md) | A container that places the widgets submitted inside it (<code><a href="containers/kit-toolbar-strip.html">toolbar_strip</a></code>, <code><a href="containers/kit-toolbar-group.html">toolbar_group</a></code>): while it is the current kit context&#x27;s host, a <code><a href="widget/kit-widget-scope.html">widget_scope</a></code> of a measured size asks it for its rectangle instead of taking one at ImGui&#x27;s cursor. A widget given an explicit rectangle never asks. |
| [`kit::state_preview_scope`](widget/kit-state-preview-scope.md) | Shows the widgets submitted inside it in a state they are not in, for its lifetime: the Widget gallery draws its hover, held and focus samples with it (the undrawn states). Only the look changes (<code>widget_scope::look()</code>); behaviour, the frame record&#x27;s state and what the widgets return keep their real state. Flags outside <code>PREVIEWABLE_STATES</code> are ignored; nested scopes add up. Needs a current kit context. |
| [`kit::widget_scope`](widget/kit-widget-scope.md) | One widget&#x27;s registration, behaviour and record for its lifetime. Cannot be copied or moved. |

## Enumerations

### `kit::field_mark_flags` {#symbol-kit-field-mark-flags}

```cpp
enum class field_mark_flags : u8 {
    NONE = 0,
    PERSISTED = 1 << 0,
    INVALID = 1 << 1,
    READ_ONLY = 1 << 2,
    MIXED = 1 << 3
};
```

What a field shows about its value: <code>PERSISTED</code> (a persist edge plus a 1 px persistSoft ring outside: the value survives Stop), <code>INVALID</code> (an error edge), <code>READ_ONLY</code> (no fill, muted text; it can be selected and copied, never changed), <code>MIXED</code> (the values of a multiple selection differ: a faint dash where the value&#x27;s text starts instead of a value; a text edit starts from an empty text, a number&#x27;s from the dash that stands for each one&#x27;s own value (<code>fields.h</code>), so Enter on it changes nothing, and a drag starts from the value the field is given). Fields take them in their props; a property row gives its own (<code><a href="containers/kit-property-row.html">property_row</a></code>&#x27;s <code>field_marks()</code>). Here rather than in <code>fields.h</code> because dropdowns (<code>controls.h</code>) take them too.

### `kit::mouse_button_flags` {#symbol-kit-mouse-button-flags}

```cpp
enum class mouse_button_flags : u8 {
    NONE = 0,
    LEFT = 1 << 0,
    RIGHT = 1 << 1,
    MIDDLE = 1 << 2,
    ALL = LEFT | RIGHT | MIDDLE
};
```

The mouse buttons an interactive widget answers to (ButtonBehavior&#x27;s).

### `kit::shortcut_route` {#symbol-kit-shortcut-route}

```cpp
enum class shortcut_route : u8 {
    FOCUSED = 0,
    GLOBAL
};
```

Who a shortcut answers to: <code>FOCUSED</code>, only while the window submitting it (or one of its children) has the keyboard focus; <code>GLOBAL</code>, whatever has the focus, unless an item or window that claimed the same keys has it (a text field being edited keeps Ctrl+Z for its own undo).

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::PREVIEWABLE_STATES"></a><code>kit::PREVIEWABLE_STATES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="record.html#symbol-kit-item-state-flags">item_<wbr>state_<wbr>flags</a></code> | <code class="signature">item_<wbr>state_<wbr>flags::<wbr>HOVERED \| item_<wbr>state_<wbr>flags::<wbr>HELD \| item_<wbr>state_<wbr>flags::<wbr>FOCUSED</code> | The states a <code><a href="widget/kit-state-preview-scope.html">state_preview_scope</a></code> can show: hovered, held and focused. |

## Macros

### `kit::CONJURE_ENUM_FLAGS` {#symbol-kit-conjure-enum-flags}

```cpp
CONJURE_ENUM_FLAGS(mouse_button_flags)
```

## Functions

### Public

#### `kit::available_size` {#function-kit-available-size}

<div class="function-declaration" id="function-kit-available-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> available_size();</code></pre></div>

<p>The width left on the current line and the height left below the layout cursor in the window&#x27;s content region, in pixels (a picture that fills the rest of its panel).</p>

#### `kit::available_width` {#function-kit-available-width}

<div class="function-declaration" id="function-kit-available-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> available_width();</code></pre></div>

<p>The width left on the current line of the window&#x27;s layout, in pixels.</p>

#### `kit::clipboard_text` {#function-kit-clipboard-text}

<div class="function-declaration" id="function-kit-clipboard-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string clipboard_text();</code></pre></div>

<p>The clipboard&#x27;s text (UTF-8) through the same hook; empty where it holds none, and outside an ImGui frame. It asks the system, so read it when a person pastes or opens a menu that offers it, never every frame.</p>

#### `kit::drag_of_frame` {#function-kit-drag-of-frame}

<div class="function-declaration" id="function-kit-drag-of-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-u64">u64</a> drag_of_frame() <span class="k">noexcept</span>;</code></pre></div>

<p>Which drag wrote a value in this frame: the same number, never 0, in each frame of one drag of a number, a vector&#x27;s component, a colour picker&#x27;s surface, a gradient&#x27;s handle (a keyboard tweak, a held arrow key and the Escape that puts the start back included) or a caller&#x27;s own (<code>report_drag</code>), another for the next drag. 0 when none did: every other edit is written once, in the frame it ends. A caller that records each write joins those of one number into one undo step. 0 without a current kit context.</p>

#### `kit::field_id` {#function-kit-field-id}

<div class="function-declaration" id="function-kit-field-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a> field_id(std::string_view key);</code></pre></div>

<p>The id a text field of this key gets: its hidden label &quot;##key&quot;, which TempInputText rehashes, so the field and its edit share one id. Tests address fields through it.</p>

#### `kit::is_disabled` {#function-kit-is-disabled}

<div class="function-declaration" id="function-kit-is-disabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_disabled();</code></pre></div>

<p>True while the widgets being submitted are disabled (inside an enabled <code><a href="widget/kit-disabled-scope.html">disabled_scope</a></code> or ImGui&#x27;s own).</p>

#### `kit::layout_cursor` {#function-kit-layout-cursor}

<div class="function-declaration" id="function-kit-layout-cursor-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> layout_cursor();</code></pre></div>

<p>The current layout position in screen pixels (ImGui&#x27;s cursor).</p>

#### `kit::report_drag` {#function-kit-report-drag}

<div class="function-declaration" id="function-kit-report-drag-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> report_drag(<span class="k">bool</span> starts) <span class="k">noexcept</span>;</code></pre></div>

<p>Says that a drag of the caller&#x27;s own writes a value in this frame, as the kit&#x27;s fields do for theirs: <code>starts</code> with its first write, which gives it a number of its own (<code>drag_of_frame</code>), and <code>false</code> with each later one, the Escape that puts the start back included. A widget or a module&#x27;s drawer that writes while the pointer or a key is held calls it in each frame it writes, so the whole drag is one undo step. Nothing without a current kit context.</p>

#### `kit::require_kit` {#function-kit-require-kit}

<div class="function-declaration" id="function-kit-require-kit-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="kit-context/kit-kit-context.html">kit_context</a> &amp;require_kit();</code></pre></div>

<p>The current kit context; asserts there is one.</p>

#### `kit::restore_layout_state` {#function-kit-restore-layout-state}

<div class="function-declaration" id="function-kit-restore-layout-state-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> restore_layout_state(<span class="k">const</span> <a href="widget/kit-layout-state.html">layout_state</a> &amp;state);</code></pre></div>

<p>Puts the current window&#x27;s layout cursor back to a saved state (of the same window, in the same frame).</p>

#### `kit::save_layout_state` {#function-kit-save-layout-state}

<div class="function-declaration" id="function-kit-save-layout-state-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="widget/kit-layout-state.html">layout_state</a> save_layout_state();</code></pre></div>

<p>The current window&#x27;s <code><a href="widget/kit-layout-state.html">layout_state</a></code>.</p>

#### `kit::set_clipboard_text` {#function-kit-set-clipboard-text}

<div class="function-declaration" id="function-kit-set-clipboard-text-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> set_clipboard_text(std::string_view text);</code></pre></div>

<p>Puts <code>text</code> (UTF-8) on the clipboard through ImGui&#x27;s platform hook, which the engine&#x27;s ImGui layer routes to the window&#x27;s clipboard (the Inspector&#x27;s Copy as JSON). Nothing outside an ImGui frame.</p>

#### `kit::shortcut` {#function-kit-shortcut}

<div class="function-declaration" id="function-kit-shortcut-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> shortcut( <a href="../../../engine/platform/key.html#symbol-key">platform::key</a> key, <a href="../../../engine/platform/key.html#symbol-key-modifier-flags">platform::key_modifier_flags</a> modifiers = platform::key_modifier_flags::NONE, <a href="widget.html#symbol-kit-shortcut-route">shortcut_route</a> route = shortcut_route::FOCUSED );</code></pre></div>

<p>True in the frame the key (the engine&#x27;s key vocabulary, platform/key.h) is pressed with exactly these modifiers held (<code>CONTROL</code>, <code>SHIFT</code>, <code>ALT</code> and <code>SUPER</code>; <code>CONTROL</code> is Cmd on macOS, as ImGui swaps them there; <code>CAPS_LOCK</code> and <code>NUM_LOCK</code> are no part of a shortcut and are ignored), when the route lets this submission have it (ImGui&#x27;s Shortcut and its routing). Submit it every frame, pressed or not: a route is honoured from the frame after it is claimed. False for a key ImGui has none for (<code>key::UNKNOWN</code>, <code>F25</code>), and outside an ImGui frame.</p>

#### `kit::store_bool` {#function-kit-store-bool}

<div class="function-declaration" id="function-kit-store-bool-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> store_bool(std::string_view key, <span class="k">bool</span> value);</code></pre></div>

<p>Stores a flag <code>stored_bool</code> reads back under <code>key</code> in the current id stack.</p>

#### `kit::store_f32` {#function-kit-store-f32}

<div class="function-declaration" id="function-kit-store-f32-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> store_f32(std::string_view key, <a href="../../../engine/core/types.html#symbol-f32">f32</a> value);</code></pre></div>

<p>Stores a value <code>stored_f32</code> reads back under <code>key</code> in the current id stack.</p>

#### `kit::stored_bool` {#function-kit-stored-bool}

<div class="function-declaration" id="function-kit-stored-bool-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> stored_bool(std::string_view key, <span class="k">bool</span> fallback = false);</code></pre></div>

<p>A flag the current window keeps across frames under <code>key</code> (<code>stored_f32</code>&#x27;s storage); <code>fallback</code> until one is stored.</p>

#### `kit::stored_f32` {#function-kit-stored-f32}

<div class="function-declaration" id="function-kit-stored-f32-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> stored_f32(std::string_view key, <a href="../../../engine/core/types.html#symbol-f32">f32</a> fallback = <span class="mi">0.0</span>f);</code></pre></div>

<p>A value the current window keeps across frames under <code>key</code> in the current id stack (ImGui&#x27;s per-window state storage, where sections and groups keep their open state): what a widget remembers of its own, such as the Euler angles a rotation field shows. <code>fallback</code> until a value is stored; an empty key stores nothing and reads the fallback. Inside an ImGui window.</p>

#### `kit::submit` {#function-kit-submit}

<div class="function-declaration" id="function-kit-submit-1"><pre><code><span class="k">template</span> &lt;<span class="k">typename</span> PropsType&gt; <span class="k">decltype</span>(<span class="k">auto</span>) submit(std::string_view key, <span class="k">const</span> PropsType &amp;props, <span class="k">const</span> <a href="widget/kit-widget-options.html">widget_options</a> &amp;options = {});</code></pre></div>

<p>Measures a widget with the current kit context&#x27;s metrics, takes a slot of that size at the layout position, opens its <code><a href="widget/kit-widget-scope.html">widget_scope</a></code> and draws it: the free function of the widget pattern for any props type with a <code>measure(props, <a href="paint/kit-text-metrics.html">text_metrics</a>)</code> and a <code>draw(<a href="widget/kit-widget-scope.html">widget_scope</a> &amp;, props)</code>, found by argument-dependent lookup.</p>

#### `kit::to_string` {#function-kit-to-string}

<div class="function-declaration" id="function-kit-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="widget.html#symbol-kit-shortcut-route">shortcut_route</a> route) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;focused&quot;, &quot;global&quot;; &quot;&quot; outside the enumeration.</p>

#### `kit::widget_id` {#function-kit-widget-id}

<div class="function-declaration" id="function-kit-widget-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a> widget_id(std::string_view key);</code></pre></div>

<p>The id a widget of this key gets in the current window and id stack (the id ImGui would give a label); 0 for an empty key, as a <code><a href="widget/kit-widget-scope.html">widget_scope</a></code> of an empty key has no id.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
