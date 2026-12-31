---
kind: class
---

[Engine](../../../engine.md) → [Scene](../../scene.md) → [scene_manager.h](../scene-manager.md)

# scene_manager
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::scene` |
| Include File Path | `engine/include/conjure/scene/scene_manager.h` |
| Source File Path | `engine/src/scene/scene_manager.cpp` |
| C++ guides | [Scenes, hierarchy and prefabs](../guides/index.md), [Scene files, prefabs and snapshots](../guides/scene-files-and-prefabs.md) |

## Syntax

```cpp
class CONJURE_API scene_manager
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">scene_manager(
    <a href="../../ecs/world/world.html">ecs::world</a> &amp;world,
    <a href="../../assets/asset-manager/asset-manager.html">assets::asset_manager</a> &amp;assets);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~scene_manager();</code></td><td>Drops the load records (and their asset handles); the scene&#x27;s entities stay in the world.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mAssets</code></td><td><code class="signature"><a href="../../assets/asset-manager/asset-manager.html">assets::asset_manager</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mClearing</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKept</code></td><td><code class="signature">std::unordered_set&lt;<a href="../../core/types.html#symbol-u64">u64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLayers</code></td><td><code class="signature"><a href="layer-table.html">layer_table</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLoadOrder</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLoadResults</code></td><td><code class="signature">std::<wbr>unordered_<wbr>map&lt;<wbr>u32,<wbr> <a href="scene-manager-tracked-load.html">tracked_<wbr>load</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Next<wbr>Generation</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">2</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNextRequest</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>On<wbr>Before<wbr>Unload</code></td><td><code class="signature"><a href="../../core/event/event.html">core::<wbr>event</a>&lt;<wbr>scene_<wbr>id,<wbr> std::<wbr>span&lt;<wbr><span class="k">const</span> <a href="../../ecs/entity/entity.html">ecs::<wbr>entity</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOnDestroyed</code></td><td><code class="signature"><a href="../../ecs/observer/observer-id.html">ecs::observer_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOnLoaded</code></td><td><code class="signature"><a href="../../core/event/event.html">core::event</a>&lt;<a href="../scene/scene-id.html">scene_id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>On<wbr>Load<wbr>Failed</code></td><td><code class="signature"><a href="../../core/event/event.html">core::<wbr>event</a>&lt;<wbr>load_<wbr>request_<wbr>id,<wbr> <span class="k">const</span> <a href="../../core/error/error.html">core::<wbr>error</a> &amp;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOnParented</code></td><td><code class="signature"><a href="../../ecs/observer/observer-id.html">ecs::observer_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPending</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="scene-manager-pending-load.html">pending_<wbr>load</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Unloads</code></td><td><code class="signature">std::vector&lt;<a href="../scene/scene-id.html">scene_id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRecords</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="scene-manager-loaded-record.html">loaded_<wbr>record</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScene</code></td><td><code class="signature"><a href="../scene/scene.html">scene</a></code></td><td>—</td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSelf</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="scene-manager.html">scene_<wbr>manager</a> *&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Survivor<wbr>Assets</code></td><td><code class="signature">std::<wbr>unordered_<wbr>map&lt;<wbr>u64,<wbr> <a href="../../assets/asset-manager/asset-load-batch.html">assets::<wbr>asset_<wbr>load_<wbr>batch</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTransforms</code></td><td><code class="signature"><a href="../transform-system/transform-system.html">transform_system</a></code></td><td>—</td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unloading<wbr>All</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unmark<wbr>After<wbr>Change</code></td><td><code class="signature">std::unordered_set&lt;<a href="../../core/types.html#symbol-u64">u64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWorld</code></td><td><code class="signature"><a href="../../ecs/world/world.html">ecs::world</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `active` {#function-active}

<div class="function-declaration" id="function-active-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../scene/scene.html">scene</a> &amp;active() <span class="k">noexcept</span>;</code></pre></div>

<p>The one scene over the world.</p>

<div class="function-declaration" id="function-active-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../scene/scene.html">scene</a> &amp;active() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `apply_pending_loads` {#function-apply-pending-loads}

<div class="function-declaration" id="function-apply-pending-loads-1"><pre><code><span class="k">void</span> apply_pending_loads();</code></pre></div>

<p>Applies pending unloads, then pending loads in request order. A load still in flight stops the pass. A failed asset or a scene left incomplete by a module change drops its request, logs an error and fires <code>on_load_failed</code> without applying the scene.</p>

#### `assets` {#function-assets}

<div class="function-declaration" id="function-assets-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../assets/asset-manager/asset-manager.html">assets::asset_manager</a> &amp;assets() <span class="k">noexcept</span>;</code></pre></div>

<p>The asset manager the scene binds through and loads scene assets from.</p>

#### `capture_records` {#function-capture-records}

<div class="function-declaration" id="function-capture-records-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="scene-records.html">scene_records</a> capture_records() <span class="k">const</span>;</code></pre></div>

<p>Copies the records of the loaded scenes in load order, each with a copy of its asset batch. An editor play session keeps it beside its <code><a href="../scene-snapshot/scene-snapshot.html">scene_snapshot</a></code>: a script that loads or unloads scenes during play changes the records, which <code>scene::restore</code> does not touch. While the copy lives the captured scenes&#x27; assets stay resident, also when a scene unloads during play, so <code>restore_records</code> needs no load.</p>

#### `find_loaded` {#function-find-loaded}

<div class="function-declaration" id="function-find-loaded-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../scene/scene-id.html">scene_id</a>&gt; find_loaded(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;asset) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The oldest loaded scene with this asset id or a file path registered to it, or nullopt.</p>

#### `forget_load_result` {#function-forget-load-result}

<div class="function-declaration" id="function-forget-load-result-1"><pre><code><span class="k">void</span> forget_load_result(
    <a href="load-request-id.html">load_request_id</a> request);</code></pre></div>

<p>Releases the answer without cancelling the load or unloading the scene.</p>

#### `info` {#function-info}

<div class="function-declaration" id="function-info-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="loaded-scene-info.html">loaded_scene_info</a>&gt; info(
    <a href="../scene/scene-id.html">scene_id</a> id) <span class="k">const</span>;</code></pre></div>

<p>The record of a loaded scene with its current roots (gathered on each call), or nullopt.</p>

#### `is_load_pending` {#function-is-load-pending}

<div class="function-declaration" id="function-is-load-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_load_pending(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a request for the asset waits.</p>

#### `is_loaded` {#function-is-loaded}

<div class="function-declaration" id="function-is-loaded-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_loaded(
    <a href="../scene/scene-id.html">scene_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the id names a loaded scene (unload and <code>REPLACE</code> loads retire ids for good).</p>

#### `keep` {#function-keep}

<div class="function-declaration" id="function-keep-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> keep(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> root,
    <span class="k">bool</span> enabled = true);</code></pre></div>

<p>Keeps a live root and its subtree through scene replacement and individual unloads. False for a dead entity, or when marking a non-root or marking during a scene change. Removing a mark works on any live entity. Parenting clears the mark. Reloading may produce a second copy.</p>

#### `layers` {#function-layers}

<div class="function-declaration" id="function-layers-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="layer-table.html">layer_table</a> &amp;layers() <span class="k">noexcept</span>;</code></pre></div>

<p>The layer names, filled by the engine from <code>project.json</code>.</p>

<div class="function-declaration" id="function-layers-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="layer-table.html">layer_table</a> &amp;layers() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `load` {#function-load}

<div class="function-declaration" id="function-load-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../scene/scene-id.html">scene_id</a>&gt; load(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    <a href="../scene-manager.html#symbol-load-mode">load_mode</a> mode = load_mode::REPLACE);</code></pre></div>

<p>Loads a scene asset synchronously (<code>load_blocking</code>, dependencies included) and applies it. Returns <code>LOAD_FAILED</code> when the asset is not a scene, failed to load or still lacks component values after a code module changed. The open scene stays intact. Retry after a successful reread. Returns <code>SCENE_NOT_LOADED</code> when an <code>on_structure_changed</code> handler unloads the scene during loading.</p>

#### `load_error_text` {#function-load-error-text}

<div class="function-declaration" id="function-load-error-text-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string load_error_text(
    <a href="load-request-id.html">load_request_id</a> request) <span class="k">const</span>;</code></pre></div>

<p>A short explanation and next step for a player, empty while waiting or on success. The full diagnostic remains in <code>load_result</code> and the log.</p>

#### `load_file` {#function-load-file}

<div class="function-declaration" id="function-load-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../scene/scene-id.html">scene_id</a>&gt; load_file(
    <a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;fs,
    std::string_view path,
    <a href="../scene-manager.html#symbol-load-mode">load_mode</a> mode = load_mode::REPLACE,
    <a href="../scene-manager.html#symbol-older-scenes">older_scenes</a> older = older_scenes::AS_WRITTEN);</code></pre></div>

<p>Parses a scene file from the file system, applies it and loads the referenced assets as a batch (the record keeps the handles). <code>older</code> says what becomes of a scene from before version 2 (<code><a href="../scene-manager.html#symbol-older-scenes">older_scenes</a></code>). <code>SCENE_NOT_LOADED</code> as for load.</p>

#### `load_result` {#function-load-result}

<div class="function-declaration" id="function-load-result-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../core/result/result.html">core::result</a>&lt;<a href="../scene/scene-id.html">scene_id</a>&gt;&gt; load_result(
    <a href="load-request-id.html">load_request_id</a> request) <span class="k">const</span>;</code></pre></div>

<p>Empty while waiting. Otherwise returns the exact live instance or the load failure. A forgotten request or a scene already replaced or unloaded gives <code>SCENE_NOT_LOADED</code>.</p>

#### `loaded_scenes` {#function-loaded-scenes}

<div class="function-declaration" id="function-loaded-scenes-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="loaded-scene-info.html">loaded_scene_info</a>&gt; loaded_scenes() <span class="k">const</span>;</code></pre></div>

<p>Every loaded scene in load order, with its current roots.</p>

#### `on_before_unload` {#function-on-before-unload}

<div class="function-declaration" id="function-on-before-unload-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/event/event.html">core::event</a>&lt;scene_id, std::span&lt;<span class="k">const</span> <a href="../../ecs/entity/entity.html">ecs::entity</a>&gt;&gt; &amp;on_before_unload() <span class="k">noexcept</span>;</code></pre></div>

<p>Fires before a scene&#x27;s entities die with the roots about to be destroyed (scripting destroys the script instances of the unloading entities here, all of them when nothing else survives); <code>unload_all</code> fires it once more with <code>SCENE_ID_AUTHORED</code> and the remaining roots when any entity is left. <code>unload_leaves_nothing_alive</code> tells a handler whether any entity survives. Handlers may load scenes; one loaded during <code>unload_all</code> is cleared and retired with the rest.</p>

#### `on_load_failed` {#function-on-load-failed}

<div class="function-declaration" id="function-on-load-failed-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/event/event.html">core::event</a>&lt;load_request_id, <span class="k">const</span> <a href="../../core/error/error.html">core::error</a> &amp;&gt; &amp;on_load_failed() <span class="k">noexcept</span>;</code></pre></div>

<p>Fires when a deferred request is dropped: the asset <code>FAILED</code>, is not a scene, or could not be applied.</p>

#### `on_loaded` {#function-on-loaded}

<div class="function-declaration" id="function-on-loaded-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/event/event.html">core::event</a>&lt;<a href="../scene/scene-id.html">scene_id</a>&gt; &amp;on_loaded() <span class="k">noexcept</span>;</code></pre></div>

<p>Fires once a load (synchronous or deferred) has instantiated and ordered its roots.</p>

#### `pending_count` {#function-pending-count}

<div class="function-declaration" id="function-pending-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> pending_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Requests not yet applied.</p>

#### `read_text` {#function-read-text}

<div class="function-declaration" id="function-read-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../prefab-nested/scene-text.html">scene_text</a>&gt; read_text(
    <a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;fs,
    std::string_view path);</code></pre></div>

<p>Reads a scene file as <code>load_file</code> does, without loading it: what its text keeps beside the entities. For a scene that was loaded from its asset and is to be written by an editor. Such a scene&#x27;s entities are as its file wrote them, so a scene from before version 2 is read <code>AS_WRITTEN</code> here.</p>

#### `release_component_values` {#function-release-component-values}

<div class="function-declaration" id="function-release-component-values-1"><pre><code><span class="k">void</span> release_component_values(
    std::span&lt;<span class="k">const</span> <a href="../../ecs/component/component-id.html">ecs::component_id</a>&gt; components);</code></pre></div>

<p>A module whose code made the values of <code>components</code> is about to close: the texts kept for the loaded scenes swap the prefab versions they hold for ones without those values (<code>without_component_values</code>). The asset manager calls this through its release listener.</p>

#### `request_load` {#function-request-load}

<div class="function-declaration" id="function-request-load-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="load-request-id.html">load_request_id</a> request_load(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    <a href="../scene-manager.html#symbol-load-mode">load_mode</a> mode = load_mode::REPLACE);</code></pre></div>

<p>Queues an asynchronous load applied by <code>apply_pending_loads</code> once the asset is resident. Like load and <code>load_file</code> it replaces the loaded scenes and the authored entities unless mode is <code>ADDITIVE</code>.</p>

#### `request_tracked_load` {#function-request-tracked-load}

<div class="function-declaration" id="function-request-tracked-load-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="load-request-id.html">load_request_id</a> request_tracked_load(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    <a href="../scene-manager.html#symbol-load-mode">load_mode</a> mode = load_mode::REPLACE,
    std::string_view path = {});</code></pre></div>

<p>Queues the same load as <code>request_load</code>, retaining its individual answer until <code>forget_load_result</code> or <code>restore_records</code>. A retry has a new request even if the scene is already resident. Supply the path if known. Otherwise the level&#x27;s name is used once the file can be read.</p>

#### `request_unload` {#function-request-unload}

<div class="function-declaration" id="function-request-unload-1"><pre><code><span class="k">void</span> request_unload(
    <a href="../scene/scene-id.html">scene_id</a> id);</code></pre></div>

<p>Queues an unload applied at the next <code>apply_pending_loads</code>; unknown ids are ignored.</p>

#### `restore_records` {#function-restore-records}

<div class="function-declaration" id="function-restore-records-1"><pre><code><span class="k">void</span> restore_records(
    <span class="k">const</span> <a href="scene-records.html">scene_records</a> &amp;records);</code></pre></div>

<p>Puts the records back as <code>capture_records</code> copied them, once <code>scene::restore</code> has put the entities back with their root owners. Every scene loaded now is retired without touching an entity (<code>on_before_unload</code> does not fire: the restore already replaced the entities); each copied scene is loaded again under its own id (slot and generation, which the restored roots&#x27; owners name) with the copied batch, in the copied order. Every pending load and unload is dropped, one asked for before the capture as well, so none lands on the restored scene later; a dropped load fires no <code>on_load_failed</code>. Ids handed out since the capture stay retired: generations are not reused. An empty set retires every record (a restore that failed and left the scene empty). Unlike unload, it does not run <code>asset_manager::collect</code>, which would also release assets the restored scene names through weak references but no record holds (a prefab an editor command loaded): what only the retired records&#x27; batches held goes at the next collect. A copy whose id is invalid or names a slot already restored is skipped (asserted).</p>

#### `text_of` {#function-text-of}

<div class="function-declaration" id="function-text-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::shared_ptr&lt;<span class="k">const</span> <a href="../prefab-nested/scene-text.html">scene_text</a>&gt; text_of(
    <a href="../scene/scene-id.html">scene_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What <code>load_file</code> kept of a scene&#x27;s text beside its entities (<code>prefab_nested.h</code>), so that whoever writes the scene again can say what the text said and no entity shows. <code>nullptr</code> for a scene that is not loaded, and for one loaded from its asset: a running game does not write its scenes. It is the text as the file had it: whoever saves the scene keeps what <code>write_scene_text</code> returns for the save after that.</p>

#### `transforms` {#function-transforms}

<div class="function-declaration" id="function-transforms-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../transform-system/transform-system.html">transform_system</a> &amp;transforms() <span class="k">noexcept</span>;</code></pre></div>

<p>The propagation system <code>register_systems</code> adds to the scheduler (the engine sets its interpolation once from <code>time.interpolatePhysics</code> and the editor updates it when play changes state).</p>

#### `unload` {#function-unload}

<div class="function-declaration" id="function-unload-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; unload(
    <a href="../scene/scene-id.html">scene_id</a> id);</code></pre></div>

<p>Emits <code>on_before_unload</code>, destroys unkept roots in reverse order, drops the scene&#x27;s asset handles and runs <code>asset_manager::collect</code>. <code>SCENE_NOT_LOADED</code> for an unknown id.</p>

#### `unload_all` {#function-unload-all}

<div class="function-declaration" id="function-unload-all-1"><pre><code><span class="k">void</span> unload_all();</code></pre></div>

<p>Forgets kept roots, unloads every scene in reverse order, then clears authored entities. <code>unload_all</code> fires <code>on_before_unload</code> once more with <code>SCENE_ID_AUTHORED</code> and the remaining roots when any entity is left. A scene an <code>on_before_unload</code> handler loads meanwhile is cleared and retired with the rest, so no scene is loaded afterwards.</p>

#### `unload_leaves_nothing_alive` {#function-unload-leaves-nothing-alive}

<div class="function-declaration" id="function-unload-leaves-nothing-alive-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> unload_leaves_nothing_alive(
    <a href="../scene/scene-id.html">scene_id</a> id,
    std::span&lt;<span class="k">const</span> <a href="../../ecs/entity/entity.html">ecs::entity</a>&gt; roots,
    std::vector&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>&gt; &amp;unloading) <span class="k">const</span>;</code></pre></div>

<p>For an <code>on_before_unload</code> handler: whether the unload it is told about leaves no entity alive. True for <code>SCENE_ID_AUTHORED</code> with no kept roots and otherwise when the subtrees of <code>roots</code> are every entity of the world. The whole world is counted, not the loaded scene records, so entities that belong to no record keep it <code>false</code>: an unsaved editor scene&#x27;s authored entities, the roots scripts spawn at run time. <code>unloading</code> is cleared, then receives the subtrees of <code>roots</code> depth first (empty for a full clear, including raw entities in a selective final pass). This decides which script instances an unload destroys and when the script asset holds end, so both follow one rule.</p>

#### `unloading_all` {#function-unloading-all}

<div class="function-declaration" id="function-unloading-all-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> unloading_all() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True during <code>unload_all</code>, including the unloads before a replacement. A listener can keep shared assets across the change even when spawned entities outlive the outgoing scene roots.</p>

### Private

#### `allocate_record` {#function-allocate-record}

<div class="function-declaration" id="function-allocate-record-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> allocate_record();</code></pre></div>

#### `apply_document` {#function-apply-document}

<div class="function-declaration" id="function-apply-document-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../scene/scene-id.html">scene_id</a>&gt; apply_document(
    <span class="k">const</span> <a href="../scene-serializer/scene-document.html">scene_document</a> &amp;document,
    <a href="../scene-manager.html#symbol-load-mode">load_mode</a> mode,
    <a href="../../assets/asset-manager/asset-load-batch.html">assets::asset_load_batch</a> batch,
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;asset,
    std::string path,
    std::shared_ptr&lt;<span class="k">const</span> <a href="../prefab-nested/scene-text.html">scene_text</a>&gt; text = nullptr);</code></pre></div>

#### `collect_owned_roots` {#function-collect-owned-roots}

<div class="function-declaration" id="function-collect-owned-roots-1"><pre><code><span class="k">void</span> collect_owned_roots(
    <a href="../scene/scene-id.html">scene_id</a> id,
    std::vector&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>&gt; &amp;out) <span class="k">const</span>;</code></pre></div>

#### `collect_remaining_roots` {#function-collect-remaining-roots}

<div class="function-declaration" id="function-collect-remaining-roots-1"><pre><code><span class="k">void</span> collect_remaining_roots(
    std::vector&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>&gt; &amp;roots) <span class="k">const</span>;</code></pre></div>

#### `find_record` {#function-find-record}

<div class="function-declaration" id="function-find-record-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="scene-manager-loaded-record.html">loaded_record</a> *find_record(
    <a href="../scene/scene-id.html">scene_id</a> id) <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-find-record-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="scene-manager-loaded-record.html">loaded_record</a> *find_record(
    <a href="../scene/scene-id.html">scene_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `finish_change` {#function-finish-change}

<div class="function-declaration" id="function-finish-change-1"><pre><code><span class="k">void</span> finish_change(
    <span class="k">bool</span> nested);</code></pre></div>

#### `finish_load` {#function-finish-load}

<div class="function-declaration" id="function-finish-load-1"><pre><code><span class="k">void</span> finish_load(
    <a href="load-request-id.html">load_request_id</a> request,
    <span class="k">const</span> <a href="../../core/result/result.html">core::result</a>&lt;<a href="../scene/scene-id.html">scene_id</a>&gt; &amp;result);</code></pre></div>

#### `hold_kept_assets` {#function-hold-kept-assets}

<div class="function-declaration" id="function-hold-kept-assets-1"><pre><code><span class="k">void</span> hold_kept_assets();</code></pre></div>

#### `retire_record` {#function-retire-record}

<div class="function-declaration" id="function-retire-record-1"><pre><code><span class="k">void</span> retire_record(
    <a href="../scene/scene-id.html">scene_id</a> id);</code></pre></div>

#### `retire_scenes` {#function-retire-scenes}

<div class="function-declaration" id="function-retire-scenes-1"><pre><code><span class="k">void</span> retire_scenes();</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
