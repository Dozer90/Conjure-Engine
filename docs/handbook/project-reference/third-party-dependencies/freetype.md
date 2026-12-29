[Learn the Source](../../index.md) → [Project Reference](../index.md) → [Third-Party Dependencies](index.md)

# FreeType
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
This chapter covers FreeType in the engine: what it is used for, the pin in `third_party/CMakeLists.txt`, how it is
fetched and built as `conjure::thirdparty::freetype`, the `conjure_freetype` runtime component that is its only
consumer, its licences and the notice fragment that carries them, and where the component ships. Read it before
bumping the pin, changing how FreeType is built or changing what ships with it. The general rules for third-party code
are in [Building and Configuration](../../development/building-and-configuration.md#8-third-party-dependencies).
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## FreeType in the engine

FreeType rasterises the glyphs of game fonts: those of DYNAMIC text while the game runs, at the size the game draws
them, into [the glyph pool](../../engine/text/guides/glyph-pool.md), and those of RASTER and SDF fonts when they are
imported ([Baking](../../engine/text/guides/fonts-and-import.md#baking)). Layout never asks it for anything: the font
importer cooks the metrics, advances and kerning with the engine's own OpenType reader, and the cooked family hands
FreeType only its font program. The editor's own interface draws through ImGui's stb_truetype, not FreeType.

FreeType is linked into one shared library, `conjure_freetype`, a runtime component the engine loads at startup and
that links no engine code. `conjure_shared` and the engine's libraries hold none of FreeType, and a game ships the
component only when it draws DYNAMIC text. [The FreeType rasteriser](../../engine/text/guides/freetype-rasteriser.md)
covers the component's C boundary and its identity check.

## Pin

| Archive | Pin | SHA-256 | Size | Licence |
|---|---|---|---|---|
| FreeType | `2.15.0`, `freetype-2.15.0.tar.xz` from `download.savannah.gnu.org` | `93cd47eb719c325107f2d3cf087d06299e944c3b48a40b55537302304dea1dd5` | 2,716,928 B | FreeType License (`FTL`); two compiled files under MIT licences of their own ([Licences](#licences)) |

The archive is pinned by URL and SHA-256, so FetchContent refuses bytes that differ. When the server does not answer,
the same file comes from its official mirror, `download-mirror.savannah.gnu.org`. Nothing else is downloaded for it: no
zlib, libpng, bzip2, Brotli or HarfBuzz.

## Fetch and configuration

The declaration names `SOURCE_SUBDIR cmake_not_used`, a folder the archive does not have, so FreeType's own
`CMakeLists.txt` never runs and nothing is looked for on the machine. After the fetch the configure reads
`FREETYPE_MAJOR`, `FREETYPE_MINOR` and `FREETYPE_PATCH` from `include/freetype/freetype.h`, stops with a `FATAL_ERROR`
when they are not the pinned version, and caches the version as `CONJURE_FREETYPE_VERSION` for the component's
identity. A tree configured offline needs the sources unpacked already, or `FETCHCONTENT_SOURCE_DIR_FREETYPE` naming an
unpacked copy of the same release
([Building and Configuration](../../development/building-and-configuration.md#freetype)).

What is compiled is decided by two files in `engine/src/text/freetype/config/`, named to FreeType through
`FT_CONFIG_OPTIONS_H` and `FT_CONFIG_MODULES_H`:

| File | Decides |
|---|---|
| `conjure_ftoption.h` | FreeType's `ftoption.h`, then off: environment properties (`FREETYPE_PROPERTIES`), LZW, zlib, bzip2, PNG, HarfBuzz (linked or loaded at run time), Brotli, Apple's HVF, SVG glyphs, Macintosh fonts and resource-fork guessing; on: `FT_CONFIG_OPTION_DISABLE_STREAM_SUPPORT`, so faces open only from memory |
| `conjure_ftmodule.inc` | the modules: the auto-hinter, the TrueType and CFF drivers, the PostScript helpers CFF needs (`psaux`, `psnames`, `pshinter`), `sfnt`, the anti-aliasing renderer and the two SDF renderers |

With environment properties off, every process rasterises a glyph to the same bytes, which the glyph hash test
relies on.

## The target and the component

`conjure_thirdparty_freetype` (`conjure::thirdparty::freetype`) is a static library of FreeType's base files and the
module sources above, compiled with `FT2_BUILD_LIBRARY`, hidden C visibility, and the two configuration headers as
public definitions. Its include directories are `SYSTEM`, so its headers never trigger the engine's warnings.

Only `conjure_freetype` links it (`engine/src/text/freetype/CMakeLists.txt`). FreeType declares its API with default
visibility, which the hidden preset does not override, so the component hides FreeType at link time: GNU ld and lld
take the archive with `--exclude-libs`, ld64 exports only the component's two entry points, and MSVC exports nothing
without `dllexport`. `tools/check_distribution_symbols.py` checks the component library beside the runtime as well.
Two dependency rules hold the split: `conjure_freetype` must not link `conjure_shared` or `conjure_core`, and
`conjure_shared` must not hold `conjure_thirdparty_freetype`. `tools/check_style.py` lists `ft2build` and
`freetype/` among its third-party include roots, so they take angle brackets, and
`tests/text/test_freetype_includes.cpp` fails when a FreeType header is included outside the component's folder.

## Licences

FreeType is offered under two licences, the FreeType License and the GPL version 2; the engine takes the FreeType
License. Its notice is registered beside the pin as `SCOPE RUNTIME COMPONENT freetype` with three licence files:

| File | Covers |
|---|---|
| `docs/FTL.TXT` (in the archive) | FreeType under the FreeType License |
| `third_party/licenses/freetype_fthash.txt` | `src/base/fthash.c`, under its own MIT licence |
| `third_party/licenses/freetype_harfbuzz.txt` | `src/autofit/ft-hb-ft.c`, under HarfBuzz's Old MIT licence, which the auto-hinter includes even though HarfBuzz is off and its code compiles to nothing |

The FreeType License asks for a credit in the documentation of software built on it. The notice's note carries it:
that the software is based in part on the work of the FreeType Team, and the copyright line of the FreeType Project,
with the licence each file is under.

`COMPONENT freetype` keeps FreeType out of `THIRD_PARTY_NOTICES.txt`. The configure writes its entry to the
component's own notice fragment, `notices/THIRD_PARTY_NOTICES.freetype.txt` in the build tree, which opens with the
heading `Optional component: conjure_freetype (<library file>)`
([Optional runtime components](index.md#optional-runtime-components)). The tracked `THIRD_PARTY_NOTICES.md` lists
FreeType with the scope Runtime.

## Where it ships

| Place | What |
|---|---|
| a build tree | `conjure_freetype` beside every executable that links the text module, and the fragment beside the runtime notices of each target that ships them |
| the editor package | the component and its fragment beside the editor, which loads it at startup, and again in `player/`, from which an export copies it |
| an exported game | the component and its fragment only when the cook holds a DYNAMIC font |

The font type's export inspector names the `freetype` component for every DYNAMIC family. The export then copies
`conjure_freetype` from the runtime's folder into the game, lists it in the game's `project.json` with the file
identity it recorded, appends the fragment to the game's `THIRD_PARTY_NOTICES.txt` after a blank line, and notes why
in its report, for example `conjure_freetype.dll (N bytes) ships because 'engine://fonts/inter/inter.font.json' needs
the runtime component 'freetype'`. A missing component or fragment fails the export, naming both. The exported game
loads the listed file through the runtime-loading gate, which the allowlist in
`tools/portability/runtime_components.json` names for the engine's application only.

## Bumping the pin

1. Change `freetypeVersion` and the `URL_HASH` in `third_party/CMakeLists.txt`. The configure prints the archive's
   actual hash when the recorded one no longer matches, and the version check compares the new headers with the pin.
2. Compare the new release's `ftoption.h` and module list with the two configuration files, and add any new source
   file a listed module needs to the static target.
3. Check the licence files: `docs/FTL.TXT`, and whether `fthash.c` and `ft-hb-ft.c` are still compiled under the
   licences recorded in `third_party/licenses/`. Update the copyright year in the notice's note to the release's.
4. Regenerate `THIRD_PARTY_NOTICES.md` with `tools/third_party_notices.py` and commit it with the change.
5. Run the text tests. The component's identity carries FreeType's version, so the engine and the component of one
   build always agree, and a component of the old build is refused. A new release may rasterise differently: the
   glyph hash case of `tests/text/test_glyph_pool.cpp` then fails and prints each new hash for
   `tests/text/data/dynamic_glyph_hashes.json`, and the UI visual tests, which draw the engine font through the
   component, may need their references reviewed. Look at the glyphs before accepting either.

## Related

- [The FreeType rasteriser](../../engine/text/guides/freetype-rasteriser.md): the component, its C boundary and the identity check
- [Building and Configuration](../../development/building-and-configuration.md#freetype): the fetch and the offline configure
- [Third-Party Dependencies](index.md#optional-runtime-components): optional runtime components and their notice fragments
- [Text module](../../engine/text.md)
- `third_party/CMakeLists.txt`, `engine/src/text/freetype/`, `tests/text/CMakeLists.txt`
<!-- doc-content:body:end -->
