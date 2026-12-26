# content

Engine content: the assets every project can use with no import step, reached through the asset database's read-only
`engine` mount as `engine://...` (`docs/design/19_ui_system.md` 12.8). The build installs this folder, without its
README files, into `<bin>/engine/` beside the executables (`third_party/CMakeLists.txt`, target
`conjure_thirdparty_engine_content_files`); the application opens `<bin>/engine` as a read-only file system and the
assets subsystem mounts it as `engine` in the database of an application with a project (one with none reads it only
through the file-system mount).

| Folder | Holds |
|---|---|
| `fonts/inter/` | `inter.font.json`, the engine font (Inter, DYNAMIC, Latin-1 and general punctuation), and the `.meta` of every file installed beside it. The four faces (`Inter-Regular.ttf`, `Inter-Bold.ttf`, `Inter-Italic.ttf`, `Inter-BoldItalic.ttf`) and `LICENSE.txt` come from the pinned Inter archive, not from this folder |
| `shapes/` | Five mesh sources and their `mesh/0` parts, a shared neutral material and the cylinder's convex hull source |
| `skies/` | Soft daylight for the starting scene's background and lighting |

Run `python -I tools/make_starting_content.py` to reproduce the two starting folders from scratch.
The script makes the geometry, sky and stable IDs without external files. Games pack only the assets they use.
The renderer supplies the shape and sky importers, and physics supplies the hull importer.
A build without the corresponding importer omits its files.

Rules, because the database never writes into the engine mount:

- Every installed file has a committed `.meta` with a fixed uuid naming its importer. A missing or unreadable one is an
  error naming the file, never a created meta.
- No file that no importer reads is installed: it would be a record no export can cook. READMEs stay here.
- A file added to the archive's copy list needs its `.meta` here, in the folder it is installed to.

See `tests/text/test_engine_content.cpp` for the inventory and `tests/engine/test_application_headless.cpp`
for a full read-only import and the empty game's pack.
