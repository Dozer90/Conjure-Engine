---
kind: header
---

[Engine](../../engine.md) → [Core](../core.md)

# native_path.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/core/native_path.h` |
| C++ guides | [Processes, libraries and images](guides/system.md) |

<p>Paths past Windows&#x27; classic limit. A Win32 call refuses the usual form of a path of <code>MAX_PATH</code> (260) characters or more, CreateDirectoryW one of 248 or more, and the loader fails a library with an embedded manifest (every MSVC build of a module) from about 250 characters on, even in a process that opted into long paths. All of them take the extended-length form (\\?\C:\..., \\?\UNC\server\share\...) up to about 32,767 characters.</p>

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-EXTENDED_PATH_THRESHOLD"></a><code>EXTENDED_PATH_THRESHOLD</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">248</span></code> | The length (in UTF-16 code units) from which <code>native_path()</code> returns the extended-length form on Windows: the limit of CreateDirectoryW, the lowest one, which is also below the loader&#x27;s limit for a library with a manifest. |

## Functions

### Public

#### `canonical_path` {#function-canonical-path}

<div class="function-declaration" id="function-canonical-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path canonical_path(
    <span class="k">const</span> std::filesystem::path &amp;path,
    std::error_code &amp;error);</code></pre></div>

<p>The path the file system knows <code>path</code> by, in its usual form and whatever its length: absolute, with links resolved and names spelled as on disk in the part that exists, the missing rest appended as written. For comparing paths and for asking whether one lies inside another. A link to something missing counts as missing. The path that was given does not have to exist; an empty one stays empty. When the system cannot answer for another reason (no permission, a drive that is not ready) <code>error</code> says so and the result is empty; otherwise <code>error</code> is cleared. Use this in place of <code>std::filesystem::weakly_canonical</code>: given the extended-length form of a file that is not there yet, Microsoft&#x27;s drops the prefix and goes on from the wrong folder. Callable from any thread.</p>

#### `display_path` {#function-display-path}

<div class="function-declaration" id="function-display-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path display_path(
    <span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>The usual form of a path a system call handed back: the one to compare, show to a person, write to a file or give to another program. Windows: \\?\C:\... becomes C:\... and \\?\UNC\server\share\... becomes \\server\share\...; a path that has no usual form (\\.\, a volume name) and every other path is returned unchanged. Linux and macOS: the path unchanged. Callable from any thread.</p>

#### `native_path` {#function-native-path}

<div class="function-declaration" id="function-native-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path native_path(
    <span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>The form of <code>path</code> a file, folder or library call takes whatever its length. Windows: when the path or its absolute form has <code>EXTENDED_PATH_THRESHOLD</code> characters or more, it is returned absolute, normalised (no &quot;.&quot; or &quot;..&quot;, backslashes) and with the extended-length prefix (\\?\, or \\?\UNC\ for a share). A path already in a literal form (\\?\, \\.\ or \??\, or one the standard library completes to such a form, as it does &quot;//?/C:/...&quot;) is only normalised, since Windows takes those as they are. Any other path is returned unchanged. Linux and macOS: the path unchanged. Callable from any thread.</p>

#### `native_walk_root` {#function-native-walk-root}

<div class="function-declaration" id="function-native-walk-root-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path native_walk_root(
    <span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>Like <code><a href="#function-native-path-1">native_path</a>()</code> without the length threshold, for calls that go on below the path (a recursive walk, <code>remove_all</code>, a recursive copy, a listing whose entries are used as they come): a short root can hold an entry past the limit, and a walk that started from the usual form ends there. Windows: the absolute, normalised, extended-length form of any path. Linux and macOS: the path unchanged. Callable from any thread.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
