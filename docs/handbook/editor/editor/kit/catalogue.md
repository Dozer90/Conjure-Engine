---
kind: header
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md)

# catalogue.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/catalogue.h` |
| API ↗ | [The editor](../../../../api/editor/index.md) |

<p>The widget catalogue (&quot;authoring readiness&quot;): one description per kit widget, as data. <code>A</code> description names the widget (its <code>C</code>++ function or class), its version, the kind the frame record holds for it and the kinds of the parts it records, its props with their kind, default, enumeration values and the bindable and two-way flags, the events it reports, the children it holds, a summary and an example. The authoring concepts of (a palette, property editors, a document validator, a generated schema) and the Widget gallery are drawn from it.</p>

## Structs

| File | Description |
|---|---|
| [`kit::event_desc`](catalogue/kit-event-desc.md) | Something a widget reports in the frame it happens. |
| [`kit::item_desc`](catalogue/kit-item-desc.md) | <code>A</code> type of child item a widget holds (a tree&#x27;s rows, a status strip&#x27;s segments). |
| [`kit::prop_desc`](catalogue/kit-prop-desc.md) | One prop of a widget or of a child item. |
| [`kit::widget_desc`](catalogue/kit-widget-desc.md) | One kit widget. |

## Enumerations

### `kit::children_kind` {#symbol-kit-children-kind}

```cpp
enum class children_kind : u8 {
    NONE = 0,           // nothing
    WIDGETS,            // any kit widgets, submitted while it is open
    ITEMS               // child items of the types its 'items' describe
};
```

What a widget holds.

### `kit::prop_flags` {#symbol-kit-prop-flags}

```cpp
enum class prop_flags : u8 {
    NONE = 0,
    BINDABLE = 1 << 0,  // may follow a data source (a value, a state, a text); otherwise a design choice
    TWO_WAY = 1 << 1,   // the widget writes it back (an edit, a press that turns it over, a choice)
    NULLABLE = 1 << 2,  // may hold nothing ("none")
    ARGUMENT = 1 << 3,  // an argument of the widget's function, not a member of its props struct
    REQUIRED = 1 << 4   // an argument without a default, which a document must give (its default is "")
};
```

How a prop takes part in a document.

### `kit::prop_kind` {#symbol-kit-prop-kind}

```cpp
enum class prop_kind : u8 {
    STRING = 0,         // a text shown or edited (TEXT is a Windows macro)
    ICON,               // an icon name of the kit's registry (icons.h)
    BOOL,
    INTEGER,
    NUMBER,
    ENUM,               // one of 'values'
    FLAGS,              // a set of 'values'
    TONE,               // a tone (tokens.h)
    COLOUR_TOKEN,       // a colour token (tokens.h)
    METRIC,             // a metric token (tokens.h)
    TYPE_ROLE,          // a type role (tokens.h)
    COLOUR,             // a colour value
    VECTOR,             // two numbers
    RECT,               // a rectangle in pixels
    LIST,               // a list of values or of child items
    RECORD              // a record of its own (row_marks, an anchor, a part's props)
};
```

What a prop holds.

## Macros

### `kit::CONJURE_ENUM_FLAGS` {#symbol-kit-conjure-enum-flags}

```cpp
CONJURE_ENUM_FLAGS(prop_flags)
```

## Functions

### Public

#### `kit::find_prop` {#function-kit-find-prop}

<div class="function-declaration" id="function-kit-find-prop-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">const</span> <a href="catalogue/kit-prop-desc.html">prop_desc</a> *find_prop(<span class="k">const</span> <a href="catalogue/kit-widget-desc.html">widget_desc</a> &amp;widget, std::string_view name) <span class="k">noexcept</span>;</code></pre></div>

<p><code>A</code> widget&#x27;s prop by name; <code>nullptr</code> when it has none of that name.</p>

#### `kit::find_widget_desc` {#function-kit-find-widget-desc}

<div class="function-declaration" id="function-kit-find-widget-desc-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">const</span> <a href="catalogue/kit-widget-desc.html">widget_desc</a> *find_widget_desc(std::string_view name) <span class="k">noexcept</span>;</code></pre></div>

<p>The description of a widget by name; <code>nullptr</code> when the catalogue has none.</p>

#### `kit::to_string` {#function-kit-to-string}

<div class="function-declaration" id="function-kit-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="catalogue.html#symbol-kit-prop-kind">prop_kind</a> kind) <span class="k">noexcept</span>;</code></pre></div>

<p>The kind&#x27;s name in lower snake case (&quot;<code><a href="tokens.html#symbol-kit-colour-token">colour_token</a></code>&quot;); &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="catalogue.html#symbol-kit-children-kind">children_kind</a> kind) <span class="k">noexcept</span>;</code></pre></div>

<p>The kind&#x27;s name in lower snake case (&quot;widgets&quot;); &quot;&quot; outside the enumeration.</p>

#### `kit::widget_catalogue` {#function-kit-widget-catalogue}

<div class="function-declaration" id="function-kit-widget-catalogue-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::span&lt;<span class="k">const</span> <a href="catalogue/kit-widget-desc.html">widget_desc</a>&gt; widget_catalogue() <span class="k">noexcept</span>;</code></pre></div>

<p>Every widget&#x27;s description, in the order of the headers (controls, fields, the colour picker, popups, views, containers). The names are unique.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
