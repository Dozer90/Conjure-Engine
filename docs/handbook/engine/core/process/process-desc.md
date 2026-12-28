---
kind: struct
---

[Engine](../../../engine.md) → [Core](../../core.md) → [process.h](../process.md)

# process_desc
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::core` |
| Include File Path | `engine/include/conjure/core/process.h` |
| Source File Path | `engine/src/core/system/process.cpp` |
| C++ guides | [Processes, libraries and images](../guides/system.md) |

## Syntax

```cpp
struct process_desc
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">arguments</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td>argv[1..] of the child, unquoted. An argument containing a NUL character is <code>INVALID_ARGUMENT</code>.</td></tr>
<tr><td>public</td><td><code class="signature">cancelLaunch</code></td><td><code class="signature">std::function&lt;<span class="k">bool</span>()&gt;</code></td><td><code class="signature">{}</code></td><td>Optional launch guard called synchronously by <code>start()</code>. True refuses launch with <code>CANCELLED</code>. Windows checks again while the new <code><a href="process.html">process</a></code> is still suspended.</td></tr>
<tr><td>public</td><td><code class="signature">capture<wbr>Stderr</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td>Capture the child&#x27;s standard error into <code>process_result::standardError</code>. When <code>false</code> the child inherits the parent&#x27;s standard error.</td></tr>
<tr><td>public</td><td><code class="signature">capture<wbr>Stdout</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td>Capture the child&#x27;s standard output into <code>process_result::standardOutput</code>. When <code>false</code> the child inherits the parent&#x27;s standard output.</td></tr>
<tr><td>public</td><td><code class="signature">environment</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>pair&lt;<wbr>std::<wbr>string,<wbr> std::<wbr>string&gt;&gt;</code></td><td><code class="signature">{}</code></td><td>Variables added to, or overriding, the inherited environment. A pair with an empty value removes the variable. Names are case-insensitive on Windows; an empty name, one containing &#x27;=&#x27; or a NUL character in a name or value is <code>INVALID_ARGUMENT</code>.</td></tr>
<tr><td>public</td><td><code class="signature">executable</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td>An explicit program path, or a bare name. Windows searches beside the parent program, then absolute entries in its inherited <code>PATH</code> for a bare name. For an explicit path Windows tries the named file first, then the same path with .exe appended. POSIX searches the inherited <code>PATH</code> for a bare name. A relative path is resolved against the parent&#x27;s current directory, not against <code>workingDirectory</code>. On Windows a .bat or .cmd file (any case, also spelt with trailing dots or spaces) is <code>INVALID_ARGUMENT</code> because <code>cmd.exe</code> would re-parse the arguments; a NUL character is <code>INVALID_ARGUMENT</code> everywhere.</td></tr>
<tr><td>public</td><td><code class="signature">mergeStderr</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td>Send the child&#x27;s standard error into the standard output stream so the two are interleaved in <code>process_result::standardOutput</code>. Requires <code>captureStdout</code>.</td></tr>
<tr><td>public</td><td><code class="signature">supervise<wbr>Tree</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td>Require a private job or <code><a href="process.html">process</a></code> group. Stop its remaining members on normal exit too, and bound the final drain even if a detached writer keeps a pipe open.</td></tr>
<tr><td>public</td><td><code class="signature">timeout<wbr>Seconds</code></td><td><code class="signature"><a href="../types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td>Wall-clock deadline for the child to exit and its captured output to close. At the deadline the child and reachable descendants are killed and <code>process_result::timedOut</code> is set. The readers have up to 250 ms more to drain the pipes before capture stops, even if a detached <code><a href="process.html">process</a></code> keeps a pipe open. Zero means no limit. The value must be finite and non-negative. Values above <code>process::MAX_TIMEOUT_SECONDS</code> are clamped.</td></tr>
<tr><td>public</td><td><code class="signature">working<wbr>Directory</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td>Current directory of the child. Empty inherits the parent&#x27;s. Must exist, and is <code>UNSUPPORTED</code> when <code>can_start_process_in()</code> refuses it.</td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<a id="functions"></a>
<!-- doc-legacy-anchors:end -->
