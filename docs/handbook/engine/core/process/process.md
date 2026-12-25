---
kind: class
---

[Engine](../../../engine.md) → [Core](../../core.md) → [process.h](../process.md)

# process
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::core` |
| Include File Path | `engine/include/conjure/core/process.h` |
| Source File Path | `engine/src/core/system/process.cpp` |
| C++ guides | [Processes, libraries and images](../guides/system.md) |

## Syntax

```cpp
class CONJURE_API process
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">process();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">process(
    <a href="process.html">process</a> &amp;&amp;other) <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~process();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">KILLED_<wbr>EXIT_<wbr>CODE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../types.html#symbol-i32">i32</a></code></td><td><code class="signature">-<span class="mi">1</span></code></td><td>Exit code reported for a child killed by <code>kill()</code> or by the timeout, and for a child whose exit status was lost (POSIX: SIGCHLD ignored by the host, or the child reaped elsewhere), so a lost status never reads as success.</td></tr>
<tr><td>public</td><td><code class="signature">MAX_<wbr>TIMEOUT_<wbr>SECONDS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">1.0</span>e9</code></td><td>Largest timeout honoured (about 31 years); larger finite values are clamped to it.</td></tr>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature">std::unique_ptr&lt;<a href="../event/event-state.html">state</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `is_running` {#function-is-running}

<div class="function-declaration" id="function-is-running-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_running() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the child has not exited and <code><a href="#function-wait-1">wait</a>()</code> has not been called.</p>

#### `kill` {#function-kill}

<div class="function-declaration" id="function-kill-1"><pre><code><span class="k">void</span> kill() <span class="k">noexcept</span>;</code></pre></div>

<p>Kills the child and reachable descendants, including those that outlived the child itself. No-op once <code><a href="#function-wait-1">wait</a>()</code> returned. <code><a href="#function-wait-1">wait</a>()</code> still has to be called to collect the result.</p>

#### `process_id` {#function-process-id}

<div class="function-declaration" id="function-process-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../types.html#symbol-u32">u32</a> process_id() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The operating system&#x27;s identifier of the child, 0 when not started.</p>

#### `read_error` {#function-read-error}

<div class="function-declaration" id="function-read-error-1"><pre><code><a href="../types.html#symbol-usize">usize</a> read_error(
    std::string &amp;out);</code></pre></div>

<p>Appends the standard error captured since the previous call and returns the number of bytes appended. Never blocks.</p>

#### `read_output` {#function-read-output}

<div class="function-declaration" id="function-read-output-1"><pre><code><a href="../types.html#symbol-usize">usize</a> read_output(
    std::string &amp;out);</code></pre></div>

<p>Appends the standard output captured since the previous call and returns the number of bytes appended. Never blocks.</p>

#### `run` {#function-run}

<div class="function-declaration" id="function-run-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../result/result.html">result</a>&lt;<a href="process-result.html">process_result</a>&gt; run(
    <span class="k">const</span> <a href="process-desc.html">process_desc</a> &amp;desc,
    <span class="k">const</span> std::stop_token &amp;stop = {});</code></pre></div>

<p>Starts the child and blocks until it exits or the timeout kills it. Fails with <code>INVALID_ARGUMENT</code> for an inconsistent description, <code>NOT_FOUND</code> when the executable or working directory does not exist, <code>UNSUPPORTED</code> when the working directory is too long for Windows, <code>PERMISSION_DENIED</code> or <code>BACKEND_FAILURE</code> when the operating system refuses to start it. A non-zero exit code is not an error. A stop requested through <code>stop</code> from any thread, before the start or at any time after it, ends the call soon: the child and its reachable descendants are killed as by <code><a href="#function-kill-1">kill</a>()</code>.</p>

#### `start` {#function-start}

<div class="function-declaration" id="function-start-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../result/result.html">result</a>&lt;<a href="process.html">process</a>&gt; start(
    <span class="k">const</span> <a href="process-desc.html">process_desc</a> &amp;desc);</code></pre></div>

<p>Starts the child and returns immediately. Same failures as <code><a href="#function-run-1">run</a>()</code>.</p>

#### `start_detached` {#function-start-detached}

<div class="function-declaration" id="function-start-detached-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../result/result.html">result</a>&lt;<a href="../types.html#symbol-u32">u32</a>&gt; start_detached(
    <span class="k">const</span> <a href="process-detached-desc.html">process_detached_desc</a> &amp;desc);</code></pre></div>

<p>Starts the program and returns its <code><a href="process.html">process</a></code> id without keeping a link to it. The child is not captured, waited for, nor killed by this <code><a href="process.html">process</a></code>. Same failures as <code><a href="#function-run-1">run</a>()</code>. May be called from any thread. Windows: the child inherits no handle. It leaves this <code><a href="process.html">process</a></code>&#x27;s job object when the job allows breakaway (otherwise it stays in the job and ends with it). It gets no console window, so a console program, a terminal editor such as nvim among them, runs hidden and writes to a console of its own that nobody sees; a GUI program such as <code>Code.exe</code> shows its window as usual. POSIX: the child&#x27;s standard streams are the <code>null</code> device. Every other descriptor is closed where the C library can do it (<code>posix_spawn_file_actions_addclosefrom_np</code>, glibc 2.34 and later; <code>POSIX_SPAWN_CLOEXEC_DEFAULT</code> on macOS); elsewhere (older glibc, musl) only the close-on-exec descriptors stay out, as for <code><a href="#function-start-1">start</a>()</code>. The child runs in its own session where the C library offers <code>POSIX_SPAWN_SETSID</code> (glibc 2.26 and later, macOS). A child that exited stays a zombie until the next <code><a href="#function-start-detached-1">start_detached</a>()</code> call reaps it, so at most one zombie remains per child launched.</p>

#### `wait` {#function-wait}

<div class="function-declaration" id="function-wait-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../result/result.html">result</a>&lt;<a href="process-result.html">process_result</a>&gt; wait();</code></pre></div>

<p>Blocks until the child exits and its captured output is drained, or the timeout stops the child and reachable descendants. Returns the child&#x27;s exit code and the output not yet consumed by <code><a href="#function-read-output-1">read_output</a>()</code> / <code><a href="#function-read-error-1">read_error</a>()</code>. Without a timeout a descendant that inherited the output pipe delays the return until it closes it. After a timeout it returns the bytes captured during the run and up to 250 ms of final draining, even if a detached descendant keeps writing. Fails with <code>INVALID_STATE</code> when the <code><a href="process.html">process</a></code> was never started or <code><a href="#function-wait-1">wait</a>()</code> was already called.</p>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="process.html">process</a> &amp;<span class="k">operator</span>=(
    <a href="process.html">process</a> &amp;&amp;other) <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
