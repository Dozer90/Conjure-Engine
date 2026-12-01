# Editor mockup: the approved visual target

These six images are renders of the owner-approved editor mockup ("Conjure editor, finished"), one per built-in
theme, saved by the owner on 2026-11-17. They are the visual target of the editor and of its widget kit: the editor
must look like this, not like stock ImGui.

| File | Theme |
|---|---|
| `midnight.jxl` | Midnight (default) |
| `autumn.jxl` | Autumn |
| `deep-ocean.jxl` | Deep Ocean |
| `aurora.jxl` | Aurora |
| `synthwave.jxl` | Synthwave |
| `high-contrast.jxl` | High contrast |

They are lossless JPEG XL, the repository's image standard: the pixels of the owner's lossy WebP files as Windows
Imaging Component decoded them (colour profile ignored), unchanged. A run of the kit goldens leaves them decoded as PNG
in the test output (`kit_golden/mockup/<file>.png`), which `tools/kit_triptych.py` reads.

How to read them:

- Each image is 2000 x 1125 pixels (High contrast's 2000 x 1123): the 1600 x 900 artboard rendered at 1.25 times.
  Divide a measured distance by 1.25 to get the artboard's pixels, which the widget kit's metrics use at 100 % scale.
- They show the "playing, paused" state of the grid_sweeper sample with four persisted values.
- Where the engine's built-in theme files differ from the mockup (small lightness adjustments that read better on a
  real display), the theme files win. So does the editor wherever it was deliberately changed from the mockup.
- The title row (logo, project and scene, unsaved dot, theme name, window buttons) is a custom caption bar. The
  editor still uses the operating system's title bar, so the project, scene and unsaved mark go into the OS window
  title instead.

Exact sizes for automated checks come from the mockup's CSS, not from these images; the images are for review
side by side with captures of the editor.
