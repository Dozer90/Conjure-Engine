---
kind: header
---

[Editor](../../editor.md) → [User Interface](../user-interface.md)

# theme_library.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/theme_library.h` |
| API ↗ | [The editor](../../../api/editor/index.md), [Themes](../../../api/editor/themes.md) |

<p>The themes the editor offers and the one it shows. The library lists the built-in themes (read-only, always valid) and the user themes of &lt;user config&gt;/themes/*.conjure-theme.json. A user theme that cannot be read, parsed or validated, or that takes the name of a built-in or of another user theme, is listed with its problems and never applied. Names compare without ASCII case.</p>

## Structs

| File | Description |
|---|---|
| [`theme_entry`](theme-library/theme-entry.md) | One theme the library lists. |
| [`theme_library::file_stamp`](theme-library/theme-library-file-stamp.md) | What the folder held when the user themes were last read, to tell a change from a quiet folder. |

## Classes

| File | Description |
|---|---|
| [`theme_library`](theme-library/theme-library.md) |  |

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-THEME_FOLDER_NAME"></a><code>THEME_FOLDER_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"themes"</span></code> | The folder of the user themes inside the user configuration folder. |

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
