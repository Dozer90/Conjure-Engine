---
kind: class
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [scene_assets.h](../scene-assets.md)

# scene_assets
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/scene_assets.h` |
| Source File Path | `engine/src/editor/core/scene_assets.cpp` |
| C++ guides | N/A |

## Syntax

```cpp
class CONJURE_API scene_assets
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">scene_assets();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted. Move constructors have been deleted. Move assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~scene_assets();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mDatabase</code></td><td><code class="signature"><a href="../../../engine/assets/asset-database/asset-database.html">assets::asset_database</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHeld</code></td><td><code class="signature">std::<wbr>unordered_<wbr>map&lt;<wbr>assets::<wbr>asset_<wbr>id,<wbr> <a href="scene-assets-held-asset.html">held_<wbr>asset</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mManager</code></td><td><code class="signature"><a href="../../../engine/assets/asset-manager/asset-manager.html">assets::asset_manager</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRevision</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `ask_again` {#function-ask-again}

<div class="function-declaration" id="function-ask-again-1"><pre><code><span class="k">void</span> ask_again();</code></pre></div>

<p>The module operation is over: asks for what <code><a href="#function-let-go-of-1">let_go_of</a>()</code> took and for everything else that was not there before, as far as its type is defined now. One whose load had failed is tried once more.</p>

#### `attach` {#function-attach}

<div class="function-declaration" id="function-attach-1"><pre><code><span class="k">void</span> attach(
    <a href="../../../engine/assets/asset-manager/asset-manager.html">assets::asset_manager</a> *manager,
    <a href="../../../engine/assets/asset-database/asset-database.html">assets::asset_database</a> *database);</code></pre></div>

<p>Lets go of everything and takes the assets of <code>manager</code> from now on, <code>database</code> telling which exist; <code>null</code> for none. Called with <code>null</code> while the previous ones still exist.</p>

#### `clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code><span class="k">bool</span> clear();</code></pre></div>

<p>Lets go of everything; <code>true</code> when something was held.</p>

#### `give_up` {#function-give-up}

<div class="function-declaration" id="function-give-up-1"><pre><code><span class="k">void</span> give_up(
    <span class="k">const</span> <a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id);</code></pre></div>

<p>The asset is about to go: lets go of it if it is still on its way, so that the caller can cancel its load. A loaded one stays, since the scene still shows it.</p>

#### `hold` {#function-hold}

<div class="function-declaration" id="function-hold-1"><pre><code><span class="k">void</span> hold(
    std::span&lt;<span class="k">const</span> <a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a>&gt; ids);</code></pre></div>

<p>Requests the load of each asset that is not held yet and holds it. One the database does not know, has not imported yet or finds without its source file, and one whose type no module defines now, is only remembered, so that <code><a href="#function-look-again-1">look_again</a>()</code> or <code><a href="#function-ask-again-1">ask_again</a>()</code> can ask for it once it is there. One whose import the start put off goes to the head of that list (<code>asset_database::advance_deferred</code>), and is not loaded before its import, also when there is an older version of it: the edit waits for nothing.</p>

#### `keep_only` {#function-keep-only}

<div class="function-declaration" id="function-keep-only-1"><pre><code><span class="k">void</span> keep_only(
    <span class="k">const</span> std::unordered_set&lt;<a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a>&gt; &amp;referenced);</code></pre></div>

<p>Lets go of every asset that is not among <code>referenced</code>.</p>

#### `let_go_of` {#function-let-go-of}

<div class="function-declaration" id="function-let-go-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a>&gt; let_go_of(
    std::span&lt;<span class="k">const</span> <a href="../../../engine/assets/asset-types.html#symbol-asset-type-id">assets::asset_type_id</a>&gt; types);</code></pre></div>

<p>Lets go of the assets of these types, which the module that defines them must see gone before it can be unloaded, and asks for none of them until <code><a href="#function-ask-again-1">ask_again</a>()</code>. Returns those that were held: the caller has the asset manager unload them.</p>

#### `look_again` {#function-look-again}

<div class="function-declaration" id="function-look-again-1"><pre><code><span class="k">void</span> look_again();</code></pre></div>

<p>Requests the assets that were not there before, once the records of the asset database changed: an import, an undone deletion or a file that came back may have brought them. The editor calls it every frame.</p>

#### `size` {#function-size}

<div class="function-declaration" id="function-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

### Private

#### `request` {#function-request}

<div class="function-declaration" id="function-request-1"><pre><code><span class="k">void</span> request(
    <span class="k">const</span> <a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    <a href="scene-assets-held-asset.html">held_asset</a> &amp;asset);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
