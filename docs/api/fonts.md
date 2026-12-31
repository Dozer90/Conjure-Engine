[Create with Conjure](index.md)

# Fonts
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Text in your game's UI is drawn with a font. Every project can use the engine font, Inter, without importing anything.
For a font of your own, you add its font file and a font document that describes it. This page covers both, the ways a
font can be drawn, fallback fonts, licences, and what to do when text shows as boxes.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## The engine font

Conjure comes with one font, Inter. Its font document is at this path:

```text
engine://fonts/inter/inter.font.json
```

It draws every character Inter has, among them Latin, Greek and Cyrillic letters and the euro sign, but no Chinese,
Japanese or Korean ones. Its licence is the SIL Open Font License 1.1.

The engine font is part of Conjure, not of your project:

- It is not listed in the **Assets** panel, which lists only your project's own files, the paths that start with
  `assets://`. Name it by its `engine://` path: in a label's `font` ([UI elements](ui-elements.md)) or in
  `ui.default_font` ([Project Settings](project-settings.md)).
- It is read only. To change any of its settings, make a font document of your own.

When an AI agent makes your project's first UI document, it sets `ui.default_font` to the engine font if the setting
was empty ([Authoring UI with an agent](authoring-ui-with-an-agent.md)).

> [!WARNING]
> If you copy Inter's files into your project to base a font on them, leave their `.meta` files behind. A copied
> `.meta` keeps the engine file's UUID, and the Assets panel then shows your copy as **Duplicate UUID**.

## Adding a font of your own

1. Put the font file, a `.ttf` or an `.otf`, in your project's `assets` folder, for example
   `assets/fonts/PixelHero-Regular.ttf`.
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
  "fallback": ["engine://fonts/inter/inter.font.json"]
}
```

The editor imports the document as a **Font** and the font file as a **Font file**. A label names the font by the
document's path, `assets://fonts/pixel-hero.font.json`. A character Pixel Hero lacks is drawn with Inter, its
[fallback](#fallback-fonts).

## Choosing how a font is drawn

`render.mode` says how the font's characters become pictures:

| Mode | Good for | What to know |
|---|---|---|
| `DYNAMIC`, the default | body text, numbers, chat, player names | Sharp at every size, except that a character of more than 510 pixels is enlarged and a little soft. Every character of the font file works. The game draws characters as it runs, so it ships the font file's contents and FreeType, the library that draws them. |
| `SDF` | titles that grow and shrink, large text | One picture of each character serves all sizes. Small text looks softer, and sharp corners get a little round. |
| `RASTER` | pixel fonts, games with a fixed resolution | Sharp at the sizes you list, softer between them. |

If you are not sure, keep `DYNAMIC`.

`SDF` and `RASTER` fonts are **baked**: the import draws their characters once and stores them in pages. The game then
ships neither the font file nor FreeType for them, which some licences ask for. In return, they draw only the characters
you list ([Which characters a font draws](#which-characters-a-font-draws)).

**An SDF font** needs only `"render": { "mode": "SDF" }`. If the edges of very large text look rough or round, raise
`render.sdf.bakeEmPx`.

**A RASTER font** needs its sizes. List the `size` of every label that uses the font:

```json
"render": {
  "mode": "RASTER",
  "raster": { "sizes": [16, 32], "scales": [0.667, 0.833, 1, 1.333, 2] }
}
```

The interface grows and shrinks with the window ([Sizes on any screen](ui-elements.md#sizes-on-any-screen)), so each size
is baked at each scale. A window's scale is its height divided by 1080, or its width divided by 1920 when that is
smaller: a window of 1600 by 900 has the scale 0.833. The scales above are the ones you get when you leave `scales` out.
They fit windows 1280 by 720, 1600 by 900 (a new project's), 1920 by 1080, 2560 by 1440 and 3840 by 2160.

**A pixel font** has one size it was drawn for. Bake only that one, at the scale 1, without smoothing:

```json
"raster": { "sizes": [16], "scales": [1], "antialias": false }
```

Each pixel is then fully on or off, and the text is sharp at that size and at two, three or more times it, so use label
sizes such as 16, 32 and 48. More sizes or scales do not help, because only whole multiples of the *largest* baked size
stay sharp: baked at 16 and 32, text of 48 is soft. The window counts too. Such text is sharp in windows 1080 and 2160
pixels high and softer in others, such as 720, 900 and 1440. A new project's window is 1600 by 900, so give a game with
a pixel font one of 1920 by 1080 ([Project Settings](project-settings.md#window)).

Without `sizes`, the font is baked for text of 16 pixels only. The import does not mention it. Text at a size that was
not baked is scaled from the next larger one, or from the largest when there is none, and looks soft. While you work,
the Console says so, once for each baked size it had to scale. A pixel font at a whole multiple is sharp, so it gives no
warning:

```text
RASTER_SCALE_MISS: font Pixel Hero (regular) has no glyphs baked for 24 px, so that text is scaled from its 26.75 px ones and looks soft; add the size to 'render.raster.sizes' or the scale to 'render.raster.scales' of the font document
```

> [!NOTE]
> With **Free Aspect** or a ratio, resizing the **Game** panel can change the text size and trigger a
> `RASTER_SCALE_MISS` warning. Choose a pixel size or device to keep the game's resolution fixed. The panel
> may still scale the picture to fit. Judge sharpness in the exported game before adding sizes to the font.

A few characters of a font may not be possible to bake, such as one drawn more than sixteen times as large as the text
size. The import warns, names the first of them, and a [fallback font](#fallback-fonts) draws them. A `DYNAMIC` font
shows such a character as a box.

A font whose characters do not fit its pages fails to import with `FONT_BAKE_FAILED`, and the message says what to
change: fewer glyph sets, sizes or scales, a smaller `bakeEmPx`, or `DYNAMIC`. Chinese, Japanese and Korean fonts have so
many characters that `DYNAMIC` is nearly always the right mode for them.

## The font document

The document is the font's settings: which files to read, how to draw them, and the licence. Only `format`, `version`
and `faces.regular` are required:

| Member | What it holds | When you leave it out |
|---|---|---|
| `format` | always `"conjure.font"` | the import fails |
| `version` | always `1` | the import fails |
| `name` | the family's name, which the export's notices show | the family name inside the font file, else the document's file name without `.font.json` |
| `faces.regular` | the font file, as a path relative to the document | the import fails |
| `faces.bold`, `faces.italic`, `faces.boldItalic` | the font files of the other styles. Labels draw the regular face in this version, so these only make your game larger for now | that style draws with the regular face |
| `licence` | the licence ([The licence](#the-licence)) | the licence is **Not declared**, and the font cannot ship |
| `render.mode` | `DYNAMIC`, `RASTER` or `SDF` ([Choosing how a font is drawn](#choosing-how-a-font-is-drawn)) | `DYNAMIC` |
| `render.hinting` | `LIGHT` snaps outlines to whole pixels vertically only; `NONE` leaves them as they are. An `SDF` font takes only `NONE` | `LIGHT`, or `NONE` for `SDF` |
| `render.subpixelBelowPx` | below this size in pixels, each character is drawn at four positions within a pixel, so small text spaces evenly; `0` turns it off (up to 4096) | `24` |
| `render.raster.sizes` | `RASTER`: up to 256 text sizes to bake | 16 pixels |
| `render.raster.scales` | `RASTER`: up to 256 scales to bake each size at | `[0.667, 0.833, 1, 1.333, 2]` |
| `render.raster.antialias` | `RASTER`: `false` for hard edges without grey pixels, also at whole multiples of the largest baked size | `true` |
| `render.sdf.bakeEmPx` | `SDF`: the size in pixels the characters are baked at, up to 4096. Larger keeps more detail and takes more room | `48` |
| `render.sdf.spreadPx` | `SDF`: how many baked pixels the picture reaches past the edge of a character, 2 to 32 | `6` |
| `glyphs.sets`, `glyphs.ranges` | the characters you expect to draw ([Which characters a font draws](#which-characters-a-font-draws)) | `LATIN_1` and `GENERAL_PUNCTUATION` |
| `atlas.pageSize`, `atlas.maxPages`, `atlas.paddingPx` | the pages of a baked font: their width in pixels (a power of two, 256 to 4096), how many it may fill, and the gap between characters (0 to 8) | `1024`, `16` and `1` |
| `fallback` | fonts to ask for characters this one lacks ([Fallback fonts](#fallback-fonts)) | none |
| `notes` | your own text; Conjure ignores it | |

You can keep the settings of a mode you do not use, such as `render.sdf` in a `DYNAMIC` font. They wait there until you
switch.

A document can also hold `render.dynamic.prewarm`, `glyphs.closure` and `origin`. They are for lists and records that
tools write beside a font, so you can leave them out.

Conjure reads the document strictly, so a typing mistake never goes unnoticed. It refuses:

- a member the document does not define (`FONT_MEMBER_UNKNOWN`), or one written twice (`FONT_MEMBER_DUPLICATE`);
- a value of the wrong kind or outside its range (`FONT_VALUE_INVALID`);
- the mode `MSDF`, a name kept for later (`FONT_MODE_NOT_SUPPORTED`);
- a file path with an empty, `.` or `..` part between its `/` separators, or one that holds `\`, `:` or a control
  character (`FONT_PATH_INVALID`). A path may go down into a folder below the document, never up out of it.

A document with mistakes fails to import, and its **Status** in the Assets panel says **Import failed**. The Console
reports every mistake with the document's file, the line, the member and what is wrong, so you can find it in the
file. Fix the document, save it, and the editor imports it again.

## Font files

A font file is a `.ttf` or an `.otf` file. Conjure checks it as it imports it, and the import fails, saying why, when
the file:

- is not a font, or is cut short;
- is a font collection;
- stores its outlines in the newer CFF2 form, which some variable `.otf` fonts use. Get the static `.ttf` or `.otf` files
  of the font instead;
- has no Unicode character map, or draws none of the printable ASCII characters;
- has characters built from other characters (such as "é" from "e" and its accent) in a way that never ends or takes far
  too long to draw. The message speaks of a **composite glyph**. The file is damaged or was made to do harm: get the
  font again from its maker.

The font document runs the same check on every file its `faces` name, and fails to import with `FONT_FACE_INVALID` when
one fails. When it cannot read the regular file, it fails with `FONT_FACE_MISSING`. When it cannot read another one, it
warns, and that style draws with the regular face.

A **variable font** holds many weights in one file. Conjure draws its default one only and says so in a warning, so use
the font's static files for the weight you want.

A font file never ships on its own. It goes into your game inside the font document that names it, so a font file that
no document names takes no room in your export.

## Which characters a font draws

It depends on the mode:

- **A `DYNAMIC` font** draws every character its files have. You need no list.
- **A baked font** (`RASTER` or `SDF`) draws only the characters you list, and only those its files have.

You list characters by set, by range, or both:

```json
"glyphs": {
  "sets": ["LATIN_1", "GENERAL_PUNCTUATION"],
  "ranges": [[8364, 8364], [9824, 9831]]
}
```

A range is the number of its first and its last character: 8364 is the euro sign, and 9824 to 9831 are the card suits.
The sets are:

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

A character the font lacks is drawn with a [fallback font](#fallback-fonts). When none has it either, it shows as an
empty box, the same in every font. While you work, the Console names it, once for each font and character:

```text
TEXT_CHARACTER_MISSING: neither font Pixel Hero nor its fallbacks have U+20AC (€), so it draws as the missing-character box; add a font that has it to the font document's 'fallback' list
```

The import does not warn when a set or a range holds characters the font file lacks.

**Kerning** is the space a font adds or takes away between two letters, such as "AV". Conjure keeps it for the characters
you list, in a `DYNAMIC` font too, so list the ones your texts use most. It covers characters below U+3000, up to 1024
of them; past that, the import warns and spaces the rest evenly.

If the Console warns that a font "is drawn without kerning", its kerning data is too large to read for all these
characters. The font works, but its letters are spaced evenly. Fewer sets can bring the kerning back.

## Fallback fonts

A font rarely has every character your game may need: a pixel font has no Japanese, and a player can type anything into
a name. List other font documents in `fallback`, and Conjure asks them for what this font lacks:

```json
"fallback": [
  "assets://fonts/noto-sans-jp.font.json",
  "engine://fonts/inter/inter.font.json"
]
```

- They are asked in order, and the first one that has the character draws it. A fallback can have fallbacks of its own,
  which are asked right after it.
- Each font keeps its own mode. A `RASTER` pixel font with a `DYNAMIC` fallback works well: the game's own texts look
  right, and a player's name shows boxes only for characters that no font in the list has. Inter has no Chinese,
  Japanese or Korean ones, so add a font that does if your players may type them.
- The line keeps the height of the label's own font, so a fallback with much taller letters can reach past it.
- Every font in the list ships with your game, and so does its licence.
- To have the engine font behind every font of the project, turn on
  [Engine font fallback](#the-engine-font-as-a-fallback-for-every-font) instead of adding it to each list.

A path that names no font document in the project is a warning at the import. The font still works, but it cannot be
exported until you add the document or take the path out. A font cannot name itself, or the same font twice.

> [!WARNING]
> Two fonts must not list each other, directly or through a third font. Neither of them loads then, and all their text
> draws as boxes. The **Assets** panel shows **Cyclic dependency** as their status. Take one of them out of the other's
> list. If each needs the other's characters, give both the same third font as a fallback instead.

The Console has a warning for each font of such a loop, which names the files in order:

```text
'assets://fonts/title.font.json' (asset <id>) is part of a dependency cycle, so it can never load: 'assets://fonts/title.font.json' -> 'assets://fonts/body.font.json' -> 'assets://fonts/title.font.json'. Take one asset of the loop out of the list that names it, such as a font's 'fallback'
```

### The engine font as a fallback for every font

Turn on **Engine font fallback** in [Project Settings](project-settings.md#ui), and Conjure asks the engine font for
every character that a label's font and its fallbacks lack. It is asked last, and a font that already lists it keeps it
at its place in the list. The setting is off at first, and a change takes effect the next time you press Play.

With the setting on, a game that ships any other font ships the engine font too, and FreeType with it, because the
engine font is `DYNAMIC`. A game without another font ships neither.

## The licence

The `licence` member says what your game's export lists for the font:

| Member | What it holds |
|---|---|
| `type` | the licence, one of the names below |
| `file` | the licence text, a path like `faces.regular`'s |
| `copyright` | one line, such as `Copyright (c) 2026 The Pixel Hero Authors` |
| `notice` | any text that must travel with the font |
| `noticeFile` | a NOTICE file that must travel with the font, as Apache-2.0 asks when the font has one; a path like `file`'s |

The type decides whether an export may ship the font, and what it writes for it into `CONTENT_NOTICES.txt`
([Exporting](exporting.md)):

| `type` | Can it ship? | What the export lists |
|---|---|---|
| `OFL-1.1`, `Apache-2.0`, `MIT`, `Ubuntu-font-1.0` | yes, with the text of its licence | the family and its path, the licence's name, the copyright line, the text of the licence and of the NOTICE file, and the notice |
| `CC0-1.0` | yes | the family and its path, the licence's name and the notice |
| `COMMERCIAL_EMBED`, for a licence that lets a game hold the font file | yes | the family and its path, the licence's name and the notice, only when there is a notice |
| `COMMERCIAL_BAKED`, for a licence that allows pictures of the characters only | as `RASTER` or `SDF`, not as `DYNAMIC` | the same |
| `COMMERCIAL_DESKTOP`, for a licence that covers no games | no | |
| `UNDECLARED` | no | |

Fonts whose lists come out the same, such as two families of one maker, share one entry with both their names.

You can import, edit and play with a font under every type. Only an export that includes the font checks the licence, and
it stops with one of these reasons:

| The export says | What to do |
|---|---|
| `its licence is not declared` | set `licence.type` |
| `does not let a game ship the font` | use another font, or set the type of the licence you have bought for the game |
| `does not let a game ship the font file, which a DYNAMIC font does` | set `render.mode` to `RASTER` or `SDF` |
| `goes with the game, and the export has no text of it` | save the licence as a text file and name it in `licence.file` |
| `the NOTICE file its licence names cannot be read` | put the file back, or correct `licence.noticeFile` |

A licence or NOTICE file that cannot be read is a warning at the import. One that is not UTF-8 text fails the import
(`FONT_LICENCE_INVALID`).

> [!IMPORTANT]
> Conjure does not read your licence: it lists what the type asks for. Make sure the font's licence lets you ship it
> with your game.

## Text settings

A `DYNAMIC` font draws each character at the size it is shown and keeps the picture in a pool of pages that all such
fonts share. Baked fonts have pages of their own and need no settings here. Two settings in the `ui.text` section of
the project file set the size of the pool and how fast it fills.

| Setting | Default | What it does |
|---|---|---|
| `ui.text.dynamic_pool_pages` | `16` | how many pages the pool normally holds, from 1 to 16383. Each page is 512 by 512 pixels, a quarter of a megabyte. |
| `ui.text.rasterise_per_frame` | `256` | how many new pictures Conjure draws in one frame, at least 1. Past it, a character the pool holds at another size is drawn from the nearest size, scaled, until a later frame draws it at its own size. |

Conjure reads both when the project opens, so a change takes effect the next time it opens. You change them on the
**UI** page of [Project Settings](project-settings.md#ui), under **Advanced**: **Text memory** is the first, in
megabytes, and **New characters per frame** the second.

Conjure draws the texts of your screens ahead of time, with what each frame leaves of that second number, so a menu that
opens for the first time does not hold up the game.

When every page is full, the page used least recently is cleared for new characters. When one frame needs more than the
pool holds, the pool grows, up to four times its size, and the Console says so once:

```text
TEXT_POOL_OVER_BUDGET: the text of one frame needs more than the glyph pool's 16 pages, so the pool grows, to 64 pages at most, until that text is gone; raise ui.text.dynamic_pool_pages
```

Nothing looks wrong then, and an extra page goes away once no text has needed it for 60 frames. Raise the setting
if your game shows that much text often. Only when even four times the pages are too few do new characters draw as boxes,
with one more warning:

```text
each of the 64 pages the glyph pool can grow to holds a glyph drawn this frame: glyphs that find no room draw as missing-glyph boxes; raise ui.text.dynamic_pool_pages
```

Each size of a character is a picture of its own, so text shown at many sizes, and large text, needs the most room. An
`SDF` font suits such text better. A character more than 510 pixels wide or high on the screen is drawn at 510 and
enlarged, which looks a little soft. A 4K window doubles every size, so a large title can reach that there first.

## Text with no font

A label that names no `font` uses the font that `ui.default_font` in Project Settings names. When that setting is
empty too, the label's text has no font:

- **While you play in the editor**, the text draws as boxes, and the Console shows one error, under the category `ui`:

  ```text
  a label with no font of its own finds no default font, so its text draws as boxes: set ui.default_font in the project file, or give the label a font
  ```

- **When you export**, the export stops with `UI_NO_FONT` and writes no pack. The message names every label without a
  font, by its node's name and its document, or by the node's number when it has no name:

  ```text
  UI_NO_FONT: text with no font in node 'Score' of 'assets://ui/hud.ui.json'; set a font on the node, or name a font document in MyGame.cnjr ui.default_font
  ```

The two fixes are the ones the message gives: give each named label a `font`, or set `ui.default_font` to a font
document, such as the engine font.

A `ui.default_font` that names no asset, or a document that does not load as a font, is an error in the Console when
the game starts, and the text of labels without a font draws as missing-glyph boxes. An export stops on a
`ui.default_font` that names no asset ([Exporting](exporting.md#what-goes-into-the-pack)).

### When the default font ships

An export puts a font into your game only when the game uses it:

- A font that a label names ships because the label's document needs it.
- A font in the `fallback` list of a font that ships also ships.
- The `ui.default_font` font ships only when at least one label has no font of its own. A game whose labels all name
  their fonts does not carry the default font for that setting.
- A font named in a script field or listed in [Always Export](project-settings.md#assets) ships too.
- With **Engine font fallback** on, the engine font ships whenever another font does.

The Console then says why the default font and the engine font are in the pack, in a line of the category `engine` such
as this one, where `<size>` is the cooked font's size:

```text
export: 'engine://fonts/inter/inter.font.json' (<size> bytes cooked) is in the pack because node 'Score' of 'assets://ui/hud.ui.json' has no font and MyGame.cnjr ui.default_font names it
```

[Why something shipped](exporting.md#why-something-shipped) lists the other reasons a line can give.

The exported game's `project.json` keeps `ui.default_font` only when the pack holds that font. Otherwise the setting
is empty there, so the game never asks for a font it does not have. `ui.engine_font_fallback` stays on there only when
the engine font shipped with another font.

A `DYNAMIC` font needs FreeType to draw its characters, so a game that ships one ships FreeType too
([Exporting](exporting.md#runtime-components)). A game whose fonts are all `RASTER` or `SDF` does not.

If you build Conjure from source, [Fonts and import](../handbook/engine/text/guides/fonts-and-import.md) in Learn the
Source explains how fonts are read and drawn inside the engine.
<!-- doc-content:body:end -->
