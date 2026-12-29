---
kind: header
---

[Engine](../../engine.md) → [Platform](../platform.md)

# file_opener.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/platform/file_opener.h` |
| C++ guides | [Windows and events](guides/windows-and-events.md) |

<p>Hands a file to the desktop: to the program the person set for its kind, or to the file manager. Windows asks the shell, on a thread with an apartment of its own while the window keeps answering; Linux runs xdg-open and macOS open, through <code><a href="../core/process/process.html">core::process</a></code> (an argument list, never a shell). Neither waits for the program that opens. Paths are absolute and UTF-8. Main thread only.</p>

## Forward Declarations

### `window` {#symbol-window}

```cpp
class window;
```

## Functions

### Public

#### `open_folder` {#function-open-folder}

<div class="function-declaration" id="function-open-folder-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; open_folder(
    <a href="window/window.html">window</a> &amp;owner,
    std::string_view path);</code></pre></div>

<p>Opens the folder itself in the system&#x27;s file manager. As <code><a href="#function-open-with-default-program-1">open_with_default_program</a>()</code>, except it requires a directory and reports <code>NOT_FOUND</code> for a file or a missing folder.</p>

#### `open_with_default_program` {#function-open-with-default-program}

<div class="function-declaration" id="function-open-with-default-program-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; open_with_default_program(
    <a href="window/window.html">window</a> &amp;owner,
    std::string_view path);</code></pre></div>

<p>Opens the file with the program set for its kind. Windows shows its own choice of programs when none is set; what the person chooses there is not reported. <code>INVALID_ARGUMENT</code> for a path that is not absolute, <code>NOT_FOUND</code> when no file is there, <code>FEATURE_UNAVAILABLE</code> (platform) for a window of the <code>null</code> backend and where the desktop has nothing to open files with, <code>IO_FAILURE</code> when the system refuses. A program that fails after it started, or a failure inside xdg-open, is not reported.</p>

#### `show_in_file_manager` {#function-show-in-file-manager}

<div class="function-declaration" id="function-show-in-file-manager-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; show_in_file_manager(
    <a href="window/window.html">window</a> &amp;owner,
    std::string_view path);</code></pre></div>

<p>Shows the file in the system&#x27;s file manager: selected on Windows and macOS, its folder on Linux. Fails as <code><a href="#function-open-with-default-program-1">open_with_default_program</a>()</code> does.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
