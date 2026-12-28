# text

Fonts and text for the game UI and, later, world text (`docs/design/19_ui_system.md` 3.1, 12). Static library
`conjure::text`, namespace `conjure::text`, depends on `conjure::core` and `conjure::assets`; no FreeType (the
`conjure_freetype` component is loaded at run time, 12.1.15) and no ImGui. Part of `conjure_shared`; ships in every
build.

U0 holds the skeleton: the log category and the ImGui-free OpenType reader and font check, moved out of the editor kit
(3.5), which the kit's typography and code ligatures now use. U1 adds kerning to the reader (GPOS pair adjustment, else
the legacy `kern` table; 12.1.5) and the font document (`.font.json`, 12.1.2): its strict parser, which names the JSON
pointer and line of every failure, and its canonical writer; the font importers (12.1.14): a `.font.json` document cooks
its faces' character maps (whole for a DYNAMIC family), advances and kerning (between the characters of its glyph sets,
its ranges and the generated glyph list beside it, `<name>.glyphs.json`), the regular face's line metrics, the font
programs and the licence record into a `font_family`, a `.ttf` or `.otf` keeps its facts (names, licence, embedding,
weight, slant, coverage), a licence text is checked to be UTF-8; the asset registration (`conjure.text.font` cooked only
when referenced, with the tofu family as its pinned fallback and an export inspector naming `freetype` and the licence
notice, and refusing a font its licence does not let a game ship); and layout with kerning, line breaking and the
`CLIP`, `ELLIPSIS` and `SHRINK` overflows, and `measure()`, through a fixed-capacity cache (12.2, 12.4); and the
DYNAMIC glyph pool (12.1.7, 12.1.8): R8 pages filled on demand through the internal rasteriser interface, rasterised
across the job system and packed in request order, with page eviction, the per-frame budget and the face lifetime rule
across a font reload; and the `conjure_freetype` component behind that interface (12.1.6, 12.1.15). U2 adds the baked
render modes (12.1.3): the import of a RASTER or SDF family makes its glyph images with the installed rasteriser,
coverage at every size times scale or one distance field a glyph, and cooks them as R8 pages with the metrics and
without the font programs, so an exported game needs neither the font nor FreeType. A document's
`fallback` list makes a chain (12.1.16): the cooked family depends on those documents, the loader flattens them depth
first with each once, and layout takes each character from the first family that has it in the face the text asks for,
or in that family's regular face. After the chain comes the global fallback (`layout_cache::set_global_fallback`), and a
character nothing has is glyph 0 of the run's own family, which the game UI draws as a box; it is counted and, outside a
Distribution build, named once in the log.
A DYNAMIC family loads only while a rasteriser is installed.

The glyph pool holds `ui.text.dynamic_pool_pages` pages. While the text of one frame needs more it grows, to four times
that count, says so once (`TEXT_POOL_OVER_BUDGET`), and gives each extra page back when no text has needed it for 60
frames. A glyph larger than a page is rasterised at the size at which it fills one and drawn scaled up. Glyphs can be
rasterised before they show (`prewarm`, `start_prewarm`): low-priority jobs draw them with what
the frame's own requests leave of `ui.text.rasterise_per_frame`, and the next `begin_frame()` joins the jobs and packs
their glyphs. A document with `render.dynamic.prewarm` set to `CLOSURE` cooks its glyph list's characters and sizes into
the family, and `prewarm_closure` queues those, once at a scale until `forget_prewarms`.

## Public headers (`conjure/text/`)

| Header | Main types |
|---|---|
| `log_category.h` | `LOG_TEXT` |
| `byte_reader.h` | `in_range`, `read_u8`, `read_u16`, `read_i16`, `read_u32` (big-endian, 0 outside the data), `opentype_tag` |
| `opentype_font.h` | `opentype_font` (an sfnt font that owns its bytes: table directory, glyph count, `face_metrics`, advances, the character map stb_truetype selects, read by a `character_map_rule`, `characters()`, kerning that `kerning_tables::SKIP` leaves unread for text drawn without it, `kerning(left, right)`, `kerning_pairs(glyphs)`), `glyph_kerning`, `character_map_rule` (as stb_truetype reads a format 4 map, for the editor kit, or as OpenType defines it, for the font importers), `kerning_tables`, `format4_glyph`, `format12_glyph`, `read_face_metrics`, `font_table`, `NO_GLYPH`, `MIN_UNITS_PER_EM`, `MAX_UNITS_PER_EM`, `MAX_KERNING_SUBTABLES`, `MAX_KERNING_READS` |
| `font_document.h` | `font_document` and its parts (`font_faces`, `font_licence`, `font_origin`, `font_render_settings`, `font_glyphs`, `font_atlas`), `parse_font_document`, `write_font_document`, `is_engine_font_document`, `font_glyph_list`, `parse_font_glyph_list`, `font_diagnostic`, `format_diagnostic`, the `font_error` category (`text.font`), `font_render_mode`, `font_hinting`, `font_face_style`, `font_glyph_set`, `glyph_set_ranges`, `font_licence_type`, `display_name` |
| `text_layout.h` | `font_family` (the cooked payload of `conjure.text.font`, shared; `create_fallback()` is the tofu family; `identity()`, `document()`, `has_face`, `face_of`, `chain_size`, `chain_family`, `find_in_chain`, `metrics_at`, `glyph_for`, `advance`, `kerning`, `font_program`, `prewarm_characters`, `prewarm_sizes`, `licence`), `font_chain_glyph`, `font_ref`, `text_style`, `overflow_mode`, `layout_request`, `positioned_glyph`, `text_line`, `text_metrics`, `laid_out_text`, `layout_cache` (`layout`, `measure`, `set_global_fallback`, `family_at`, `missing_characters`), the free `layout()`/`measure()` |
| `register.h` | `register_asset_types`, the type names (`FONT_TYPE_NAME`, `FONT_FILE_TYPE_NAME`, `FONT_LICENCE_TYPE_NAME`), the importer ids, `FREETYPE_COMPONENT`, `install_freetype_component`, `uninstall_glyph_rasteriser` |
| `glyph_atlas.h` | `glyph_atlas` (the baked pages of a RASTER or SDF family: `page_size`, `page_count`, `page_pixels`, `size_at`, `find`), `glyph_atlas_size` |
| `glyph_pool.h` | `glyph_pool` (`begin_frame`, `lookup`, `rasterise`, `result`, `page_pixels`, `dirty_pages`, `prewarm`, `prewarm_closure`, `forget_prewarms`, `start_prewarm`, `report_scale_miss`, `stats`), `glyph_key`, `glyph_placement`, `glyph_lookup`, `glyph_lookup_status`, `glyph_pool_desc`, `glyph_pool_stats`, `GLYPH_POOL_PAGE_SIZE`, `DEFAULT_GLYPH_POOL_PAGES`, `DEFAULT_RASTERISE_PER_FRAME`, `GLYPH_SUBPIXEL_PHASES`, `GLYPH_POOL_MAX_PAGES`, `GLYPH_POOL_MAX_GROWTH`, `GLYPH_POOL_IDLE_FRAMES`, `GLYPH_POOL_PREWARM_QUEUE`, `NO_GLYPH_REQUEST` |
| `font_check.h` | `check_font_data(data, characters, outlines, rule)`, `character_range`, `font_outlines` (TrueType only by default, as the editor kit's rasteriser reads; the font importers also accept CFF, which FreeType reads): the check a file passes before a rasteriser reads it, computing the glyph of every named character by the caller's `character_map_rule` and refusing composite glyphs that contain themselves, nest too deep or expand to too many components |

Private files: `opentype_font.cpp`, `font_check.cpp`, `font_document.cpp`, `log_category.cpp`; `font_family.cpp` and
`font_family_data.h` (the family and its little-endian payload), `font_importers.h` with `font_importer.cpp` (the
document importer and the family loader), `font_file_importer.cpp` (the `.ttf` and `.otf` importer and the `name` table
reader), `font_licence.cpp`, `register.cpp`, `layout_cache.cpp`; `glyph_pool.cpp` (the pool);
`glyph_atlas.cpp` (the baked pages' view); `glyph_bake.h` and `glyph_bake.cpp` (the bake of RASTER and SDF families:
measure, pack in one order, render on the job system, and check each distance field against the glyph's coverage);
`glyph_rasteriser.h` with `glyph_rasteriser.cpp`
(`detail::glyph_rasteriser`, its per-slot contexts and faces, the process's installation point, and the component's
install and uninstall, with the adapter from the component's C table: the identity check, the services that route the
component's memory to `core::memory` and its log to `LOG_TEXT`).

## The `conjure_freetype` component (`freetype/`)

A shared library of its own, built in every tree that builds the module and placed next to its executables;
`conjure_text` depends on it without linking it. It links FreeType 2.15.0 (`third_party/CMakeLists.txt`: a fixed
module list, configured by `freetype/config/`) and no engine library, and exports two C functions and none of
FreeType's (hidden at link time on Linux and macOS, `freetype/CMakeLists.txt`):
`conjure_freetype_identity` (interface version, the build's hash of `freetype_component.h`, FreeType's version) and
`conjure_freetype_create` (the function table, given the services and the identity the caller expects). Only the C
types of `freetype_component.h` cross the boundary: the engine lends allocate, free and log; faces are opaque handles;
glyph images are written into the caller's buffers. `component.cpp` holds the entry points, `ft_rasteriser.cpp` the
FreeType calls (one `FT_Library` per context, light hinting, the subpixel phase as a load transform, and unhinted
distance fields from FreeType's `sdf` module). FreeType's
headers are included only here (`test_freetype_includes.cpp` holds the rule), the component's link closure holds no
engine library and `conjure_shared`'s holds no FreeType (`conjure_forbid_dependency`, held to its names in
`tests/text/CMakeLists.txt`). Its notice is a component notice: `THIRD_PARTY_NOTICES.freetype.txt`, never part of the
base file (`cmake/ConjureNotices.cmake`).

## Threading model

Free functions and value types: no shared state, so any thread may call them on its own data. An `opentype_font` is
movable, not copyable, and read-only after `parse()`, so its `kerning()` and `kerning_pairs()` may be called from any
thread. A `font_family` is a read-only shared payload: copies may be read from any thread, and a family's identity is a
process counter, never an address. The importers and the loader's `load_cpu` run on asset workers, and the import
of a single source on the main thread; a bake runs on the job system the types were registered with, the importing
thread helping, and its result does not depend on the threads; registration and a `layout_cache` are main-thread only. A `glyph_pool` is main-thread only except the jobs its `rasterise()` hands the job
system. Each slot owns a rasteriser context, its faces and a scratch buffer. One thread uses the slot throughout a
batch. After the join, a different thread can use it in the next batch. The pool uses `parallel_slot_count` to size and
clear only the slots the batch can use. `parallel_for_slots` gives the caller slot zero and assigns workers and outside
waiters distinct slots in order of arrival. Keep the worker count fixed throughout `rasterise()`. The buffers stay valid
until the main thread packs all images after the join. `create_context()` can run on several threads at once. The main
thread releases unused faces in `begin_frame()` once nothing outside the pool holds their payload. The installed
rasteriser changes on the main thread between frames. A pool keeps its rasteriser, contexts and faces until its next
`begin_frame()` or destruction, so shutdown ends the pool before the component's library unloads. A pool whose
`glyph_pool_desc::installedRasteriser` is false (its owner does not hold the component's library) never picks the
installed rasteriser up.

## Dependencies

`conjure::core`, `conjure::assets`; yyjson privately (`conjure::thirdparty::yyjson`): the font document's parser reads
it directly because `core::json` keeps no source positions and every diagnostic names a line. Privately too,
`conjure::thirdparty::engine_content`, which links no code: it installs `<bin>/engine` (the engine font, Inter, from
`engine/content/` and the pinned Inter archive; `engine/content/README.md`) before any executable that links the
module is built. `conjure::ui` and the editor kit (`conjure_editor_kit`) depend on it.

## Testing

`tests/text/` (`conjure_text_tests`), one file per public header plus `test_font_importer.cpp` (the importers and the
loader; `text_test_support.h` registers the types over a memory file system), `test_glyph_bake.cpp` (the bake and the
baked payload) and `test_engine_content.cpp` (the
installed `<bin>/engine`: a committed meta for every file, and the engine font imported through a read-only mount);
the other fonts are built by hand (`conjure/testing/truetype_builder.h`), so no case needs a downloaded font. The
pool's cases install the fake rasteriser of `tests/text/support/` (the static library `conjure_text_test_fakes`:
deterministic box glyphs, with counts of its contexts and faces); the component's cases
(`test_freetype_component.cpp`) load the build's `conjure_freetype` by its absolute path, with a second copy whose
interface hash differs (the 10,000 mutated fonts are `[slow]`, labelled `slow` by the tag side file of
`tests/text/CMakeLists.txt`), and the pool's real-FreeType cases compare the engine font's glyphs with
`tests/text/data/dynamic_glyph_hashes.json`. The kit's cases for its baked characters and the
bundled fonts stay in `tests/editor/kit/text/`.

```
python tools/build.py --target conjure_text_tests
ctest --test-dir <build dir> -R "^text\."
```
