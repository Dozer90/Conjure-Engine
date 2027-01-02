[Create with Conjure](index.md)

# Make it yours
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
This page is for you once you know your way around the editor ([The editor tour](editor-tour.md)) and want it to
look and work your way. After it you can switch themes and make your own, gradients included; choose the fonts and the
size of the text; arrange the panels, keep layouts of your own, and get the default one back; find every preference and
the file that keeps it; look up the keyboard shortcuts; and know which settings follow you and which follow the project.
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

1. Open **Edit > Preferences...**, choose **Themes**, and press **Edit Themes...** to open the **Themes** panel.
2. Click a theme in the list.
3. Press **Set active**.

The editor shows the theme at once. It remembers your choice for every project, and the next time it starts.

You can also pick a **Theme** in **Preferences** on the start screen, before you open a project. With a project open,
**Window > Themes** opens the panel directly.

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

1. Open **Edit > Preferences...**, choose **Themes**, press **Edit Themes...**, and select a theme to start from.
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

To turn them off or on, open **Edit > Preferences...**, choose **Code Font**, and change **Code ligatures**. The editor
saves your choice at once for every project.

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
| right | **Inspector**; **Properties** opens here when you show it |
| bottom left | **Assets** and **Persist**; **Profiler** and **History** open here when you show them |
| bottom right | **Console**; **AI Session** opens here when you show it |

**Themes** and **Widget gallery** open as floating panels. **Export**, **Project Settings**, and **Preferences** each
open in a window of their own. No layout keeps the windows of **Project Settings** and **Preferences**.
[The editor tour](editor-tour.md) explains what each panel does.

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

### Keep your own layouts

Save an arrangement you like under a name, and you can use it again in every project. The **Layout** drop-down at the
right end of the toolbar shows which layout you chose, such as **Layout: Default**.

1. Arrange the panels.
2. Choose **Layout** > **Save Current Layout...**.
3. Type a **Name** and press **Save**.

To use a layout, open **Layout** and click its name. **Default** is always at the top. The arrow at the end of the name
opens a menu for that layout:

| Item | What it does |
|---|---|
| **Update to Current** | saves the panels as they are now in this layout |
| **Rename...** | gives the layout another name |
| **Remove** | deletes the layout, after a question. Your panels stay where they are, and you cannot undo it |

- **Moving a panel does not change the layout you saved.** The toolbar keeps showing the layout's name. Choose
  **Update to Current** to save the change, or click the name to go back to what you saved.
- **A name is used once,** whatever its letter case. **Default** is taken.
- **A layout fits a window of any size,** because each panel keeps its share of the window. Panels that the open project
  does not have, such as those of another project's modules, are left out.
- **Custom** in the toolbar means that the layout this project uses is not among yours: you removed it, or the project
  comes from another computer. Your panels stay where they are.

### How your layout is kept

The editor saves the arrangement of your panels as you change it, in the project: the file `.conjure/editor_layout.ini`
in the project's folder. It records where each panel sits, which panels are open, and which layout you chose, and
opening the project brings it all back.

- **Each project has its own arrangement.** A new project starts with the default layout.
- **The arrangement travels with the project folder,** since the file is inside it.
- **The layouts you saved are yours, in every project.** They are in `layouts.json` in your user configuration folder
  ([Where your preferences live](#where-your-preferences-live)). The editor never writes over that file when it cannot
  read it, or when another open editor changed it. You can save layouts again once the file is whole and you have
  started the editor again.
- **The start screen has no layout.** The **Window** menu is disabled until you open a project.

### Back to the default layout

Any of these puts the panels back as they were on the first opening:

- **Window** > **Reset layout**;
- the toolbar's **Layout** drop-down > **Default** or **Reset Layout**;
- a right-click on any tab > **Reset layout**.

The default panels open in their places, every other panel closes, and the result is saved.

> [!WARNING]
> You cannot undo a reset. The default replaces your arrangement, so [save it as a layout](#keep-your-own-layouts) first
> if you want it back later. The layouts you saved stay as they are.

## Preferences

Open **Edit > Preferences...**. Choose a page on the left, or search for a setting. The changes you make here apply to
every project. For settings that belong to your game, open [Project Settings](project-settings.md).

<!-- screenshot: make-it-yours/preferences: the Preferences window on its first page, with the list of pages and the search at the left; the feature_test sample project open on its startup scene, nothing selected; Midnight theme, 100 % scale -->
![The Preferences window, with its pages listed at the left](images/make-it-yours/preferences.jxl)

### Every Preference

| Preference | What it does | Default | How you change it |
|---|---|---|---|
| Backend (`graphicsBackend`) | what the editor draws with when you next start it or open a project | **Auto** | **Graphics** in **Preferences** |
| GPU validation (`gpuValidation`) | checks how the editor uses the graphics card when you next start it or open a project. These checks slow the editor down | **Off** | **Graphics** in **Preferences** |
| Theme (`activeTheme`) | the theme the editor shows | `Midnight` | **Themes** in **Preferences**, or **Set active** in the **Themes** panel |
| Code ligatures (`codeLigatures`) | joins pairs of characters into one sign in code text | on (`true`) | **Code Font** in **Preferences** |
| Box selection (`boxSelection`) | whether a [box in the Scene view](editor-tour.md#selecting-with-a-box) must touch the bounds (`intersect`), contain the origin (`origin`), or enclose the bounds (`encompass`) | **Encompass** (`encompass`) | **Scene View** in **Preferences** |
| Precise Intersect (`preciseIntersect`) | with **Intersect**, checks [sprite pixels and mesh triangles](editor-tour.md#precise-intersect) when the box cuts through the bounds | off (`false`) | **Scene View** in **Preferences** |
| Rotations (`rotationForm`) | shows rotations as three angles (`angles`) or as a quaternion (`quaternion`) | **Angles** (`angles`) | **Inspector** in **Preferences**, **Rotation** |
| Colours (`colourForm`) | how colours are written: `rgba`, `rgba255`, `hsva`, `hex`, or `integer` ([Rotations and colours](#rotations-and-colours)) | **RGBA (0-1)** (`rgba`) | **Inspector** in **Preferences**, **Colour** |
| The form of one property (`valueForms`) | shows that property in a form of its own | none | right-click its row > **Show As** |
| Undo steps (`undoSteps`) | the most steps Undo can take back, from 16 to 10000 | `1024` | **Undo History** in **Preferences**, **Steps** |
| Undo size (`undoSizeMib`) | the most space the undo history may use, from 64 to 65536 MiB | `4096` | **Undo History** in **Preferences**, **Size** |
| Warning before changes that can't be undone (`warnUnrecorded`) | asks before you make a change that is [too large to undo](editor-tour.md#changes-too-large-to-undo) | on (`true`) | **Undo History** in **Preferences**, **Warn when Undo isn't possible** |
| UI scale (`uiScale`) | scales all the editor's text and controls, from 50 to 300 percent | `100` | in the settings file only, then start the editor again |
| Recent projects (`recentProjects`) | the projects on the start screen and in **File** > **Recent projects**, most recent first, at most 10 | empty | opening a project adds it; **Remove from List** in its menu on the start screen takes it off |
| New project folder (`newProjectLocation`) | the **Location** that **New Project** starts with | the folder your last project is in | making a project in another folder |
| Column widths (`columnWidths`) | the widths you dragged between columns, such as the **Inspector**'s names and values or the **Assets** list's columns | the starting widths | drag the line between two columns; double-click it to give a column its starting width back |
| Assets view (`assetsView`) | shows the open folder in the **Assets** panel as a list or as tiles | `list` | **List** and **Tiles** in the **Assets** panel |
| Scale lock (`scaleLock`) | keeps an object's proportions when you change one axis of its **Scale** | off (`false`) | the lock on the **Scale** row in the **Inspector** |
| Console levels (`consoleLevels`) | which levels the **Console** lists | **Info** to **Fatal** (`60`) | **Levels** in the **Console** |
| Grouped messages (`groupDuplicates`) | lists a message that repeats once, with a count | on (`true`) | **Group duplicates** in the **Console** |
| Game previews (`gamePreviews`) | remembers the screen you preview, hidden entries, and your own sizes | **Free Aspect** | the [Game panel](editor-tour.md#game) menu and **Customise...** |
| Show on Play (`showOnPlay`) | brings the **Game** panel to the front when you press Play | on (`true`) | **Show on Play** in the **Game** panel's header |
| Scene view exposure (`matchGameExposure`) | gives the 3D **Scene** view the exposure of the game's camera, so both look equally bright | on (`true`) | **Match game exposure** on the **Scene View** page in **Preferences**, or on the **Scene** panel's shading menu |
| Startup check (`checkGameStartup`) | runs a game you export [before the export finishes](exporting.md#checking-that-the-game-starts) | on (`true`) | **Check Game Startup** in the **Export** window |
| Compiling after Generate UI (`recompileScriptsAfterUi`) | compiles your scripts once **Generate UI** has [written the new names](generated-ui-code.md#generating-the-code) | on (`true`) | **Recompile scripts after UI regeneration** on the **UI** page of **Project Settings** |

The editor saves a change you make in the editor at once, for every project.

### Rotations and colours

On the **Inspector** page of **Edit > Preferences...**, **Default Inspector Mode** sets how the editor writes every
rotation and every colour. This is the same orange in each of the five forms:

| Form | Orange, fully opaque |
|---|---|
| **RGBA (0-1)** | 1, 0.5, 0, 1 |
| **RGBA (0-255)** | 255, 128, 0, 255 |
| **HSVA** | 30, 100, 100, 100: the hue in degrees, the rest in percent |
| **Hex** | `#ff8000ff` |
| **Integer** | 4286578943, which is the hex value as one whole number |

To show one property in another form, right-click its row and choose **Show As**. Your choice holds for this property on
every object, and it stays when you change the default. Choose the form that is the default to let the property follow
the default again.

The colours of materials and of the **Themes** panel follow the same default. There, too, **Show As** changes the form:
for one property of all materials, or for all colours of the **Themes** panel at once. **Hex** and **Integer** cannot
hold a colour brighter than white, so a colour that can glow shows as **RGBA (0-1)** instead.

A form changes only how you read and type a value, never the value itself. To copy a colour in a form of your choice,
use **Copy As** in [the same menu](editor-tour.md#inspector).

### The undo history

Open **Edit > Preferences...** and choose **Undo History**. Set **Steps** to the most changes you want to undo, and
**Size** to the space they can take. The window shows **Size** in GB. The settings file stores it in MiB (1024 per GB).

**Size** counts memory and disk together. At most 256 MiB of it is memory. The rest is for large files that you replace
or delete: the editor keeps them in the project's `.conjure/undo` folder and removes them when it closes. So a large
**Size** needs that much free disk space only when you delete or replace that much.

When a new change needs room, the oldest steps go, as many as it takes. A lower limit drops the oldest steps at once.

With **Warn when Undo isn't possible** on, the editor asks before a change that is
[too large to undo](editor-tour.md#changes-too-large-to-undo). With it off, the editor makes the change at once and
empties the undo history. Deleting something that large asks either way.

### Where your preferences live

Your preferences, layouts, themes, and fonts live in your user configuration folder:

| System | Folder |
|---|---|
| Windows | `%APPDATA%\Conjure`, which is usually `C:\Users\<you>\AppData\Roaming\Conjure` |
| Linux | `$XDG_CONFIG_HOME/conjure`, or `~/.config/conjure` when that variable is not set |
| macOS | `~/Library/Application Support/Conjure` |

The folder holds:

- `editor_settings.json`, your preferences;
- `layouts.json`, the layouts you saved, once you save one;
- `themes`, your themes;
- `fonts`, your fonts, once you make that folder;
- `editor_settings.json.bak`, only after the editor set aside a damaged settings file.

To use another folder, start the editor with `--user-config <folder>`, for example to keep a portable copy on a USB
drive. When the editor cannot find any folder, it keeps your preferences for the session only and logs a warning.

### The Settings File

`editor_settings.json`, in your [user configuration folder](#where-your-preferences-live), is plain JSON. Here is an
example of the file:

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
  "colourForm": "hex",
  "valueForms": {"conjure.scene.local_transform.rotation": "quaternion"},
  "assetsView": "tiles",
  "boxSelection": "intersect",
  "preciseIntersect": true,
  "gamePreviews": {"selected": "9:16", "hidden": ["800x600"], "custom": []},
  "showOnPlay": false
}
```

- **The editor reads it when it starts.** You can edit it in any text editor; your changes take effect the next time
  the editor starts.
- **Several editors can share it.** Each change re-reads the file before it writes, so one editor does not undo
  another's changes. Two changes in the same instant can still lose one: the last one wins.
- **From `columnWidths` on, a preference is in the file only once you changed it.** `consoleLevels` is the sum of the
  levels you want: 1 for **Trace**, 2 for **Debug**, 4 for **Info**, 8 for **Warning**, 16 for **Error**, and 32 for
  **Fatal**.
- **A damaged file is never lost.** When the file is not valid JSON, or one of the values up to `recentProjects` is
  wrong (a `uiScale` of 400, say), the editor uses the defaults for everything and logs a warning. Before it next saves,
  it copies the damaged file to `editor_settings.json.bak`. A wrong value further down only gives that preference its
  default.
- **Keys the editor does not know are kept** when it saves.

AI agents share some of these preferences. The
[`selection.box`](../handbook/editor/editor/guides/ai-protocol.md#selection-by-box) command follows **Box selection**
and **Precise Intersect** as a drag does, unless it is given different choices.

For a [screen sprite](editor-tour.md#selecting), the box uses the rectangle the sprite covers in the view, or
its position when **Box selection** is **Origin**. **Precise Intersect** changes box selection only. A click
still tests the rectangle.

## Keyboard shortcuts

The shortcuts are fixed: the editor has no setting to change them.

### Everywhere

| Keys | Does | Same as |
|---|---|---|
| Ctrl+Z | undo | **Edit** > **Undo** |
| Ctrl+Y | redo | **Edit** > **Redo** |
| Ctrl+S | save the scene; the first time, ask for a path | **File** > **Save scene** |
| Ctrl+D | duplicate the selected entities, with their children | **Entity** > **Duplicate** |
| F | frame the selection, or the whole scene when nothing is selected | **Entity** > **Focus** |
| F5 | play the scene, pause the running game, or resume a paused one. A running game that has the focus and holds the mouse gets F5 itself | **Play** > **Play**, **Pause**, and **Resume** |
| Shift+F5 | stop playing | **Play** > **Stop** |
| Shift+F1 | release the mouse that a running game holds | **Play** > **Release Mouse** |

These work whichever panel has the focus, but in **Assets** Ctrl+D duplicates files instead. They wait while a dialog is
open and while you [fly the camera](editor-tour.md#moving-the-camera) in the **Scene** view. Ctrl+D and F also do
nothing while you type in a field or while the **Game** panel hands the keyboard to your game. While the game is playing
or paused, undo, redo, and saving the scene are switched off.

In **Project Settings** and **Properties**, Ctrl+Z first takes back the changes that still wait for **Apply**.

### In the panels

| Keys | Where | Does |
|---|---|---|
| Q, W, E, R | **Scene** | choose the **Select**, **Move**, **Rotate**, or **Scale** tool |
| W, A, S, D, E, Q while you hold the right button | **Scene**, in 3D | [fly](editor-tour.md#moving-the-camera) forward, left, back, right, up, and down; Shift makes it faster |
| Alt+left or right drag | **Scene**, in 3D | [orbit](editor-tour.md#moving-the-camera) around the focus point |
| Ctrl+click, Shift+click | **Scene** | add the entity you click to the selection, or take it out |
| drag with the **Select** tool | **Scene** | [draw a box](editor-tour.md#selecting-with-a-box) and select what it takes |
| Shift or Ctrl as you let go of the box | **Scene** | Shift adds what the box takes to the selection; Ctrl switches each entity in or out |
| Escape while you draw the box | **Scene** | give the box up |
| Ctrl while you drag a handle of a tool | **Scene** | switch [snapping](editor-tour.md#snapping) on or off for that long |
| Alt while you drag a handle of the **Scale** tool, or a number of **Scale** | **Scene**, **Inspector** | switch the [lock of the three axes](editor-tour.md#scaling) on or off for that long |
| Ctrl while you drag a light's handle | **Scene** | change the light in the toolbar's [snap steps](editor-tour.md#snapping); Escape puts it back |
| F2 | **Scene**, **Hierarchy** | rename the selected entity in the **Hierarchy**; Enter keeps the new name, Escape cancels |
| Del | **Scene**, **Hierarchy** | delete the selected entities |
| F2 | **Assets** | rename the selected file or folder |
| Ctrl+X, then Ctrl+V | **Assets** | move the selected files and folders into the folder you open; Escape gives up |
| Ctrl+D | **Assets** | duplicate the selected files and folders |
| Del | **Assets** | delete the selected file or folder; Undo brings it back |
| Ctrl+click | **Hierarchy**, **Assets** | add a row to the selection, or take it out |
| Shift+click | **Hierarchy**, **Assets** | select every row between the last one and this one |
| Shift+right click, Shift+click | **Inspector** | copy the value of a row; paste it into another |
| Alt+click | **Inspector**, while playing or paused | pin a value to keep when play stops, or unpin it |

The **Scene** tool keys, Q, W, E, and R, work while the **Scene** panel has the focus or the pointer is over it, and not
while you type in a field. F2, Del, and the Ctrl keys of **Assets** need the keyboard focus: click in the panel first.
Renaming, moving, and duplicating files wait until you stop the game.

### In lists, fields and dialogs

| Keys | Does |
|---|---|
| Up, Down, Home, End, Page Up, Page Down | move through a list or tree; with Shift, extend the selection where several rows can be selected |
| Left, Right | in a tree, fold or unfold a row, or move to its parent or first child; among tiles, move to the one before or after |
| Enter on a row | act on it as a double click does; in the **Hierarchy**, frame the entity in the **Scene** view |
| Tab, Shift + Tab | go to the next or previous control; in a field for text or a number, you can type at once. In a slot for an asset or object, press Enter first |
| Shift while you drag a number | change it ten times as fast |
| Enter in a field | keep what you typed |
| Escape in a field or the colour picker | put back the value it had before you started |
| Enter in a dialog | press its main button, except in dialogs that delete something or trust a project |
| Escape in a dialog | cancel it |

## What follows you and what follows the project

Some settings belong to you and follow you into every project. Others belong to the project and follow it to
whoever opens it.

| Setting | Follows | Kept in |
|---|---|---|
| [every preference](#every-preference), such as the theme, the UI scale, the undo history's limits, how colours are written, and the column widths you drag | you | `editor_settings.json` in your user configuration folder |
| the layouts you saved | you | `layouts.json` there |
| your themes | you | the `themes` folder there |
| your fonts | you | the `fonts` folder there |
| the projects you trust (**Trust This Project**) | you, on this computer only | `trusted_projects.json` in your per-user state folder: `%LOCALAPPDATA%\Conjure` on Windows, `~/.local/state/conjure` on Linux (or `$XDG_STATE_HOME/conjure`), `~/Library/Application Support/Conjure` on macOS |
| where the panels are now, and which are open | the project | `.conjure/editor_layout.ini` in the project's folder |
| how fast you fly in the **Scene** view | the project | `.conjure/editor_camera.json` in the project's folder |
| the project's settings: window, time, physics, rendering, audio, layers, sound groups, and the rest | the project | the [project file](project-settings.md#the-project-file), whose name ends in `.cnjr` and which you edit in the [**Project Settings**](project-settings.md) window |

The editor forgets the rest when it closes: the gizmo tool, its space and snap, the **Scene** view's toggles, the
**Inspector**'s **Advanced** option, and the selection.

How the editor does all this inside is in Learn the Source: [Themes](../handbook/editor/editor/guides/themes.md),
[Fonts and code ligatures](../handbook/editor/editor/guides/fonts.md) and
[The workspace UI](../handbook/editor/editor/guides/workspace-ui.md).
<!-- doc-content:body:end -->
