---
kind: class
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_cache.h](../asset-cache.md)

# asset_cache
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_cache.h` |
| Source File Path | `engine/src/assets/asset_cache.cpp` |
| C++ guides | [Cooking, caches and packs](../guides/cooking-and-packs.md) |

## Syntax

```cpp
class CONJURE_API asset_cache
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">asset_cache(
    <a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;fileSystem,
    std::string_view cacheRoot,
    std::string_view platform);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~asset_cache();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mBlobRoot</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFileSystem</code></td><td><code class="signature"><a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPlatform</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRoot</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `blob_path` {#function-blob-path}

<div class="function-declaration" id="function-blob-path-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string blob_path(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Path of the blob of a uuid: blobs/&lt;first two hex chars&gt;/&lt;uuid&gt;.cab under the root.</p>

#### `clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; clear() <span class="k">const</span>;</code></pre></div>

<p>Deletes every blob of this platform.</p>

#### `commit_staged` {#function-commit-staged}

<div class="function-declaration" id="function-commit-staged-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; commit_staged(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Replaces the cached blob of <code>id</code> with the staged one. <code>IO_ERROR</code> when the file system refuses, or when nothing is staged for <code>id</code>; the staged blob then stays for the caller to commit again or discard, and the cached blob is as it was.</p>

#### `contains` {#function-contains}

<div class="function-declaration" id="function-contains-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> contains(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>True when a blob file exists for the uuid (not validated).</p>

#### `discard_staged` {#function-discard-staged}

<div class="function-declaration" id="function-discard-staged-1"><pre><code><span class="k">void</span> discard_staged(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Removes the staged blob of <code>id</code>; an id with nothing staged is not an error.</p>

#### `is_valid` {#function-is-valid}

<div class="function-declaration" id="function-is-valid-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> is_valid(
    <span class="k">const</span> <a href="../cooked-blob/cooked-blob-header.html">cooked_blob_header</a> &amp;header,
    <span class="k">const</span> <a href="cache-expectation.html">cache_expectation</a> &amp;expected) <span class="k">noexcept</span>;</code></pre></div>

<p>True when the header matches the expectation and the current blob format.</p>

#### `platform` {#function-platform}

<div class="function-declaration" id="function-platform-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view platform() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `read` {#function-read}

<div class="function-declaration" id="function-read-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../cooked-blob/cooked-blob.html">cooked_blob</a>&gt; read(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Reads and fully validates a blob. <code>CACHE_MISS</code> when absent, <code>CACHE_CORRUPT</code> on any validation failure (including a header that names another uuid).</p>

#### `read_header` {#function-read-header}

<div class="function-declaration" id="function-read-header-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../cooked-blob/cooked-blob-header.html">cooked_blob_header</a>&gt; read_header(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Reads and validates only the header. <code>CACHE_MISS</code> when absent, <code>CACHE_CORRUPT</code> when the header is malformed, names another uuid or gives a size the file does not have (a truncated file). The payload is not read, so a damaged payload of the right size passes.</p>

#### `remove` {#function-remove}

<div class="function-declaration" id="function-remove-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; remove(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Deletes a blob. Succeeds when there was none.</p>

#### `remove_temporaries` {#function-remove-temporaries}

<div class="function-declaration" id="function-remove-temporaries-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt; remove_temporaries() <span class="k">const</span>;</code></pre></div>

<p>Deletes every *.tmp left by an interrupted write. Returns how many were removed.</p>

#### `root` {#function-root}

<div class="function-declaration" id="function-root-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view root() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `vfs` {#function-vfs}

<div class="function-declaration" id="function-vfs-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;vfs() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `write` {#function-write}

<div class="function-declaration" id="function-write-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; write(
    <span class="k">const</span> <a href="../cooked-blob/cooked-blob.html">cooked_blob</a> &amp;blob) <span class="k">const</span>;</code></pre></div>

<p>Writes a blob through &lt;path&gt;.tmp + rename. <code>IO_ERROR</code> when the file system refuses. It stages and commits in one call, so it replaces a blob staged under the same id.</p>

#### `write_staged` {#function-write-staged}

<div class="function-declaration" id="function-write-staged-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; write_staged(
    <span class="k">const</span> <a href="../cooked-blob/cooked-blob.html">cooked_blob</a> &amp;blob) <span class="k">const</span>;</code></pre></div>

<p>Writes the blob beside its final place without replacing the cached one. <code><a href="#function-commit-staged-1">commit_staged</a>()</code> puts it in place, <code><a href="#function-discard-staged-1">discard_staged</a>()</code> removes it. Any thread; one staged blob per id at a time, in every process together: the staged file has one name whichever process writes it, so one process at a time imports into a cache. <code>IO_ERROR</code> when the file system refuses; nothing is left staged then, and the cached blob is as it was.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
