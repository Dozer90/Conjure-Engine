---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# kit_context.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/kit_context.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md) |

<p>The kit context: what every kit widget draws with. It owns the tokens of the shown theme, the typography of the ten type roles, the icon registry with its mesh cache, the one edit session text fields share and the frame record. <code><a href="../ui/editor-layer/ui-editor-layer.html">editor_layer</a></code> owns one and makes it current while it draws (<code>set_current</code>, <code><a href="kit-context/kit-current-kit-scope.html">current_kit_scope</a></code>); modules reach the same one through the shared library.</p>

## Structs

| File | Description |
|---|---|
| [`kit::canary_report`](kit-context/kit-canary-report.md) | What one <code>end_frame()</code> found. |
| [`kit::path_picker`](kit-context/kit-path-picker.md) | The system&#x27;s picker behind the path fields, so the kit knows no platform: <code>pick</code> waits for the person and gives the chosen path or nullopt; <code>unavailable</code> says why there is none. A path field&#x27;s &quot;...&quot; is enabled only with a <code>pick</code> and no <code>unavailable</code>. |
| [`kit::path_request`](kit-context/kit-path-request.md) | A path field&#x27;s question to the picker: the kind, one file type (its name and its extensions without dots, a space apart; none when <code>extensions</code> is empty) and the folder the dialog opens in (empty: the system&#x27;s choice). |
| [`kit::stock_colour`](kit-context/kit-stock-colour.md) | One row of the stock colour table: the ImGui colour, its group and its colour. A <code>PRIMITIVE</code> row is <code>token</code>; a <code>STOCK_WIDGET</code> row&#x27;s <code>COMPAT</code> look is <code>token</code> moved towards <code>mixWith</code> by <code>mix</code> (<code>readable_mix</code> with the text token when <code>readable</code>, so ImGui&#x27;s one text colour stays legible on it); either is then faded by <code>alpha</code>. Two rows are stepped instead: HeaderHovered and HeaderActive are the hovered and held steps of Header&#x27;s colour through <code>derive_state_steps</code>, so they stay <code>MIN_STATE_STEP</code> apart and move as the kit&#x27;s families do. HeaderHovered&#x27;s <code>mix</code> gives the part of the way left after Header&#x27;s mix that its step asks for (0.6 is a third of the way on from Header&#x27;s 0.4); HeaderActive&#x27;s row holds Header&#x27;s own mix, and its step is the selected family&#x27;s held step, <code>SELECTED_HELD_MIX</code> towards the pole away from the text. |
| [`kit::width_store`](kit-context/kit-width-store.md) | Where grids and tables given a persist scope keep dragged widths (#352), in pixels at 100 %: <code>find</code> is asked once per key and window; <code>remember</code> hears once at a drag&#x27;s release, and nullopt at a double click&#x27;s reset. |

## Classes

| File | Description |
|---|---|
| [`kit::current_kit_scope`](kit-context/kit-current-kit-scope.md) | Makes a context current for the scope&#x27;s lifetime and restores the previous one. |
| [`kit::kit_context`](kit-context/kit-kit-context.md) | The tokens, typography, icons, edit session and frame record of the kit. |
| [`kit::stock_canary_scope`](kit-context/kit-stock-canary-scope.md) | Pushes the canary on every <code>STOCK_WIDGET</code> colour for its lifetime when the current kit context&#x27;s canary is enabled (and nothing otherwise), so a stock widget inside a migrated surface shows magenta and <code>end_frame()</code> counts it. Inside an ImGui frame. |

## Enumerations

### `kit::path_kind` {#symbol-kit-path-kind}

```cpp
enum class path_kind : u8 {
    OPEN_FILE = 0,      // an existing file
    PICK_FOLDER         // an existing folder
};
```

What a path field&#x27;s &quot;...&quot; asks the system&#x27;s dialog for.

### `kit::stock_group` {#symbol-kit-stock-group}

```cpp
enum class stock_group : u8 {
    PRIMITIVE = 0,      // a token, read by ImGui's primitives
    HIDDEN,             // always transparent
    STOCK_WIDGET        // read only by stock widgets: the canary, or the COMPAT look
};
```

How the kit treats one ImGui colour.

### `kit::stock_style` {#symbol-kit-stock-style}

```cpp
enum class stock_style : u8 {
    CANARY = 0,         // CANARY_COLOUR, so stock widgets show and are counted
    COMPAT              // the nearest kit look, for legacy module panels
};
```

What the <code>STOCK_WIDGET</code> colours show.

## Forward Declarations

### `ImDrawListSplitter` {#symbol-imdrawlistsplitter}

```cpp
struct ImDrawListSplitter;
```

### `ImGuiStyle` {#symbol-imguistyle}

```cpp
struct ImGuiStyle;
```

### `kit::edit_session` {#symbol-kit-edit-session}

```cpp
class edit_session;
```

### `kit::layout_host` {#symbol-kit-layout-host}

```cpp
class layout_host;
```

### `kit::typography` {#symbol-kit-typography}

```cpp
class typography;
```

### `kit::typography_metrics` {#symbol-kit-typography-metrics}

```cpp
class typography_metrics;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::CANARY_COLOUR"></a><code>kit::CANARY_COLOUR</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../theme/theme-colour.html">theme_<wbr>colour</a></code> | <code class="signature">{<span class="mi">255</span>, <span class="mi">0</span>, <span class="mi">255</span>, <span class="mi">254</span>}</code> | The canary: magenta with alpha 254, so a deliberate opaque magenta is never mistaken for it. |
| <a id="variable-kit::DEFAULT_STOCK_STYLE"></a><code>kit::DEFAULT_STOCK_STYLE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="kit-context.html#symbol-kit-stock-style">stock_<wbr>style</a></code> | <code class="signature"><span class="na">CONJURE_<wbr>DEBUG</span> != <span class="mi">0</span> ? stock_<wbr>style::<wbr>CANARY : stock_<wbr>style::<wbr>COMPAT</code> | The global style a kit context starts with (<code>kit_context::stock()</code>): <code>CANARY</code> in Debug builds, so a stock widget anywhere outside a legacy module panel shows magenta and is counted, <code>COMPAT</code> in the others. |
| <a id="variable-kit::DOCKING_PREVIEW_ALPHA"></a><code>kit::DOCKING_PREVIEW_ALPHA</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.625</span>f</code> | The alpha the docking preview colour gets: ImGui multiplies it by 0.4 for the target area, so the area shows accent at 25 %. |

## Functions

### Public

#### `kit::apply_stock_style` {#function-kit-apply-stock-style}

<div class="function-declaration" id="function-kit-apply-stock-style-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> apply_stock_style(<span class="k">const</span> <a href="../theme/theme.html">theme</a> &amp;value, <a href="../../../engine/core/types.html#symbol-f32">f32</a> uiScale, <a href="kit-context.html#symbol-kit-stock-style">stock_style</a> style, <a href="kit-context.html">ImGuiStyle</a> &amp;target);</code></pre></div>

<p>Replaces <code>target</code> with the theme&#x27;s ImGui style: a fresh ImGuiStyle scaled by the kit&#x27;s scale (<code>kit_scale(fonts.size, &#x27;uiScale&#x27;)</code>), its paddings, spacings and indent multiplied by the density&#x27;s factor and rounded to whole pixels, the window, child, popup, frame and grab rounding at <code>metrics.rounding</code> times the scale, square tabs, the 6 px scrollbar (rounded fully), 1 px dock splitters, no tab borders, and neither ImGui&#x27;s tab-bar line nor its tab overline (the dock chrome paints its own), and every colour from <code>stock_colours()</code> in <code>style</code>. Nothing of the old style survives, so the result depends on the arguments alone.</p>

#### `kit::current` {#function-kit-current}

<div class="function-declaration" id="function-kit-current-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="kit-context/kit-kit-context.html">kit_context</a> *current() <span class="k">noexcept</span>;</code></pre></div>

<p>The kit context the free functions and widgets use; <code>nullptr</code> when none is current.</p>

#### `kit::density_factor` {#function-kit-density-factor}

<div class="function-declaration" id="function-kit-density-factor-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> density_factor(<a href="../theme.html#symbol-theme-density">theme_density</a> density) <span class="k">noexcept</span>;</code></pre></div>

<p>The factor a theme density applies to ImGui&#x27;s paddings and spacings: compact three quarters, comfortable ImGui&#x27;s own, spacious one and a half.</p>

#### `kit::resolve_stock_colour` {#function-kit-resolve-stock-colour}

<div class="function-declaration" id="function-kit-resolve-stock-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../theme/theme-colour.html">theme_colour</a> resolve_stock_colour( <span class="k">const</span> <a href="kit-context/kit-stock-colour.html">stock_colour</a> &amp;entry, <span class="k">const</span> <a href="tokens/kit-token-set.html">token_set</a> &amp;tokens, <a href="kit-context.html#symbol-kit-stock-style">stock_style</a> style ) <span class="k">noexcept</span>;</code></pre></div>

<p>The colour one row takes for these tokens in a style: transparent for <code>HIDDEN</code>, <code>CANARY_COLOUR</code> for <code>STOCK_WIDGET</code> in the <code>CANARY</code> style, otherwise the row&#x27;s token, mix and alpha (for HeaderHovered and HeaderActive, the steps from Header&#x27;s colour through <code>derive_state_steps</code>, as <code><a href="kit-context/kit-stock-colour.html">stock_colour</a></code> says, then the alpha).</p>

#### `kit::set_current` {#function-kit-set-current}

<div class="function-declaration" id="function-kit-set-current-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> set_current(<a href="kit-context/kit-kit-context.html">kit_context</a> *context) <span class="k">noexcept</span>;</code></pre></div>

<p>Makes a context current (<code>nullptr</code>: none).</p>

#### `kit::stock_colours` {#function-kit-stock-colours}

<div class="function-declaration" id="function-kit-stock-colours-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::span&lt;<span class="k">const</span> <a href="kit-context/kit-stock-colour.html">stock_colour</a>&gt; stock_colours() <span class="k">noexcept</span>;</code></pre></div>

<p>Every ImGuiCol entry once, in ImGui&#x27;s order (checked by a <code>static_assert</code> against <code>ImGuiCol_COUNT</code>).</p>

#### `kit::to_string` {#function-kit-to-string}

<div class="function-declaration" id="function-kit-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="kit-context.html#symbol-kit-stock-group">stock_group</a> group) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;primitive&quot;, &quot;hidden&quot;, &quot;<code>stock_widget</code>&quot;; &quot;&quot; outside the enumeration.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
