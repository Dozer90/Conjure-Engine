---
kind: header
---

[Engine](../../../engine.md) → [Core](../../core.md)

# native_file_system.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/core/vfs/native_file_system.h` |
| C++ guides | [Files and the virtual file system](../guides/files.md) |

<p>Declarations for <code><a href="native-file-system/vfs-native-file-system.html">native_file_system</a>.h</code>.</p>

## Structs

| File | Description |
|---|---|
| [`vfs::native_entry`](native-file-system/vfs-native-entry.md) | One entry of an on-disk folder: its path (the folder as given to <code>list_native_directory</code>, then the entry&#x27;s name) and its kind. |
| [`vfs::native_file_identity`](native-file-system/vfs-native-file-identity.md) | Which file it is and which state of it, as far as that shows without reading it (<code>identify_native_file</code>). |

## Classes

| File | Description |
|---|---|
| [`vfs::native_file_system`](native-file-system/vfs-native-file-system.md) | A directory on disk exposed as a <code><a href="file-system/vfs-file-system.html">file_system</a></code>. Every path is resolved under the root; anything that would escape it (&quot;../x&quot;, &quot;/../x&quot;, &quot;C:/x&quot;, &quot;//server/x&quot;) is <code>PERMISSION_DENIED</code>. Stateless apart from the root, so one instance may be used from any number of threads. Files are read through handles that share deletion, so an open reader never makes a <code>write_file_atomic</code>, rename or remove of the same file fail. <code>write_file_atomic</code> is durable: the new contents are flushed to the storage device (FlushFileBuffers, fsync) before they replace the old ones, at the cost of one device flush per call. Two limits: a volume whose driver has no flush at all still takes the write, without this guarantee, and logs one warning per process; on macOS the flush is fsync, which hands the data to the drive without waiting for the drive&#x27;s own write cache, so the guarantee there is only as strong as that cache. Neither <code>write_file_atomic</code> nor a rename onto an existing file replaces a read-only file (<code>IO_FAILURE</code>, as <code>write_native_file_atomic</code> describes). |

## Enumerations

### `vfs::native_cleanup` {#symbol-vfs-native-cleanup}

```cpp
enum class native_cleanup : u8 {
    ENTRY,
    TREE,
};
```

<code>ENTRY</code> removes a single name, refusing a nonempty directory. <code>TREE</code> also removes the contents of real directories and allows undo cleanup to clear read-only files.

### `vfs::native_entry_kind` {#symbol-vfs-native-entry-kind}

```cpp
enum class native_entry_kind : u8 {
    REGULAR_FILE,
    DIRECTORY,
    // A symbolic link (to a file or a folder, whether or not that still exists) or, on Windows, a junction.
    LINK,
    // Anything else: a device, a pipe, a socket, or an entry whose kind could not be read.
    OTHER,
};
```

What an entry on disk is by itself, a link not followed: <code>list_native_directory</code> reports it.

### `vfs::native_move` {#symbol-vfs-native-move}

```cpp
enum class native_move : u8 {
    CHECK,
    COMMIT,
    STORE,
};
```

<code>CHECK</code> inspects the route and volume without writing. <code>COMMIT</code> moves a project entry. <code>STORE</code> also permits the ordinary rename fallback into a private, checked store slot.

### `vfs::read_only_files` {#symbol-vfs-read-only-files}

```cpp
enum class read_only_files : u8 {
    // The operating system decides: some versions of Windows end the removal at such a file, POSIX at the first
    // entry in such a folder (IO_FAILURE).
    REFUSE,
    // Windows: the attribute is cleared and the file removed. POSIX: the folder's owner gets every right on it,
    // and what is in it is removed.
    REMOVE,
};
```

What <code>remove_native_entry</code> does about a read-only file, and on POSIX about a folder its owner may not change.

## Functions

### Public

#### `vfs::copy_native_file_in_pieces` {#function-vfs-copy-native-file-in-pieces}

<div class="function-declaration" id="function-vfs-copy-native-file-in-pieces-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">void</span>&gt; copy_native_file_in_pieces( <span class="k">const</span> std::filesystem::path &amp;source, <span class="k">const</span> std::filesystem::path &amp;destination, <span class="k">const</span> std::function&lt;<span class="k">bool</span>(u64, u64)&gt; &amp;progress );</code></pre></div>

<p>Copies a regular file to an owned staging path in an existing directory. Reports bytes done and total before copying and after each MiB or final fraction. Returning <code>false</code> stops with <code>CANCELLED</code>. A failure may leave a partial copy. A successful copy preserves execution permissions.</p>

#### `vfs::create_native_directory` {#function-vfs-create-native-directory}

<div class="function-declaration" id="function-vfs-create-native-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">void</span>&gt; create_native_directory(<span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>Makes the one folder <code>path</code> names, whose parent must exist. <code>ALREADY_EXISTS</code> when anything has the name, so whoever gets success made the folder and may remove it again. The path rules of <code>native_kind_of</code> apply.</p>

#### `vfs::flush_native_file` {#function-vfs-flush-native-file}

<div class="function-declaration" id="function-vfs-flush-native-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">void</span>&gt; flush_native_file(<span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>Has the operating system push the contents of the file at the on-disk path <code>path</code>, whoever wrote them, to its storage device (FlushFileBuffers, fsync): once this returns, a power cut no longer loses them. The file, its times included, stays as it is. The limits of <code>write_file_atomic</code>&#x27;s flush apply: a volume whose driver has no flush at all is a success with one warning per process, and on macOS fsync does not wait for the drive&#x27;s own write cache. The name is not flushed. Windows: a file that another program keeps from being written, as a virus scanner can for a moment, is tried again for about two seconds, and a read-only one is writable until this returns. A link stands for what it names. No VFS rule applies: the path is not normalised or confined to a root; the caller owns it. <code>NOT_FOUND</code> when nothing is at <code>path</code>; <code>IO_FAILURE</code> naming it when it cannot be opened or the device reports an error.</p>

#### `vfs::identify_native_directory` {#function-vfs-identify-native-directory}

<div class="function-declaration" id="function-vfs-identify-native-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<a href="native-file-system/vfs-native-file-identity.html">native_file_identity</a>&gt; identify_native_directory(<span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>The identity of a directory itself for a guarded rename. Check links and mount boundaries separately. Moving the directory keeps its volume and file number. Editing its children can change its size and times.</p>

#### `vfs::identify_native_file` {#function-vfs-identify-native-file}

<div class="function-declaration" id="function-vfs-identify-native-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<a href="native-file-system/vfs-native-file-identity.html">native_file_identity</a>&gt; identify_native_file(<span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>What tells the file at the on-disk path <code>path</code> and its present state from another file and from a later state, however large it is. A program that sets the write time back after its write shows in <code>changeTime</code> alone. A write within the resolution of the volume&#x27;s times, two seconds on FAT, does not show; read the contents where that matters. A link stands for what it names. No VFS rule applies: the path is not normalised or confined to a root; the caller owns it. <code>NOT_FOUND</code> when nothing is at <code>path</code>; <code>IO_FAILURE</code> naming it when it is no regular file or cannot be looked at.</p>

#### `vfs::is_file_in_use` {#function-vfs-is-file-in-use}

<div class="function-declaration" id="function-vfs-is-file-in-use-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">bool</span>&gt; is_file_in_use(<span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>Whether another program, or this one, holds the file at the on-disk path <code>path</code> in a way that keeps it from being replaced or removed: ask before replacing a folder of files, rather than failing halfway. Windows: <code>true</code> while any handle to the file is open, whatever it shares, and while the file runs as a program or is loaded as a library; of a read-only file only the open handles are seen. POSIX: always <code>false</code>, since a file that is open or running there can be renamed and removed, and who uses it keeps the old contents. The file is opened for a moment and nothing in it changes, its times included. The answer holds for the moment of the call only. A link is judged itself, not what it names; a folder is never in use, whatever is open inside it. No VFS rule applies: the path is not normalised or confined to a root; the caller owns it. <code>NOT_FOUND</code> when nothing is at <code>path</code>; <code>IO_FAILURE</code> when the file cannot be opened to look (an access control list that refuses it).</p>

#### `vfs::is_private_file` {#function-vfs-is-private-file}

<div class="function-declaration" id="function-vfs-is-private-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">bool</span>&gt; is_private_file(<span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>Whether the entry at the on-disk path <code>path</code> is a regular file that only the user the process runs as may open, by the rule <code>write_private_file</code> establishes. POSIX: a regular file (a symbolic link is not followed and is never private) owned by the effective user with no permission bit for its group or for others. Windows: a file that is not a reparse point, on a volume that keeps access control lists, owned by the process user, whose list is protected from inheritance and holds nothing but entries allowing that user. The limits of <code>write_private_file</code> apply (privileged accounts, access control lists on POSIX). <code>NOT_FOUND</code> when nothing is at <code>path</code>, <code>IO_FAILURE</code> when the entry cannot be inspected. A file another user made private is <code>IO_FAILURE</code> on Windows, where it cannot be opened to look, and <code>false</code> on POSIX.</p>

#### `vfs::list_native_directory` {#function-vfs-list-native-directory}

<div class="function-declaration" id="function-vfs-list-native-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;std::vector&lt;<a href="native-file-system/vfs-native-entry.html">native_entry</a>&gt;&gt; list_native_directory( <span class="k">const</span> std::filesystem::path &amp;directory );</code></pre></div>

<p>The entries directly in the folder at the on-disk path <code>directory</code>, in the order the operating system lists them, without &quot;.&quot; and &quot;..&quot;, each with its own kind: a link is reported as <code>LINK</code> and never followed, so a link to a folder is not listed as a folder. <code>directory</code> itself may be a link to a folder, whose entries are listed. No VFS rule applies: the path is not normalised or confined to a root; the caller owns it. On Windows a path beyond the classic length limit is read in the extended-length form, and the entries still carry the form given. <code>NOT_FOUND</code> when nothing is at <code>directory</code>; <code>IO_FAILURE</code> naming it when it is not a folder or cannot be read. A path that goes through a file (a file where one of its folders should be) is reported as each system reports it: <code>NOT_FOUND</code> on Windows, <code>IO_FAILURE</code> on POSIX.</p>

#### `vfs::move_native_entry` {#function-vfs-move-native-entry}

<div class="function-declaration" id="function-vfs-move-native-entry-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">void</span>&gt; move_native_entry( <span class="k">const</span> std::filesystem::path &amp;from, <span class="k">const</span> std::filesystem::path &amp;to );</code></pre></div>

<p>Moves the entry at the on-disk path <code>from</code> (a file, a folder with what is in it, or a link, which moves as a link whether or not it names anything) to <code>to</code> on the same volume, creating the folders above <code>to</code>. Nothing is ever replaced or copied. Windows: a program that has the entry open without sharing deletion prevents the move, and so does one that has anything below a folder open; since a virus scanner or an indexer does that for a moment, the move is tried again for about half a second. No VFS rule applies: the paths are not normalised or confined to a root, and their names not checked; the caller owns them. <code>NOT_FOUND</code> when nothing is at <code>from</code>, <code>ALREADY_EXISTS</code> when anything is at <code>to</code>, a broken link too (where a POSIX system or drive has no rename that spares what is there, NFS for example, a file that another program puts there between that look and the move is replaced), <code>IO_FAILURE</code> for everything else, another volume included. Nothing has moved after an error.</p>

#### `vfs::move_native_entry_below` {#function-vfs-move-native-entry-below}

<div class="function-declaration" id="function-vfs-move-native-entry-below-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">void</span>&gt; move_native_entry_below( <span class="k">const</span> std::filesystem::path &amp;root, <span class="k">const</span> std::filesystem::path &amp;from, <span class="k">const</span> std::filesystem::path &amp;to, <a href="native-file-system.html#symbol-vfs-native-move">native_move</a> mode = native_move::COMMIT );</code></pre></div>

<p>Moves one entry between relative names below the trusted folder <code>root</code>. No copy. The leaf may be a link. An absolute name, an empty name, &quot;.&quot; or &quot;..&quot; or a parent link (including a junction) is <code>INVALID_ARGUMENT</code>. <code>ALREADY_EXISTS</code> at an occupied target. Parents below the trusted root must not cross a detectable mount boundary. <code>CHECK</code> allows missing destination parents and checks the nearest existing folder without creating anything. <code>COMMIT</code> and <code>STORE</code> require both parents. On systems without exclusive rename, only real directories and <code>STORE</code> may fall back to rename after checking the target again. A racing empty directory or a racing writer to a store slot may lose its name. Assumes no concurrent replacement of a checked parent with a link during the call.</p>

#### `vfs::native_kind_of` {#function-vfs-native-kind-of}

<div class="function-declaration" id="function-vfs-native-kind-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<a href="native-file-system.html#symbol-vfs-native-entry-kind">native_entry_kind</a>&gt; native_kind_of(<span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>What is at the on-disk path <code>path</code> itself: a link is reported as <code>LINK</code> and not followed, a broken one too. <code>NOT_FOUND</code> only when the operating system says that nothing is there; whatever keeps it from looking (a drive or a share that does not answer, a folder that refuses it) is <code>IO_FAILURE</code>. No VFS rule applies: the path is not normalised or confined to a root; the caller owns it.</p>

#### `vfs::remove_native_entry` {#function-vfs-remove-native-entry}

<div class="function-declaration" id="function-vfs-remove-native-entry-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">void</span>&gt; remove_native_entry( <span class="k">const</span> std::filesystem::path &amp;path, <a href="native-file-system.html#symbol-vfs-read-only-files">read_only_files</a> readOnly = read_only_files::REFUSE );</code></pre></div>

<p>Removes the entry at the on-disk path <code>path</code> and, for a folder, everything in it, deepest first. A link (a symbolic link, a junction on Windows, a broken one too) is removed as a link: what it points at stays, and a link met inside a folder is never followed either. Nothing at <code>path</code> is success. The first entry that cannot be removed (on Windows, a file another program holds open without sharing deletion; on POSIX, one in a folder without write permission, see <code>readOnly</code>) ends it with <code>IO_FAILURE</code> whose message names that entry and the operating system&#x27;s reason (&quot;remove &#x27;&lt;entry&gt;&#x27;: ...&quot;; &quot;list &#x27;&lt;folder&gt;&#x27;: ...&quot; for a folder that cannot be read); what was removed before it stays removed, nothing after it is touched. Messages name entries in the form given (the path, then the names below it; never the extended-length form), with &#x27;/&#x27; separators. Each link is judged when the walk reaches it, so the removal is not safe against another program that replaces a folder in the tree with a link while it runs: what that link points at would then be removed. No VFS rule applies: the path is not normalised or confined to a root; the caller owns it. <code>INVALID_ARGUMENT</code>, with nothing removed, for a path that names no entry: an empty one, one that ends in a separator, and one whose last part is &quot;.&quot; or &quot;..&quot;. <code>readOnly</code> says what happens to a read-only file on Windows, where some versions refuse to delete one, and to what is in a folder without its owner&#x27;s write permission on POSIX, where a file&#x27;s own mode never matters.</p>

#### `vfs::remove_native_entry_below` {#function-vfs-remove-native-entry-below}

<div class="function-declaration" id="function-vfs-remove-native-entry-below-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">void</span>&gt; remove_native_entry_below( <span class="k">const</span> std::filesystem::path &amp;root, <span class="k">const</span> std::filesystem::path &amp;relative, <a href="native-file-system.html#symbol-vfs-native-cleanup">native_cleanup</a> how );</code></pre></div>

<p>Cleans up a kept entry below a trusted root. The name rules of <code>move_native_entry_below</code> apply. Missing entries succeed. Links and junctions are removed as links. POSIX uses open parent directories. Windows rechecks the route before removal but cannot prevent a concurrent swap. Returns the first failure. Earlier removals stand.</p>

<div class="function-declaration" id="function-vfs-remove-native-entry-below-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">void</span>&gt; remove_native_entry_below( <span class="k">const</span> std::filesystem::path &amp;root, <span class="k">const</span> std::filesystem::path &amp;relative );</code></pre></div>

<p>Removes a relative entry below the trusted folder <code>root</code>, deepest first. The same parent and name rules as <code>move_native_entry_below</code>. Removes links and Windows junctions themselves. A missing entry is success. Stops at the first failure and names the entry. Earlier removals stand. Rechecks parents while walking, without locking them against concurrent replacement during a system call.</p>

#### `vfs::write_native_file_atomic` {#function-vfs-write-native-file-atomic}

<div class="function-declaration" id="function-vfs-write-native-file-atomic-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">void</span>&gt; write_native_file_atomic( <span class="k">const</span> std::filesystem::path &amp;path, std::span&lt;<span class="k">const</span> std::byte&gt; data );</code></pre></div>

<p>Replaces the file at the on-disk path <code>path</code> with <code>data</code> in one step, the way <code>native_file_system::write_file_atomic</code> does inside its root: the data goes into a new file beside <code>path</code> (&quot;&lt;name&gt;.tmp-&lt;uuid&gt;&quot;) that is flushed to the storage device (FlushFileBuffers, fsync) and then renamed over <code>path</code>. After a failure, a crash or a power cut the path holds the old contents (none, for a file that did not exist) or the new ones, never a part. The cost is one device flush per call. The limits of <code>write_file_atomic</code>&#x27;s flush apply: a volume whose driver has no flush at all takes the write without the guarantee and logs one warning per process, and on macOS fsync does not wait for the drive&#x27;s own write cache. Missing parent directories are created. A relative path is resolved against the working directory, and a bare file name is written there. No VFS rule applies: the path is not normalised, confined to a root or checked for portable names; the caller owns it. <code>INVALID_ARGUMENT</code>, with nothing written, for an empty path, a path that ends in a separator and a directory at the path (a symbolic link to a directory counts as one); <code>IO_FAILURE</code> for everything else (a parent that is a file, a refused open, write, flush or rename). Every message names the file: the path as given, except a refused rename&#x27;s, which names it in the form handed to the system (&quot;./save.json&quot; for a bare name; on Windows the extended-length form, &quot;//?/C:/...&quot;, where the path needed or already had it) beside the temporary. A failure removes the new file again; should that removal fail as well, it stays beside <code>path</code>. Replacing is not writing through. A read-only file is not replaced on any platform (<code>IO_FAILURE</code> naming the file &quot;read-only&quot;, the file and the folder left as they were): on POSIX a regular file whose mode has no write bit for anyone, whoever the process runs as (root included), on Windows a file with the read-only attribute. POSIX: the file at <code>path</code> afterwards is a new one with mode 0666 less the umask; the old file&#x27;s custom mode, access control lists, extended attributes and hard links are not kept; a symbolic link to a file (or a dangling one) at <code>path</code> is replaced by a regular file and the file it named is not written, whatever its mode. Windows: a file that another program holds open without sharing deletion is not replaced either (<code>IO_FAILURE</code>); the new file takes the access control list the folder hands down, not the old file&#x27;s.</p>

#### `vfs::write_private_file` {#function-vfs-write-private-file}

<div class="function-declaration" id="function-vfs-write-private-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../result/result.html">result</a>&lt;<span class="k">void</span>&gt; write_private_file( <span class="k">const</span> std::filesystem::path &amp;path, std::span&lt;<span class="k">const</span> std::byte&gt; data );</code></pre></div>

<p>Writes <code>data</code> to the file at the on-disk path <code>path</code> so that only the user the process runs as may open it: the place for a secret that other accounts of the machine must not read. The data goes into a new file beside <code>path</code> that is created with the restriction already in place (POSIX: mode 0600; Windows: an access control list that names that user alone, inherits nothing from the folder and makes the user the owner), and that file then takes the place of <code>path</code> in one step. A reader therefore sees the old contents or the new ones, never a part, and what was at <code>path</code> before (a file with wider permissions, a symbolic link) is replaced, not written through; a read-only file there is not replaced (<code>IO_FAILURE</code>, as at <code>write_native_file_atomic</code>). The folder must exist. <code>path</code> must name a file: an empty path, one that ends in a separator and one that is a directory are <code>INVALID_ARGUMENT</code>, and nothing is created. Limits. <code>UNSUPPORTED</code>, with nothing written, when the volume cannot restrict a file to its owner: FAT and exFAT, and POSIX mounts whose owner and mode are fixed by mount options. Accounts the operating system lets pass any permission still read the file (root; on Windows administrators and backup operators). Access control lists beyond the mode bits are not examined on POSIX (macOS). The folder is the caller&#x27;s business: an account that may write it can replace or delete the file, though not read it. The data is not flushed to the device, so a power cut may lose it. Every other failure is <code>IO_FAILURE</code> with the operating system&#x27;s text. The data is written only once the restriction was checked on the new file, and a failure removes that file again; should the removal fail as well, it stays beside <code>path</code> as &quot;&lt;name&gt;.tmp-&lt;uuid&gt;&quot;, either holding none of the data or restricted to its owner.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="internals-and-algorithms"></a>
<a id="is_private_file"></a>
<a id="native_file_system"></a>
<a id="native_file_systemcreate_directories"></a>
<a id="native_file_systemenumerate"></a>
<a id="native_file_systemis_read_only"></a>
<a id="native_file_systemmreadonly"></a>
<a id="native_file_systemmroot"></a>
<a id="native_file_systemnative_file_system"></a>
<a id="native_file_systemnative_file_system_1"></a>
<a id="native_file_systemnative_path_of"></a>
<a id="native_file_systemopen_read"></a>
<a id="native_file_systemread_file"></a>
<a id="native_file_systemremove"></a>
<a id="native_file_systemremove_all"></a>
<a id="native_file_systemrename"></a>
<a id="native_file_systemresolve"></a>
<a id="native_file_systemresolve_writable"></a>
<a id="native_file_systemroot"></a>
<a id="native_file_systemstat"></a>
<a id="native_file_systemto_native"></a>
<a id="native_file_systemwrite_bytes"></a>
<a id="native_file_systemwrite_file"></a>
<a id="native_file_systemwrite_file_atomic"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<a id="vfsis_private_file"></a>
<a id="vfsnative_file_system"></a>
<a id="vfsnative_file_systemcreate_directories"></a>
<a id="vfsnative_file_systemenumerate"></a>
<a id="vfsnative_file_systemis_read_only"></a>
<a id="vfsnative_file_systemmreadonly"></a>
<a id="vfsnative_file_systemmroot"></a>
<a id="vfsnative_file_systemnative_file_system"></a>
<a id="vfsnative_file_systemnative_file_system_1"></a>
<a id="vfsnative_file_systemnative_path_of"></a>
<a id="vfsnative_file_systemopen_read"></a>
<a id="vfsnative_file_systemread_file"></a>
<a id="vfsnative_file_systemremove"></a>
<a id="vfsnative_file_systemremove_all"></a>
<a id="vfsnative_file_systemrename"></a>
<a id="vfsnative_file_systemresolve"></a>
<a id="vfsnative_file_systemresolve_writable"></a>
<a id="vfsnative_file_systemroot"></a>
<a id="vfsnative_file_systemstat"></a>
<a id="vfsnative_file_systemto_native"></a>
<a id="vfsnative_file_systemwrite_bytes"></a>
<a id="vfsnative_file_systemwrite_file"></a>
<a id="vfsnative_file_systemwrite_file_atomic"></a>
<a id="vfswrite_private_file"></a>
<a id="write_private_file"></a>
<!-- doc-legacy-anchors:end -->
