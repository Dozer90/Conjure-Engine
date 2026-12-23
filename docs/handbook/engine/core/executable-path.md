---
kind: header
---

[Engine](../../engine.md) → [Core](../core.md)

# executable_path.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/core/executable_path.h` |
| C++ guides | [Processes, libraries and images](guides/system.md) |

<p>Where the running program lives. The engine finds its built-in content (engine://), the shader index, the managed SDK, the runtime components and the engine plugins beside it (steps 5, 7 and 15), and <code>conjure_runtime</code> finds the <code>project.json</code> of an exported game there.</p>

## Functions

### Public

#### `executable_directory` {#function-executable-directory}

<div class="function-declaration" id="function-executable-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path executable_directory();</code></pre></div>

<p>The directory of the running executable, however long its path. The current directory, with a <code>WARN</code> in the log, when the platform cannot say. On Windows a program started by an extended-length path gets its directory in that form, with the prefix. Callable from any thread.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
