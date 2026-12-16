---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# context.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/context.h` |
| C++ guides | [UI](guides/index.md), [Store and values](guides/store-and-values.md) |

<p>A UI context: a surface, the instances shown on it and the names they are registered under. The runtime holds one <code>GAME</code> context; previews and in-world panels are later kinds. A context is owned by the thread that created it (the main thread): a value write or read from any other thread fails with <code>WRONG_THREAD</code> (4.3), so nothing is ever applied inline from a worker.</p>

## Structs

| File | Description |
|---|---|
| [`context_desc`](context/context-desc.md) | The settings a context is created with. |
| [`insets`](context/insets.md) | Safe-area <code><a href="context/insets.html">insets</a></code> in surface pixels, zero on desktop. |
| [`ui_context::registration`](context/ui-context-registration.md) |  |

## Classes

| File | Description |
|---|---|
| [`ui_context`](context/ui-context.md) | A context: its instances, registrations, dirty-instance list and surface. Not copyable or movable: the runtime hands out references to it. |

## Enumerations

### `context_kind` {#symbol-context-kind}

```cpp
enum class context_kind : u8 {
    GAME,       // the game's own UI on the game picture
    PREVIEW,    // an editor preview drawing into its own target
    PANEL       // an in-world panel
};
```

What a context serves.

### `scale_policy` {#symbol-scale-policy}

```cpp
enum class scale_policy : u8 {
    MATCH_MIN,      // the smaller of the two axis ratios, so a HUD fits at any aspect
    MATCH_HEIGHT,   // the vertical ratio
    PHYSICAL        // the operating system's content scale
};
```

How reference units become surface pixels. This build lays out <code>MATCH_MIN</code> only: the runtime refuses a context of another policy with <code>NOT_YET_SUPPORTED</code>, and <code>ui_context::scale()</code> reads <code>MATCH_MIN</code> whatever it holds.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-PLAYER_ANY"></a><code>PLAYER_ANY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u8">u8</a></code> | <code class="signature"><span class="mi">0</span>xFF</code> | The owning player of a context every player&#x27;s input reaches. |

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
