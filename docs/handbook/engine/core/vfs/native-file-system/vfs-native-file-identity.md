---
kind: struct
---

[Engine](../../../../engine.md) → [Core](../../../core.md) → [native_file_system.h](../native-file-system.md)

# vfs::native_file_identity
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::core::vfs` |
| Include File Path | `engine/include/conjure/core/vfs/native_file_system.h` |
| Source File Path | `engine/src/core/vfs/native_file_system.cpp` |
| C++ guides | [Files and the virtual file system](../../guides/files.md) |

## Syntax

```cpp
struct native_file_identity
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">changeTime</code></td><td><code class="signature"><a href="../../types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">file</code></td><td><code class="signature">std::array&lt;u64, <span class="mi">2</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">size</code></td><td><code class="signature"><a href="../../types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">stable<wbr>File<wbr>Number</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">volume</code></td><td><code class="signature"><a href="../../types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">writeTime</code></td><td><code class="signature"><a href="../../types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `same_file_and_time` {#function-same-file-and-time}

<div class="function-declaration" id="function-same-file-and-time-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> same_file_and_time(
    <span class="k">const</span> <a href="vfs-native-file-identity.html">native_file_identity</a> &amp;other) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether both are the same file with the same size and write time. A move, a new hard link or an attribute changes <code>changeTime</code> alone, so it is left out.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
