# Editor mockup: the starting design

These six images are renders of the approved editor mockup ("Conjure editor, finished"), one per original built-in
theme, saved on 2026-11-17. They were the editor's starting design: the visual target the editor and its widget kit
were first built to, so that the editor would not look like stock ImGui.

Since 2026-12-09 the reference is the editor itself. The widget kit's goldens and the structural layout references are
captured from renders of the reviewed and approved editor
([Widget kit goldens](../../handbook/development/testing-and-benchmarks.md#widget-kit-goldens)). These images are kept
as history; no tool or test reads them.

| File | Theme |
|---|---|
| `midnight.jxl` | Midnight (default) |
| `autumn.jxl` | Autumn |
| `deep-ocean.jxl` | Deep Ocean |
| `aurora.jxl` | Aurora |
| `synthwave.jxl` | Synthwave |
| `high-contrast.jxl` | High contrast |

They are lossless JPEG XL, the repository's image standard: the pixels of the original lossy WebP files as Windows
Imaging Component decoded them (colour profile ignored), unchanged.

How to read them:

- Each image is 2000 x 1125 pixels (High contrast's 2000 x 1123): the 1600 x 900 artboard rendered at 1.25 times.
  Divide a measured distance by 1.25 to get the artboard's pixels.
- They show the "playing, paused" state of the grid_sweeper sample with four persisted values.
- The editor differs from them in many places, deliberately; wherever they disagree, the editor and its built-in
  theme files are right.
- The title row (logo, project and scene, unsaved dot, theme name, window buttons) is a custom caption bar. The
  editor keeps the operating system's title bar and shows the project, the scene and the unsaved-changes dot in its
  menu bar instead.
