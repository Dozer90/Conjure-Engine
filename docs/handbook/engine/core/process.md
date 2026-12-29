---
kind: header
---

[Engine](../../engine.md) → [Core](../core.md)

# process.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/core/process.h` |
| C++ guides | [Processes, libraries and images](guides/system.md) |

<p>A child <code><a href="process/process.html">process</a></code> started by <code>start()</code>, or run to completion by <code>run()</code>. Move-only. Destroying a <code><a href="process/process.html">process</a></code> that was not waited for terminates the child and its reachable descendants. Destruction stops capture without waiting for a detached <code><a href="process/process.html">process</a></code> to close its output. Threading: <code>read_output()</code>, <code>read_error()</code>, <code>is_running()</code> and <code>kill()</code> may be called from any thread, including while another thread blocks in <code>wait()</code>. <code>start()</code>, <code>wait()</code> and destruction belong to one thread at a time.</p>

## Structs

| File | Description |
|---|---|
| [`process_desc`](process/process-desc.md) | Everything needed to launch a child <code><a href="process/process.html">process</a></code>. |
| [`process_detached_desc`](process/process-detached-desc.md) | Everything needed to launch a detached child <code><a href="process/process.html">process</a></code> with <code>process::start_detached()</code>. Same as <code><a href="process/process-desc.html">process_desc</a></code>, except that it has no output capture, standard error merge or timeout. |
| [`process_result`](process/process-result.md) | What a finished child produced. |

## Classes

| File | Description |
|---|---|
| [`process`](process/process.md) | A child <code><a href="process/process.html">process</a></code> started by <code>start()</code>, or run to completion by <code>run()</code>. Move-only. Destroying a <code><a href="process/process.html">process</a></code> that was not waited for terminates the child and its reachable descendants. Destruction stops capture without waiting for a detached <code><a href="process/process.html">process</a></code> to close its output. Threading: <code>read_output()</code>, <code>read_error()</code>, <code>is_running()</code> and <code>kill()</code> may be called from any thread, including while another thread blocks in <code>wait()</code>. <code>start()</code>, <code>wait()</code> and destruction belong to one thread at a time. |

## Forward Declarations

### `process::state` {#symbol-process-state}

```cpp
class state;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-MAX_WINDOWS_WORKING_DIRECTORY"></a><code>MAX_WINDOWS_WORKING_DIRECTORY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">258</span></code> | The longest folder, in UTF-16 code units without a trailing separator, that Windows starts a program in (<code>MAX_PATH</code> without the separator and the terminator). The extended-length form does not lift this limit. |

## Functions

### Public

#### `can_start_process_in` {#function-can-start-process-in}

<div class="function-declaration" id="function-can-start-process-in-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> can_start_process_in(
    <span class="k">const</span> std::filesystem::path &amp;directory);</code></pre></div>

<p>False when <code>directory</code> is too long to be the working directory of a program: on Windows, when its absolute form has more than <code>MAX_WINDOWS_WORKING_DIRECTORY</code> characters. Always <code>true</code> on Linux and macOS. Whether the folder exists is not checked. For work that needs a tool to run there and should say so before it starts.</p>

#### `computer_name` {#function-computer-name}

<div class="function-declaration" id="function-computer-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string computer_name();</code></pre></div>

<p>The computer&#x27;s own name in UTF-8, which tells it from others that share a folder with it (the DNS host name of GetComputerNameExW / gethostname). &quot;&quot; when the system does not tell. A Linux under Windows (WSL) has the name of its Windows.</p>

#### `current_process_id` {#function-current-process-id}

<div class="function-declaration" id="function-current-process-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="types.html#symbol-u32">u32</a> current_process_id() <span class="k">noexcept</span>;</code></pre></div>

<p>The operating system&#x27;s identifier of the calling <code><a href="process/process.html">process</a></code> (GetCurrentProcessId / getpid).</p>

#### `is_process_running` {#function-is-process-running}

<div class="function-declaration" id="function-is-process-running-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_process_running(
    <a href="types.html#symbol-u32">u32</a> processId) <span class="k">noexcept</span>;</code></pre></div>

<p>Whether a <code><a href="process/process.html">process</a></code> with the identifier <code>processId</code> runs on this computer now, whoever started it. The system gives the identifier of one that ended to a later one, so <code>true</code> does not say that it is the same. False for 0 and for a number no <code><a href="process/process.html">process</a></code> can have.</p>

#### `open_file_limit` {#function-open-file-limit}

<div class="function-declaration" id="function-open-file-limit-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="types.html#symbol-u64">u64</a> open_file_limit() <span class="k">noexcept</span>;</code></pre></div>

<p>Soft limit on open files for this <code><a href="process/process.html">process</a></code>, or zero if unknown. Linux first tries once to raise the limit to the hard one. Windows has no such descriptor limit on native handles and returns the maximum <code><a href="types.html#symbol-u64">u64</a></code>. Leave room for other users, including saves and the editor&#x27;s tools.</p>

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
<a id="process"></a>
<a id="process_desc"></a>
<a id="process_descarguments"></a>
<a id="process_desccapturestderr"></a>
<a id="process_desccapturestdout"></a>
<a id="process_descenvironment"></a>
<a id="process_descexecutable"></a>
<a id="process_descmergestderr"></a>
<a id="process_desctimeoutseconds"></a>
<a id="process_descworkingdirectory"></a>
<a id="process_result"></a>
<a id="process_resultelapsedseconds"></a>
<a id="process_resultexitcode"></a>
<a id="process_resultstandarderror"></a>
<a id="process_resultstandardoutput"></a>
<a id="process_resulttimedout"></a>
<a id="processis_running"></a>
<a id="processkill"></a>
<a id="processkilled_exit_code"></a>
<a id="processmax_timeout_seconds"></a>
<a id="processmstate"></a>
<a id="processoperator"></a>
<a id="processprocess"></a>
<a id="processprocess_1"></a>
<a id="processprocess_id"></a>
<a id="processread_error"></a>
<a id="processread_output"></a>
<a id="processrun"></a>
<a id="processstart"></a>
<a id="processstate"></a>
<a id="processwait"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
