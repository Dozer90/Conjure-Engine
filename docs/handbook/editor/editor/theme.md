---
kind: header
---

[Editor](../../editor.md) → [User Interface](../user-interface.md)

# theme.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/theme.h` |
| API ↗ | [The editor](../../../api/editor/index.md) |

<p><code>A</code> complete <code><a href="theme/theme.html">theme</a></code>: after <code>parse_theme</code> every role holds a value, from the file or from the base.</p>

## Structs

| File | Description |
|---|---|
| [`builtin_theme_file`](theme/builtin-theme-file.md) | One built-in <code><a href="theme/theme.html">theme</a></code> file as it was embedded. |
| [`theme`](theme/theme.md) | <code>A</code> complete <code><a href="theme/theme.html">theme</a></code>: after <code>parse_theme</code> every role holds a value, from the file or from the base. |
| [`theme_chrome`](theme/theme-chrome.md) | The chrome: the areas gradients may fill (3.15: title area, toolbar, status bar, viewport backdrop) and the 2D grid of the scene view. |
| [`theme_colour`](theme/theme-colour.md) | One display-referred sRGB colour with straight alpha, 8 bits per component. |
| [`theme_colour_role`](theme/theme-colour-role.md) | One colour role: its name in the file, its member of <code><a href="theme/theme-colours.html">theme_colours</a></code> and whether a file may leave it out (the five roles of 04b 3.16.2, which take a value derived from the <code><a href="theme/theme.html">theme</a></code>&#x27;s own colours instead of the base&#x27;s). |
| [`theme_colours`](theme/theme-colours.md) | The semantic colour roles (3.15). The editor maps them onto every ImGui colour and onto its own drawing; a <code><a href="theme/theme.html">theme</a></code> cannot restyle one widget. |
| [`theme_derived_roles`](theme/theme-derived-roles.md) | The values <code>derive_theme_roles</code> gives the five optional roles. |
| [`theme_fill`](theme/theme-fill.md) | The fill of a chrome area: a flat colour or a gradient. Gradients interpolate in sRGB between the stops, as CSS does; before the first stop the first colour holds, after the last stop the last. |
| [`theme_fonts`](theme/theme-fonts.md) | Font families by name (the <code>UI</code> resolves them with <code>resolve_theme_fonts</code>) and the <code>UI</code> font size. |
| [`theme_gradient_stop`](theme/theme-gradient-stop.md) | One stop of a gradient: a colour at a position from 0 (start) to 1 (end). |
| [`theme_metrics`](theme/theme-metrics.md) | The shape of the widgets: corner rounding and spacing. |
| [`theme_parse_result`](theme/theme-parse-result.md) | What <code>parse_theme</code> read: the complete <code><a href="theme/theme.html">theme</a></code> (every member the document lacks or spells wrongly holds the base&#x27;s value; the name is the document&#x27;s own, &quot;&quot; when it has none) and every <code>DOCUMENT</code> problem found. The <code><a href="theme/theme.html">theme</a></code> is usable only when there is none; even then it may break a rule of <code>validate_theme</code>. |
| [`theme_problem`](theme/theme-problem.md) | One thing wrong with a <code><a href="theme/theme.html">theme</a></code>, with the path of the member it concerns (&quot;<code>colours.text</code>&quot;, &quot;<code>chrome.status.linear.stops</code>[2]&quot;; &quot;&quot; for the document as a whole). |

## Enumerations

### `theme_density` {#symbol-theme-density}

```cpp
enum class theme_density : u8 {
    COMPACT = 0,
    COMFORTABLE,
    SPACIOUS
};
```

How much room the widgets get (<code>metrics.density</code>: &quot;compact&quot;, &quot;comfortable&quot;, &quot;spacious&quot;).

### `theme_fill_kind` {#symbol-theme-fill-kind}

```cpp
enum class theme_fill_kind : u8 {
    FLAT = 0,       // one colour
    LINEAR,         // a linear gradient, 2 to 4 stops
    RADIAL          // a radial gradient, 2 to 3 stops
};
```

How a chrome area is filled.

### `theme_rule` {#symbol-theme-rule}

```cpp
enum class theme_rule : u8 {
    DOCUMENT = 0,   // not a theme document: JSON, member names and types, colour spellings, schema_version, base
    NAME,           // the name is empty, too long, not UTF-8, has control characters or surrounding spaces
    FONTS,          // an empty family, a size outside MIN_FONT_SIZE to MAX_FONT_SIZE
    METRICS,        // rounding outside 0 to MAX_ROUNDING
    GRADIENT,       // stop count, stop positions (0 to 1, ascending), a radial centre outside the area
    ALPHA,          // a role a rule reads is not opaque
    CONTRAST,       // a WCAG contrast ratio below the minimum
    DISTINCTION     // accent, play and persist too close in CIEDE2000 or in lightness
};
```

The rule a problem breaks.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-DARK_THEME_BASE"></a><code>DARK_THEME_BASE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"dark"</span></code> | The base every <code><a href="theme/theme.html">theme</a></code> falls back to unless it names a built-in <code><a href="theme/theme.html">theme</a></code>: Midnight&#x27;s values. |
| <a id="variable-DEFAULT_MONO_FONT"></a><code>DEFAULT_MONO_FONT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"Fira Code"</span></code> |  |
| <a id="variable-DEFAULT_UI_FONT"></a><code>DEFAULT_UI_FONT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"Inter"</span></code> | The fonts the built-in themes name and the editor ships next to its executable (3.15): the <code>UI</code> font and the font of numbers, logs, paths and code. JetBrains Mono ships too, as a family a <code><a href="theme/theme.html">theme</a></code> may choose. |
| <a id="variable-MAX_FONT_SIZE"></a><code>MAX_FONT_SIZE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">32.0</span>f</code> |  |
| <a id="variable-MAX_LINEAR_STOPS"></a><code>MAX_LINEAR_STOPS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">4</span></code> |  |
| <a id="variable-MAX_RADIAL_STOPS"></a><code>MAX_RADIAL_STOPS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">3</span></code> |  |
| <a id="variable-MAX_ROUNDING"></a><code>MAX_ROUNDING</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">12.0</span>f</code> |  |
| <a id="variable-MAX_THEME_NAME_LENGTH"></a><code>MAX_THEME_NAME_LENGTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">64</span></code> | The longest <code><a href="theme/theme.html">theme</a></code> name, in bytes of UTF-8. |
| <a id="variable-MIN_FAINT_CONTRAST"></a><code>MIN_FAINT_CONTRAST</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">3.0</span></code> |  |
| <a id="variable-MIN_FONT_SIZE"></a><code>MIN_FONT_SIZE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">8.0</span>f</code> | The ranges of <code>fonts.size</code> (pixels at 100 % <code>UI</code> scale) and <code>metrics.rounding</code> (pixels). |
| <a id="variable-MIN_GRADIENT_STOPS"></a><code>MIN_GRADIENT_STOPS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">2</span></code> | How many stops a gradient takes (3.15): linear 2 to 4, radial 2 to 3. |
| <a id="variable-MIN_STATE_COLOUR_DIFFERENCE"></a><code>MIN_STATE_COLOUR_DIFFERENCE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">20.0</span></code> | How far accent, play and persist must lie apart: CIEDE2000 and CIELAB lightness (<code>L</code>*). |
| <a id="variable-MIN_STATE_LIGHTNESS_DIFFERENCE"></a><code>MIN_STATE_LIGHTNESS_DIFFERENCE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">8.0</span></code> |  |
| <a id="variable-MIN_TEXT_CONTRAST"></a><code>MIN_TEXT_CONTRAST</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">4.5</span></code> | The WCAG contrast ratios the rules ask for: body text (text, strong, muted, <code>accentText</code>, <code>playText</code> and the status text) and the faint text of hints. |
| <a id="variable-OVERLAY_OPACITY"></a><code>OVERLAY_OPACITY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.85</span>f</code> |  |
| <a id="variable-PREFAB_LINE_MIX"></a><code>PREFAB_LINE_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.30</span>f</code> |  |
| <a id="variable-PREFAB_SOFT_MIX"></a><code>PREFAB_SOFT_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.10</span>f</code> | How the five optional roles are derived when a <code><a href="theme/theme.html">theme</a></code> file leaves them out, fitted to the mockup&#x27;s palettes: <code>prefabSoft</code> is panel mixed this far towards prefab, <code>prefabLine</code> further, overlay is sunken at this opacity and <code>statusDim</code> the status text mixed this far towards the mean of the status fill&#x27;s colours. frame is muted. |
| <a id="variable-READABLE_MIX_STEPS"></a><code>READABLE_MIX_STEPS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">20</span></code> | How many steps <code>readable_mix</code> tries between the amount asked for and none. |
| <a id="variable-STATUS_DIM_MIX"></a><code>STATUS_DIM_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.16</span>f</code> |  |
| <a id="variable-THEME_FILE_EXTENSION"></a><code>THEME_FILE_EXTENSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">".conjure-theme.json"</span></code> | The extension of a <code><a href="theme/theme.html">theme</a></code> file: &quot;&lt;name&gt;.conjure-<code><a href="theme/theme.html">theme</a>.json</code>&quot;. |
| <a id="variable-THEME_SCHEMA_VERSION"></a><code>THEME_SCHEMA_VERSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1</span></code> | The <code>schema_version</code> this editor writes and reads. |

## Functions

### Public

#### `builtin_theme_files` {#function-builtin-theme-files}

<div class="function-declaration" id="function-builtin-theme-files-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::span&lt;<span class="k">const</span> <a href="theme/builtin-theme-file.html">builtin_theme_file</a>&gt; builtin_theme_files() <span class="k">noexcept</span>;</code></pre></div>

<p>The built-in <code><a href="theme/theme.html">theme</a></code> files in the order of <code><a href="#function-builtin-themes-1">builtin_themes</a>()</code>, as the build embedded them from engine/src/editor/core/themes (the one copy of their values).</p>

#### `builtin_themes` {#function-builtin-themes}

<div class="function-declaration" id="function-builtin-themes-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::span&lt;<span class="k">const</span> <a href="theme/theme.html">theme</a>&gt; builtin_themes();</code></pre></div>

<p>The built-in themes in their fixed order: Midnight (the default and the &quot;dark&quot; base), Autumn, Deep Ocean, Aurora, Synthwave, High contrast. Embedded into the editor at build time from their <code><a href="theme/theme.html">theme</a></code> files, parsed once on the first call (thread-safe) and complete; every one passes <code>validate_theme</code>.</p>

#### `derive_theme_roles` {#function-derive-theme-roles}

<div class="function-declaration" id="function-derive-theme-roles-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="theme/theme-derived-roles.html">theme_derived_roles</a> derive_theme_roles(
    <span class="k">const</span> <a href="theme/theme.html">theme</a> &amp;value) <span class="k">noexcept</span>;</code></pre></div>

<p>The five optional roles derived from a <code><a href="theme/theme.html">theme</a></code>&#x27;s own colours (the mixes above). <code>A</code> derived value that would break its rule is pulled back towards its starting colour, as <code>readable_mix</code> does, until it passes: strong on <code>prefabSoft</code> reaches <code>MIN_TEXT_CONTRAST</code>, <code>statusDim</code> reaches <code>MIN_FAINT_CONTRAST</code> on every colour of the status fill. The mean of a gradient&#x27;s stops is their unweighted sRGB mean.</p>

#### `find_builtin_theme` {#function-find-builtin-theme}

<div class="function-declaration" id="function-find-builtin-theme-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">const</span> <a href="theme/theme.html">theme</a> *find_builtin_theme(
    std::string_view name);</code></pre></div>

<p>The built-in <code><a href="theme/theme.html">theme</a></code> of that name, compared without ASCII case; <code>nullptr</code> when there is none.</p>

#### `mix_theme_colours` {#function-mix-theme-colours}

<div class="function-declaration" id="function-mix-theme-colours-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="theme/theme-colour.html">theme_colour</a> mix_theme_colours(
    <span class="k">const</span> <a href="theme/theme-colour.html">theme_colour</a> &amp;from,
    <span class="k">const</span> <a href="theme/theme-colour.html">theme_colour</a> &amp;to,
    <a href="../../engine/core/types.html#symbol-f32">f32</a> amount) <span class="k">noexcept</span>;</code></pre></div>

<p><code>from</code> moved towards <code>to</code> by <code>amount</code> (clamped to 0 to 1; not finite counts as 0), each component interpolated in sRGB and rounded, alpha included.</p>

#### `parse_theme` {#function-parse-theme}

<div class="function-declaration" id="function-parse-theme-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="theme/theme-parse-result.html">theme_parse_result</a> parse_theme(
    std::string_view text);</code></pre></div>

<p>Reads a <code><a href="theme/theme.html">theme</a></code> file&#x27;s text (a UTF-8 <code><a href="../../engine/core/types.html#symbol-byte">byte</a></code> order mark is skipped). Reports every problem, each by the path of its member, rather than stopping at the first: text that is not JSON, a root that is not an object, an unknown member, a member of the wrong type, a colour that is not &quot;#rrggbb&quot; / &quot;#rrggbbaa&quot;, a fill that is not one of the forms of the header comment, a <code>schema_version</code> other than <code>THEME_SCHEMA_VERSION</code>, a missing name, an unknown base or density. Missing members take the base <code><a href="theme/theme.html">theme</a></code>&#x27;s values.</p>

<div class="function-declaration" id="function-parse-theme-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="theme/theme-parse-result.html">theme_parse_result</a> parse_theme(
    <span class="k">const</span> <a href="../../engine/core/json/value/json-value.html">core::json::value</a> &amp;root);</code></pre></div>

<p><code>parse_theme</code> over a document already parsed (a protocol argument).</p>

#### `parse_theme_colour` {#function-parse-theme-colour}

<div class="function-declaration" id="function-parse-theme-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="theme/theme-colour.html">theme_colour</a>&gt; parse_theme_colour(
    std::string_view text) <span class="k">noexcept</span>;</code></pre></div>

<p>Reads &quot;#rrggbb&quot; (opaque) or &quot;#rrggbbaa&quot;, hex digits in either case; nullopt for anything else (no shorthand, no whitespace, no prefix but &#x27;#&#x27;).</p>

#### `parse_theme_density` {#function-parse-theme-density}

<div class="function-declaration" id="function-parse-theme-density-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="theme.html#symbol-theme-density">theme_density</a>&gt; parse_theme_density(
    std::string_view text) <span class="k">noexcept</span>;</code></pre></div>

<p>Parses a density spelling (exact, lower case); nullopt for anything else.</p>

#### `readable_mix` {#function-readable-mix}

<div class="function-declaration" id="function-readable-mix-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="theme/theme-colour.html">theme_colour</a> readable_mix(
    <span class="k">const</span> <a href="theme/theme-colour.html">theme_colour</a> &amp;from,
    <span class="k">const</span> <a href="theme/theme-colour.html">theme_colour</a> &amp;to,
    <a href="../../engine/core/types.html#symbol-f32">f32</a> amount,
    <span class="k">const</span> <a href="theme/theme-colour.html">theme_colour</a> &amp;text,
    <a href="../../engine/core/types.html#symbol-f64">f64</a> minimumContrast = MIN_TEXT_CONTRAST) <span class="k">noexcept</span>;</code></pre></div>

<p><code>from</code> moved towards <code>to</code> by <code>amount</code> when <code>text</code> keeps <code>minimumContrast</code> (<code>MIN_TEXT_CONTRAST</code> unless given) on the result; otherwise by the largest of the amounts amount * k / <code>READABLE_MIX_STEPS</code> (k from <code>READABLE_MIX_STEPS</code> - 1 down to 0) at which it does, and when none does, by the one of them that gives <code>text</code> the most contrast. Alpha is not read. With <code>text</code> equal to <code>to</code> it dims a colour towards a background as far as it stays readable on it at <code>minimumContrast</code>. (The kit&#x27;s disabled text is derived differently, holding faint&#x27;s contrast class on several surfaces at once: <code>kit::make_token_set</code>, <code>DISABLED_TEXT_MIX</code>.)</p>

#### `resolve_theme_fonts` {#function-resolve-theme-fonts}

<div class="function-declaration" id="function-resolve-theme-fonts-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="theme/theme-fonts.html">theme_fonts</a> resolve_theme_fonts(
    <span class="k">const</span> <a href="theme/theme.html">theme</a> &amp;value,
    std::span&lt;<span class="k">const</span> std::string_view&gt; available);</code></pre></div>

<p>The fonts the <code>UI</code> loads for a <code><a href="theme/theme.html">theme</a></code>, given the families it can load (<code>available</code>): each family the <code><a href="theme/theme.html">theme</a></code> names when <code>available</code> holds it (compared without ASCII case; the result uses the spelling of <code>available</code>), otherwise the default family (<code>DEFAULT_UI_FONT</code>, <code>DEFAULT_MONO_FONT</code>) when available holds it, otherwise the first available family, otherwise &quot;&quot; (the <code>UI</code>&#x27;s own built-in font). <code>A</code> call that replaces any family logs one <code>WARN</code> naming every replacement; the size is kept.</p>

#### `serialise_theme` {#function-serialise-theme}

<div class="function-declaration" id="function-serialise-theme-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string serialise_theme(
    <span class="k">const</span> <a href="theme/theme.html">theme</a> &amp;value);</code></pre></div>

<p>The text of a <code><a href="theme/theme.html">theme</a></code> file holding this <code><a href="theme/theme.html">theme</a></code> (pretty JSON, UTF-8, ending in a line break). <code>A</code> fill is written with the members of its kind only (flat: colour; linear: angle and stops; radial: centre and stops), so <code><a href="#function-parse-theme-1">parse_theme</a>(<a href="#function-serialise-theme-1">serialise_theme</a>(t))</code>.value == t holds for every <code><a href="theme/theme.html">theme</a></code> <code>parse_theme</code> can produce: its numbers are finite, its base is &quot;dark&quot; or the name of a built-in, and each fill&#x27;s members of the other kinds hold their defaults. Otherwise those members come back as their defaults and an unknown base as &quot;dark&quot;.</p>

#### `theme_colour_difference` {#function-theme-colour-difference}

<div class="function-declaration" id="function-theme-colour-difference-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../engine/core/types.html#symbol-f64">f64</a> theme_colour_difference(
    <span class="k">const</span> <a href="theme/theme-colour.html">theme_colour</a> &amp;first,
    <span class="k">const</span> <a href="theme/theme-colour.html">theme_colour</a> &amp;second) <span class="k">noexcept</span>;</code></pre></div>

<p>The CIEDE2000 difference of two colours (CIELAB relative to the white, kL = kC = kH = 1), the measure of the <code>DISTINCTION</code> rule: 0 for equal colours, symmetric, about 1 where a difference starts to be seen side by side and 2 where it is seen at a glance. Alpha is not read.</p>

#### `theme_colour_roles` {#function-theme-colour-roles}

<div class="function-declaration" id="function-theme-colour-roles-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::span&lt;<span class="k">const</span> <a href="theme/theme-colour-role.html">theme_colour_role</a>&gt; theme_colour_roles() <span class="k">noexcept</span>;</code></pre></div>

<p>Every colour role in the order of <code><a href="theme/theme-colours.html">theme_colours</a></code> (and of a written file).</p>

#### `theme_contrast_ratio` {#function-theme-contrast-ratio}

<div class="function-declaration" id="function-theme-contrast-ratio-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../engine/core/types.html#symbol-f64">f64</a> theme_contrast_ratio(
    <span class="k">const</span> <a href="theme/theme-colour.html">theme_colour</a> &amp;first,
    <span class="k">const</span> <a href="theme/theme-colour.html">theme_colour</a> &amp;second) <span class="k">noexcept</span>;</code></pre></div>

<p>The WCAG 2 contrast ratio of two colours, 1 (equal luminance) to 21 (black on white); alpha is not read.</p>

#### `theme_file_name` {#function-theme-file-name}

<div class="function-declaration" id="function-theme-file-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string theme_file_name(
    std::string_view themeName);</code></pre></div>

<p>The portable file name of a <code><a href="theme/theme.html">theme</a></code>: the name in lower-case ASCII letters and digits with every other run of characters turned into one &#x27;-&#x27;, cut to 48 characters, plus <code>THEME_FILE_EXTENSION</code> (&quot;Deep Ocean&quot; -&gt; &quot;deep-<code>ocean.conjure</code>-<code><a href="theme/theme.html">theme</a>.json</code>&quot;). <code>A</code> name with no ASCII letter or digit gives &quot;<code><a href="theme/theme.html">theme</a></code>&quot;, and a stem that is a Windows device name (&quot;con&quot;) gets &quot;-<code><a href="theme/theme.html">theme</a></code>&quot; appended. Different names can give the same file name; the <code><a href="theme/theme.html">theme</a></code> library numbers the second one.</p>

#### `theme_to_json` {#function-theme-to-json}

<div class="function-declaration" id="function-theme-to-json-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../engine/core/json/document/json-document.html">core::json::document</a> theme_to_json(
    <span class="k">const</span> <a href="theme/theme.html">theme</a> &amp;value);</code></pre></div>

<p>The <code><a href="theme/theme.html">theme</a></code> as a JSON document of the file format, every member written (a written file never depends on its base): colours in role order, numbers that are whole as integers, a number that is not finite as <code>null</code> (which <code>parse_theme</code> refuses, as <code>validate_theme</code> refuses the number).</p>

#### `to_string` {#function-to-string}

<div class="function-declaration" id="function-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string to_string(
    <span class="k">const</span> <a href="theme/theme-colour.html">theme_colour</a> &amp;colour);</code></pre></div>

<p>The lower-case spelling of a colour: &quot;#rrggbb&quot; when it is opaque, &quot;#rrggbbaa&quot; otherwise.</p>

<div class="function-declaration" id="function-to-string-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="theme.html#symbol-theme-density">theme_density</a> density) <span class="k">noexcept</span>;</code></pre></div>

<p>The file spelling of a density (&quot;comfortable&quot;).</p>

<div class="function-declaration" id="function-to-string-3"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="theme.html#symbol-theme-rule">theme_rule</a> rule) <span class="k">noexcept</span>;</code></pre></div>

<p>The name of a rule (&quot;contrast&quot;).</p>

<div class="function-declaration" id="function-to-string-4"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string to_string(
    <span class="k">const</span> <a href="theme/theme-problem.html">theme_problem</a> &amp;problem);</code></pre></div>

<p>&quot;path: message&quot;, or the message alone for the document.</p>

#### `validate_theme` {#function-validate-theme}

<div class="function-declaration" id="function-validate-theme-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::vector&lt;<a href="theme/theme-problem.html">theme_problem</a>&gt; validate_theme(
    <span class="k">const</span> <a href="theme/theme.html">theme</a> &amp;value);</code></pre></div>

<p>Checks the rules of 3.15 and returns every violation (empty: the <code><a href="theme/theme.html">theme</a></code> may be applied): the name, fonts, metrics and gradients (2 to 4 linear stops, 2 to 3 radial, positions from 0 to 1 in ascending order, equal neighbours allowed, a radial centre inside the area); every role a contrast or difference rule reads is opaque; text, strong and muted reach <code>MIN_TEXT_CONTRAST</code> on panel, head and sunken, faint <code>MIN_FAINT_CONTRAST</code>; <code>accentText</code> on <code>accentSoft</code>, <code>playText</code> on <code>playSoft</code>, strong on <code>prefabSoft</code> and the status text on every colour of the status fill reach <code>MIN_TEXT_CONTRAST</code>, <code>statusDim</code> <code>MIN_FAINT_CONTRAST</code> on every colour of the status fill (overlay, <code>prefabLine</code> and frame have no rule and may be translucent); accent, play and persist differ pairwise by at least <code>MIN_STATE_COLOUR_DIFFERENCE</code> in CIEDE2000 and <code>MIN_STATE_LIGHTNESS_DIFFERENCE</code> in <code>L</code>*, so meaning never rests on hue alone. Contrast is the WCAG 2 ratio of relative luminances; CIELAB uses the white.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
