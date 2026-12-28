[Create with Conjure](index.md)

# Make it yours
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
This page is for you once you know your way around the editor ([The editor tour](editor-tour.md)) and want it to
look and work your way. After it you can switch themes and make your own, gradients included; choose the fonts and the
size of the text; arrange the panels and get the default layout back; find every preference and the file that keeps
it; look up the keyboard shortcuts; and know which settings follow you and which follow the project.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Themes

A theme sets the editor's colours, the fills of its bars, its fonts and the roundness of its corners. It changes the
editor only: your scenes, your game and the **Game** panel never take a theme's colours.

Your theme belongs to you, not to the project. Choosing one changes no project file, and every project you open shows
the theme you chose.

### The built-in themes

Fifteen themes come with the editor. **Midnight** is the default.

| Theme | Look |
|---|---|
| **Midnight** | graphite panels, a blue accent and a flat blue status bar |
| **Autumn** | warm brown panels, an orange accent and an ember status bar |
| **Deep Ocean** | blue-green panels, a cyan accent and a teal status bar |
| **Aurora** | near-black panels, a violet accent and a green-to-magenta status bar |
| **Synthwave** | purple panels, a pink accent and a purple-to-orange status bar |
| **High contrast** | black panels, white text, a yellow accent and squarer corners |
| **Emerald**, **Citrine**, **Amethyst**, **Ruby**, **Tangerine**, **Teal**, **Rose**, **Sky**, **Graphite** | Midnight tinted in one colour: the panels, lines and controls take the tint, with an accent and a flat status bar to match |

Autumn, Deep Ocean, Aurora and Synthwave also shade the menu bar, the status bar and the **Scene** view's backdrop
with gradients.

Built-in themes are read-only. You cannot change or delete them, but you can copy one and change the copy.

<!-- screenshot: make-it-yours/theme-list: the Themes panel floating over the editor, its list scrolled to the top with Midnight selected and marked "built-in, active", the Theme, Files and Colours sections open, and Chrome, Fonts and Metrics, open as well, below them out of view; the feature_test sample project open on its startup scene, nothing selected; Midnight theme, 100 % scale -->
![The Themes panel open over the editor, with Midnight selected in its list](images/make-it-yours/theme-list.jxl)

### Switch themes

1. Choose **Edit** > **Preferences** > **Themes...**. The **Themes** panel opens, floating over the editor.
2. Click a theme in the list.
3. Press **Set active**.

The editor shows the theme at once. It remembers your choice for every project, and the next time it starts.

**Edit** > **Preferences** > **Themes...** works on the start screen too, before you open a project. With a project
open, **Window** > **Themes** opens the same panel.

> [!NOTE]
> The **Widget gallery** panel (**Window** > **Widget gallery**) has a **Theme** drop-down as well. It lists the
> built-in themes only, and a choice there is saved like **Set active**.

### The Theme editor

The **Themes** panel is the Theme editor. From top to bottom it holds:

- **A row of buttons.** **Set active**, **Edit** (your own themes only), **Duplicate** and **Delete**. While you work
  on a copy, **Discard** and **Save** appear at the right end.
- **The list of themes.** It starts on the theme in use. Built-in themes are marked **built-in** and the theme in use
  **active**. A theme of yours that has a problem is marked **cannot be applied**: point at it to read why.
- **The values of the selected theme,** in the sections **Theme** (its name, its file and what the panel last did),
  **Files** (**Import** and **Export**), **Colours**, **Chrome**, **Fonts** and **Metrics**.

The tooltip of a colour or a fill names its place in the theme file, such as `colours.accentSoft in the theme file`.

<!-- screenshot: make-it-yours/theme-editor: the Themes panel just after Duplicate on Midnight: the working copy "Midnight copy" with unsaved changes, the buttons Set active, Duplicate, Delete, Discard and Save showing, the Theme, Files and Colours sections open, and Chrome, Fonts and Metrics, open as well, below them out of view, no colour picker open; the feature_test sample project open on its startup scene, nothing selected; Midnight theme, 100 % scale -->
![The Themes panel just after Duplicate, editing the working copy Midnight copy](images/make-it-yours/theme-editor.jxl)

### Make your own theme

1. Choose **Edit** > **Preferences** > **Themes...** and select the theme to start from.
2. Press **Duplicate**. The panel makes a working copy, named after the theme with "copy" added (`Midnight copy`).
3. In the **Theme** section, type a name for your theme in **Name** and press Enter.
4. Change what you like. Click a colour's swatch to open the colour picker, and press Escape there to put the old
   colour back. The bars' fills are in **Chrome**, the fonts in **Fonts**, and the corner **Rounding** and the
   **Density** in **Metrics**.
5. Press **Save**. The panel writes the theme to your themes folder and says "Saved", with the theme's name and file.
6. Press **Set active** to use your theme from now on.

While the panel is open, the whole editor previews your working copy, so you see each change as you make it.
**Discard**, or closing the panel, shows your active theme again. A theme you saved but did not set active leaves the
screen when you close the panel; it stays in the list for later.

> [!TIP]
> Start from the built-in theme closest to what you want. Every value is already set, so you change only what you
> need. Changing a value of a built-in theme without pressing **Duplicate** makes the copy for you.

A few things to know about the working copy:

- **One copy at a time.** While your copy has unsaved changes, **Edit** and **Duplicate** wait: **Save** it or
  **Discard** it first.
- **Changing a theme later.** Select one of your themes and press **Edit**. **Save** then replaces its file.
- **Renaming.** A copy you rename before saving is saved as a new theme, and the original stays. A name that another
  of your themes has is refused, and so is the name of a built-in theme.

### What each colour paints

The **Colours** section lists 30 colours. They are named for what they mean, not for one control, so a colour
changes every place that shows that meaning.

| Colours | What they paint |
|---|---|
| **Panel**, **Head**, **Sunken** | panel backgrounds; headers and title rows; fields, lists and the console |
| **Tab bar**, **Menu** | the tab bars of docked panels; menus and pop-ups |
| **Line**, **Line 2** | separators and borders, and the darker line beside them |
| **Control**, **Control line** | buttons and field frames; their edges |
| **Text**, **Strong**, **Muted**, **Faint** | body text; emphasised text; secondary text; hints and disabled text |
| **Accent**, **Accent soft**, **Accent text** | selection, focus and the active tool; the selection's background; text on that background |
| **Play**, **Play soft**, **Play text** | play mode; its soft fill (the **Play**/**Pause** button while paused); text on that fill |
| **Persist**, **Persist soft** | values you pinned to keep when play stops; their soft fill |
| **Prefab**, **Prefab soft**, **Prefab line** | prefab instances; the prefab banner's fill and border |
| **Script**, **Warning**, **Error** | script components and their icons; warnings; errors |
| **Overlay**, **Status dim**, **Frame** | the **Scene** view's chips and axes disc; quieter status bar text; the camera frame in the **Scene** view |

The **Chrome** section holds the bars and the **Scene** view's background:

- **Title** fills the menu bar, **Toolbar** the toolbar and **Status** the status bar, with **Status text** for the
  status bar's text.
- **Viewport backdrop** fills the **Scene** view where your scene draws nothing.
- **Grid** and **Grid major** are the **Scene** view's grid lines.

### The rules a theme must pass

The editor refuses a theme that would be hard to read. While your copy breaks a rule, the field concerned is marked,
the **Theme** section lists each problem, **Save** is disabled, and the preview keeps the last version that passed.

- **Text, Strong** and **Muted** need a contrast of at least 4.5:1 against **Panel**, **Head** and **Sunken**.
  **Faint** needs 3:1.
- **Accent text** on **Accent soft**, **Play text** on **Play soft**, **Strong** on **Prefab soft**, and the
  **Status text** on every colour of the status bar's fill need 4.5:1. **Status dim** needs 3:1 on the status bar.
- **Accent**, **Play** and **Persist** must differ clearly from each other, in lightness as well as in hue, so no state
  rests on colour alone.
- The colours these rules read must be opaque. The colour picker offers an alpha slider only for the other colours,
  for **Grid** and **Grid major**, and for the **Title**, **Toolbar** and **Viewport backdrop** fills. The status
  bar's fill stays opaque.
- **Name** is 1 to 64 characters long, with no space at either end. An accented or non-Latin letter counts as two
  to four characters.
- **Size** in **Fonts** is 8 to 32 pixels, and **Rounding** in **Metrics** is 0 to 12 pixels.

### Gradient fills

The four fills of the **Chrome** section, **Title**, **Toolbar**, **Status** and **Viewport backdrop**, each have a
**Kind**:

| Kind | Values |
|---|---|
| **Flat** | one **Colour** |
| **Linear** | an **Angle** in degrees (0 runs upwards, 90 to the right, 180 downwards) and 2 to 4 **Stops** |
| **Radial** | a **Centre**, as fractions of the area across and down (0, 0 is the top left), and 2 to 3 **Stops** |

A radial gradient is an ellipse around the centre that reaches the farthest corner. Changing the **Kind** keeps your
colours: a flat colour becomes two equal stops, and a gradient made flat keeps its first colour.

**Stops** shows the gradient as a bar, with a handle under it for each stop:

- Click the bar away from the handles to add a stop there.
- Drag a handle to move its stop between its neighbours. Escape, while you drag, puts it back.
- Click a handle to select its stop. Under the bar are its colour swatch, its position (0 to 1) and a button that
  removes it.
- With a handle focused, Left and Right nudge the stop (hold Shift for larger steps), Delete removes it, and Insert
  adds a stop halfway to its neighbour.

<!-- screenshot: make-it-yours/gradient-stops: the Themes panel's Chrome section with the working copy "Midnight copy": the Status group open with Kind set to Linear, Angle 90 and three stops, the middle stop selected so its colour, position and remove button show under the bar; the other fill groups closed; the editor behind it previewing the copy; the feature_test sample project open, nothing selected; 100 % scale -->
![The Status fill in the Chrome section: a linear gradient at 90 degrees with three stops, the middle one selected](images/make-it-yours/gradient-stops.jxl)

### Share, import and delete themes

The **Files** section and the **Delete** button handle theme files. Type or paste a full path, starting at the drive or
the root, or press **...** at the end of the row's field, just before its button, to choose it in your system's dialog.
Choosing only fills the row: press its button to act.

- **Export.** Select any theme, built-in ones included. Type a folder or a file path into the **Export** row, or choose
  a folder with **...**, and press **Export**. A folder gets the theme's own file name.
- **Import.** Type the full path of a theme file into the **Import** row, or choose one with **...** (the dialog shows
  `.json` files), and press **Import**. The theme is saved as one of yours. It replaces a theme of yours that has the
  same name.
- **Delete.** Select one of your themes, press **Delete** and confirm in the **Delete theme** dialog. Deleting the
  theme in use switches the editor to Midnight.

> [!WARNING]
> **Delete** removes the theme's file from your disk, and it cannot be undone. Export the theme first if you might
> want it back.

### Where your themes are kept

Your themes are files in the `themes` folder of your user configuration folder
([Where your preferences live](#where-your-preferences-live)), one file per theme. The file name comes from the
theme's name: lower-case letters and digits, with a hyphen for each run of other characters. `Ocean Night` is saved
as `ocean-night.conjure-theme.json`. When that name is taken, a number follows it (`-2`, `-3`).

The editor looks at the folder about twice a second. A theme file you add, change or remove there shows in the list
without a restart, and a change to the theme in use shows at once. You can therefore write a theme in any text
editor:

```json
{
  "schema_version": 1,
  "name": "Midnight Glow",
  "chrome": {
    "title": {"linear": {"angle": 90, "stops": [["#121418", 0], ["#3a1f5c", 1]]}},
    "status": {"radial": {"centre": [0.25, 0.75], "stops": [["#9a4a00", 0], ["#3a1f5c", 1]]}, "text": "#ffffff"},
    "viewportBackdrop": {"linear": {"stops": [["#000000", 0], ["#111111", 1]]}}
  },
  "fonts": {"mono": "JetBrains Mono"}
}
```

- **Only `name` is required.** Every value you leave out comes from `base`: the name of a built-in theme, or `"dark"`
  for Midnight, which is the default.
- **Colours** are written `"#rrggbb"`, or `"#rrggbbaa"` with an alpha. A fill is a colour, or a `linear` or `radial`
  gradient as in the example. Each stop is a colour and a position, and a linear fill without an `angle` runs
  downwards.
- **A misspelt key** is reported as a problem rather than ignored.
- **Five colours are worked out for you** when you leave them out: **Prefab soft**, **Prefab line**, **Overlay**,
  **Status dim** and **Frame**. They come from your theme's own colours and always pass the rules.

> [!TIP]
> To see a file with every value in it, export a built-in theme and open the file.

<!-- screenshot: make-it-yours/custom-theme: the whole editor in the user theme "Midnight Glow" from the example on this page, saved and set active, the Themes panel closed: the menu bar fades from dark grey to violet and the status bar glows amber towards violet; the feature_test sample project open on its startup scene with one entity selected; 100 % scale -->
![The whole editor in the Midnight Glow theme, its menu bar fading to violet and its status bar glowing amber](images/make-it-yours/custom-theme.jxl)

### When a theme file is broken

A theme file with a problem never breaks the editor. Here is what happens:

- **It stays in the list,** marked **cannot be applied**. Point at it, or select it, to read the problems. Each one
  names the value concerned, such as `colours.text`.
- **If it is the theme you chose,** the editor shows Midnight instead and logs one warning. Your choice is kept, so
  when you fix the file the editor switches back to your theme.
- **If you are editing the file of the theme in use,** in a text editor, a half-typed value does not change the
  screen. The editor keeps the theme's last good version until the file is fixed.
- **A file that is not valid JSON** is listed under its file name, since the editor cannot read the name inside.
- **Two files that give the same theme name:** the second is marked with a problem, and no button acts on it. Rename
  the theme inside it, or remove the file. A file that uses a built-in theme's name is never applied either.

## Fonts and text

### The bundled fonts

Three font families come with the editor, each in the Regular, Medium and SemiBold weights:

| Font | Used for |
|---|---|
| **Inter** | the UI font of every built-in theme: labels, menus, buttons and fields |
| **Fira Code** | the code font of every built-in theme: values, paths and the **Console** |
| **JetBrains Mono** | a second code font you can choose instead |

They are under the SIL Open Font License, with their licence files beside them. They belong to the editor: a game
you export never carries them.

### Choose the UI and code fonts

Fonts are part of a theme.

1. Open the **Themes** panel and select your theme, or a built-in one to copy.
2. In the **Fonts** section, type a family name into **UI font** or **Code font**, for example `JetBrains Mono`, and
   press Enter.
3. Press **Save**, then **Set active**.

The editor matches the family name without spaces, hyphens, underscores or letter case, so `jetbrainsmono` works too.
A family it cannot find falls back to Inter or Fira Code, and the editor logs one warning that names the
replacement. The editor uses only the bundled fonts and your own font folder, never the fonts installed on your
system.

### Code ligatures

Fira Code joins some pairs of characters into one sign, such as `==`, `!=`, `->`, `=>` and `<=>`. The editor shows
these ligatures in code text, and they are on by default.

To turn them off or on, choose **Edit** > **Preferences** > **Code ligatures**. A tick shows they are on. The choice
is saved at once, for every project.

Ligatures change only how the code looks. Each sign keeps the width of the characters it joins, so columns line up,
and copying and pasting give you the characters you typed. JetBrains Mono has ligatures too. A code font whose
ligatures would change the width of its characters is drawn without them, and the editor logs a warning.

### Text size and UI scale

Three things set the size of the editor's text, and its controls grow and shrink with the text:

1. **Size,** in a theme's **Fonts** section: 8 to 32 pixels, and 13 in every built-in theme. The editor scales with
   it at once.
2. **The UI scale,** `uiScale` in your settings file: a percentage from 50 to 300, and 100 by default. No menu sets
   it. Edit the file, then start the editor again ([The settings file](#the-settings-file)).
3. **Your monitor's display scale,** which your operating system sets. The editor follows it, also when you drag the
   window to another monitor.

> [!TIP]
> To make the editor larger without a restart, make a copy of your theme with a larger **Size**.

### Add your own fonts

1. Make a folder named `fonts` in your user configuration folder, if it is not there yet
   ([Where your preferences live](#where-your-preferences-live)).
2. Copy the font's files into it: `<Family>-Regular.ttf` (or `<Family>.ttf`), and, if you have them,
   `<Family>-Medium.ttf` and `<Family>-SemiBold.ttf`.
3. In the **Themes** panel's **Fonts** section, press **Reload** on the **Font files** row, or start the editor again.
   The editor does not watch this folder.
4. Type the family name into **UI font** or **Code font** of your theme, then **Save** and **Set active**.

What the editor accepts:

- **TrueType fonts.** `.ttf` files, and `.otf` files only when they have TrueType outlines. A font collection
  (`.ttc`), an OpenType font with CFF outlines, a damaged file or a file over 32 MiB is refused, with a warning that
  names the file.
- **Your folder first.** The editor looks in your `fonts` folder before the `fonts` folder beside its own program, so
  a font of yours replaces a bundled font of the same family name.
- **Missing weights.** A Medium or SemiBold file that is missing falls back to Regular, with a warning.

> [!NOTE]
> The editor draws the letters of every everyday language in Latin script, such as Polish, Turkish, Vietnamese or
> Yoruba, with the usual punctuation, currency signs, arrows and symbols. A character your font doesn't have comes from
> Inter or Fira Code. Other scripts, such as Cyrillic or Chinese, show as question marks, whatever the font.

## Layouts

### The default layout

The first time you open a project, the editor arranges its panels like this:

| Area | Panels |
|---|---|
| left | **Hierarchy** |
| centre | **Scene** and **Game** |
| right | **Inspector** |
| bottom left | **Assets** and **Persist**; **Profiler** and **History** open here when you show them |
| bottom right | **Console**; **AI session** opens here when you show it |

**Export**, **Themes** and **Widget gallery** open as floating panels. **Project Settings** opens as a window of its
own, which no layout keeps. [The editor tour](editor-tour.md) explains what each panel is for.

### Rearrange the panels

- **Move a panel.** Drag its tab along the tab bar to change the order, or onto another area. The editor shows where
  the panel will dock: as a tab beside others, or in a new area beside them.
- **Float a panel.** Drag its tab away from the tab bars, or right-click the tab and choose **Undock**. A floating
  panel stays inside the editor's window.
- **Resize an area.** Drag the line between two areas.
- **Close a panel.** Right-click its tab and choose **Close**. Tabs have no close button. **Close others** closes the
  other panels in the same area.
- **Show or hide panels.** The **Window** menu lists every panel, with a tick beside each open one.

The right-click menu opens on a panel's tab, on its header when it is alone in its area, or on a floating panel's
title bar.

<!-- screenshot: make-it-yours/tab-menu: the right-click menu of the Inspector tab, showing Close, Close others, Undock and Reset layout; default layout; the feature_test sample project open on its startup scene, nothing selected; Midnight theme, 100 % scale -->
![The right-click menu of the Inspector tab](images/make-it-yours/tab-menu.jxl)

<!-- screenshot: make-it-yours/rearranged-layout: the whole editor after rearranging: the Console moved into the left area as a tab beside the Hierarchy, and the Inspector undocked as a floating panel over the right half of the Scene view; the feature_test sample project open on its startup scene with one entity selected; Midnight theme, 100 % scale -->
![The editor after rearranging: the Console beside the Hierarchy, and the Inspector floating over the Scene view](images/make-it-yours/rearranged-layout.jxl)

### How your layout is kept

The editor saves your layout as you change it, in the project: the file `.conjure/editor_layout.ini` in the project's
folder. It records where each panel sits and which panels are open, and opening the project brings it back.

- **Each project has its own layout.** A new project starts with the default layout.
- **The layout travels with the project folder,** since the file is inside it.
- **There are no named layouts.** The toolbar's **Layout** drop-down shows **Default** and offers only
  **Reset layout**, so you cannot keep several layouts and switch between them.
- **The start screen has no layout.** The **Window** menu is disabled until you open a project.

### Back to the default layout

Any of these puts the panels back as they were on the first opening:

- **Window** > **Reset layout**;
- the toolbar's **Layout** drop-down > **Reset layout**;
- a right-click on any tab > **Reset layout**.

The default panels open in their places, every other panel closes, and the result is saved.

> [!WARNING]
> **Reset layout** cannot be undone. Your arrangement is replaced, and the default is saved over it.

## Preferences

The editor has no preferences window. Your preferences are in three places: the **Edit** > **Preferences** menu
(**Themes...**, **Code ligatures**, **Box selection**, **Undo history...** and **Warn before changes that can't be
undone**), the start screen's recent projects, and one settings file.

<!-- screenshot: make-it-yours/preferences-menu: the Edit menu open with its Preferences submenu open, showing Themes..., Code ligatures with its tick, Box selection, Undo history... and Warn before changes that can't be undone with its tick; the feature_test sample project open on its startup scene, nothing selected; Midnight theme, 100 % scale -->
![The Edit menu with its Preferences submenu open](images/make-it-yours/preferences-menu.jxl)

### Every preference

| Preference | What it does | Default | How you change it |
|---|---|---|---|
| Theme (`activeTheme`) | the theme the editor shows | `Midnight` | **Set active** in the **Themes** panel, or the **Widget gallery**'s **Theme** |
| Code ligatures (`codeLigatures`) | joins pairs of characters into one sign in code text | on (`true`) | **Edit** > **Preferences** > **Code ligatures** |
| Box selection (`boxSelection`) | whether a [box in the Scene view](editor-tour.md#selecting-with-a-box) must touch the bounds (`intersect`), contain the origin (`origin`), or enclose the bounds (`encompass`) | **Encompass** (`encompass`) | **Edit** > **Preferences** > **Box selection** |
| Precise Intersect (`preciseIntersect`) | with **Intersect**, checks [sprite pixels and mesh triangles](editor-tour.md#precise-intersect) when the box cuts through the bounds | off (`false`) | [The Settings File](#the-settings-file), or send `editor.preferences.set {"preciseIntersect":true}` in the [**AI Session**](editor-tour.md#ai-session) panel |
| Undo steps (`undoSteps`) | the most steps Undo can take back, from 16 to 10000 | `1024` | **Edit** > **Preferences** > **Undo history...**, **Steps** |
| Undo size (`undoSizeMib`) | the most space the undo history may use, from 64 to 65536 MiB | `4096` | **Edit** > **Preferences** > **Undo history...**, **Size** |
| Warning before changes that can't be undone (`warnUnrecorded`) | asks before you make a change that is [too large to undo](editor-tour.md#changes-too-large-to-undo) | on (`true`) | **Edit** > **Preferences** > **Warn before changes that can't be undone** |
| UI scale (`uiScale`) | scales all the editor's text and controls, from 50 to 300 percent | `100` | in the settings file only, then start the editor again |
| Recent projects (`recentProjects`) | the projects on the start screen and in **File** > **Recent projects**, most recent first, at most 10 | empty | opening a project adds it; **Remove** on the start screen takes it off |
| Column widths (`columnWidths`) | the widths you dragged between columns, such as the **Inspector**'s names and values or the **Assets** list's columns | the starting widths | drag the line between two columns; double-click it to give a column its starting width back |
| Assets view (`assetsView`) | shows the open folder in the **Assets** panel as a list or as tiles | `list` | **List** and **Tiles** in the **Assets** panel |

The editor saves a change you make in the editor at once, for every project.

### The undo history

Choose **Edit** > **Preferences** > **Undo history...** to say how much Undo remembers:

1. Set **Steps**, the most changes you can undo, and **Size**, the most space they may use.
2. Press **Apply**.

**Size** counts memory and disk together. At most 256 MiB of it is memory. The rest is for large files that you replace
or delete: the editor keeps them in the project's `.conjure/undo` folder and removes them when it closes. So a large
**Size** needs that much free disk space only when you delete or replace that much.

When a new change needs room, the oldest steps go, as many as it takes. A lower limit drops the oldest steps at once.

**Warn before changes that can't be undone**, in the same menu, has a tick while it is on. The editor then asks before a
change that is [too large to undo](editor-tour.md#changes-too-large-to-undo). Turned off, it makes such a change at
once, which empties the undo history. Deleting something that large asks either way.

### Where your preferences live

Your preferences, themes and fonts live in your user configuration folder:

| System | Folder |
|---|---|
| Windows | `%APPDATA%\Conjure`, which is usually `C:\Users\<you>\AppData\Roaming\Conjure` |
| Linux | `$XDG_CONFIG_HOME/conjure`, or `~/.config/conjure` when that variable is not set |
| macOS | `~/Library/Application Support/Conjure` |

The folder holds:

- `editor_settings.json`, your preferences;
- `themes`, your themes;
- `fonts`, your fonts, once you make that folder;
- `editor_settings.json.bak`, only after the editor set aside a damaged settings file.

To use another folder, start the editor with `--user-config <folder>`, for example to keep a portable copy on a USB
drive. When the editor cannot find any folder, it keeps your preferences for the session only and logs a warning.

### The Settings File

To turn on Precise Intersect, close the editor and open `editor_settings.json` in your
[user configuration folder](#where-your-preferences-live). Set `"boxSelection"` to `"intersect"` and
`"preciseIntersect"` to `true`. Add either entry if it is missing. Keep your other settings.
The [`selection.box`](../handbook/editor/editor/guides/ai-protocol.md#selection-by-box) command, which AI agents can
send, follows the same preferences as a drag unless it is given different choices.

Here is an example of the file.

```json
{
  "schema_version": 1,
  "activeTheme": "Midnight",
  "uiScale": 100,
  "codeLigatures": true,
  "undoSteps": 1024,
  "undoSizeMib": 4096,
  "warnUnrecorded": true,
  "recentProjects": [
    {"root": "C:/Users/you/Games/Grid Sweeper", "name": "Grid Sweeper"}
  ],
  "columnWidths": {"inspector:Transform": 120},
  "assetsView": "tiles",
  "boxSelection": "intersect",
  "preciseIntersect": true
}
```

- **The editor reads it when it starts.** You can edit it in any text editor; your changes take effect the next time
  the editor starts.
- **Several editors can share it.** Each change re-reads the file before it writes, so one editor does not undo
  another's changes. Two changes in the same instant can still lose one: the last one wins.
- **A damaged file is never lost.** When the file is not valid JSON, or holds a value out of range (a `uiScale` of
  400, say), the editor uses the defaults and logs a warning. Before it next saves, it copies the damaged file to
  `editor_settings.json.bak`.
- **Keys the editor does not know are kept** when it saves.

## Keyboard shortcuts

The shortcuts are fixed: the editor has no setting to change them.

### Everywhere

| Keys | Does | Same as |
|---|---|---|
| Ctrl+Z | undo | **Edit** > **Undo** |
| Ctrl+Y | redo | **Edit** > **Redo** |
| Ctrl+S | save the scene; the first time, ask for a path | **File** > **Save scene** |
| F5 | play the scene, or resume a paused game | **Play** > **Play** |
| Shift+F5 | stop playing | **Play** > **Stop** |

These work whichever panel has the focus, and wait while a dialog is open. While the game is playing or paused, undo,
redo and saving the scene are switched off.

### In the panels

| Keys | Where | Does |
|---|---|---|
| Q, W, E, R | **Scene** | choose the **Select**, **Move**, **Rotate** or **Scale** tool |
| F | **Scene** | frame the selection, or the whole scene when nothing is selected |
| Ctrl+click, Shift+click | **Scene** | add the entity you click to the selection, or take it out |
| drag with the **Select** tool | **Scene** | [draw a box](editor-tour.md#selecting-with-a-box) and select what it takes |
| Shift or Ctrl as you let go of the box | **Scene** | Shift adds what the box takes to the selection; Ctrl switches each entity in or out |
| Escape while you draw the box | **Scene** | give the box up |
| F2 | **Hierarchy** | rename the selected entity; Enter keeps the new name, Escape cancels |
| Del | **Hierarchy** | delete the selected entities |
| Del | **Assets** | delete the selected file; Undo brings it back |
| Ctrl+click | **Hierarchy** | add a row to the selection, or take it out |
| Shift+click | **Hierarchy** | select every row between the last one and this one |
| Alt+click | **Inspector**, while playing or paused | pin a value to keep when play stops, or unpin it |

The **Scene** tool keys work while the **Scene** panel has the focus or the pointer is over it, and not while you type
in a field. F works while the pointer is over the **Scene** view. F2 and Del work while the **Hierarchy** has the
keyboard focus, and Del also while the list or the tiles of **Assets** have it.

### In lists, fields and dialogs

| Keys | Does |
|---|---|
| Up, Down, Home, End, Page Up, Page Down | move through a list or tree; with Shift, extend the selection where several rows can be selected |
| Left, Right | in a tree, fold or unfold a row, or move to its parent or first child; among tiles, move to the one before or after |
| Enter on a row | act on it as a double click does; in the **Hierarchy**, frame the entity in the **Scene** view |
| Tab | move the keyboard focus to the next control |
| Enter in a field | keep what you typed |
| Escape in a field or the colour picker | put back the value it had before you started |
| Enter in a dialog | press its main button, except in dialogs that delete something or trust a project |
| Escape in a dialog | cancel it |

## What follows you and what follows the project

Some settings belong to you and follow you into every project. Others belong to the project and follow it to
whoever opens it.

| Setting | Follows | Kept in |
|---|---|---|
| theme, code ligatures, box selection, Precise Intersect, the limits of the undo history and its warning, UI scale, recent projects, the column widths you drag, and the **Assets** panel's view (list or tiles) | you | `editor_settings.json` in your user configuration folder |
| your themes | you | the `themes` folder there |
| your fonts | you | the `fonts` folder there |
| your answers to **Trust this project?** | you, on this computer only | `trusted_projects.json` in your per-user state folder: `%LOCALAPPDATA%\Conjure` on Windows, `~/.local/state/conjure` on Linux (or `$XDG_STATE_HOME/conjure`), `~/Library/Application Support/Conjure` on macOS |
| the panel layout | the project | `.conjure/editor_layout.ini` in the project's folder |
| the project's settings: window, time, physics, rendering, audio and the rest | the project | `project.json`, which you edit in the **Project Settings** window |

The rest lasts only until the editor closes, or until you open another project: the gizmo tool, its space and snap,
the **Scene** view's toggles, the **Inspector**'s **Advanced** option and the selection.

How the editor does all this inside is in Learn the Source: [Themes](../handbook/editor/editor/guides/themes.md),
[Fonts and code ligatures](../handbook/editor/editor/guides/fonts.md) and
[The workspace UI](../handbook/editor/editor/guides/workspace-ui.md).
<!-- doc-content:body:end -->
