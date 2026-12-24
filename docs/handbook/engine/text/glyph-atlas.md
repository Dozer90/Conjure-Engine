---
kind: header
---

[Engine](../../engine.md) → [Text](../text.md)

# glyph_atlas.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/text/glyph_atlas.h` |
| C++ guides | [Fonts and import](guides/fonts-and-import.md), [Text](guides/index.md) |

<p>The baked pages of a font family. A view that shares the family&#x27;s payload and keeps it alive; empty for a <code>DYNAMIC</code> family and for the tofu family. Read-only, so any thread may read it.</p>

## Structs

| File | Description |
|---|---|
| [`glyph_atlas_size`](glyph-atlas/glyph-atlas-size.md) | How text of one pixel size draws from a baked family&#x27;s pages. |

## Classes

| File | Description |
|---|---|
| [`glyph_atlas`](glyph-atlas/glyph-atlas.md) | The baked pages of a font family. A view that shares the family&#x27;s payload and keeps it alive; empty for a <code>DYNAMIC</code> family and for the tofu family. Read-only, so any thread may read it. |

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
