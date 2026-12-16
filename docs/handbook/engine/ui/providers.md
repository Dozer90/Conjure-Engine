---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# providers.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/providers.h` |
| C++ guides | [UI](guides/index.md), [Running the game UI](guides/running-game-ui.md) |

<p>The interfaces through which the game UI reads what other modules own: <code>conjure_ui</code> never links the renderer or reads project settings, so the engine installs a provider and layout and paint ask it. <code>ui_subsystem</code> implements <code><a href="providers/image-metrics-provider.html">image_metrics_provider</a></code> from the renderer&#x27;s texture assets and <code><a href="providers/font-provider.html">font_provider</a></code> from the loaded font families and <code>ui.default_font</code>; a headless test built with <code>CONJURE_WITH_RENDERER</code>=<code>OFF</code> installs fakes. add the anchor resolver (13.6) and the time-zone provider (12.9) here.</p>

## Structs

| File | Description |
|---|---|
| [`image_metrics`](providers/image-metrics.md) | What layout needs of an image: its size in pixels and its colour space. 9-slice insets are authored on the image node, never read from the texture (11.2). |

## Classes

| File | Description |
|---|---|
| [`font_provider`](providers/font-provider.md) | Resolves the font family a label draws with. Called on the main thread during step 4; the provider must outlive its installation. |
| [`image_metrics_provider`](providers/image-metrics-provider.md) | Answers image sizes for layout. Called on the main thread during step 4; the provider must outlive its installation. |

## Enumerations

### `image_colour_space` {#symbol-image-colour-space}

```cpp
enum class image_colour_space : u8 {
    SRGB,
    LINEAR
};
```

How an image&#x27;s texels are sampled: an sRGB texture decodes to linear when sampled.

## Forward Declarations

### `font_family` {#symbol-font-family}

```cpp
class font_family;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
