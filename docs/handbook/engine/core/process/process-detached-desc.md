---
kind: struct
---

[Engine](../../../engine.md) → [Core](../../core.md) → [process.h](../process.md)

# process_detached_desc
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::core` |
| Include File Path | `engine/include/conjure/core/process.h` |
| Source File Path | `engine/src/core/system/process.cpp` |
| C++ guides | [Processes, libraries and images](../guides/system.md) |

## Syntax

```cpp
struct process_detached_desc
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">arguments</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td>argv[1..] of the child, unquoted. An argument containing a NUL character is <code>INVALID_ARGUMENT</code>.</td></tr>
<tr><td>public</td><td><code class="signature">environment</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>pair&lt;<wbr>std::<wbr>string,<wbr> std::<wbr>string&gt;&gt;</code></td><td><code class="signature">{}</code></td><td>Variables added to, or overriding, the inherited environment. A pair with an empty value removes the variable. Names are case-insensitive on Windows; an empty name, one containing &#x27;=&#x27; or a NUL character in a name or value is <code>INVALID_ARGUMENT</code>.</td></tr>
<tr><td>public</td><td><code class="signature">executable</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td>An explicit program path, or a bare name. Windows searches beside the parent program, then absolute entries in its inherited <code>PATH</code> for a bare name. For an explicit path Windows tries the named file first, then the same path with .exe appended. POSIX searches the inherited <code>PATH</code> for a bare name. A relative path is resolved against the parent&#x27;s current directory, not against <code>workingDirectory</code>. On Windows a .bat or .cmd file (any case, also spelt with trailing dots or spaces) is <code>INVALID_ARGUMENT</code> because <code>cmd.exe</code> would re-parse the arguments; a NUL character is <code>INVALID_ARGUMENT</code> everywhere. On Windows a bare name resolves to <code>name.exe</code> only, so a launcher that <code>PATH</code> offers as a script is refused: Visual Studio Code&#x27;s code command is bin\<code>code.cmd</code>, and a caller passes <code>Code.exe</code>, in the folder above bin, instead.</td></tr>
<tr><td>public</td><td><code class="signature">working<wbr>Directory</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td>Current directory of the child. Empty inherits the parent&#x27;s. Must exist, and is <code>UNSUPPORTED</code> when <code>can_start_process_in()</code> refuses it.</td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
