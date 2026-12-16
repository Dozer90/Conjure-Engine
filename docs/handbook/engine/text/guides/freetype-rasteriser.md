[Engine](../../../engine.md) → [Text](../../text.md) → [Text](index.md)

# The FreeType rasteriser
<!-- doc-template:guide -->

|---|---|
| Name | The FreeType rasteriser |
| Module | Text |
| `#include` | `conjure/text/register.h` |
| Overview | [Text](../../text.md) |

<!-- doc-content:purpose:start -->
DYNAMIC glyphs are rasterised by [FreeType](../../../project-reference/third-party-dependencies/freetype.md), and
FreeType lives in **`conjure_freetype`**, a shared library that links FreeType and no engine library. The engine loads
it at startup as a **runtime component**, a library it loads only where a game needs it, and
`install_freetype_component()` from `conjure/text/register.h` checks the library's identity and makes it the
process's glyph rasteriser, the one [the glyph pool](glyph-pool.md) draws through. This page covers that call, the C
boundary the component exports, the identity check, and what the component asks of FreeType.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/core/dynamic_library.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/text/register.h"

#include <filesystem>

using namespace conjure;

// The engine's startup: the runtime-loading gate, the library, then the identity check and install.
core::result<core::dynamic_library> load_freetype_component(const std::filesystem::path &file) {
    CONJURE_TRY(core::runtime_loading::admit(core::runtime_component::FREETYPE, file));
    CONJURE_TRY_ASSIGN(core::dynamic_library library, core::dynamic_library::load(file));
    CONJURE_TRY(text::install_freetype_component(library));
    return library;     // keep it loaded until uninstall_glyph_rasteriser()
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Make a loaded `conjure_freetype` the glyph rasteriser | `text::install_freetype_component(library)` |
| Remove it before the library unloads | `text::uninstall_glyph_rasteriser()`, after the glyph pools are gone |
| Know whether an export ships the component | the font type's export inspector: a DYNAMIC font names `FREETYPE_COMPONENT` |
| Build a second copy of the component | `conjure_add_freetype_component(<target> <hash>)` in CMake |
| Find where the engine loads it | [Running the engine](../../engine/guides/running-the-engine.md#runtime-components) |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
| Name | Value | Meaning |
|---|---|---|
| `FREETYPE_COMPONENT` | `"freetype"` | the runtime component's name, as exports and `project.json` list it; equal to `core::runtime_component_name(core::runtime_component::FREETYPE)` |
| `CONJURE_FREETYPE_INTERFACE_VERSION` | 1 | the version of the C boundary below |
| `CONJURE_FREETYPE_INTERFACE_HASH` | 16 hexadecimal digits | the first 16 digits of the SHA-256 of the boundary header, generated at configure |
| `CONJURE_FREETYPE_VERSION_*` | 2, 15, 0 | the FreeType version the build pins |

`install_freetype_component()` answers:

| Error | When |
|---|---|
| `INVALID_ARGUMENT` | the `dynamic_library` holds no loaded library |
| `FONT_RASTERISER_MISMATCH` | the library lacks either entry point, or its identity differs from the engine's; the message names both identities |
| `OUT_OF_MEMORY` | the identities match but the component cannot start; its reason is logged first |
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Why a component

FreeType is a large C library that only DYNAMIC text needs, so the engine does not link it. A game whose fonts are
all baked ships without it, and the export copies `conjure_freetype` and its credit only when a cooked font is DYNAMIC
([Fonts and import](fonts-and-import.md#the-export-inspector)). The component links no engine library either, so it
loads into any process, test executables that replace the global allocation functions included, and the engine's
shared library holds no FreeType. Two dependency rules in the component's CMake file hold both sides to that.

> [!NOTE]
> FreeType declares its API with default visibility, which a hidden preset does not override. The component hides
> every FreeType symbol (`--exclude-libs` of the FreeType archive with GNU ld and lld, an export list of the two entry
> points with ld64; MSVC exports nothing it is not told to), so a process that already holds another FreeType never
> binds the component's calls to it.

## The C boundary

The component and the engine share one private header, `engine/src/text/freetype/freetype_component.h`, and only C
types cross it. The library exports two C symbols:

- `conjure_freetype_identity()` returns the component's **identity record**: the interface version, the interface
  hash and FreeType's major, minor and patch versions. The record's layout and this function never change, so a
  caller can read the identity of a library of any build before it knows that build's interface.
- `conjure_freetype_create(services, expected)` takes the **services** the loading process lends and the identity the
  caller expects, and returns the **function table**, or null after logging the reason through the services.

The services are four members: a `user_data` pointer, `allocate(size, alignment)`, which returns null when out of
memory, `free`, which accepts null, and `log(level, message)` with levels INFO (0), WARNING (1) and ERROR (2). The
component allocates every byte through them, FreeType's own memory included, and frees through them what it
allocated, so the loading process counts all of it and neither side releases a block the other made. The engine lends
`core::memory::tracked_allocate()` and `tracked_free()`, and logs the messages in the `text` category.

The function table holds its size, the interface version, the instance and these functions:

| Function | Does |
|---|---|
| `create_context`, `destroy_context` | one FreeType library; contexts may be created from several threads at once |
| `create_face`, `destroy_face` | a face of the first font of a font program, in memory the caller keeps alive until the face is destroyed |
| `measure_glyph` | the image a glyph needs: its width and height (0 x 0 without ink) and the position of its top left pixel from the pen, x right and y up |
| `render_glyph` | the glyph's one-byte coverage into the caller's buffer, rows top first, `pitch` bytes apart |
| `destroy_instance` | the component itself |

A glyph request names the glyph index, the em size in pixels, a shift to the right in `[0, 1)` pixels (the subpixel
phase) and the hinting, LIGHT (0) or NONE (1). A context, and every face made from it, is used by one thread at a
time. The caller destroys every face before its context and every context before the instance.

Each function returns 0 on success, otherwise a FreeType error code: `0x06` ("invalid argument") for a null pointer, a
size, shift or hinting out of range, or a buffer or pitch too small for the image, refused before a byte is written;
`0x10` ("invalid glyph index") for a glyph past the font's last; and `0x02` ("unknown file format") for an empty
program or a font without outlines.

## The identity check

The identity is what makes two builds compatible: an engine loads only a component whose identity equals its own, all
of it.

- The **interface version** changes when the boundary changes on purpose.
- The **interface hash** is the first 16 hexadecimal digits of the SHA-256 of the boundary header. CMake computes it at
  configure, configures again when the header changes, and writes it with FreeType's version into a generated header
  that both the component and `conjure_text` include. Any edit to the header, a comment included, gives a new hash.
- The **FreeType version** is the pinned one, read from FreeType's own headers in the component and from the build's
  pin in the engine.

`install_freetype_component()` checks in this order: the library is loaded, it exports both entry points, and its
identity equals the engine's. Only then does it call `conjure_freetype_create()`, which checks the identity again and,
when they differ, logs both through the services from a stack buffer, allocating nothing. A refusal names the library
by its file name:

```
conjure_freetype.dll is a conjure_freetype component of another build: it is interface 1 (hash <16 digits>,
FreeType 2.15.0), and this engine expects interface 1 (hash <16 digits>, FreeType 2.15.0)
```

A refusal leaves the installed rasteriser as it was. A component that passes replaces any rasteriser installed before;
the glyph pools of the applications that hold the component pick it up at their next `begin_frame()`. Only a holder's
pool takes the rasteriser: the UI subsystem of an application that does not hold `conjure_freetype` sets
`glyph_pool_desc::installedRasteriser` to false, so its pool never uses a library it cannot keep loaded ([The glyph
pool](glyph-pool.md#the-rasteriser-the-pool-uses)).

## How the engine loads it

The engine's application loads its runtime components after it mounts the file systems and before it registers any
asset type ([Running the engine](../../engine/guides/running-the-engine.md#runtime-components)):

- a run from sources loads `conjure_freetype` from the executable's folder; a component that is missing or refused is
  one ERROR, and DYNAMIC text then draws nothing;
- a cooked game loads it only when its `project.json` lists it, from the listed file, through the runtime-loading gate
  ([`runtime_loading.h`](../../core/runtime-loading.md)), and stops with `RUNTIME_COMPONENT_FAILED` when it does not
  load;
- the loaded library is held per process: a second application in the process uses it too, and the last to stop
  uninstalls and unloads it.

The engine's application is the one place in the engine that loads the component; the portability check holds it to
that site and to its `admit()` call.

> [!WARNING]
> Shutdown is in this order: destroy the glyph pools (the UI subsystem's), call `text::uninstall_glyph_rasteriser()`,
> then unload the library. A pool keeps the rasteriser's contexts and faces until its next `begin_frame()` or its
> destruction, and a context keeps the component's instance, so unloading earlier would leave code running from an
> unloaded library.

## What FreeType is asked

- **One FreeType library per context.** A context is an `FT_Library` made with `FT_New_Library` over an `FT_Memory`
  that calls the services, with FreeType's default modules added. `FREETYPE_PROPERTIES` from the environment is never
  read, so a player's environment cannot change how glyphs look.
- **Faces from memory.** `FT_New_Memory_Face` over the font program the cooked family holds. A face that is not
  scalable is refused.
- **Sizes.** The em is set in 26.6 fixed point at 72 dpi, so one point is one pixel, up to 16384 pixels.
- **Subpixel phases.** The shift is a translation of the outline (`FT_Set_Transform`), so four phases of one glyph are
  four renderings, not one image moved.
- **Hinting.** LIGHT loads with `FT_LOAD_TARGET_LIGHT`, FreeType's light hinting, which hints vertically only; NONE
  loads with `FT_LOAD_NO_HINTING`. Embedded bitmaps are never used (`FT_LOAD_NO_BITMAP`), and every glyph
  renders in `FT_RENDER_MODE_LIGHT` to eight-bit gray.
- **Measure, then render.** A face keeps the last glyph it loaded, so the pool's `measure_glyph` followed by
  `render_glyph` for the same request loads the outline once.

FreeType is built with a fixed module list (TrueType, CFF, the PostScript helpers, the autohinter, the smooth
rasteriser and the SDF renderers) and without compression, PNG, HarfBuzz, Brotli, SVG or Mac resource forks; the
[FreeType page](../../../project-reference/third-party-dependencies/freetype.md) lists the options.

## What the glyph pool sees

The engine adapts the function table to the module's private rasteriser interface
(`engine/src/text/glyph_rasteriser.h`), and turns FreeType's codes into engine errors, which the pool logs once per
font and draws as the tofu box:

| Case | Error |
|---|---|
| a face that FreeType cannot open | `FONT_FACE_INVALID`, "FreeType cannot read the font program of N bytes (FreeType error 0x..)" |
| a glyph that FreeType cannot measure or render | `FONT_FACE_INVALID`, "FreeType cannot rasterise glyph G at S px (FreeType error 0x..)" |
| an image wider or taller than 65535 pixels | `FONT_FACE_INVALID` |
| a context that cannot be made | `BACKEND_FAILURE`; the pool asks again next frame |

## Building and testing the component

`engine/src/text/freetype/CMakeLists.txt` defines `conjure_add_freetype_component(<target> <interface hash>)`, which
builds a copy of the component whose identity carries the given hash, and calls it once for `conjure_freetype` with
the real hash. `conjure_text` depends on `conjure_freetype` without linking it, so every executable that links the
module finds the component beside it. The text tests build a second copy, `conjure_freetype_altered`, with another hash
in its own folder, to prove the engine refuses it.

The component's tests (`tests/text/test_freetype_component.cpp`) load the real library and check its identity and
exports, that it allocates only through the services and frees all of it, that a subpixel shift moves the ink, that a
mismatched caller is refused with both identities logged, the refusal corpus of error codes, and 10,000 randomly
mutated copies of a font that each open, rasterise or are refused without a leak (labelled `slow`).
`tests/text/test_freetype_includes.cpp` fails when a FreeType header is included outside the component's folder.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `result<void> install_freetype_component(const core::dynamic_library &library)` | check a loaded `conjure_freetype` and make it the process's glyph rasteriser; main thread, between frames |
| `void uninstall_glyph_rasteriser() noexcept` | remove the installed rasteriser; DYNAMIC text then draws nothing |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [The glyph pool](glyph-pool.md), [Fonts and import](fonts-and-import.md), [Running the engine](../../engine/guides/running-the-engine.md#runtime-components), [Processes, libraries and images](../../core/guides/system.md#shared-libraries)
- 🛠 Handbook: [Text module](../../text.md), [FreeType](../../../project-reference/third-party-dependencies/freetype.md)
<!-- doc-content:related:end -->
