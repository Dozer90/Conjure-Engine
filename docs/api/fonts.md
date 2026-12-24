[Create with Conjure](index.md)

# Fonts
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Text in your game's UI is drawn with a font. Every project can use the engine font, Inter, without importing anything.
For a font of your own, you add its font file and a font document that describes it. This page covers both, the two
settings that size the text renderer, and what happens when text has no font.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## The engine font

Conjure comes with one font, Inter, in its regular face. Its font document is at this path:

```text
engine://fonts/inter/inter.font.json
```

It draws the characters of the `LATIN_1` and `GENERAL_PUNCTUATION` glyph sets ([Glyph sets](#glyph-sets)), and its
licence is the SIL Open Font License 1.1.

The engine font is part of Conjure, not of your project:

- It is not listed in the **Assets** panel, which lists only your project's own files, the paths that start with
  `assets://`. Name it by its `engine://` path: in a label's `font` ([UI elements](ui-elements.md)) or in
  `ui.default_font` ([Project settings](project-settings.md)).
- It is read only. To change any of its settings, make a font document of your own.

When an AI agent makes your project's first UI document, it sets `ui.default_font` to the engine font if the setting
was empty ([Authoring UI with an agent](authoring-ui-with-an-agent.md)).

> [!WARNING]
> If you copy Inter's files into your project to base a font on them, leave their `.meta` files behind. A copied
> `.meta` keeps the engine file's UUID, and the Assets panel then shows your copy as **Duplicate UUID**.

## Adding a font of your own

1. Put the font file in your project's `assets` folder, for example `assets/fonts/PixelHero-Regular.ttf`.
2. Put its licence text beside it, for example `assets/fonts/OFL.txt`.
3. Beside them, save a font document, a text file whose name ends in `.font.json`, such as
   `assets/fonts/pixel-hero.font.json`.

```json
{
  "format": "conjure.font",
  "version": 1,
  "name": "Pixel Hero",
  "faces": {
    "regular": "PixelHero-Regular.ttf"
  },
  "licence": {
    "type": "OFL-1.1",
    "file": "OFL.txt",
    "copyright": "Copyright (c) 2026 The Pixel Hero Authors"
  },
  "render": {
    "mode": "DYNAMIC"
  },
  "glyphs": {
    "sets": ["LATIN_1", "GENERAL_PUNCTUATION", "CURRENCY"]
  }
}
```

The editor imports the document as a **Font** and the font file as a **Font file**. A label names the font by the
document's path, `assets://fonts/pixel-hero.font.json`.

## The font document

The document is the font's settings: which file to read, which characters to draw, and its licence. Conjure reads it
strictly:

| Member | What it holds | When you leave it out |
|---|---|---|
| `format` | always `"conjure.font"` | the import fails |
| `version` | always `1` | the import fails |
| `name` | the family's name, which the export's notices show | the family name inside the font file, else the document's file name without `.font.json` |
| `faces.regular` | the font file, as a path relative to the document | the import fails |
| `licence` | the licence: `type`, `file`, `copyright` and `notice` ([The licence](#the-licence)) | the licence is **Not declared** |
| `render.mode` | how glyphs are drawn: `DYNAMIC` | `DYNAMIC` |
| `render.hinting` | `LIGHT` snaps outlines to whole pixels vertically only; `NONE` leaves them as they are | `LIGHT` |
| `render.subpixelBelowPx` | below this size in pixels, each glyph is drawn at four positions within a pixel, so small text spaces evenly; `0` turns it off (up to 4096) | `24` |
| `glyphs.sets` | the glyph sets the font draws, each named once | `LATIN_1` and `GENERAL_PUNCTUATION` |
| `notes` | your own text; Conjure ignores it | |

`render.raster`, `render.sdf` and `atlas` hold the settings of render modes that later versions of Conjure add. They
are checked and kept, but a `DYNAMIC` font does not use them.

What the strict reading refuses:

- a member the document does not define (`FONT_MEMBER_UNKNOWN`), or one written twice (`FONT_MEMBER_DUPLICATE`);
- a member that a later version adds, such as `faces.bold`, `faces.italic` or `glyphs.ranges`
  (`FONT_NOT_YET_SUPPORTED`);
- `render.mode` `RASTER` or `SDF`, which this version does not draw (`FONT_MODE_NOT_SUPPORTED`): use `DYNAMIC`;
- a value of the wrong kind or outside its range (`FONT_VALUE_INVALID`);
- a file path with an empty, `.` or `..` part between its `/` separators, or one that holds `\`, `:` or a control
  character (`FONT_PATH_INVALID`). A path may go down into a folder below the document, never up out of it.

A document with mistakes fails to import, and its **Status** in the Assets panel says **Import failed**. The Console
reports every mistake with the document's file, the line, the member and what is wrong, so you can find it in the
file. Fix the document, save it, and the editor imports it again.

## Font files

A font file is a `.ttf` file. Conjure checks it as it imports it, and the import fails, saying why, when the file:

- is not a font, or is cut short;
- is a font collection;
- has CFF outlines, as most `.otf` files do: Conjure reads TrueType outlines only;
- has no Unicode character map, or draws none of the printable ASCII characters;
- has characters built from other characters (such as "é" from "e" and its accent) in a way that never ends or takes far
  too long to draw. The message speaks of a **composite glyph**. The file is damaged or was made to do harm: get the
  font again from its maker.

The font document runs the same check on the file its `faces.regular` names. The document fails to import with
`FONT_FACE_MISSING` when it cannot read that file, and with `FONT_FACE_INVALID` when the file fails the check.

A font file never ships on its own. It goes into your game inside the font document that names it, so a font file that
no document names takes no room in your export.

## Glyph sets

`glyphs.sets` lists the blocks of characters the font draws:

| Set | Characters |
|---|---|
| `BASIC_LATIN` | U+0020 to U+007E |
| `LATIN_1` | U+0020 to U+007E and U+00A0 to U+00FF |
| `LATIN_EXTENDED_A` | U+0100 to U+017F |
| `GREEK` | U+0370 to U+03FF |
| `CYRILLIC` | U+0400 to U+04FF |
| `GENERAL_PUNCTUATION` | U+2000 to U+206F |
| `CURRENCY` | U+20A0 to U+20CF |
| `CJK_SYMBOLS` | U+3000 to U+303F |
| `HIRAGANA` | U+3040 to U+309F |
| `KATAKANA` | U+30A0 to U+30FF |
| `CJK_UNIFIED` | U+4E00 to U+9FFF |
| `HANGUL` | U+AC00 to U+D7AF |

The font draws only the characters of its sets. A character outside them, or one of them that the font file has no
glyph for, draws as a missing-glyph box. The import does not warn about such characters.

Kerning, the spacing a font file gives particular pairs of letters such as "AV", is kept for the characters below
U+3000. The sets from `CJK_SYMBOLS` on start at U+3000 or above, so they are not kerned.

If the Console warns that a font "is drawn without kerning", its kerning data is too large to read for all these
characters. The font works, but its letters are spaced evenly. Fewer sets can bring the kerning back.

## The licence

The `licence` member says what your game's export lists for the font:

| Member | What it holds |
|---|---|
| `type` | the licence, one of the names below |
| `file` | the licence text, a path like `faces.regular`'s |
| `copyright` | one line, such as `Copyright (c) 2026 The Pixel Hero Authors` |
| `notice` | any text that must travel with the font |

The type decides what the export writes for the font into `CONTENT_NOTICES.txt` ([Exporting](exporting.md)):

| `type` | What the export lists |
|---|---|
| `OFL-1.1`, `Apache-2.0`, `MIT`, `Ubuntu-font-1.0` | the family and its path, the licence's name, the copyright line, the licence file's text and the notice |
| `CC0-1.0` | the family and its path, the licence's name and the notice |
| `COMMERCIAL_EMBED`, `COMMERCIAL_BAKED`, `COMMERCIAL_DESKTOP`, `UNDECLARED` | the family and its path, the licence's name and the notice, only when there is a notice |

When the licence file cannot be read, the font still imports, with a warning, and carries no licence text. A licence
file that is not UTF-8 text fails the import (`FONT_LICENCE_INVALID`).

> [!IMPORTANT]
> Conjure does not read your licence: it lists what the type asks for. Make sure the font's licence lets you ship it
> with your game.

## Text settings

Conjure draws each glyph at the size it is shown, the first time it is needed, and keeps the image in a shared pool of
pages. Two settings in the `ui.text` section of `project.json` size that work:

| Setting | Default | What it does |
|---|---|---|
| `ui.text.dynamic_pool_pages` | `16` | how many pages the pool holds, from 1 to 16383. Each page is 512 by 512 pixels of one byte each, a quarter of a megabyte, shared by every font. |
| `ui.text.rasterise_per_frame` | `256` | how many new glyph images Conjure draws in one frame, at least 1. Past it, a glyph the pool holds at another size is drawn from the nearest size, scaled, until a later frame draws it at its own size. |

Conjure reads both when the project opens, so a change takes effect the next time it opens. The Project settings
panel shows them but does not edit them ([Project settings](project-settings.md#ui)).

When every page is full, the page drawn least recently is cleared for new glyphs. When every page holds a glyph drawn
in this very frame, there is no room: a new glyph draws as a missing-glyph box, and the Console shows one warning,
under the category `text`, with your page count in it:

```text
every one of the glyph pool's 16 pages holds a glyph drawn this frame: glyphs that find no room draw as missing-glyph boxes; raise ui.text.dynamic_pool_pages
```

Raise `ui.text.dynamic_pool_pages` until the boxes go. Each size of a glyph is an image of its own, so text shown at
many sizes, and large text, needs the most room.

## Text with no font

A label that names no `font` uses the font that `ui.default_font` in Project settings names. When that setting is
empty too, the label's text has no font:

- **While you play in the editor**, the text draws as boxes, and the Console shows one error, under the category `ui`:

  ```text
  a label with no font of its own finds no default font, so its text draws as boxes: set ui.default_font in project.json, or give the label a font
  ```

- **When you export**, the export stops with `UI_NO_FONT` and writes no pack. The message names every label without a
  font, by its node's name and its document, or by the node's number when it has no name:

  ```text
  UI_NO_FONT: text with no font in node 'Score' of 'assets://ui/hud.ui.json'; set a font on the node, or name a font document in project.json ui.default_font
  ```

The two fixes are the ones the message gives: give each named label a `font`, or set `ui.default_font` to a font
document, such as the engine font.

A `ui.default_font` that names no asset, or a document that does not load as a font, is an error in the Console when
the game starts, and the text of labels without a font draws as missing-glyph boxes. An export stops on a
`ui.default_font` that names no asset ([Exporting](exporting.md#what-goes-into-the-pack)).

### When the default font ships

An export puts a font into your game only when the game uses it:

- A font that a label names ships because the label's document needs it.
- The `ui.default_font` font ships only when at least one label has no font of its own. A game whose labels all name
  their fonts does not carry the default font, even when it is set.

The Console then says why the default font is in the pack, in a line of the category `engine` such as this one, where
`<size>` is the cooked font's size:

```text
export: 'engine://fonts/inter/inter.font.json' (<size> bytes cooked) is in the pack because node 'Score' of 'assets://ui/hud.ui.json' has no font and project.json ui.default_font names it
```

The exported game's `project.json` keeps `ui.default_font` only when the pack holds that font. Otherwise the setting
is empty there, so the game never asks for a font it does not have.

Every font of this version draws its glyphs as the game runs, which takes the FreeType component: a game that ships a
font ships FreeType too ([Exporting](exporting.md#runtime-components)).

If you build Conjure from source, [Fonts and import](../handbook/engine/text/guides/fonts-and-import.md) in Learn the
Source explains how fonts are read and drawn inside the engine.
<!-- doc-content:body:end -->
