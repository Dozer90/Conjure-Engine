[Engine](../../../engine.md) → [Core](../../core.md)

# Files and the virtual file system
<!-- doc-template:guide -->

|---|---|
| Name | Files and the virtual file system |
| Module | Core |
| `#include` | `conjure/core/vfs/file_system.h`, `conjure/core/vfs/memory_file_system.h`, `conjure/core/vfs/mount_table.h`, `conjure/core/vfs/native_file_system.h`, `conjure/core/vfs/path_utils.h`, `conjure/core/vfs/vfs.h` |
| Overview | [Core](../../core.md) |

<!-- doc-content:purpose:start -->
Read and write game files through one interface, whether they live in a project folder on disk, in memory
or behind a `scheme://` name such as `project://scenes/main.scene`. Include `conjure/core/vfs/vfs.h` for
the whole area (`conjure::core::vfs`); it pulls in `conjure/core/vfs/file_system.h` (the interface),
`conjure/core/vfs/native_file_system.h` (a directory on disk), `conjure/core/vfs/memory_file_system.h`
(an in-memory tree), `conjure/core/vfs/mount_table.h` (routes schemes to backends) and
`conjure/core/vfs/path_utils.h` (lexical path helpers).
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/core/vfs/vfs.h"

#include <filesystem>
#include <memory>

using namespace conjure;
using namespace conjure::core;

result<void> mount_project(vfs::mount_table &mounts, const std::filesystem::path &projectRoot) {
    CONJURE_TRY(mounts.mount("project", std::make_shared<vfs::native_file_system>(projectRoot)));
    CONJURE_TRY(mounts.mount("cooked", std::make_shared<vfs::memory_file_system>()));
    return {};
}

result<std::string> load_scene_text(vfs::file_system &files) {
    return files.read_text_file("project://scenes/main.scene");
}

result<void> save_settings(vfs::file_system &files, std::string_view jsonText) {
    return files.write_text_file("project://settings.json", jsonText);
}
```

The engine mounts `project://`, `assets://`, `engine://`, `cooked://` and `modules://` for you; game code
normally receives a `vfs::file_system &` (the mount table) and never touches `std::filesystem` directly.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Read a whole text or binary file | `files.read_text_file(path)`, `files.read_file(path)` |
| Write a file (and its parent directories) | `files.write_text_file(path, text)`, `files.write_file(path, bytes)` |
| Save so that a crash or a power cut cannot ruin the file | `files.write_file_atomic(path, bytes)` |
| Do the same for an on-disk path outside any file system root | `vfs::write_native_file_atomic(path, bytes)` |
| List or remove there, links not followed | `vfs::list_native_directory(dir)`, `vfs::remove_native_entry(path)` |
| Ask what is there, a link not followed | `vfs::native_kind_of(path)` |
| Ask whether a program keeps a file there from being replaced | `vfs::is_file_in_use(path)` |
| Move a file, a folder or a link there without replacing anything | `vfs::move_native_entry(from, to)` |
| Move or remove below a folder you trust, never through a link | `vfs::move_native_entry_below(root, from, to)`, `vfs::remove_native_entry_below(root, name)` |
| Tell a file and its state from another one without reading it | `vfs::identify_native_file(path)` |
| Make sure a power cut does not lose a file that is there | `vfs::flush_native_file(path)` |
| Keep a secret other accounts of the machine must not read | `vfs::write_private_file(path, bytes)` on an on-disk path: a new file created owner-only (mode 0600; on Windows an access control list naming the process user alone) replaces `path`; `UNSUPPORTED` on FAT and exFAT; not flushed. `vfs::is_private_file(path)` checks an existing file |
| Check a name the user typed before creating it | `vfs::path_utils::is_portable_name(name)` |
| Check or describe an entry | `files.exists(path)`, `files.stat(path)` |
| List a directory | `files.enumerate(dir, flags, callback)` |
| Move, delete, create folders | `rename()`, `remove()`, `remove_all()`, `create_directories()` |
| Read parts of a big file | `files.open_read(path)` then `file::read_at(offset, buffer)` |
| Address files as `scheme://path` | `vfs::mount_table` with `mount("project", backend)` |
| Expose a folder on disk | `vfs::native_file_system(rootPath)` |
| Fake a file system in a test | `vfs::memory_file_system` |
| Split, join or normalise a path string | `vfs::path_utils::join()`, `normalize()`, `extension()`,... |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Paths and the error contract

Paths are UTF-8 and `/`-separated. Backslashes and a leading `/` are accepted and normalised, `""` names
the root of a backend, and a bare path is relative to that root. Every backend returns the same generic
error codes, so one error-handling path works everywhere:

| Code | Meaning |
|---|---|
| `NOT_FOUND` | the path (or the source of a rename, or an unmounted scheme) does not exist |
| `INVALID_ARGUMENT` | a directory where a file is required or vice versa; the root where an entry is required; a bare path given to a mount table; a [name that is not portable](#names-of-new-files-and-folders) where an entry is created |
| `ALREADY_EXISTS` | a file sits where `create_directories()` wants a directory; a directory sits where `rename()` wants to put a file |
| `INVALID_STATE` | `remove()` on a non-empty directory (use `remove_all()`) |
| `PERMISSION_DENIED` | the backend is read-only, or the path tries to escape the root |
| `OUT_OF_RANGE` | `file::read_at()` past the end of the file |
| `IO_FAILURE` | the operating system refused, and the message carries its text as UTF-8 (on Windows in the user's language, or `Win32 error N` for a code without one); or a write or rename would replace a [read-only file](#reading-and-writing) |

> [!WARNING]
> Anything that would leave the backend root (`../x`, `/../x`, `C:/x`, `//server/x`) is
> `PERMISSION_DENIED`, even when the target exists on disk. A `native_file_system` is a sandbox: pass the
> directory you want reachable as its root instead of walking out of it.

When code outside the file system needs the real location of a file (to start a process on it or to load it as
a library), `native_file_system::to_native(path)` maps a backend path to its `std::filesystem::path` on disk. It
is checked like every other call, so it returns a `result`: the path of the root or of something below it, or
`PERMISSION_DENIED` for a path that would leave the root. The mapping is lexical, so the path does not have to
exist and a read-only instance maps paths too.

```cpp
vfs::native_file_system project(projectRoot);
CONJURE_TRY_ASSIGN(const std::filesystem::path onDisk, project.to_native("tools/bake.exe"));
// project.to_native("../elsewhere/bake.exe") is PERMISSION_DENIED
```

## Names of new files and folders

A project made on one platform must open on the others, so every backend applies one rule wherever a call
creates an entry: `write_file()`, `write_file_atomic()`, `write_text_file()`, `create_directories()` and the
destination of `rename()`. Each segment of the path must be a portable name, on every platform and whether
or not the segment exists already. Anything else is `INVALID_ARGUMENT`, and nothing is written.

| Not allowed in a name | Examples | Why |
|---|---|---|
| one of `: * ? " < > \|` | `notes.txt:draft`, `what?.txt` | Windows reserves them; a `:` would write a hidden stream of `notes.txt` |
| a control character (U+0000 to U+001F, U+007F) | a tab or a line break | invisible, and refused by Windows |
| a dot or a space at the end | `report.`, `slot 1 ` | Windows drops both: the entry would land as `report` |
| a Windows device name, in any case, with any extension | `nul`, `Aux.txt`, `com1.tar.gz` | `CON`, `PRN`, `AUX`, `NUL`, `COM1` to `COM9`, `LPT1` to `LPT9` are devices, not files |

Everything else is fine: spaces inside a name, a leading dot, several dots, any non-ASCII text
(`über.png`), names that only resemble a device (`com10`, `console`, `nulls.txt`).

```cpp
result<void> create_save_slot(vfs::file_system &files, std::string_view slotName) {
    // The same verdict the file system would give, before anything is attempted.
    if (!vfs::path_utils::is_portable_name(slotName)) {
        return make_error(error_code::INVALID_ARGUMENT, "'{}' cannot be the name of a save", slotName);
    }
    return files.create_directories(vfs::path_utils::join("project://saves", slotName));
}
```

> [!NOTE]
> Only creation is strict. `read_file()`, `open_read()`, `stat()`, `exists()`, `enumerate()`, `remove()`,
> `remove_all()` and the source of `rename()` judge no name, so an entry that already carries such a name
> (made on Linux, or by another program) can still be read, renamed to a portable name and removed.

> [!WARNING]
> `is_portable_name()` takes one name, not a path: `"saves/slot1"` is not a name. A path that starts with a
> drive letter (`a:b.txt`) is an escape and stays `PERMISSION_DENIED`.

## Reading and writing

`read_text_file()` drops a leading UTF-8 byte order mark and transcodes nothing else; `read_file()`
returns the raw bytes. Writes create missing parent directories and truncate an existing file.

```cpp
result<void> save_slot(vfs::file_system &files, u32 slot, std::span<const std::byte> state) {
    const std::string path = vfs::path_utils::join("project://saves", "slot" + std::to_string(slot) + ".bin");
    return files.write_file_atomic(path, state);
}

result<std::vector<std::byte>> load_slot(vfs::file_system &files, u32 slot) {
    const std::string path = vfs::path_utils::join("project://saves", "slot" + std::to_string(slot) + ".bin");
    return files.read_file(path);
}
```

> [!TIP]
> Use `write_file_atomic()` for anything a player would miss: save games, project files, settings. It
> writes to a temporary sibling (`<path>.tmp-<uuid>`) and swaps it into place, so a concurrent reader never
> sees a partial file. On disk it is also durable: the new contents are flushed to the storage device
> before the swap, so after a crash or a power cut the path holds either the old contents or the new ones,
> never a torn file. Two limits: a volume whose driver has no flush at all still takes the write, without
> this guarantee, and logs one warning per process; on macOS the flush is `fsync`, which hands the data to
> the drive without waiting for the drive's own write cache, so the guarantee there is only as strong as
> that cache.

> [!WARNING]
> That flush makes `write_file_atomic()` wait for the drive, typically a few milliseconds per call and far
> more on a slow one. Use it for what cannot be made again and `write_file()` for scratch output, logs and
> caches. Do not call it once per frame, and expect a loop that writes thousands of files with it to take
> seconds.

> [!WARNING]
> Replacing a file is not writing into it. `write_file_atomic()` on disk puts a new file where the old one
> was, so some files are not replaced at all and the old file's own settings do not carry over:
>
> - A read-only file is never replaced, on any platform: the call fails with `IO_FAILURE`, the message names the
>   file as read-only, and the old file stays as it was with no temporary left beside it. On Linux and macOS that
>   is a regular file whose mode has no write bit for anyone, whoever the process runs as (root included); on
>   Windows, a file with the read-only attribute. `vfs::write_native_file_atomic()` and a `rename()` onto an
>   existing file of a `native_file_system` refuse it the same way.
> - On Linux and macOS the new file gets the default permissions (`0666` less the umask). A custom mode,
>   access control lists, extended attributes and hard links are lost, and a symbolic link at the path is
>   replaced by a regular file whatever the mode of the file it named.
> - On Windows a file another program holds open without allowing deletion is not replaced either (`IO_FAILURE`,
>   the old file stays). The new file takes the permissions the folder hands down.
>
> The read-only check and the swap are two steps, so a mode changed between them is not seen.

For cancellable native output, use a temporary destination. `native_file_system::write_file_in_pieces`
reports cumulative bytes after each piece. `copy_native_file_in_pieces` reports progress before copying
and after each MiB or last fraction. Returning false gives `CANCELLED` and can leave a partial file.
For copies larger than 1 MiB the copy sets permissions but does not preserve the source write time.
For a staged copy, check the result even after the last progress update. The stream can still fail on close.
Write, flush, and close errors name the destination and give the system reason when available. On Windows the device error
takes precedence over the C runtime's more general explanation.

> [!NOTE]
> To turn text into bytes for `write_file()`, use `std::as_bytes(std::span<const char>(text))`; or call
> `write_text_file()`, which does exactly that.

### Saving to a path outside a root

`vfs::write_native_file_atomic(path, bytes)` (`conjure/core/vfs/native_file_system.h`) replaces a file at an
ordinary on-disk path the same way: a flushed temporary beside it, then one swap. Use it when the path is not
inside any `native_file_system`, for example a file named on the command line. None of the file system's path
rules apply: the path is used as given, a relative path is resolved against the working directory, and names
are not checked. Missing parent directories are created.

It answers `INVALID_ARGUMENT`, with nothing written, for an empty path, a path ending in a separator, or a
folder at the path; every other failure is `IO_FAILURE`, and the message names the file. On a failure the
temporary is removed again. Saving a JSON document with `json::document::write_file()` goes through this
function (see C++ guide: [JSON](json.md#files-and-strictness)).

Beside it, `vfs::list_native_directory(dir)` and `vfs::remove_native_entry(path)` list and remove at an on-disk
path under the same terms: the path is used as given and confined to no root. Both are link-aware: a link (a
symbolic link, broken or not, or a Windows junction) that they meet in a folder is never followed.

- `list_native_directory()` answers the entries directly in the folder, in the order the system lists them, each a
  `native_entry` with its `path` (the folder as given, then the entry's name) and its `kind`: `REGULAR_FILE`,
  `DIRECTORY`, `LINK` or `OTHER`. A link to a folder is a `LINK`, never a folder. `dir` itself may be a link to a
  folder, whose entries are listed. Nothing at `dir` is `NOT_FOUND`; a `dir` that is not a folder, or cannot be
  read, is `IO_FAILURE` naming it.
- `remove_native_entry()` removes the entry and, for a folder, everything in it, deepest first. A link is removed as
  a link, the one at `path` included, and what it points at stays. Nothing at the path is success. The first entry that
  cannot be removed ends the removal with `IO_FAILURE`, and the message names that entry and the system's reason
  (`remove '<entry>': ...`, or `list '<folder>': ...` for a folder it cannot read). What was removed before it stays
  removed, and nothing after it is touched. A path that names no entry (empty, ending in a separator, or ending in
  `.` or `..`) is `INVALID_ARGUMENT`, with nothing removed. Some versions of Windows refuse to delete a read-only file:
  with `read_only_files::REMOVE` as the second argument its attribute is cleared then and the file removed. On Linux and
  macOS what is in a folder without its owner's write permission cannot be removed; with `REMOVE` the owner gets the
  permission first.

`vfs::native_kind_of(path)` answers the kind of one entry, a link as `LINK`. `NOT_FOUND` means that the system says
nothing is there; when it cannot look (a share that does not answer, a folder that refuses it), the error is
`IO_FAILURE`, so code that deletes something because another thing is missing can tell the two apart.

`vfs::move_native_entry(from, to)` moves an entry on one volume and creates the folders above `to`. A link moves as a
link, a broken one too. It replaces nothing: something at `to` is `ALREADY_EXISTS`, nothing at `from` is `NOT_FOUND`,
and another volume is `IO_FAILURE`, never a copy. On Windows a virus scanner or an indexer can hold a file for a moment,
so a move that is refused for that reason is tried again for about half a second.

`vfs::create_native_directory(path)` makes one folder, whose parent must be there, and answers `ALREADY_EXISTS` when
anything has the name.

`vfs::move_native_entry_below(root, from, to, mode)` and `vfs::remove_native_entry_below(root, name, how)` do the same
work below a folder you trust. Their names are relative to `root`. An empty or absolute name, `.`, `..`, or a way
through a link or a junction is `INVALID_ARGUMENT`, so nothing outside `root` moves or goes. A link at the end of the
name is the entry itself.

- The move copies nothing, replaces nothing (`ALREADY_EXISTS`), and does not cross into a mounted volume. Both folders
  above the names must be there. `native_move::CHECK` says whether the move would be allowed and writes nothing, also
  when the target's folder is still missing; `native_move::COMMIT`, the default, moves; `native_move::STORE` is for a
  move into a private store of your own, and may fall back to an ordinary rename on a system that has no rename that
  refuses to replace.
- The removal succeeds when nothing is there and stops at the first failure. With `native_cleanup::ENTRY` it removes one
  name and refuses a folder that is not empty; `native_cleanup::TREE` removes the contents too, read-only files
  included.

Neither locks the folders it has checked, so another program can still swap one for a link meanwhile.

`vfs::identify_native_file(path)` answers a `native_file_identity`: the volume, the file's number on it, its size, and
its times. `same_file_and_time()` compares two of them, so you can tell that a file is still the one you saw without
reading it. `stableFileNumber` is false on a file system such as FAT, where a move can change the number.
`vfs::identify_native_directory(path)` does it for a folder, whose size and times change with its contents.

`vfs::flush_native_file(path)` has the system push a file's contents to its storage device, as `write_file_atomic()`
does with the files it writes, and with the same limits. Call it on files that another function or program wrote, before
you delete what they replace. On Windows it waits about two seconds for a file that another program holds.

`vfs::is_file_in_use(path)` says before a replacement whether it would fail. On Windows a file is in use while anybody
has it open and while it runs as a program or a loaded library; of a read-only file only the open handles are seen. On
Linux and macOS the answer is always `false`: a file in use can be replaced there, and the program that uses it keeps
the old contents. The answer holds for the moment of the call, so a replacement can still fail after it.

> [!WARNING]
> `remove_native_entry()` judges each link when its walk reaches it. Another program that replaces a folder in the
> tree with a link while the removal runs gets what that link points at removed. Use it on folders no other program
> is changing.

## Listing directories

`enumerate()` reports entries in ascending path order on every backend, so listings are deterministic.
Each callback receives the entry's path (relative to the backend root, or a full URI when going through a
mount table) and its `file_stat`. With neither `FILES` nor `DIRECTORIES` set both kinds are reported;
`RECURSIVE` descends into subdirectories.

```cpp
result<std::vector<std::string>> list_scenes(vfs::file_system &files) {
    std::vector<std::string> scenes = {};
    const result<void> listed = files.enumerate(
      "project://scenes",
      vfs::enumerate_flags::RECURSIVE | vfs::enumerate_flags::FILES,
      [&scenes](std::string_view path, const vfs::file_stat &) {
          if (vfs::path_utils::has_extension(path, "scene")) {
              scenes.emplace_back(path);
          }
      }
    );
    if (!listed.has_value()) {
        return listed.get_error();
    }
    return scenes;
}
```

`file_stat` carries `size` (bytes, 0 for directories), `writeTimeNanoseconds` (comparable within one
backend), `isDirectory` and `isRegular`.

## Random access reads

`open_read()` returns a `std::unique_ptr<vfs::file>` whose `size()` is fixed at open time and whose
`read_at(offset, buffer)` may be called from several threads at once. An offset equal to the size reads
zero bytes; one past it is `OUT_OF_RANGE`.

```cpp
#include <algorithm>

result<std::vector<std::byte>> read_header(vfs::file_system &files, std::string_view uri, usize bytes) {
    CONJURE_TRY_ASSIGN(const std::unique_ptr<vfs::file> handle, files.open_read(uri));
    std::vector<std::byte> header(std::min<u64>(handle->size(), bytes));
    CONJURE_TRY_ASSIGN(const usize read, handle->read_at(0, header));
    header.resize(read);
    return header;
}
```

> [!NOTE]
> An open handle never blocks anyone: the file can be rewritten, replaced atomically, renamed over or
> removed while you hold it, on every platform. The handle keeps reading the contents it was opened on.

## Mounts and schemes

A `vfs::mount_table` is itself a `file_system` whose paths are URIs: `scheme://path`. `mount()` binds a
scheme (`"assets"` and `"assets://"` are interchangeable) to any backend held by `std::shared_ptr`; one
backend may sit behind several schemes, and a mount table may be mounted inside another. A bare path is
`INVALID_ARGUMENT` and an unmounted scheme is `NOT_FOUND`.

| Scheme | Content |
|---|---|
| `project://` | the open project: scenes, settings, source assets |
| `assets://` | imported assets |
| `engine://` | engine-provided content |
| `cooked://` | cooked output for the runtime |
| `modules://<name>/` | a module's content, but not in an exported game, which holds it in its pack: load it through the asset manager |

```cpp
result<void> stage_scene(vfs::mount_table &mounts) {
    // Like every rename, this needs the destination folder to exist already.
    CONJURE_TRY(mounts.create_directories("cooked://scenes"));
    // Same backend: a real rename. Different backends: copy, then remove the source.
    CONJURE_TRY(mounts.rename("project://scenes/main.scene", "cooked://scenes/main.scene"));
    return {};
}
```

> [!WARNING]
> `rename()` across two different backends copies the file and removes the source; it works for files
> only (a directory is `UNSUPPORTED`). Within one backend, including one backend mounted under two
> schemes or reached through a nested mount table, it is a real rename and moves directories too.

Across backends `rename()` keeps the error contract of a real rename and checks it before copying
anything, against the backends that actually store the two files and in the same order as one backend
does: an escape or a read-only backend at either end is `PERMISSION_DENIED`, then the root of a backend
at either end and a destination [name that is not portable](#names-of-new-files-and-folders) are
`INVALID_ARGUMENT`, and only then are the files looked for: a missing source is `NOT_FOUND`, a
directory at the destination is `ALREADY_EXISTS` and a missing destination folder is `NOT_FOUND`. The
copy is written with `write_file_atomic()`, so readers never see half of it.

> [!CAUTION]
> A move between backends is two steps, not one atomic rename. If the source cannot be removed after the
> copy, `rename()` returns that error and removes a copy that created a new file. A file the copy replaced
> is not restored: the destination then holds the new contents and the source is still there.

> [!WARNING]
> `find_mount()` returns a raw `file_system *` that is valid only until the scheme is unmounted. Prefer
> going through the mount table itself; operations in flight keep their backend alive even when another
> thread unmounts it.

`is_read_only()` on a mount table is true when at least one backend is mounted and all of them are
read-only. `schemes()` lists the mounted schemes in ascending order.

## A file system for tests

`vfs::memory_file_system` keeps the tree in memory, is safe to share between threads and never touches the
disk. Write times come from a counter that increases with every successful mutation (`write_counter()`),
so tests are deterministic. `set_read_only(true)` freezes a fixture once it is populated.

```cpp
TEST_CASE("manifest_loader - reads the project name") {
    vfs::memory_file_system files = {};
    CONJURE_REQUIRE_OK(files.write_text_file("manifest.json", R"({"name":"demo"})"));
    files.set_read_only(true);

    const result<std::string> text = files.read_text_file("manifest.json");
    CONJURE_REQUIRE_OK(text);
    CHECK(*text == R"({"name":"demo"})");
    CHECK(files.write_counter() == 1);
}
```

> [!TIP]
> Test file I/O against a `memory_file_system`, or against a `native_file_system` rooted in a
> `testing::temp_directory`. Code that takes `vfs::file_system &` works unchanged with either.

## Path utilities

`vfs::path_utils` is lexical only: nothing here touches the disk, and input backslashes come out as
forward slashes.

| Function | Example |
|---|---|
| `normalize(path)` | `"./a//b\\..\\c/"` -> `"a/c"`; drive letters and `//server/share` are preserved |
| `join(left, right)` | `join("a/", "b")` -> `"a/b"`; an absolute right side replaces the left |
| `parent(path)` | `"a/b/c.txt"` -> `"a/b"`; a root keeps its separator: `"/a"` -> `"/"`, `"C:/a"` -> `"C:/"` |
| `filename(path)` | `"a/b/c.txt"` -> `"c.txt"` |
| `stem(path)` | `"archive.tar.gz"` -> `"archive.tar"`; `".gitignore"` stays whole |
| `extension(path)` | `"texture.PNG"` -> `".png"` (lower-cased, with the dot) |
| `has_extension(path, ext)` | `has_extension("a.PNG", "png")` is true; the dot is optional |
| `is_absolute(path)` | true for `/a`, `C:/a`, `//server/share` |
| `is_portable_name(name)` | true for `"notes.txt"`; false for `"a:b"`, `"report."`, `"nul.txt"`, `""`, `"a/b"` (see [names](#names-of-new-files-and-folders)) |
| `relative_to(path, base)` | `relative_to("a/b/c", "a/x")` -> `"../b/c"` |

> [!NOTE]
> `relative_to()` compares path segments exactly; only a drive letter is compared ignoring case. A lexical
> helper cannot know whether the volume a path will be used on is case-sensitive.

## Threading

`native_file_system` holds no mutable state: one instance serves any number of threads. `memory_file_system`
and `mount_table` guard themselves with a mutex. `enumerate()` callbacks may call back into the same
file system. `file::read_at()` is safe from several threads on one handle.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `result<std::vector<std::byte>> file_system::read_file(string_view path)` | whole file as bytes |
| `result<std::string> file_system::read_text_file(string_view path)` | whole file as text, BOM dropped |
| `result<void> file_system::write_file(string_view path, span<const std::byte>)` | create or truncate |
| `result<void> file_system::write_file_atomic(string_view path, span<const std::byte>)` | write via a temporary, flush it to the device, swap |
| `result<void> file_system::write_text_file(string_view path, string_view text)` | `write_file` for UTF-8 text |
| `result<file_stat> file_system::stat(string_view path)` / `bool exists(path)` | describe or test an entry |
| `result<void> file_system::enumerate(string_view dir, enumerate_flags, const enumerate_callback &)` | list entries in path order |
| `result<void> file_system::rename(string_view from, string_view to)` | move or rename |
| `result<void> file_system::remove(path)` / `remove_all(path)` / `create_directories(path)` | delete, delete recursively, mkdir -p |
| `result<std::unique_ptr<file>> file_system::open_read(string_view path)` | random-access handle |
| `bool file_system::is_read_only() const` | every mutation would be `PERMISSION_DENIED` |
| `result<usize> file::read_at(u64 offset, span<std::byte> out)` / `u64 file::size() const` | positional read |
| `native_file_system(std::filesystem::path root, bool readOnly = false)` | a directory on disk |
| `const path &native_file_system::root() const` / `result<path> to_native(string_view) const` | map back to disk paths; an escape is `PERMISSION_DENIED` |
| `result<void> write_private_file(const std::filesystem::path &, span<const std::byte>)` / `result<bool> is_private_file(const std::filesystem::path &)` | a file only the process user may open (`conjure/core/vfs/native_file_system.h`); privileged accounts still read it |
| `result<void> write_native_file_atomic(const std::filesystem::path &, span<const std::byte>)` | replace a file at an on-disk path in one flushed step (`conjure/core/vfs/native_file_system.h`) |
| `result<vector<native_entry>> list_native_directory(const path &)` | an on-disk folder's entries, links not followed |
| `result<void> remove_native_entry(const path &, read_only_files = REFUSE)` | remove an on-disk entry (a folder whole); links never followed |
| `result<native_entry_kind> native_kind_of(const path &)` | what an on-disk entry is by itself; `NOT_FOUND` only for nothing, `IO_FAILURE` when the system cannot look |
| `result<void> move_native_entry(const path &, const path &)` | move an on-disk entry on its volume, a link as a link; replaces nothing |
| `result<void> move_native_entry_below(const path &root, const path &from, const path &to, native_move = COMMIT)` / `result<void> remove_native_entry_below(const path &root, const path &relative, native_cleanup)` | move or remove by names below a trusted folder, never through a link |
| `result<void> create_native_directory(const path &)` | one new folder; `ALREADY_EXISTS` when the name is taken |
| `result<native_file_identity> identify_native_file(const path &)` / `identify_native_directory(const path &)` | which file or folder this is, and in which state |
| `result<void> flush_native_file(const path &)` | push a file's contents to its storage device, whoever wrote them |
| `result<bool> is_file_in_use(const path &)` | whether an open handle or a running program keeps a file from being replaced (Windows) |
| `memory_file_system()` / `void set_read_only(bool)` / `u64 write_counter() const` | in-memory tree |
| `result<void> mount_table::mount(string_view scheme, shared_ptr<file_system>)` / `unmount(scheme)` | bind or unbind a scheme |
| `file_system *mount_table::find_mount(string_view scheme) const` / `vector<string> schemes() const` | inspect mounts |
| `static result<pair<string_view, string_view>> mount_table::split(string_view uri)` | `"assets://a/b"` -> `{"assets", "a/b"}` |
| `std::string path_utils::normalize(string_view)` / `join(left, right)` / `extension(path)` | lexical helpers |
| `string_view path_utils::parent(path)` / `filename(path)` / `stem(path)` | lexical helpers (views) |
| `bool path_utils::has_extension(path, ext)` / `is_absolute(path)` / `std::string relative_to(path, base)` | lexical helpers |
| `bool path_utils::is_portable_name(string_view name)` | the rule for names of new entries |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Errors and results](errors-and-results.md) for `result<T>`, `CONJURE_TRY` and the error codes above
- C++ guide: [JSON](json.md) to parse what you read and serialise what you write
- C++ guide: [Processes, libraries and images](system.md) for the other operating-system services in core
- 🛠 Handbook: [Core module](../../core.md) for the backend internals, atomic replace, the flush and sharing semantics
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
