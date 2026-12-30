---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Save
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The game's settings and UTF-8 files. Calls from other threads return defaults or do nothing, with one warning per Play. Play saves under the project, separately from the player's files. Exported games with the same project name share a folder. A rename starts a new one. Settings are read once and saved together. If two copies run at once, the last writer wins.</p>

## Syntax

```csharp
public static class Save
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Methods

### Public

#### `Delete` {#function-delete}

<div class="function-declaration" id="function-delete-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Delete(
    <span class="k">string</span> key)</code></pre></div>

<p>Forget a setting. Deleting an absent setting does nothing.</p>

#### `GetBool` {#function-getbool}

<div class="function-declaration" id="function-getbool-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> GetBool(
    <span class="k">string</span> key,
    <span class="k">bool</span> fallback = <span class="k">false</span>)</code></pre></div>

<p>Read a switch, or the fallback if absent or of another type.</p>

#### `GetFloat` {#function-getfloat}

<div class="function-declaration" id="function-getfloat-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">float</span> GetFloat(
    <span class="k">string</span> key,
    <span class="k">float</span> fallback = <span class="mi">0f</span>)</code></pre></div>

<p>Read a float or an integer converted to float. Large integers can round. Missing keys and other types return the fallback. For example, <code><a href="Save.html#function-getfloat">Save.GetFloat</a></code>("volume", 1f).</p>

#### `GetInt` {#function-getint}

<div class="function-declaration" id="function-getint-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> GetInt(
    <span class="k">string</span> key,
    <span class="k">int</span> fallback = <span class="mi">0</span>)</code></pre></div>

<p>Read an integer or a whole float in the int range. Missing keys, fractions, values outside that range, and other types return the fallback. For example, <code><a href="Save.html#function-getint">Save.GetInt</a></code>("lives", 3).</p>

#### `GetString` {#function-getstring}

<div class="function-declaration" id="function-getstring-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">string</span> GetString(
    <span class="k">string</span> key,
    <span class="k">string</span> fallback = <span class="s">""</span>)</code></pre></div>

<p>Read a string, or the fallback if absent or of another type.</p>

#### `Has` {#function-has}

<div class="function-declaration" id="function-has-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> Has(
    <span class="k">string</span> key)</code></pre></div>

<p>Whether a setting exists. For example, <code><a href="Save.html#function-has">Save.Has</a></code>("best").</p>

#### `ReadText` {#function-readtext}

<div class="function-declaration" id="function-readtext-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">string</span> ReadText(
    <span class="k">string</span> name,
    <span class="k">string</span> fallback = <span class="s">""</span>)</code></pre></div>

<p>Read a UTF-8 file by name. For example, <code><a href="Save.html#function-readtext">Save.ReadText</a></code>("map.json", "{}").</p>

#### `Set` {#function-set}

<div class="function-declaration" id="function-set-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Set(
    <span class="k">string</span> key,
    <span class="k">bool</span> value)</code></pre></div>

<p>Set a switch. Reads see the new value immediately. Disk writes are grouped at frame end.</p>

<div class="function-declaration" id="function-set-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Set(
    <span class="k">string</span> key,
    <span class="k">int</span> value)</code></pre></div>

<p>Set a whole number. For example, <code><a href="Save.html#function-set">Save.Set</a></code>("best", score).</p>

<div class="function-declaration" id="function-set-3"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Set(
    <span class="k">string</span> key,
    <span class="k">float</span> value)</code></pre></div>

<p>Set a decimal number. NaN and infinity are ignored.</p>

<div class="function-declaration" id="function-set-4"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Set(
    <span class="k">string</span> key,
    <span class="k">string</span> value)</code></pre></div>

<p>Set a string. Use <code><a href="Save.html#function-delete">Delete</a></code> to remove a setting.</p>

#### `TryFlush` {#function-tryflush}

<div class="function-declaration" id="function-tryflush-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> TryFlush(
    <span class="k">out</span> <span class="k">string</span> reason)</code></pre></div>

<p>Write all pending settings now on the main thread. Returns <code>true</code> with an empty reason after the write succeeds or when nothing is pending. A failed initial read with no changes returns <code>false</code>. On failure, reason explains why. Pending changes stay in memory so you can call <code><a href="Save.html#function-tryflush">TryFlush</a></code> again. Use this at a checkpoint, since the game waits for the write to finish.</p>

#### `WriteText` {#function-writetext}

<div class="function-declaration" id="function-writetext-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> WriteText(
    <span class="k">string</span> name,
    <span class="k">string</span> text)</code></pre></div>

<p>Replace one UTF-8 file immediately, returning <code>false</code> on failure. Use a file name without a folder. For example, <code><a href="Save.html#function-writetext">Save.WriteText</a></code>("map.json", json). Files are limited to 8 MiB.</p>
