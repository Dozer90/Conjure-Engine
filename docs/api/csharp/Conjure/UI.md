---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UI
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The game's user interface. Instances reaches the instances of the project's UI registry through the facades the editor generates (<code><a href="UI.html#property-instances">UI.Instances.Hud.Health</a></code> = 80), and <code><a href="UI.html#function-showscreen">ShowScreen</a></code> presents one. The Captures properties tell gameplay which input the game UI holds this frame, read straight from the shared frame block (no native call), so a game can skip its own handling of that input: a click on a button does not also fire the gun. The UI only ever holds presses, text and scrolling; key and button releases, mouse moves and stick positions always reach <code><a href="Input.html">Input</a></code> as well. Every value is <code>false</code> while nothing holds the input, and before the native handshake.</p>

## Syntax

```csharp
public static class UI
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-capturesgamepad"><td><code class="signature"><span class="k">static</span> <span class="k">bool</span> CapturesGamepad { <span class="k">get</span>; }</code></td><td><p>True while the game UI holds the gamepads this frame, for instance while a menu that takes the stick is open.</p></td></tr>
<tr id="property-captureskeyboard"><td><code class="signature"><span class="k">static</span> <span class="k">bool</span> CapturesKeyboard { <span class="k">get</span>; }</code></td><td><p>True while the game UI holds the keyboard this frame, for instance while a text field edits.</p></td></tr>
<tr id="property-capturespointer"><td><code class="signature"><span class="k">static</span> <span class="k">bool</span> CapturesPointer { <span class="k">get</span>; }</code></td><td><p>True while the game UI holds the pointer this frame: the mouse is over one of its interactive elements or under a blocking modal, a drag it started is still going, or an open popup takes the next press wherever it lands.</p></td></tr>
<tr id="property-instances"><td><code class="signature"><span class="k">static</span> <a href="UiInstances.html">UiInstances</a> Instances { <span class="k">get</span>; }</code></td><td><p>The registered instances of the game's UI: each registration of the project's UI registry is a property of it, generated with the facades (<code><a href="UI.html#property-instances">UI.Instances.Hud</a></code>). Every access is one native lookup, so code on a hot path keeps the facade it returns. An unknown name gives a facade whose IsValid is <code>false</code>.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Hide` {#function-hide}

<div class="function-declaration" id="function-hide-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Hide&lt;T&gt;(
    <span class="k">in</span> T document)
    <span class="k">where</span> T : <span class="k">struct</span>, <a href="IUiContract-1.html">IUiContract</a>&lt;T&gt;</code></pre></div>

<p>Hides a screen or a menu. Hiding a menu also closes the menus it opened. Their values are kept.</p>

#### `PopModal` {#function-popmodal}

<div class="function-declaration" id="function-popmodal-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> PopModal()</code></pre></div>

<p>Closes the top menu. Returns <code>false</code> when there is no menu to close.</p>

<div class="function-declaration" id="function-popmodal-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> PopModal&lt;T&gt;(
    <span class="k">in</span> T expected)
    <span class="k">where</span> T : <span class="k">struct</span>, <a href="IUiContract-1.html">IUiContract</a>&lt;T&gt;</code></pre></div>

<p>Closes the expected menu only if it is still on top, including earlier requests this frame.</p>

#### `PushModal` {#function-pushmodal}

<div class="function-declaration" id="function-pushmodal-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> PushModal&lt;T&gt;(
    <span class="k">in</span> T menu)
    <span class="k">where</span> T : <span class="k">struct</span>, <a href="IUiContract-1.html">IUiContract</a>&lt;T&gt;</code></pre></div>

<p>Opens a menu over the current screen at the next sync. The game decides whether to pause.</p>

#### `ShowScreen` {#function-showscreen}

<div class="function-declaration" id="function-showscreen-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> ShowScreen&lt;T&gt;(
    <span class="k">in</span> T screen)
    <span class="k">where</span> T : <span class="k">struct</span>, <a href="IUiContract-1.html">IUiContract</a>&lt;T&gt;</code></pre></div>

<p>Shows <code>screen</code> as the game's screen: at the start of the next SYNC it replaces the screen shown before, at once, and that screen is hidden and kept. Showing the shown screen again changes nothing. Throws <code><a href="UiInstanceNotAliveException.html">UiInstanceNotAliveException</a></code> when the instance is gone.</p>
