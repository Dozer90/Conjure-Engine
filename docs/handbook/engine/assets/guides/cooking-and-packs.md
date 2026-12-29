[Engine](../../../engine.md) → [Assets](../../assets.md) → [Assets](index.md)

# Cooking, caches and packs
<!-- doc-template:guide -->

|---|---|
| Name | Cooking, caches and packs |
| Module | Assets |
| `#include` | `conjure/assets/asset_cache.h`, `conjure/assets/asset_cooker.h`, `conjure/assets/asset_extension_desc.h`, `conjure/assets/asset_pack.h`, `conjure/assets/asset_source.h`, `conjure/assets/asset_type_registry.h`, `conjure/assets/asset_types.h`, `conjure/assets/cooked_blob.h` |
| Overview | [Assets](../../assets.md) |

<!-- doc-content:purpose:start -->
Where the bytes the manager loads come from: the cooked blob format, the editor's cache, the `asset_source`
interface that hides cache, pack and memory behind one door, the cooker that exports a pack (with the rules that
decide which content ships and the export inspectors that explain it) and the records a plugin module uses to offer
importers and asset types. Headers: `conjure/assets/cooked_blob.h`, `conjure/assets/asset_cache.h`,
`conjure/assets/asset_source.h`, `conjure/assets/asset_cooker.h`, `conjure/assets/asset_pack.h` and
`conjure/assets/asset_extension_desc.h`, with the inspector types of `conjure/assets/asset_type_registry.h`.
Everything is in `namespace conjure::assets`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example-cook-then-load-the-pack"></a>

Copied from `tests/assets/test_export_roundtrip.cpp`. The cooker needs the database and the cache the editor
already has; the runtime needs only the pack file.

```cpp
#include "conjure/assets/asset_cooker.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_pack.h"
#include "conjure/assets/asset_source.h"

#include <memory>
#include <span>
#include <utility>

using namespace conjure;
using namespace conjure::assets;

core::result<cook_report> export_game(
  asset_database &database,
  core::vfs::file_system &files,
  core::jobs::job_system &jobs,
  std::span<const asset_id> sceneRoots
) {
    asset_cooker cooker(database, *database.cache(), files, jobs);
    cook_settings settings = {};
    settings.outputDirectory = "export";                        // export/content.cpak + export/manifest.json
    settings.roots.assign(sceneRoots.begin(), sceneRoots.end()); // the closure of these is shipped
    return cooker.cook(settings);                                // all or nothing
}

core::result<void> open_runtime(core::vfs::file_system &files, core::jobs::job_system &jobs, pack_reader &reader) {
    CONJURE_TRY(reader.open(files, "export/content.cpak"));     // validates the header and the content hash
    asset_manager_desc desc = {};
    desc.jobs = &jobs;
    desc.source = std::make_unique<pack_asset_source>(reader);  // the reader must outlive the manager
    asset_manager runtime(std::move(desc));
    // register types, then load exactly as in the editor
    return {};
}
```

> [!WARNING]
> `pack_asset_source` holds a pointer to the `pack_reader` and `cache_asset_source` holds pointers to the
> `asset_cache` and the `asset_database`; they own none of them. Keep those objects alive for as long as the
> manager that uses the source, and construct them first.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Export the game's content | `asset_cooker::cook(settings)` |
| Ship a type's assets only when content uses them (fonts, UI documents) | register the type with `asset_type_flags::COOK_WHEN_REFERENCED` ([Cooked only when reached](#cooked-only-when-reached)) |
| Add roots once you know what the closure holds | `cook_settings::extendRoots` ([Adding roots from the closure](#adding-roots-from-the-closure)) |
| Credit, refuse or ask for a runtime component per cooked asset | `asset_type_desc::exportInspector`; read `cook_report::notices` and `runtimeComponents` ([Export inspectors](#export-inspectors)) |
| Load from the exported pack at runtime | `pack_reader::open()` then `pack_asset_source` as the manager's source |
| Load from the editor cache | `cache_asset_source(cache, database)` |
| Feed hand-made blobs to a manager in a test | `memory_asset_source::add(blob)` |
| Search several packs (the game's, then plugins') | `composite_asset_source`, or `asset_manager::add_source()` |
| Inspect what is in a pack | `pack_reader::toc()`, `find(id)`, `name_of(entry)`, `dependencies_of(entry)` |
| Offer an importer or asset type from a plugin module | `importer_extension_desc`, `asset_type_extension_desc` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The cooked blob

A cooked blob (`conjure/assets/cooked_blob.h`) is what an importer produces, the cache stores and a loader
consumes: an 80-byte little-endian `cooked_blob_header` (magic `CJAB`, `formatVersion`, `type`, `typeVersion`,
`importerVersion`, `sourceHash`, `settingsHash`, `payloadHash`, `payloadSize`, `dependencyCount`, `flags`,
`id`), then the dependency uuids, then the payload at the next 16-byte boundary. `cooked_blob` holds the three
parts and owns its bytes.

| Signature (short) | Purpose |
|---|---|
| `cooked_blob make_cooked_blob(header, dependencies, payload)` | fills `payloadHash`, `payloadSize` and `dependencyCount` from the parts |
| `vector<byte> write_cooked_blob(const cooked_blob &)` | serialise (derived fields recomputed first) |
| `result<cooked_blob_header> parse_cooked_blob_header(bytes)` | header only; `CACHE_CORRUPT` on bad magic or format |
| `result<cooked_blob> parse_cooked_blob(bytes)` | header, sizes against the buffer and the payload hash; anything wrong is `CACHE_CORRUPT` |
| `result<cooked_blob> parse_cooked_blob(std::vector<std::byte> &&bytes)` | same validation; the buffer becomes the payload, with no second allocation |
| `u64 hash_bytes(bytes)` | the 64-bit content hash used everywhere in the module |
| `header.payload_offset()` / `header.total_size()` | layout helpers for a consistent header |

The payload layout belongs to the module that owns the type; the convention is a fixed header struct followed
by raw arrays. You only build blobs by hand in tests (`memory_asset_source`); importers return payload bytes
and the database writes the blob.

## The cache

`asset_cache` (`conjure/assets/asset_cache.h`) stores one blob per asset under
`<cacheRoot>/<platform>/blobs/<xx>/<uuid>.cab` (`xx` = the first two hex characters of the uuid). Every write goes to a
`.tmp` sibling and is renamed into place (a staged blob waits under that same name, so `remove_temporaries()` clears
what a crash left of either, and one process at a time imports into a cache); every read validates the whole blob. The
database owns the cache (`database.cache()`); tools read it directly.

| Signature (short) | Purpose |
|---|---|
| `asset_cache(fs, cacheRoot, platform)` / `root()` / `platform()` / `blob_path(id)` | layout |
| `bool contains(id)` | a file exists (not validated) |
| `result<cooked_blob_header> read_header(id)` / `result<cooked_blob> read(id)` | `CACHE_MISS` when absent, `CACHE_CORRUPT` on any validation failure, including a header that names another uuid |
| `result<void> write(blob)` | atomic: stages, commits, and discards on a failed commit; it replaces a blob staged under the same id |
| `result<void> write_staged(blob)` / `result<void> commit_staged(id)` / `void discard_staged(id)` | write a blob beside the cached one, put it in place later, or drop it: an import stages every file of a source before it replaces any. A failed `write_staged` leaves nothing; a failed `commit_staged` leaves the staged file for another commit or a discard, and the cached blob as it was |
| `static bool is_valid(header, cache_expectation)` | the staleness rule: `type`, `typeVersion`, `importerVersion`, `sourceHash`, `settingsHash` and the current format version must all match |
| `result<void> remove(id)` / `result<u32> remove_temporaries()` / `result<void> clear()` | maintenance (`clear()` empties this platform only) |

> [!NOTE]
> The cache is disposable. Delete `.conjure/cache` and the next `scan()` re-imports everything; nothing in it
> is committed to version control. Each platform has its own blob directory, so a Windows and a Linux build of
> the editor can share a checkout.

## Sources

`asset_source` (`conjure/assets/asset_source.h`) is the interface the load pipeline reads blobs through, so the
editor, the runtime, plugin packs and tests all run the same code: `contains(id)`, `type_of(id)`,
`find_by_path(assetPath)` and `read(id)`, which returns a validated blob or `NOT_FOUND`, `CACHE_MISS`,
`CACHE_CORRUPT` or `PACK_CORRUPT`. `read()` may be called from any thread.

| Source | Backed by | Use |
|---|---|---|
| `cache_asset_source(cache, database)` | the editor cache and database | editor and development builds; a record whose status forbids loading (`META_INVALID`, `NO_IMPORTER`, `CYCLIC_DEPENDENCY`, `MISSING_SOURCE`) fails `read()` with that code |
| `pack_asset_source(reader)` | an opened `pack_reader` | the shipped game |
| `memory_asset_source` | blobs added with `add(blob, assetPath)`; `remove(id)`, `size()` | tests and tools |
| `composite_asset_source` | other sources, searched in the order added with `add(source)` | the project pack first, then plugin packs |

`asset_manager::swap_source()` replaces the primary source (the editor switches from cache to a pack preview
this way; loaded payloads stay, and a read in flight finishes on the old source first) and `add_source()`
appends a secondary one searched after the primary.

## The cooker

`asset_cooker` (`conjure/assets/asset_cooker.h`) produces the export pack from the database and the cache.
`cook(settings)` scans, computes the closure (the `roots`, plus `alwaysInclude`, plus the `engine://` assets, plus every
record under `rootPrefixes`; or every record when `includeAll` is set; types flagged `COOK_WHEN_REFERENCED` and the
starting shapes and skies are [cooked only when reached](#cooked-only-when-reached)), imports whatever is stale
(recomputing the closure after each round, since an import can change a source's dependencies; each source is imported
at most once per cook), asks `extendRoots` for more roots, drops types flagged `EXCLUDE_FROM_PACK`, re-verifies every
blob, runs each member's export inspector and writes `content.cpak` (and `manifest.json` unless `writeManifest` is
false) into `outputDirectory`.

If you use a scan to choose roots, pass its report to `cook_scanned()` to avoid a second scan.
For a [windowed export](database-and-import.md#windowed-export), scan and cook the same
`cook_snapshot` on one worker. Its `cook_control::main` callback must finish or stop the indexed
operations on the host thread before returning. A false return from `progress` asks the cook to stop.

It is **all or nothing**. If any member of the final closure fails, or an export inspector refuses one, the call fails
with `IMPORT_FAILED`, nothing is written and `last_report().failures` lists every failing asset with its path and
message. The message is the importer's or the inspector's, or a sentence that says what is wrong with the record and what
to do, since an export shows it to the maker of the game:

| The record | What the message says |
|---|---|
| `MISSING_SOURCE` | the file is gone; or it has another id now, because its `.meta` was lost or cannot be read; or, for a sub-asset whose source is there, that the `.meta` is out of date |
| `CYCLIC_DEPENDENCY` | the asset leads back to itself, with the shortest loop through it as asset paths, the first ten of them and how many more |
| `NO_IMPORTER` | the engine cannot read this kind of file |
| `META_INVALID` | the `.meta` is missing or damaged |
| `DUPLICATE_UUID` | the `.meta` has the id of another asset, which it names |

An error that `extendRoots` returns fails the call with that error, also writing nothing. An asset that only
an older version of the graph referenced (a texture deleted and replaced in its material) does not fail the cook.
With `includeAll`, a stray file no importer handles and a source deleted from disk do not fail it either: they are
left out and listed in `warnings`. A corrupt or duplicate `.meta`, a dependency cycle or a failed import still fail
an `includeAll` cook. The files of an importer whose `never_packed()` is true (scripts, the UI's contracts manifest) are
left out before any of that, under `includeAll` and `rootPrefixes` alike, with no warning: no pack holds them, so a
script copied together with its `.meta` stops no export. One that `roots` or `alwaysInclude` names is taken as any other
record.

| `cook_settings` | Meaning |
|---|---|
| `outputDirectory` | where the two files go (required) |
| `platform` | informational; the database's cache platform is what gets cooked |
| `roots` / `alwaysInclude` | the assets to ship and the assets to ship even if nothing references them |
| `extendRoots` | a `cook_extend_roots` callback that adds roots from the closure reached so far; empty, the closure of the roots is the cook ([Adding roots from the closure](#adding-roots-from-the-closure)) |
| `rootPrefixes` / `skipPrefixes` | asset path prefixes: every record under a root prefix ships, and none under a skip prefix does unless something names or needs it. Under a root prefix, a `NO_IMPORTER` or `MISSING_SOURCE` record, a file without a `.meta` that no importer reads, and a record of a `COOK_WHEN_REFERENCED` type that nothing reaches are left out with a warning. The export skips `modules://` and adds `modules://<name>/` for each module it ships |
| `includeAll` | ship every record instead of a closure; `NO_IMPORTER` and `MISSING_SOURCE` records are skipped with a warning (`'<path>' skipped: record is NO_IMPORTER`); one that `roots` or `alwaysInclude` names or a shipped asset depends on still fails the cook. A record of a `COOK_WHEN_REFERENCED` type ships only when reached or named here too, and so do the starting shapes and skies |
| `writeManifest` | also write `manifest.json` (default true) |

| `cook_report` | Meaning |
|---|---|
| `assetCount`, `packBytes`, `duplicatesRemoved`, `contentHash` | what the pack holds |
| `failures` | `cook_failure { id, assetPath, message }` for every asset that failed the cook, and for an inspector's refusal |
| `warnings` | what was left out without failing the cook |
| `notices` | the export inspectors' notices, sorted, each once |
| `runtimeComponents` | `cook_runtime_component { component, firstMember, assetPath }`: each runtime-loaded component a member needs, sorted by `component`, each once, with the first member in uuid order that needs it |

`last_report()` returns the report of the last `cook()`, whether it succeeded or not.

> [!TIP]
> Cook from the scenes you ship, not with `includeAll`. The closure follows the dependency lists importers
> declared, so unreferenced test content stays out of the pack, and two cooks of the same content are
> byte-identical (no timestamps, no absolute paths), which makes exports diffable.

### Cooked only when reached

Every `engine://` record is normally a root of a cook, because engine content is small and a game may name it from
anywhere. There are two exceptions, and `includeAll` skips both the same way:

- **A type registered with `asset_type_flags::COOK_WHEN_REFERENCED`** (`conjure/assets/asset_types.h`): its records ship
  only when the closure of the roots reaches them, or when `roots` or `alwaysInclude` name them. The font and UI types
  use the flag, so the engine font, or a project font that nothing uses, never ships. A type sets it with the rest of
  its flags ([Registering](database-and-import.md#registering)).
- **The starting library**, everything below `engine://shapes/` and `engine://skies/`: every project can use these
  shapes and skies, and a game ships only those its content reaches, those the settings name, and those under a root
  prefix. An empty game holds none.

A record's type is known only once it has been imported, so the cook first imports the stale candidates whose status can
cook. The candidates are the engine records outside the starting library and the records under `rootPrefixes`, or with
`includeAll` every record that is neither named nor left out.

| A candidate... | Result |
|---|---|
| of a flagged type that the closure reaches, or that `roots` or `alwaysInclude` names | cooked like any member |
| of a flagged type that nothing reaches | left out without a word, or under a root prefix with a `warnings` entry and a WARN: `'<path>' not cooked: its type ships only when something references it` |
| whose import fails, and that the final closure reaches | a cook failure with the importer's message |
| whose import fails, and that nothing reaches (its type is flagged, known from an earlier import) | left out; a `warnings` entry and a WARN: `'<path>' not cooked: nothing reaches it and its import failed: <message>` |
| that cannot cook (`META_INVALID`, `DUPLICATE_UUID`, ..., and without `includeAll` also a `NO_IMPORTER` or `MISSING_SOURCE` record of the engine's content) | not imported, so its type stays unknown: it stays a root and fails the cook with the message for its status ([The cooker](#the-cooker)) |

### Adding roots from the closure

Some roots are known only once the closure is: the font a UI's text falls back to ships only when the cook holds a
label with no font of its own. `cook_settings::extendRoots` is called with the closure once it is stable (nothing
left to import), as a span in uuid order, on the main thread. It returns more roots, or none. The cook adds the new
ones, computes the closure again (importing what the new roots bring) and calls the callback again, until it names
nothing new. A root it names a second time is not new, so a callback that gives the same answer every time ends the
loop.

```cpp
#include "conjure/assets/asset_cooker.h"

#include <algorithm>
#include <span>
#include <vector>

using namespace conjure;
using namespace conjure::assets;

// Cooks the closure of 'scene' and, when that closure holds 'hud', the font the HUD's text falls back to.
core::result<cook_report> cook_game(asset_cooker &cooker, asset_id scene, asset_id hud, asset_id defaultFont) {
    cook_settings settings = {};
    settings.outputDirectory = "export";
    settings.roots = {scene};
    settings.extendRoots = [&](std::span<const asset_id> closure) -> core::result<std::vector<asset_id>> {
        if (!std::binary_search(closure.begin(), closure.end(), hud)) {
            return std::vector<asset_id>{};                       // nothing new: this closure is the cook
        }
        if (defaultFont.is_null()) {
            return core::error(core::error_code::INVALID_ARGUMENT, "the HUD's text has no font");
        }
        return std::vector<asset_id>{defaultFont};                // cooked with its own dependencies
    };
    return cooker.cook(settings);
}
```

> [!WARNING]
> An id the callback returns that the database does not know fails the cook with `NOT_FOUND`, as an unknown root
> does, and writes nothing. An error the
> callback returns fails `cook()` with that error, adds one entry with the error's text to
> `last_report().failures` and writes nothing: this is how an export refuses content it cannot ship. The engine's
> export runs its font-use analysis this way (C++ guide:
> [Export and diagnostics](../../engine/guides/export-and-diagnostics.md#the-game-ui-in-an-export)).

### Export inspectors

A type can explain its export. `asset_type_desc::exportInspector` (`conjure/assets/asset_type_registry.h`) is an
`asset_export_inspector`: a function that takes a member's `cooked_blob` (the payload as the pack will hold it) and
its asset path, and returns an `asset_export_inspection`. Before the pack is written, the cooker calls it for every
member of the type, on the main thread. It reads cooked data only, so its answer is deterministic.

| `asset_export_inspection` | Effect |
|---|---|
| `notices` | added to `cook_report::notices`: text the export must carry, such as a licence to credit. The engine's export writes them into `CONTENT_NOTICES.txt`, each one's first line as its heading |
| `refusal` | not empty: the member must not ship. It becomes a `cook_failure` with this message, the cook fails with `IMPORT_FAILED`, logs the message as an ERROR and writes nothing |
| `runtimeComponents` | the ids of the runtime-loaded components the member needs at run time, added to `cook_report::runtimeComponents`. Name only a component the engine ships: today that is `freetype`, which the font type names for a `DYNAMIC` family; the engine's export refuses an id it does not know |

An empty inspection says nothing, and a type without an inspector ships unexamined. The font type's inspector credits
each cooked family's licence, refuses a font its licence does not let a game ship, and asks for `freetype` when the
family is `DYNAMIC`.

```cpp
#include "conjure/assets/asset_type_registry.h"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

using namespace conjure;
using namespace conjure::assets;

// 'dialogue_asset' and 'dialogue_loader' as in Database, importers and hot reload.
asset_export_inspection inspect_dialogue(const cooked_blob &blob, std::string_view assetPath) {
    asset_export_inspection inspection = {};
    if (blob.payload.empty()) {
        inspection.refusal = std::string(assetPath) + " has no lines";      // the cook fails, nothing is written
        return inspection;
    }
    inspection.notices.push_back("Dialogue (" + std::string(assetPath) + ")\nWritten for this game, CC BY 4.0");
    return inspection;
}

core::result<void> register_dialogue_type(asset_type_registry &types) {
    asset_type_desc desc = make_asset_type_desc<dialogue_asset>(
      std::make_unique<dialogue_loader>(), 1, asset_type_flags::COOK_WHEN_REFERENCED
    );
    desc.exportInspector = &inspect_dialogue;
    return types.register_type(std::move(desc));
}
```

> [!IMPORTANT]
> A type flagged `EXCLUDE_FROM_PACK` cannot have an inspector: the cooker never reads its members, so it would never
> run, and `register_type()` refuses the description with `INVALID_ARGUMENT`.

## Packs

`content.cpak` (`conjure/assets/asset_pack.h`) is a 64-byte `pack_header` (magic `CPAK`, `formatVersion`,
`entryCount`, the offsets of the TOC, dependency table, string table and blobs, and a `contentHash` of every
byte after the header), a TOC of 72-byte `pack_toc_entry` records sorted by uuid, the dependency table, a string
table of asset paths and the payloads, 16-byte aligned with identical payloads stored once. The runtime never
needs `manifest.json`; it is a JSON array of `{uuid, type, name, size, hash, dependencies[]}` for tools.

| Signature (short) | Purpose |
|---|---|
| `pack_writer::add(blob, assetPath)` | re-verifies the payload hash; `ALREADY_EXISTS` for a repeated uuid |
| `vector<byte> build(pack_stats &)` / `result<pack_stats> write(fs, packPath)` | serialise (sort, dedup through a hash, the layout from sizes, then one write into a buffer of the final size); write atomically |
| `string build_manifest()` / `result<void> write_manifest(fs, path)` | the manifest |
| `pack_reader::open(fs, packPath)` / `open_bytes(bytes)` / `is_open()` | validates magic, version, zero header flags and padding (the content hash does not cover the header), table bounds, TOC order, names that fit the string table and the content hash; `PACK_CORRUPT` on any failure |
| `const pack_toc_entry *find(id)` / `find_by_name(assetPath)` | binary search over the TOC; by recorded path, a binary search over a name index built at open (the first entry in uuid order when several share a name) |
| `result<cooked_blob> read(entry)` | positional read of one payload, hash checked |
| `toc()` / `dependencies_of(entry)` / `name_of(entry)` / `content_hash()` / `header()` | inspection |

> [!CAUTION]
> A pack that fails validation at `open()` is refused as a whole (`PACK_CORRUPT`); the runtime does not start
> on a partially written or modified pack. Always let `pack_writer::write()` or the cooker produce the file; both
> write to a temporary and rename.

A type's version is not part of that validation. Each TOC entry records the `typeVersion` its blob was cooked
with, and the load pipeline compares it with the version the type is registered with. A pack cooked before a
type's `version` was bumped therefore opens, and only its entries of that type fail: each ends `FAILED` with
`TYPE_VERSION_MISMATCH` when it is loaded, and every other entry loads as usual (C++ guide:
[Referencing and loading](referencing-and-loading.md#fallbacks-errors-and-queries)). Cook the pack again after
bumping a version; the cache counts the old blobs as stale, so the cook re-imports them.

### What a pack costs

Allow memory for the input blobs and a complete pack buffer even with `pack_writer::write_in_pieces()`.
Its callback counts bytes twice, once for assembly and once for writing. With a callback, native output
writes the temporary file in pieces of at most 1 MiB. Other file systems report the write in one go.
Return false to cancel before the temporary replaces the earlier pack.

A game that opens its pack reads every byte once, because the content hash covers all of it, but keeps only the tables:
`pack_reader::open()` reads them whole and passes the payloads through the hash `pack_reader::HASH_CHUNK_SIZE` (256 KiB)
at a time, and `open_bytes()` hashes the buffer where it lies and copies only the tables. A start therefore needs the
tables in memory, not a second copy of the pack. Payloads are read later, one at a time, as `read()` asks for them.

## Extension records for plugin modules

A plugin module cannot call `register_type()` itself at load time; it publishes trivially copyable records
(`conjure/assets/asset_extension_desc.h`) under the extension points `"assets.importer"` and `"assets.type"`,
and the engine's assets consumer instantiates and registers them on attach. Copied from
`tests/assets/test_asset_extension_desc.cpp`:

```cpp
#include "conjure/assets/asset_extension_desc.h"
#include "conjure/assets/binary_asset.h"

#include <memory>

using namespace conjure;
using namespace conjure::assets;

// A module offering the built-in binary type would publish these two records; your own importer
// and loader (see the previous page) slot in the same way.
std::unique_ptr<asset_importer> create_binary_importer() {
    return std::make_unique<binary_importer>();
}

std::unique_ptr<asset_loader> create_binary_loader() {
    return std::make_unique<binary_loader>();
}

constexpr importer_extension_desc BINARY_IMPORTER = {"conjure.assets.binary", &create_binary_importer};
constexpr asset_type_extension_desc BINARY_TYPE = {
  "conjure.assets.binary", binary_importer::VERSION, asset_type_flags::NONE, &create_binary_loader
};

core::result<void> attach(asset_type_registry &types, importer_registry &importers) {
    CONJURE_TRY(register_asset_type_extension(types, BINARY_TYPE));       // engine plumbing calls these
    return register_importer_extension(importers, BINARY_IMPORTER);
}
```

`importer_extension_desc { const char *id; unique_ptr<asset_importer> (*create)(); }` and
`asset_type_extension_desc { const char *name; u32 version; asset_type_flags flags; unique_ptr<asset_loader> (*createLoader)(); }`.
Registration fails with `INVALID_ARGUMENT` when the factory is missing, returns nothing or produces an importer or loader whose id or
type does not match the record. The module system chapter explains how records reach the engine: 🛠 Handbook: [Module
system](../../../extensions/module-system.md).
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `cooked_blob_header`, `cooked_blob`, `make_cooked_blob`, `write_cooked_blob`, `parse_cooked_blob[_header]`, `hash_bytes` | the cooked format |
| `asset_cache(fs, cacheRoot, platform)`: `read`, `read_header`, `write`, `write_staged`, `commit_staged`, `discard_staged`, `contains`, `is_valid`, `remove`, `remove_temporaries`, `clear` | blob storage per platform |
| `asset_source`: `contains`, `type_of`, `find_by_path`, `read`; `memory_asset_source`, `cache_asset_source`, `pack_asset_source`, `composite_asset_source` | blob providers |
| `asset_cooker(database, cache, fs, jobs)`: `result<cook_report> cook(const cook_settings &)`, `last_report()` | export |
| `using cook_extend_roots = function<result<vector<asset_id>>(span<const asset_id> closure)>` | `cook_settings::extendRoots`: more roots from a stable closure |
| `cook_report::notices`, `cook_report::runtimeComponents` (`cook_runtime_component`) | what the export inspectors said |
| `using asset_export_inspector = function<asset_export_inspection(const cooked_blob &, string_view assetPath)>` | `asset_type_desc::exportInspector`: notices, a refusal and runtime components per cooked member |
| `pack_writer`: `add`, `build`, `write`, `build_manifest`, `write_manifest`; `pack_reader`: `open`, `open_bytes`, `find`, `find_by_name`, `read`, `toc` | the pack |
| `register_importer_extension(importers, desc)` / `register_asset_type_extension(types, desc)` | plugin records |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Assets](index.md), [Referencing and loading](referencing-and-loading.md)
- C++ guide: [Database, importers and hot reload](database-and-import.md): the importers that produce blobs and the database that decides what is stale
- C++ guide: [Export and diagnostics](../../engine/guides/export-and-diagnostics.md): how the engine's export uses
  `extendRoots`, the notices and the runtime components
- C++ guide: [Files and the virtual file system](../../core/guides/files.md), [Glossary](../../../project-reference/glossary.md)
- 🛠 Handbook: [Assets module](../../assets.md): cache validation, cooker determinism, pack layout
- 🛠 Handbook: [Module system](../../../extensions/module-system.md): how extension records are collected
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
