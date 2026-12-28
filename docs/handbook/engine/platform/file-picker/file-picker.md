---
kind: class
---

[Engine](../../../engine.md) → [Platform](../../platform.md) → [file_picker.h](../file-picker.md)

# file_picker
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::platform` |
| Include File Path | `engine/include/conjure/platform/file_picker.h` |
| Source File Path | `engine/src/platform/file_picker.cpp` |
| C++ guides | N/A |

## Syntax

```cpp
class CONJURE_API file_picker final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> file_picker(
    <a href="../window/window.html">window</a> &amp;owner);</code></td><td>Finds the system&#x27;s picker for <code>owner</code> (on Linux, zenity or kdialog on <code>PATH</code>).</td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mOwner</code></td><td><code class="signature"><a href="../window/window.html">window</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProgram</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReason</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `available` {#function-available}

<div class="function-declaration" id="function-available-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> available() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code><a href="#function-pick-1">pick</a>()</code> can show a dialog: <code><a href="#function-unavailable-reason-1">unavailable_reason</a>()</code> is empty.</p>

#### `pick` {#function-pick}

<div class="function-declaration" id="function-pick-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;std::string&gt; pick(
    <span class="k">const</span> <a href="file-picker-request.html">file_picker_request</a> &amp;request);</code></pre></div>

<p>Shows the dialog and waits until the person closes it: the chosen path, or nullopt for a cancel, a picker that is not available, and (each logged) a dialog that could not be shown, a picker program that failed or a path given back that does not exist.</p>

#### `unavailable_reason` {#function-unavailable-reason}

<div class="function-declaration" id="function-unavailable-reason-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view unavailable_reason() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;&quot; when a dialog can be shown; otherwise why not, as a sentence for the person.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
